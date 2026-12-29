#include "core/ActionLookup.h"
#include "core/ReaperApi.h"

#include <cctype>
#include <cstring>

namespace rvf::actions {

const std::vector<Entry>& Table()
{
    static const std::vector<Entry> table = [] {
        std::vector<Entry> t;
        for (int id = 1; id < 65000; ++id)
        {
            const char* n = kbd_getTextFromCmd(id, nullptr);
            if (!n || !*n) continue;
            Entry e{ id, n, n };
            for (char& c : e.lower) c = (char)std::tolower((unsigned char)c);
            t.push_back(std::move(e));
        }
        return t;
    }();
    return table;
}

int Known(int id, const char* english)
{
    const char* t = kbd_getTextFromCmd(id, nullptr);
    if (t && std::strcmp(t, english) == 0) return id;
    for (const Entry& e : Table())
        if (e.name == english) return e.id;
    return (t && *t) ? id : 0;
}

int FirstContaining(std::initializer_list<const char*> lowerParts, int lo, int hi)
{
    for (const Entry& e : Table())
    {
        if (e.id < lo) continue;
        if (e.id >= hi) break;   // table triée par identifiant
        bool ok = true;
        for (const char* p : lowerParts)
            if (e.lower.find(p) == std::string::npos) { ok = false; break; }
        if (ok) return e.id;
    }
    return 0;
}

} // namespace rvf::actions
