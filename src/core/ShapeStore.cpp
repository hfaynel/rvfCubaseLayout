#include "core/ShapeStore.h"
#include "core/ReaperApi.h"
#include "core/CrashLog.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace rvf::shapes {

namespace {

std::vector<Shape> g_all;
bool g_loaded = false;

// Chemins en UTF-8 (noms accentués) <-> std::filesystem
fs::path PathOf(const std::string& utf8) { return fs::u8path(utf8); }
std::string Utf8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }

std::string UserId(const std::string& category, const std::string& fileStem)
{
    return "user:" + category + "/" + fileStem;
}

// Catégorie et nom de fichier (sans .json) d'un id utilisateur
bool SplitUserId(const std::string& id, std::string* category, std::string* stem)
{
    if (id.rfind("user:", 0) != 0) return false;
    const std::string rest = id.substr(5);
    const size_t slash = rest.find('/');
    if (slash == std::string::npos) return false;
    *category = rest.substr(0, slash);
    *stem = rest.substr(slash + 1);
    return !stem->empty();
}

fs::path FileFor(const std::string& category, const std::string& stem)
{
    fs::path dir = PathOf(Folder());
    if (category != "User") dir /= PathOf(category);
    return dir / PathOf(stem + ".json");
}

bool ReadFile(const fs::path& p, std::string* out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

bool WriteFile(const fs::path& p, const std::string& text)
{
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << text;
    return (bool)f;
}

void LoadUserShapes(std::vector<Shape>& out)
{
    std::error_code ec;
    const fs::path root = PathOf(Folder());
    if (!fs::is_directory(root, ec)) return;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
    {
        if (it.depth() > 1) { it.disable_recursion_pending(); continue; }   // un niveau de catégories
        const fs::path& p = it->path();
        if (!it->is_regular_file(ec) || p.extension() != ".json") continue;
        std::string text, err;
        Shape s;
        if (!ReadFile(p, &text) || !FromJson(text, &s, &err))
        {
            crash::Note("shapes: %s ignored (%s)", Utf8(p.filename()).c_str(), err.c_str());
            continue;
        }
        // La catégorie vient du dossier (le fichier peut avoir été déplacé à la main)
        s.category = it.depth() == 1 ? Utf8(p.parent_path().filename()) : std::string("User");
        s.factory = false;
        s.id = UserId(s.category, Utf8(p.stem()));
        out.push_back(std::move(s));
    }
}

// Nom libre dans la catégorie : « Nom », sinon « Nom 2 », « Nom 3 »...
std::string FreeStem(const std::string& category, const std::string& name)
{
    const std::string base = SafeFileName(name);
    std::error_code ec;
    for (int n = 1; n < 1000; ++n)
    {
        const std::string stem = n == 1 ? base : base + " " + std::to_string(n);
        if (!fs::exists(FileFor(category, stem), ec)) return stem;
    }
    return base + " " + std::to_string(GetTickCount());
}

} // namespace

std::string Folder()
{
    const char* res = GetResourcePath();
    // Dossier : garde l'ancien nom de l'extension (sinon les fichiers de l'utilisateur seraient perdus de vue)
    const fs::path p = PathOf(res ? res : "") / "rvfReaperLayout" / "Shapes";
    std::error_code ec;
    fs::create_directories(p, ec);
    return Utf8(p);
}

void Reload()
{
    g_all = FactoryShapes();
    LoadUserShapes(g_all);
    g_loaded = true;
}

const std::vector<Shape>& All()
{
    if (!g_loaded) Reload();
    return g_all;
}

const Shape* Find(const std::string& id)
{
    for (const Shape& s : All()) if (s.id == id) return &s;
    return nullptr;
}

std::string Save(Shape s)
{
    s.factory = false;
    if (s.category.empty() || s.category == "User") s.category = "User";
    else s.category = SafeFileName(s.category);
    if (s.name.empty()) s.name = "Shape";
    const std::string stem = FreeStem(s.category, s.name);
    if (!WriteFile(FileFor(s.category, stem), ToJson(s))) return {};
    Reload();
    return UserId(s.category, stem);
}

bool Rename(const std::string& id, const std::string& newName)
{
    std::string cat, stem;
    const Shape* s = Find(id);
    if (!s || s->factory || !SplitUserId(id, &cat, &stem) || newName.empty()) return false;
    Shape copy = *s;
    copy.name = newName;
    const std::string newStem = FreeStem(cat, newName);
    if (!WriteFile(FileFor(cat, newStem), ToJson(copy))) return false;
    std::error_code ec;
    fs::remove(FileFor(cat, stem), ec);
    Reload();
    return true;
}

std::string Duplicate(const std::string& id)
{
    const Shape* s = Find(id);
    if (!s) return {};
    Shape copy = *s;   // une forme d'usine dupliquée devient une forme utilisateur
    copy.name += " copy";
    return Save(std::move(copy));
}

bool Remove(const std::string& id)
{
    std::string cat, stem;
    if (!SplitUserId(id, &cat, &stem)) return false;
    std::error_code ec;
    const bool ok = fs::remove(FileFor(cat, stem), ec);
    Reload();
    return ok;
}

std::string FilePath(const std::string& id)
{
    std::string cat, stem;
    if (!SplitUserId(id, &cat, &stem)) return {};
    return Utf8(FileFor(cat, stem));
}

} // namespace rvf::shapes
