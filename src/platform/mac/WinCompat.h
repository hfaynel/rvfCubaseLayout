#pragma once
// macOS : couche de compatibilité Win32 (docs/MAC.md). SWELL (fourni par REAPER, swell-modstub) émule
// l'essentiel de l'API Win32 en UTF-8 ; ce fichier ajoute ce qui manque au code commun : fonctions « W »
// (wchar_t = UTF-32 sur macOS, converti en UTF-8), conversions de chaînes, fichiers, temps, sous-classement
// de fenêtres... Le code Windows n'en voit rien : il n'est inclus que par les en-têtes de
// platform/mac/include (windows.h, shellapi.h...), placés avant ceux du système sur macOS seulement.
//
// Chemins : les fonctions de fichiers ci-dessous remplacent « \ » par « / » (le code écrit des chemins
// Windows, ex. dir + L"\\theme.json"). %APPDATA% = ~/Library/Application Support.
#ifndef __APPLE__
#error "platform/mac/WinCompat.h est réservé à macOS"
#endif

#include "platform/mac/SwellRename.h"
#include "swell.h"
#undef GetCursorPos
#undef ClientToScreen
#undef ScreenToClient
#undef GetWindowRect
#undef WindowFromPoint
#undef TrackPopupMenu
#undef SetWindowPos
#undef GetMonitorInfo

// SWELL fait de SetCursorPos une macro (SWELL_SetCursorPos), qui renommait aussi ImGui::SetCursorPos :
// une vraie fonction à la place
#ifdef SetCursorPos
#undef SetCursorPos
#endif

// --- Coordonnées écran ------------------------------------------------------------------------------
// SWELL garde celles de Cocoa : y vers le haut, origine en bas à gauche de l'écran principal (rectangles
// d'une vue : top > bottom). Le code commun est écrit pour Windows (y vers le bas, top < bottom : hauteurs,
// I_TCPY, comparaisons). Toutes les fonctions en coordonnées écran sont donc remplacées ici, pour notre
// code seulement, par des versions retournées : y' = hauteur de l'écran principal - y. Les coordonnées
// clientes (vues SWELL retournées, y vers le bas) ne changent pas. Messages de SWELL portant un point
// écran (WM_NCHITTEST, WM_CONTEXTMENU, WM_MOUSEWHEEL) : FlipScreenLParam avant de les lire, et l'inverse
// avant d'en envoyer un à une fenêtre de REAPER.
namespace rvf::mac {
int    PrimaryScreenHeight();
inline int FlipY(int y) { return PrimaryScreenHeight() - y; }
void   FlipRect(RECT* r);   // retourne les y et remet top < bottom
LPARAM FlipScreenLParam(LPARAM lp);
} // namespace rvf::mac
// Versions y vers le bas (SwellRename.h a renommé celles de SWELL en rvf_swell_*). Fonctions globales et
// non macros : ImGui::GetCursorPos, ImGui::SetWindowPos... gardent leur nom.
void GetCursorPos(POINT* pt);
void ClientToScreen(HWND h, POINT* pt);
void ScreenToClient(HWND h, POINT* pt);
bool GetWindowRect(HWND h, RECT* r);
HWND WindowFromPoint(POINT pt);
int  TrackPopupMenu(HMENU menu, int flags, int x, int y, int resvd, HWND h, const RECT* r);
#ifndef SWP_HIDEWINDOW
#define SWP_HIDEWINDOW 0x0080
#endif
void SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, int flags);
BOOL GetMonitorInfo(HMONITOR mon, void* info);

inline BOOL SetCursorPos(int x, int y) { return SWELL_SetCursorPos(x, rvf::mac::FlipY(y)); }

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <strings.h>
#include <unistd.h>

// --- Types ------------------------------------------------------------------------------------------
typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; };
    long long QuadPart;
} LARGE_INTEGER;
typedef const wchar_t* LPCWSTR;
typedef wchar_t* LPWSTR;
typedef void* HMODULE;
#ifndef UNREFERENCED_PARAMETER
#define UNREFERENCED_PARAMETER(x) (void)(x)
#endif

// --- Constantes -------------------------------------------------------------------------------------
#define CP_ACP  0
#define CP_UTF8 65001
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#ifndef FILE_ATTRIBUTE_DIRECTORY
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#endif
#ifndef FILE_ATTRIBUTE_HIDDEN
#define FILE_ATTRIBUTE_HIDDEN 0x02
#endif
#ifndef FILE_ATTRIBUTE_NORMAL
#define FILE_ATTRIBUTE_NORMAL 0x80
#endif
#define ERROR_SUCCESS        0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED  5
#define ERROR_FILE_EXISTS    80
#define ERROR_ALREADY_EXISTS 183
#define MOVEFILE_REPLACE_EXISTING 0x1
#define MOVEFILE_COPY_ALLOWED     0x2
#define _TRUNCATE ((size_t)-1)
#ifndef WHEEL_DELTA
#define WHEEL_DELTA 120
#endif
#ifndef MK_SHIFT
#define MK_SHIFT   0x0004
#define MK_CONTROL 0x0008
#endif
#ifndef WM_WINDOWPOSCHANGED
#define WM_WINDOWPOSCHANGED 0x0047
#endif
#ifndef GWLP_USERDATA
#define GWLP_USERDATA GWL_USERDATA
#endif
#ifndef GWLP_WNDPROC
#define GWLP_WNDPROC GWL_WNDPROC
#endif
#ifndef GWLP_HWNDPARENT
#define GWLP_HWNDPARENT GWL_HWNDPARENT
#endif
#ifndef RDW_INVALIDATE
#define RDW_INVALIDATE  0x0001
#define RDW_ERASE       0x0004
#define RDW_ALLCHILDREN 0x0080
#define RDW_NOCHILDREN  0x0040
#define RDW_NOERASE     0x0020
#define RDW_UPDATENOW   0x0100
#define RDW_FRAME       0x0400
#endif
#ifndef GA_PARENT
#define GA_PARENT    1
#define GA_ROOT      2
#define GA_ROOTOWNER 3
#endif
#ifndef MONITOR_DEFAULTTONULL
#define MONITOR_DEFAULTTONULL    0
#define MONITOR_DEFAULTTOPRIMARY 1
#define MONITOR_DEFAULTTONEAREST 2
#endif
#ifndef SM_SWAPBUTTON
#define SM_SWAPBUTTON 23
#endif

// --- Chaînes ----------------------------------------------------------------------------------------
#define _stricmp  strcasecmp
#define _strnicmp strncasecmp
#define _wcsicmp  wcscasecmp
#define _wcsnicmp wcsncasecmp
#define GetClassNameA  GetClassName
#define GetWindowTextA GetWindowText
#define SetWindowTextA SetWindowText
#define lstrlenW(s) ((int)wcslen(s))

// UTF-8 <-> wchar_t (UTF-32). Mêmes conventions que Windows : cbMultiByte / cchWideChar = -1 -> chaîne
// terminée, terminateur compté ; destination nulle (ou taille 0) -> taille nécessaire.
int MultiByteToWideChar(UINT codePage, DWORD flags, const char* src, int srcLen, wchar_t* dst, int dstLen);
int WideCharToMultiByte(UINT codePage, DWORD flags, const wchar_t* src, int srcLen, char* dst, int dstLen,
                        const char* defChar, BOOL* usedDef);

// Les fonctions « _s » de MSVC utilisées par le code
inline int strncpy_s(char* dst, size_t dstSize, const char* src, size_t count)
{
    if (!dst || !dstSize) return EINVAL;
    size_t n = std::strlen(src ? src : "");
    if (count != _TRUNCATE && count < n) n = count;
    if (n >= dstSize) n = dstSize - 1;
    if (n) std::memcpy(dst, src, n);
    dst[n] = 0;
    return 0;
}
inline int strcpy_s(char* dst, size_t dstSize, const char* src) { return strncpy_s(dst, dstSize, src, _TRUNCATE); }
template <size_t N> inline int strcpy_s(char (&dst)[N], const char* src) { return strncpy_s(dst, N, src, _TRUNCATE); }
template <size_t N> inline int strncpy_s(char (&dst)[N], const char* src, size_t count) { return strncpy_s(dst, N, src, count); }
inline int strcat_s(char* dst, size_t dstSize, const char* src)
{
    const size_t l = strnlen(dst, dstSize);
    return l < dstSize ? strncpy_s(dst + l, dstSize - l, src, _TRUNCATE) : EINVAL;
}
template <size_t N> inline int strcat_s(char (&dst)[N], const char* src) { return strcat_s(dst, N, src); }
inline int localtime_s(struct tm* out, const time_t* t) { return localtime_r(t, out) ? 0 : EINVAL; }
inline int gmtime_s(struct tm* out, const time_t* t) { return gmtime_r(t, out) ? 0 : EINVAL; }
inline int fopen_s(FILE** f, const char* name, const char* mode)
{
    *f = std::fopen(name, mode);
    return *f ? 0 : errno;
}

// --- Fichiers (chemins wchar_t, « \ » accepté) -------------------------------------------------------
FILE* _wfopen(const wchar_t* name, const wchar_t* mode);
inline int _wfopen_s(FILE** f, const wchar_t* name, const wchar_t* mode)
{
    *f = _wfopen(name, mode);
    return *f ? 0 : errno;
}
DWORD GetFileAttributesA(const char* path);
DWORD GetFileAttributesW(const wchar_t* path);
BOOL  DeleteFileW(const wchar_t* path);
BOOL  CreateDirectoryW(const wchar_t* path, void* security);
BOOL  MoveFileW(const wchar_t* from, const wchar_t* to);
BOOL  MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD flags);
BOOL  CopyFileW(const wchar_t* from, const wchar_t* to, BOOL failIfExists);
BOOL  RemoveDirectoryW(const wchar_t* path);

struct WIN32_FIND_DATAW
{
    DWORD dwFileAttributes = 0;
    FILETIME ftCreationTime{}, ftLastAccessTime{}, ftLastWriteTime{};
    DWORD nFileSizeHigh = 0, nFileSizeLow = 0;
    wchar_t cFileName[MAX_PATH]{};
};
// Masque « dossier\* » ou « dossier\*.ext » (seul « * » en tête du nom est géré)
HANDLE FindFirstFileW(const wchar_t* pattern, WIN32_FIND_DATAW* data);
BOOL   FindNextFileW(HANDLE h, WIN32_FIND_DATAW* data);
BOOL   FindClose(HANDLE h);

enum GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard };
struct WIN32_FILE_ATTRIBUTE_DATA
{
    DWORD dwFileAttributes = 0;
    FILETIME ftCreationTime{}, ftLastAccessTime{}, ftLastWriteTime{};
    DWORD nFileSizeHigh = 0, nFileSizeLow = 0;
};
BOOL GetFileAttributesExW(const wchar_t* path, GET_FILEEX_INFO_LEVELS level, void* out);

// Dernière erreur (errno traduit en codes Windows pour les cas testés par le code)
DWORD GetLastError();
void  SetLastError(DWORD e);

// %APPDATA% -> ~/Library/Application Support ; autres variables : environnement POSIX
DWORD GetEnvironmentVariableW(const wchar_t* name, wchar_t* buf, DWORD size);
DWORD GetEnvironmentVariableA(const char* name, char* buf, DWORD size);

// Ouvre un fichier, un dossier ou une adresse (Finder, navigateur) : « open »
inline HINSTANCE ShellExecuteW(HWND, const wchar_t*, const wchar_t* file, const wchar_t*, const wchar_t*, int)
{
    char u[4096];
    WideCharToMultiByte(CP_UTF8, 0, file ? file : L"", -1, u, sizeof(u), nullptr, nullptr);
    for (char* p = u; *p; ++p) if (*p == '\\') *p = '/';
    return ShellExecute(nullptr, "open", u, nullptr, nullptr, 0) ? (HINSTANCE)(intptr_t)33 : (HINSTANCE)(intptr_t)2;
}

// --- Temps ------------------------------------------------------------------------------------------
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f);
BOOL QueryPerformanceCounter(LARGE_INTEGER* c);
unsigned long long GetTickCount64();
void GetSystemTimeAsFileTime(FILETIME* ft);
inline DWORD GetCurrentProcessId() { return (DWORD)getpid(); }

// --- Fenêtres ---------------------------------------------------------------------------------------
#define SetWindowLongPtr  SetWindowLong
#define GetWindowLongPtr  GetWindowLong
#define SetWindowLongPtrW SetWindowLong
#define GetWindowLongPtrW GetWindowLong
#define DefWindowProcW    DefWindowProc
inline BOOL LockWindowUpdate(HWND) { return TRUE; }   // sans équivalent : le repeint de Cocoa est déjà groupé
BOOL IsIconic(HWND h);                 // fenêtre (ou sa fenêtre Cocoa) réduite dans le Dock
HWND GetAncestor(HWND h, UINT flags);  // GA_ROOT / GA_ROOTOWNER : vue de contenu de la fenêtre Cocoa
int  MapWindowPoints(HWND from, HWND to, POINT* pts, UINT count);
BOOL RedrawWindow(HWND h, const RECT* r, void* rgn, UINT flags);

// Sous-classement (comctl32) : SetWindowSubclass / DefSubclassProc / RemoveWindowSubclass, par
// enchaînement de GWL_WNDPROC (SWELL). Une seule procédure par (fenêtre, id).
typedef LRESULT (*SUBCLASSPROC)(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
BOOL    SetWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data);
BOOL    RemoveWindowSubclass(HWND h, SUBCLASSPROC proc, UINT_PTR id);
LRESULT DefSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

// Écrans (SWELL fournit HMONITOR, MONITORINFO, GetMonitorInfo, EnumDisplayMonitors)
HMONITOR MonitorFromRect(const RECT* r, DWORD flags);
HMONITOR MonitorFromPoint(POINT pt, DWORD flags);
HMONITOR MonitorFromWindow(HWND h, DWORD flags);

// Clavier : SWELL n'a que GetAsyncKeyState (bit 0x8000 = enfoncée)
#ifndef GetKeyState
#define GetKeyState(k) ((SHORT)GetAsyncKeyState(k))
#endif

// --- Divers (types et constantes absents de SWELL) ----------------------------------------------------
#ifndef VK_LSHIFT   // SWELL ne distingue pas gauche / droite : codes Windows, jamais reçus sur macOS
#define VK_LSHIFT   0xA0
#define VK_RSHIFT   0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU    0xA4
#define VK_RMENU    0xA5
#endif
#ifndef WM_MOUSELEAVE
#define WM_MOUSELEAVE 0x02A3   // jamais envoyé par SWELL
#endif
#ifndef BM_CLICK
#define BM_CLICK 0x00F5
#endif
#ifndef CLR_INVALID
#define CLR_INVALID 0xFFFFFFFF
#endif
#define MENUITEMINFOA   MENUITEMINFO
#define InsertMenuItemA InsertMenuItem
// AppendMenu : insertion en fin de menu (MF_POPUP : id = sous-menu)
inline BOOL AppendMenuA(HMENU m, UINT flags, UINT_PTR id, const char* text)
{
    SWELL_InsertMenu(m, GetMenuItemCount(m), flags | MF_BYPOSITION, id, text);
    return TRUE;
}
inline LONG CompareFileTime(const FILETIME* a, const FILETIME* b)
{
    const unsigned long long x = ((unsigned long long)a->dwHighDateTime << 32) | a->dwLowDateTime;
    const unsigned long long y = ((unsigned long long)b->dwHighDateTime << 32) | b->dwLowDateTime;
    return x < y ? -1 : x > y ? 1 : 0;
}
// Toutes les fenêtres de SWELL sont dans le processus de REAPER (pas de fenêtre d'un autre processus)
inline DWORD GetWindowThreadProcessId(HWND, DWORD* pid)
{
    if (pid) *pid = (DWORD)getpid();
    return GetCurrentThreadId();
}
inline int wcsncpy_s(wchar_t* dst, size_t dstSize, const wchar_t* src, size_t count)
{
    if (!dst || !dstSize) return EINVAL;
    size_t n = wcslen(src ? src : L"");
    if (count != _TRUNCATE && count < n) n = count;
    if (n >= dstSize) n = dstSize - 1;
    if (n) wmemcpy(dst, src, n);
    dst[n] = 0;
    return 0;
}
template <size_t N> inline int wcsncpy_s(wchar_t (&dst)[N], const wchar_t* src, size_t count) { return wcsncpy_s(dst, N, src, count); }

// _wstat64 (chemin wchar_t) : struct _stat64 = struct stat
#include <sys/stat.h>
#define _stat64 stat
int _wstat64(const wchar_t* path, struct stat* st);

BOOL SetFileAttributesW(const wchar_t* path, DWORD attrs);   // sans effet (pas d'attributs Windows)
BOOL CreateHardLinkW(const wchar_t* link, const wchar_t* target, void* security);
BOOL GetDiskFreeSpaceExW(const wchar_t* dir, ULARGE_INTEGER* freeToCaller, ULARGE_INTEGER* total, ULARGE_INTEGER* totalFree);
DWORD GetModuleFileNameW(HINSTANCE inst, wchar_t* out, DWORD size);

// Boîtes de fichiers (comdlg32) -> BrowseForFiles / BrowseForSaveFile de SWELL
#define OFN_READONLY         0x00000001
#define OFN_OVERWRITEPROMPT  0x00000002
#define OFN_HIDEREADONLY     0x00000004
#define OFN_NOCHANGEDIR      0x00000008
#define OFN_ALLOWMULTISELECT 0x00000200
#define OFN_PATHMUSTEXIST    0x00000800
#define OFN_FILEMUSTEXIST    0x00001000
#define OFN_EXPLORER         0x00080000
struct OPENFILENAMEW
{
    DWORD lStructSize = 0;
    HWND hwndOwner = nullptr;
    HINSTANCE hInstance = nullptr;
    const wchar_t* lpstrFilter = nullptr;   // « Description\0*.ext;*.ext2\0...\0\0 »
    wchar_t* lpstrCustomFilter = nullptr;
    DWORD nMaxCustFilter = 0, nFilterIndex = 0;
    wchar_t* lpstrFile = nullptr;           // entrée : nom proposé ; sortie : chemin choisi
    DWORD nMaxFile = 0;
    wchar_t* lpstrFileTitle = nullptr;
    DWORD nMaxFileTitle = 0;
    const wchar_t* lpstrInitialDir = nullptr;
    const wchar_t* lpstrTitle = nullptr;
    DWORD Flags = 0;
    WORD nFileOffset = 0, nFileExtension = 0;
    const wchar_t* lpstrDefExt = nullptr;
    LPARAM lCustData = 0;
    void* lpfnHook = nullptr;
    const wchar_t* lpTemplateName = nullptr;
    void* pvReserved = nullptr;
    DWORD dwReserved = 0, FlagsEx = 0;
};
BOOL GetOpenFileNameW(OPENFILENAMEW* ofn);
BOOL GetSaveFileNameW(OPENFILENAMEW* ofn);

// Barres de défilement natives : REAPER (macOS) passe par CoolSB_* (API REAPER) ; repli sans effet
inline BOOL GetScrollInfo(HWND, int, SCROLLINFO*) { return FALSE; }
inline int SetScrollPos(HWND, int, int, BOOL) { return 0; }

// Copie avec progression : copie entière puis un seul appel du rappel (100 %)
#define PROGRESS_CONTINUE 0
#define PROGRESS_CANCEL   1
#define PROGRESS_STOP     2
#define PROGRESS_QUIET    3
typedef DWORD (*LPPROGRESS_ROUTINE)(LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER streamSize, LARGE_INTEGER streamDone,
                                    DWORD stream, DWORD reason, HANDLE src, HANDLE dst, void* data);
BOOL CopyFileExW(const wchar_t* from, const wchar_t* to, LPPROGRESS_ROUTINE progress, void* data, BOOL* cancel, DWORD flags);

// std::filesystem::path::c_str() est en UTF-8 (char) sur macOS : mêmes fonctions « W » pour ces chemins
FILE* _wfopen(const char* name, const wchar_t* mode);
inline int _wfopen_s(FILE** f, const char* name, const wchar_t* mode)
{
    *f = _wfopen(name, mode);
    return *f ? 0 : errno;
}
BOOL CopyFileW(const char* from, const char* to, BOOL failIfExists);
BOOL MoveFileExW(const char* from, const char* to, DWORD flags);
BOOL DeleteFileW(const char* path);
BOOL CreateHardLinkW(const char* link, const char* target, void* security);
BOOL CopyFileExW(const char* from, const char* to, LPPROGRESS_ROUTINE progress, void* data, BOOL* cancel, DWORD flags);
BOOL GetDiskFreeSpaceExW(const char* dir, ULARGE_INTEGER* freeToCaller, ULARGE_INTEGER* total, ULARGE_INTEGER* totalFree);
DWORD GetFileAttributesW(const char* path);

// Module (dylib) contenant une adresse : base de l'image (dladdr) ; son chemin par GetModuleFileNameW
#define GET_MODULE_HANDLE_EX_FLAG_PIN                0x1
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x2
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS       0x4
BOOL GetModuleHandleExW(DWORD flags, const wchar_t* addr, HMODULE* out);

// Heure locale
struct SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; };
void GetLocalTime(SYSTEMTIME* st);
