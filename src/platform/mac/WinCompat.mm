// macOS : implémentation de la couche de compatibilité Win32 (voir WinCompat.h, docs/MAC.md).
#include "platform/mac/WinCompat.h"

#import <Cocoa/Cocoa.h>
#include <copyfile.h>
#include <dirent.h>
#include <fnmatch.h>
#include <mach/mach_time.h>
#include <sys/stat.h>
#include <sys/time.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

// --- Chaînes ----------------------------------------------------------------------------------------
namespace {
// Décode un caractère UTF-8 ; renvoie le nombre d'octets lus (1 si invalide : caractère de remplacement)
int DecodeUtf8(const unsigned char* s, int avail, uint32_t* cp)
{
    const unsigned char c = s[0];
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (!n || n > avail) { *cp = 0xFFFD; return 1; }
    uint32_t v = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
    for (int i = 1; i < n; ++i)
    {
        if ((s[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return 1; }
        v = (v << 6) | (s[i] & 0x3F);
    }
    *cp = v;
    return n;
}
int EncodeUtf8(uint32_t cp, char* out)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000)
    {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp > 0x10FFFF) cp = 0xFFFD;
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

std::string Utf8(const wchar_t* w)
{
    std::string s;
    if (!w) return s;
    char buf[4];
    for (; *w; ++w) s.append(buf, (size_t)EncodeUtf8((uint32_t)*w, buf));
    return s;
}
// Chemin Windows -> POSIX : « \ » -> « / »
std::string PosixPath(const wchar_t* w)
{
    std::string s = Utf8(w);
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}
std::string PosixPath(const char* p)
{
    std::string s = p ? p : "";
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}
std::wstring Wide(const char* s)
{
    std::wstring w;
    const int len = (int)std::strlen(s);
    for (int i = 0; i < len;)
    {
        uint32_t cp;
        i += DecodeUtf8((const unsigned char*)s + i, len - i, &cp);
        w.push_back((wchar_t)cp);
    }
    return w;
}

thread_local DWORD t_lastError = 0;
void SetErrorFromErrno()
{
    switch (errno)
    {
    case ENOENT:  t_lastError = ERROR_FILE_NOT_FOUND; break;
    case ENOTDIR: t_lastError = ERROR_PATH_NOT_FOUND; break;
    case EACCES: case EPERM: t_lastError = ERROR_ACCESS_DENIED; break;
    case EEXIST:  t_lastError = ERROR_ALREADY_EXISTS; break;
    default:      t_lastError = (DWORD)errno; break;
    }
}
BOOL Result(bool ok)
{
    if (ok) t_lastError = 0;
    else SetErrorFromErrno();
    return ok ? TRUE : FALSE;
}
} // namespace

int MultiByteToWideChar(UINT, DWORD, const char* src, int srcLen, wchar_t* dst, int dstLen)
{
    if (!src) return 0;
    const bool terminated = srcLen < 0;
    if (terminated) srcLen = (int)std::strlen(src);
    int count = 0;
    for (int i = 0; i < srcLen;)
    {
        uint32_t cp;
        i += DecodeUtf8((const unsigned char*)src + i, srcLen - i, &cp);
        if (dst && dstLen > 0)
        {
            if (count >= dstLen) return 0;
            dst[count] = (wchar_t)cp;
        }
        ++count;
    }
    if (terminated)
    {
        if (dst && dstLen > 0)
        {
            if (count >= dstLen) return 0;
            dst[count] = 0;
        }
        ++count;
    }
    return count;
}

int WideCharToMultiByte(UINT, DWORD, const wchar_t* src, int srcLen, char* dst, int dstLen, const char*, BOOL* usedDef)
{
    if (usedDef) *usedDef = FALSE;
    if (!src) return 0;
    const bool terminated = srcLen < 0;
    if (terminated) srcLen = (int)wcslen(src);
    int count = 0;
    char buf[4];
    for (int i = 0; i < srcLen; ++i)
    {
        const int n = EncodeUtf8((uint32_t)src[i], buf);
        if (dst && dstLen > 0)
        {
            if (count + n > dstLen) return 0;
            std::memcpy(dst + count, buf, (size_t)n);
        }
        count += n;
    }
    if (terminated)
    {
        if (dst && dstLen > 0)
        {
            if (count >= dstLen) return 0;
            dst[count] = 0;
        }
        ++count;
    }
    return count;
}

// --- Fichiers ---------------------------------------------------------------------------------------
FILE* _wfopen(const wchar_t* name, const wchar_t* mode)
{
    FILE* f = std::fopen(PosixPath(name).c_str(), Utf8(mode).c_str());
    Result(f != nullptr);
    return f;
}

namespace {
DWORD AttributesOf(const std::string& p)
{
    struct stat st{};
    if (stat(p.c_str(), &st) != 0) { SetErrorFromErrno(); return INVALID_FILE_ATTRIBUTES; }
    DWORD a = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    const char* base = std::strrchr(p.c_str(), '/');
    if (base && base[1] == '.') a |= FILE_ATTRIBUTE_HIDDEN;
    return a;
}
void ToFileTime(const struct timespec& ts, FILETIME* ft)
{
    // Intervalles de 100 ns depuis le 1er janvier 1601
    const unsigned long long v = ((unsigned long long)ts.tv_sec + 11644473600ULL) * 10000000ULL + (unsigned long long)ts.tv_nsec / 100;
    ft->dwLowDateTime = (DWORD)(v & 0xFFFFFFFF);
    ft->dwHighDateTime = (DWORD)(v >> 32);
}
}

DWORD GetFileAttributesA(const char* path) { return AttributesOf(PosixPath(path)); }
DWORD GetFileAttributesW(const wchar_t* path) { return AttributesOf(PosixPath(path)); }
BOOL DeleteFileW(const wchar_t* path) { return Result(unlink(PosixPath(path).c_str()) == 0); }
BOOL RemoveDirectoryW(const wchar_t* path) { return Result(rmdir(PosixPath(path).c_str()) == 0); }
BOOL CreateDirectoryW(const wchar_t* path, void*) { return Result(mkdir(PosixPath(path).c_str(), 0755) == 0); }
BOOL MoveFileW(const wchar_t* from, const wchar_t* to)
{
    const std::string t = PosixPath(to);
    struct stat st{};
    if (stat(t.c_str(), &st) == 0) { t_lastError = ERROR_ALREADY_EXISTS; return FALSE; }
    return Result(rename(PosixPath(from).c_str(), t.c_str()) == 0);
}
BOOL MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD flags)
{
    const std::string f = PosixPath(from), t = PosixPath(to);
    if (!(flags & MOVEFILE_REPLACE_EXISTING))
    {
        struct stat st{};
        if (stat(t.c_str(), &st) == 0) { t_lastError = ERROR_ALREADY_EXISTS; return FALSE; }
    }
    if (rename(f.c_str(), t.c_str()) == 0) { t_lastError = 0; return TRUE; }
    if (errno == EXDEV && (flags & MOVEFILE_COPY_ALLOWED))   // autre volume : copie puis suppression
    {
        if (copyfile(f.c_str(), t.c_str(), nullptr, COPYFILE_ALL) == 0 && unlink(f.c_str()) == 0) { t_lastError = 0; return TRUE; }
    }
    SetErrorFromErrno();
    return FALSE;
}
BOOL CopyFileW(const wchar_t* from, const wchar_t* to, BOOL failIfExists)
{
    const std::string t = PosixPath(to);
    if (failIfExists)
    {
        struct stat st{};
        if (stat(t.c_str(), &st) == 0) { t_lastError = ERROR_FILE_EXISTS; return FALSE; }
    }
    return Result(copyfile(PosixPath(from).c_str(), t.c_str(), nullptr, COPYFILE_ALL) == 0);
}

BOOL GetFileAttributesExW(const wchar_t* path, GET_FILEEX_INFO_LEVELS, void* out)
{
    struct stat st{};
    const std::string p = PosixPath(path);
    if (stat(p.c_str(), &st) != 0) { SetErrorFromErrno(); return FALSE; }
    auto* d = (WIN32_FILE_ATTRIBUTE_DATA*)out;
    *d = WIN32_FILE_ATTRIBUTE_DATA{};
    d->dwFileAttributes = AttributesOf(p);
    d->nFileSizeLow = (DWORD)((unsigned long long)st.st_size & 0xFFFFFFFF);
    d->nFileSizeHigh = (DWORD)((unsigned long long)st.st_size >> 32);
    ToFileTime(st.st_mtimespec, &d->ftLastWriteTime);
    ToFileTime(st.st_atimespec, &d->ftLastAccessTime);
    ToFileTime(st.st_birthtimespec, &d->ftCreationTime);
    t_lastError = 0;
    return TRUE;
}

namespace {
struct FindState { DIR* dir = nullptr; std::string folder, mask; };
bool NextMatch(FindState* fs, WIN32_FIND_DATAW* data)
{
    while (dirent* e = readdir(fs->dir))
    {
        if (fnmatch(fs->mask.c_str(), e->d_name, FNM_CASEFOLD) != 0) continue;
        const std::string full = fs->folder + "/" + e->d_name;
        struct stat st{};
        *data = WIN32_FIND_DATAW{};
        if (stat(full.c_str(), &st) == 0)
        {
            data->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            data->nFileSizeLow = (DWORD)((unsigned long long)st.st_size & 0xFFFFFFFF);
            data->nFileSizeHigh = (DWORD)((unsigned long long)st.st_size >> 32);
            ToFileTime(st.st_mtimespec, &data->ftLastWriteTime);
            ToFileTime(st.st_birthtimespec, &data->ftCreationTime);
        }
        if (e->d_name[0] == '.') data->dwFileAttributes |= FILE_ATTRIBUTE_HIDDEN;
        const std::wstring w = Wide(e->d_name);
        wcsncpy(data->cFileName, w.c_str(), MAX_PATH - 1);
        return true;
    }
    return false;
}
}

HANDLE FindFirstFileW(const wchar_t* pattern, WIN32_FIND_DATAW* data)
{
    std::string p = PosixPath(pattern);
    const size_t slash = p.find_last_of('/');
    auto* fs = new FindState;
    fs->folder = slash == std::string::npos ? "." : p.substr(0, slash);
    fs->mask = slash == std::string::npos ? p : p.substr(slash + 1);
    if (fs->mask == "*.*") fs->mask = "*";
    fs->dir = opendir(fs->folder.c_str());
    if (!fs->dir || !NextMatch(fs, data))
    {
        SetErrorFromErrno();
        if (fs->dir) { closedir(fs->dir); t_lastError = ERROR_FILE_NOT_FOUND; }
        delete fs;
        return INVALID_HANDLE_VALUE;
    }
    return (HANDLE)fs;
}
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW* data)
{
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    return NextMatch((FindState*)h, data) ? TRUE : FALSE;
}
BOOL FindClose(HANDLE h)
{
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    auto* fs = (FindState*)h;
    if (fs->dir) closedir(fs->dir);
    delete fs;
    return TRUE;
}

DWORD GetLastError() { return t_lastError; }
void SetLastError(DWORD e) { t_lastError = e; }

namespace {
std::string EnvValue(const char* name)
{
    if (!strcasecmp(name, "APPDATA") || !strcasecmp(name, "LOCALAPPDATA"))
    {
        const char* home = std::getenv("HOME");
        return home ? std::string(home) + "/Library/Application Support" : std::string();
    }
    const char* v = std::getenv(name);
    return v ? v : "";
}
}
DWORD GetEnvironmentVariableA(const char* name, char* buf, DWORD size)
{
    const std::string v = EnvValue(name);
    if (v.empty()) return 0;
    if (!buf || size <= v.size()) return (DWORD)v.size() + 1;
    std::memcpy(buf, v.c_str(), v.size() + 1);
    return (DWORD)v.size();
}
DWORD GetEnvironmentVariableW(const wchar_t* name, wchar_t* buf, DWORD size)
{
    const std::wstring v = Wide(EnvValue(Utf8(name).c_str()).c_str());
    if (v.empty()) return 0;
    if (!buf || size <= v.size()) return (DWORD)v.size() + 1;
    wcsncpy(buf, v.c_str(), v.size() + 1);
    return (DWORD)v.size();
}

// --- Temps ------------------------------------------------------------------------------------------
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f)
{
    f->QuadPart = 1000000000LL;   // nanosecondes
    return TRUE;
}
BOOL QueryPerformanceCounter(LARGE_INTEGER* c)
{
    static mach_timebase_info_data_t tb = [] { mach_timebase_info_data_t t{}; mach_timebase_info(&t); return t; }();
    c->QuadPart = (long long)(mach_absolute_time() * tb.numer / tb.denom);
    return TRUE;
}
unsigned long long GetTickCount64()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (unsigned long long)c.QuadPart / 1000000ULL;
}
void GetSystemTimeAsFileTime(FILETIME* ft)
{
    struct timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    ToFileTime(ts, ft);
}

// --- Fenêtres ---------------------------------------------------------------------------------------
namespace {
NSWindow* WindowOf(HWND h)
{
    if (!h) return nil;
    id o = (id)h;
    if ([o isKindOfClass:[NSWindow class]]) return (NSWindow*)o;
    if ([o isKindOfClass:[NSView class]]) return [(NSView*)o window];
    return nil;
}
}

BOOL IsIconic(HWND h)
{
    NSWindow* w = WindowOf(h);
    return w && [w isMiniaturized] ? TRUE : FALSE;
}

HWND GetAncestor(HWND h, UINT flags)
{
    if (!h) return nullptr;
    if (flags == GA_PARENT) return GetParent(h);
    NSWindow* w = WindowOf(h);
    if (!w) return h;
    if (flags == GA_ROOTOWNER)   // remonte les fenêtres propriétaires (fenêtres enfants Cocoa)
        while ([w parentWindow]) w = [w parentWindow];
    return (HWND)[w contentView];
}

int MapWindowPoints(HWND from, HWND to, POINT* pts, UINT count)
{
    for (UINT i = 0; i < count; ++i)
    {
        if (from) ClientToScreen(from, &pts[i]);
        if (to) ScreenToClient(to, &pts[i]);
    }
    return 0;
}

BOOL RedrawWindow(HWND h, const RECT* r, void*, UINT flags)
{
    if (!h) return FALSE;
    if (flags & (RDW_INVALIDATE | RDW_ERASE | RDW_FRAME)) InvalidateRect(h, r, FALSE);
    if (flags & RDW_UPDATENOW) UpdateWindow(h);
    return TRUE;
}

// Sous-classement : une chaîne de procédures par fenêtre, posée devant la procédure SWELL d'origine
namespace {
struct Sub { SUBCLASSPROC proc; UINT_PTR id; DWORD_PTR data; };
struct Chain { WNDPROC original = nullptr; std::vector<Sub> subs; };
std::map<HWND, Chain> g_chains;
// Procédure en cours d'appel par fenêtre (DefSubclassProc passe à la suivante)
struct Frame { HWND h; size_t next; };
std::vector<Frame> g_frames;

LRESULT CallFrom(HWND h, size_t index, UINT msg, WPARAM wp, LPARAM lp)
{
    auto it = g_chains.find(h);
    if (it == g_chains.end()) return DefWindowProc(h, msg, wp, lp);
    Chain& c = it->second;
    if (index >= c.subs.size())
    {
        WNDPROC orig = c.original;
        if (msg == WM_NCDESTROY) g_chains.erase(it);   // fenêtre détruite : chaîne oubliée
        return orig ? orig(h, msg, wp, lp) : DefWindowProc(h, msg, wp, lp);
    }
    // Copie : la procédure peut retirer son sous-classement pendant l'appel
    const Sub s = c.subs[c.subs.size() - 1 - index];   // la dernière posée passe en premier
    g_frames.push_back({ h, index + 1 });
    const LRESULT r = s.proc(h, msg, wp, lp, s.id, s.data);
    g_frames.pop_back();
    return r;
}
LRESULT ChainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) { return CallFrom(h, 0, msg, wp, lp); }
}

BOOL SetWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data)
{
    if (!h || !proc) return FALSE;
    auto it = g_chains.find(h);
    if (it == g_chains.end())
    {
        WNDPROC orig = (WNDPROC)GetWindowLong(h, GWL_WNDPROC);
        if (!orig) return FALSE;   // fenêtre qui n'est pas de SWELL : pas de procédure à chaîner
        Chain c;
        c.original = orig;
        it = g_chains.emplace(h, std::move(c)).first;
        SetWindowLong(h, GWL_WNDPROC, (LONG_PTR)&ChainProc);
    }
    for (Sub& s : it->second.subs)
        if (s.proc == proc && s.id == id) { s.data = data; return TRUE; }
    it->second.subs.push_back({ proc, id, data });
    return TRUE;
}

BOOL RemoveWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id)
{
    auto it = g_chains.find(h);
    if (it == g_chains.end()) return FALSE;
    auto& v = it->second.subs;
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].proc == proc && v[i].id == id) { v.erase(v.begin() + (long)i); break; }
    // Plus aucune procédure, et aucune en cours d'appel : on rend la procédure d'origine
    if (v.empty())
    {
        bool busy = false;
        for (const Frame& f : g_frames) if (f.h == h) busy = true;
        if (!busy)
        {
            if ((WNDPROC)GetWindowLong(h, GWL_WNDPROC) == &ChainProc) SetWindowLong(h, GWL_WNDPROC, (LONG_PTR)it->second.original);
            g_chains.erase(it);
        }
    }
    return TRUE;
}

LRESULT DefSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    for (size_t i = g_frames.size(); i-- > 0;)
        if (g_frames[i].h == h) return CallFrom(h, g_frames[i].next, msg, wp, lp);
    return CallFrom(h, 0, msg, wp, lp);
}

// --- Écrans -----------------------------------------------------------------------------------------
namespace {
struct MonSearch { RECT r; HMONITOR best; long long bestArea; HMONITOR first; long long bestDist; HMONITOR nearest; };
long long Overlap(const RECT& a, const RECT& b)
{
    // Rectangles SWELL : top et bottom peuvent être inversés (y vers le haut)
    const long ay0 = std::min(a.top, a.bottom), ay1 = std::max(a.top, a.bottom);
    const long by0 = std::min(b.top, b.bottom), by1 = std::max(b.top, b.bottom);
    const long w = std::min(a.right, b.right) - std::max(a.left, b.left);
    const long h = std::min(ay1, by1) - std::max(ay0, by0);
    return w > 0 && h > 0 ? (long long)w * h : 0;
}
BOOL MonProc(HMONITOR m, HDC, LPRECT mr, LPARAM lp)
{
    auto* s = (MonSearch*)lp;
    if (!s->first) s->first = m;
    RECT mrc = *mr;
    rvf::mac::FlipRect(&mrc);   // écran SWELL (y vers le haut) -> nos coordonnées
    mr = &mrc;
    const long long a = Overlap(*mr, s->r);
    if (a > s->bestArea) { s->bestArea = a; s->best = m; }
    const long cx = (s->r.left + s->r.right) / 2, cy = (s->r.top + s->r.bottom) / 2;
    const long mx = (mr->left + mr->right) / 2, my = (mr->top + mr->bottom) / 2;
    const long long d = (long long)(cx - mx) * (cx - mx) + (long long)(cy - my) * (cy - my);
    if (!s->nearest || d < s->bestDist) { s->bestDist = d; s->nearest = m; }
    return TRUE;
}
}

HMONITOR MonitorFromRect(const RECT* r, DWORD flags)
{
    MonSearch s{ *r, nullptr, 0, nullptr, 0, nullptr };
    EnumDisplayMonitors(nullptr, nullptr, MonProc, (LPARAM)&s);
    if (s.best) return s.best;
    if (flags == MONITOR_DEFAULTTONEAREST) return s.nearest;
    if (flags == MONITOR_DEFAULTTOPRIMARY) return s.first;
    return nullptr;
}
HMONITOR MonitorFromPoint(POINT pt, DWORD flags)
{
    const RECT r{ pt.x, pt.y, pt.x + 1, pt.y + 1 };
    return MonitorFromRect(&r, flags);
}
HMONITOR MonitorFromWindow(HWND h, DWORD flags)
{
    RECT r{};
    GetWindowRect(h, &r);
    return MonitorFromRect(&r, flags);
}

// --- Divers fichiers --------------------------------------------------------------------------------
#include <sys/mount.h>
#include <mach-o/dyld.h>
#include <dlfcn.h>

int _wstat64(const wchar_t* path, struct stat* st) { return stat(PosixPath(path).c_str(), st); }
BOOL SetFileAttributesW(const wchar_t*, DWORD) { return TRUE; }
BOOL CreateHardLinkW(const wchar_t* link, const wchar_t* target, void*)
{
    return Result(::link(PosixPath(target).c_str(), PosixPath(link).c_str()) == 0);
}
BOOL GetDiskFreeSpaceExW(const wchar_t* dir, ULARGE_INTEGER* freeToCaller, ULARGE_INTEGER* total, ULARGE_INTEGER* totalFree)
{
    struct statfs fs{};
    if (statfs(PosixPath(dir).c_str(), &fs) != 0) { SetErrorFromErrno(); return FALSE; }
    const unsigned long long bs = (unsigned long long)fs.f_bsize;
    if (freeToCaller) freeToCaller->QuadPart = bs * fs.f_bavail;
    if (total) total->QuadPart = bs * fs.f_blocks;
    if (totalFree) totalFree->QuadPart = bs * fs.f_bfree;
    return TRUE;
}
DWORD GetModuleFileNameW(HINSTANCE inst, wchar_t* out, DWORD size)
{
    char buf[4096] = {};
    DWORD n = 0;
    for (uint32_t i = 0; inst && i < _dyld_image_count(); ++i)
        if ((const void*)_dyld_get_image_header(i) == inst)
        {
            std::strncpy(buf, _dyld_get_image_name(i), sizeof(buf) - 1);
            n = (DWORD)std::strlen(buf);
            break;
        }
    if (!n) n = GetModuleFileName(inst, buf, sizeof(buf));
    if (!n || !out || !size) return 0;
    const int w = MultiByteToWideChar(CP_UTF8, 0, buf, -1, out, (int)size);
    return w > 0 ? (DWORD)(w - 1) : 0;
}

namespace {
// Filtre Windows (wchar_t, doubles zéros) -> liste SWELL (UTF-8, même format)
std::string FilterUtf8(const wchar_t* f)
{
    std::string out;
    if (!f) return out;
    while (*f)
    {
        out += Utf8(f);
        out.push_back(0);
        f += wcslen(f) + 1;
    }
    out.push_back(0);
    return out;
}
void SetResult(OPENFILENAMEW* ofn, const char* path)
{
    if (!ofn->lpstrFile || !ofn->nMaxFile) return;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, ofn->lpstrFile, (int)ofn->nMaxFile);
    ofn->lpstrFile[ofn->nMaxFile - 1] = 0;
}
}

BOOL GetOpenFileNameW(OPENFILENAMEW* ofn)
{
    const std::string filter = FilterUtf8(ofn->lpstrFilter);
    const std::string title = Utf8(ofn->lpstrTitle ? ofn->lpstrTitle : L"Open");
    const std::string dir = PosixPath(ofn->lpstrInitialDir);
    char* r = BrowseForFiles(title.c_str(), dir.empty() ? nullptr : dir.c_str(), nullptr, false,
                             filter.size() > 1 ? filter.c_str() : nullptr);
    if (!r) return FALSE;
    SetResult(ofn, r);
    free(r);
    return TRUE;
}

BOOL GetSaveFileNameW(OPENFILENAMEW* ofn)
{
    const std::string filter = FilterUtf8(ofn->lpstrFilter);
    const std::string title = Utf8(ofn->lpstrTitle ? ofn->lpstrTitle : L"Save");
    std::string dir = PosixPath(ofn->lpstrInitialDir), file = PosixPath(ofn->lpstrFile);
    // Nom proposé avec son dossier : séparé pour la boîte de macOS
    if (const size_t k = file.find_last_of('/'); k != std::string::npos)
    {
        if (dir.empty()) dir = file.substr(0, k);
        file = file.substr(k + 1);
    }
    char out[4096] = {};
    if (!BrowseForSaveFile(title.c_str(), dir.empty() ? nullptr : dir.c_str(), file.empty() ? nullptr : file.c_str(),
                           filter.size() > 1 ? filter.c_str() : nullptr, out, sizeof(out)))
        return FALSE;
    std::string path = out;
    // Extension par défaut si l'utilisateur n'en a pas mis
    if (ofn->lpstrDefExt && *ofn->lpstrDefExt)
    {
        const size_t slash = path.find_last_of('/'), dot = path.find_last_of('.');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) path += "." + Utf8(ofn->lpstrDefExt);
    }
    SetResult(ofn, path.c_str());
    return TRUE;
}

BOOL CopyFileExW(const wchar_t* from, const wchar_t* to, LPPROGRESS_ROUTINE progress, void* data, BOOL* cancel, DWORD)
{
    if (cancel && *cancel) return FALSE;
    if (!CopyFileW(from, to, FALSE)) return FALSE;
    if (progress)
    {
        struct stat st{};
        LARGE_INTEGER size{};
        if (stat(PosixPath(to).c_str(), &st) == 0) size.QuadPart = (long long)st.st_size;
        if (progress(size, size, size, size, 1, 0, nullptr, nullptr, data) == PROGRESS_CANCEL) return FALSE;
    }
    return TRUE;
}

// Versions UTF-8 (chemins de std::filesystem)
FILE* _wfopen(const char* name, const wchar_t* mode)
{
    FILE* f = std::fopen(PosixPath(name).c_str(), Utf8(mode).c_str());
    Result(f != nullptr);
    return f;
}
BOOL CopyFileW(const char* from, const char* to, BOOL failIfExists) { return CopyFileW(Wide(from).c_str(), Wide(to).c_str(), failIfExists); }
BOOL MoveFileExW(const char* from, const char* to, DWORD flags) { return MoveFileExW(Wide(from).c_str(), Wide(to).c_str(), flags); }
BOOL DeleteFileW(const char* path) { return Result(unlink(PosixPath(path).c_str()) == 0); }
BOOL CreateHardLinkW(const char* link, const char* target, void*)
{
    return Result(::link(PosixPath(target).c_str(), PosixPath(link).c_str()) == 0);
}
BOOL CopyFileExW(const char* from, const char* to, LPPROGRESS_ROUTINE progress, void* data, BOOL* cancel, DWORD flags)
{
    return CopyFileExW(Wide(from).c_str(), Wide(to).c_str(), progress, data, cancel, flags);
}
BOOL GetDiskFreeSpaceExW(const char* dir, ULARGE_INTEGER* freeToCaller, ULARGE_INTEGER* total, ULARGE_INTEGER* totalFree)
{
    return GetDiskFreeSpaceExW(Wide(dir).c_str(), freeToCaller, total, totalFree);
}
DWORD GetFileAttributesW(const char* path) { return AttributesOf(PosixPath(path)); }

BOOL GetModuleHandleExW(DWORD, const wchar_t* addr, HMODULE* out)
{
    Dl_info di{};
    if (!dladdr((const void*)addr, &di) || !di.dli_fbase) { if (out) *out = nullptr; return FALSE; }
    if (out) *out = (HMODULE)di.dli_fbase;
    return TRUE;
}

void GetLocalTime(SYSTEMTIME* st)
{
    struct timeval tv{};
    gettimeofday(&tv, nullptr);
    const time_t t = tv.tv_sec;
    struct tm lt{};
    localtime_r(&t, &lt);
    st->wYear = (WORD)(lt.tm_year + 1900);
    st->wMonth = (WORD)(lt.tm_mon + 1);
    st->wDayOfWeek = (WORD)lt.tm_wday;
    st->wDay = (WORD)lt.tm_mday;
    st->wHour = (WORD)lt.tm_hour;
    st->wMinute = (WORD)lt.tm_min;
    st->wSecond = (WORD)lt.tm_sec;
    st->wMilliseconds = (WORD)(tv.tv_usec / 1000);
}

// --- Coordonnées écran retournées (voir WinCompat.h) ------------------------------------------------
namespace rvf::mac {

// Hauteur de l'écran principal (celui de la barre de menus) : même référence que SWELL_SetCursorPos
int PrimaryScreenHeight() { return (int)CGDisplayPixelsHigh(CGMainDisplayID()); }

void FlipRect(RECT* r)
{
    const int h = PrimaryScreenHeight();
    r->top = h - r->top;
    r->bottom = h - r->bottom;
    if (r->top > r->bottom) std::swap(r->top, r->bottom);
}

LPARAM FlipScreenLParam(LPARAM lp)
{
    return MAKELPARAM((short)LOWORD(lp), (short)FlipY((short)HIWORD(lp)));
}

} // namespace rvf::mac

using rvf::mac::FlipY;
using rvf::mac::FlipRect;
using rvf::mac::PrimaryScreenHeight;

void GetCursorPos(POINT* pt) { rvf_swell_GetCursorPos(pt); pt->y = FlipY(pt->y); }

void ClientToScreen(HWND h, POINT* pt) { rvf_swell_ClientToScreen(h, pt); pt->y = FlipY(pt->y); }

void ScreenToClient(HWND h, POINT* pt) { pt->y = FlipY(pt->y); rvf_swell_ScreenToClient(h, pt); }

bool GetWindowRect(HWND h, RECT* r)
{
    const bool ok = rvf_swell_GetWindowRect(h, r);
    if (ok) FlipRect(r);
    return ok;
}

HWND WindowFromPoint(POINT pt) { pt.y = FlipY(pt.y); return rvf_swell_WindowFromPoint(pt); }

int TrackPopupMenu(HMENU menu, int flags, int x, int y, int resvd, HWND h, const RECT* r)
{
    return rvf_swell_TrackPopupMenu(menu, flags, x, FlipY(y), resvd, h, r);
}

// Fenêtre de premier niveau (NSWindow, ou sa vue de contenu) : SWELL place l'origine Cocoa, c'est-à-dire
// le coin bas-gauche en y vers le haut. Vue enfant : coordonnées du parent (retournées), inchangées.
void SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, int flags)
{
    if (h && !(flags & SWP_NOMOVE))
    {
        id obj = (__bridge id)h;
        NSWindow* w = nil;
        if ([obj isKindOfClass:[NSWindow class]]) w = (NSWindow*)obj;
        else if ([obj isKindOfClass:[NSView class]] && [(NSView*)obj window] && [[(NSView*)obj window] contentView] == obj)
            w = [(NSView*)obj window];
        if (w)
        {
            const int height = (flags & SWP_NOSIZE) ? (int)[w frame].size.height : cy;
            y = PrimaryScreenHeight() - (y + height);
        }
    }
    rvf_swell_SetWindowPos(h, after, x, y, cx, cy, flags);
    // SWELL ignore SWP_SHOWWINDOW / SWP_HIDEWINDOW (« todo » dans swell-wnd.mm) : la vue Pistes + Timeline,
    // posée sur l'arrange et affichée ainsi, restait cachée
    if (h && (flags & SWP_SHOWWINDOW)) ShowWindow(h, (flags & SWP_NOACTIVATE) ? SW_SHOWNA : SW_SHOW);
    else if (h && (flags & SWP_HIDEWINDOW)) ShowWindow(h, SW_HIDE);
}

BOOL GetMonitorInfo(HMONITOR mon, void* info)
{
    const BOOL ok = rvf_swell_GetMonitorInfo(mon, info);
    if (ok)
    {
        auto* mi = (MONITORINFO*)info;
        FlipRect(&mi->rcMonitor);
        FlipRect(&mi->rcWork);
    }
    return ok;
}
