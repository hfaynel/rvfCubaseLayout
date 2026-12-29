#include "core/LinkGroups.h"
#include "core/CrashLog.h"
#include "core/ExtData.h"
#include "core/ReaperApi.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace rvf::link {

namespace {

constexpr const char* kSection = "rvfStudio";
constexpr const char* kMember  = "P_EXT:rvf_link";
constexpr int kMaxGroups = 32;   // groupes 1..32 de REAPER (GetSetTrackGroupMembership)

// Réglages liés -> drapeaux de groupe de REAPER (lead et follow pour chaque piste du Link)
struct Flag { unsigned param; const char* lead; const char* follow; };
constexpr Flag kFlags[] = {
    { Volume, "VOLUME_LEAD", "VOLUME_FOLLOW" },
    { Pan,    "PAN_LEAD",    "PAN_FOLLOW" },
    { Pan,    "WIDTH_LEAD",  "WIDTH_FOLLOW" },
    { Mute,   "MUTE_LEAD",   "MUTE_FOLLOW" },
    { Solo,   "SOLO_LEAD",   "SOLO_FOLLOW" },
    { Record, "RECARM_LEAD", "RECARM_FOLLOW" },
};

std::vector<MediaTrack*> Tracks()
{
    std::vector<MediaTrack*> v;
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i) v.push_back(GetTrack(nullptr, i));
    return v;
}

// Réglages et nom enregistrés du Link ; false s'il n'y en a pas
bool ReadGroup(int id, unsigned* params, std::string* name)
{
    char key[16], buf[512] = {};
    std::snprintf(key, sizeof(key), "link_%d", id);
    if (GetProjExtState(nullptr, kSection, key, buf, (int)sizeof(buf)) <= 0 || !buf[0]) return false;
    const char* bar = std::strchr(buf, '|');
    *params = (unsigned)std::strtoul(buf, nullptr, 10) & AllParams;
    *name = bar ? bar + 1 : "";
    return true;
}

void WriteGroup(int id, unsigned params, const std::string& name)
{
    char key[16];
    std::snprintf(key, sizeof(key), "link_%d", id);
    const std::string v = std::to_string(params) + "|" + name;
    SetProjExtState(nullptr, kSection, key, v.c_str());
    char gk[48];
    std::snprintf(gk, sizeof(gk), "TRACK_GROUP_NAME:%d", id);
    std::string n = name;
    GetSetProjectInfo_String(nullptr, gk, n.data(), true);
}

void ClearGroup(int id)
{
    char key[16];
    std::snprintf(key, sizeof(key), "link_%d", id);
    SetProjExtState(nullptr, kSection, key, "");
    char gk[48];
    std::snprintf(gk, sizeof(gk), "TRACK_GROUP_NAME:%d", id);
    char empty[2] = {};
    GetSetProjectInfo_String(nullptr, gk, empty, true);
}

// Drapeaux de groupe de REAPER de la piste pour ce Link (on : selon les réglages ; off : tous retirés)
void ApplyFlags(MediaTrack* tr, int id, unsigned params, bool on)
{
    const unsigned bit = 1u << (id - 1);
    for (const Flag& f : kFlags)
    {
        const bool want = on && (params & f.param);
        GetSetTrackGroupMembership(tr, f.lead,   bit, want ? bit : 0);
        GetSetTrackGroupMembership(tr, f.follow, bit, want ? bit : 0);
    }
}

// Un groupe de REAPER est-il libre (aucune piste, pas de nom, pas de Link) ?
bool Free(int id, const std::vector<MediaTrack*>& tracks)
{
    unsigned p;
    std::string n;
    if (ReadGroup(id, &p, &n)) return false;
    char gk[48], name[256] = {};
    std::snprintf(gk, sizeof(gk), "TRACK_GROUP_NAME:%d", id);
    if (GetSetProjectInfo_String(nullptr, gk, name, false) && name[0]) return false;
    const unsigned bit = 1u << (id - 1);
    static const char* const kAll[] = {
        "VOLUME_LEAD", "VOLUME_FOLLOW", "VOLUME_VCA_LEAD", "VOLUME_VCA_FOLLOW", "PAN_LEAD", "PAN_FOLLOW",
        "WIDTH_LEAD", "WIDTH_FOLLOW", "MUTE_LEAD", "MUTE_FOLLOW", "SOLO_LEAD", "SOLO_FOLLOW",
        "RECARM_LEAD", "RECARM_FOLLOW", "POLARITY_LEAD", "POLARITY_FOLLOW", "AUTOMODE_LEAD", "AUTOMODE_FOLLOW",
        "MEDIA_EDIT_LEAD", "MEDIA_EDIT_FOLLOW",
    };
    for (MediaTrack* tr : tracks)
        for (const char* f : kAll)
            if (GetSetTrackGroupMembership(tr, f, 0, 0) & bit) return false;
    return true;
}

unsigned ParamOfKey(const char* key)
{
    if (!key) return 0;
    if (!std::strcmp(key, "D_VOL")) return Volume;
    if (!std::strcmp(key, "D_PAN") || !std::strcmp(key, "D_WIDTH") || !std::strcmp(key, "D_DUALPANL") ||
        !std::strcmp(key, "D_DUALPANR")) return Pan;
    if (!std::strcmp(key, "B_MUTE")) return Mute;
    if (!std::strcmp(key, "I_SOLO") || !std::strcmp(key, "B_SOLO_DEFEAT")) return Solo;
    if (!std::strcmp(key, "I_RECARM")) return Record;
    if (!std::strcmp(key, "I_RECMON")) return Monitor;
    return 0;
}

std::vector<MediaTrack*> s_prevSel;   // sélection au dernier passage (Selection)

} // namespace

int GroupOf(MediaTrack* tr)
{
    if (!tr) return 0;
    const int id = std::atoi(ext::Get(tr, kMember).c_str());
    return id >= 1 && id <= kMaxGroups ? id : 0;
}

bool Get(int id, Group* out)
{
    if (id < 1 || id > kMaxGroups) return false;
    Group g;
    g.id = id;
    if (!ReadGroup(id, &g.params, &g.name)) return false;
    for (MediaTrack* tr : Tracks()) if (GroupOf(tr) == id) g.members.push_back(tr);
    if (g.members.empty()) return false;
    *out = std::move(g);
    return true;
}

std::vector<Group> All()
{
    std::vector<Group> out;
    std::set<int> ids;
    for (MediaTrack* tr : Tracks()) if (const int id = GroupOf(tr)) ids.insert(id);
    for (int id : ids)
    {
        Group g;
        if (Get(id, &g)) out.push_back(std::move(g));
    }
    return out;
}

ImU32 Color(int id)
{
    static const ImU32 kCol[] = {
        0xFF3DA3E8, 0xFFD9C14F, 0xFF5AC47B, 0xFFDB7BA0, 0xFF9F6CE0, 0xFF4AC2D8, 0xFFE08C5A, 0xFF5A64E0,
    };   // ABGR (ImGui) : orange, cyan, vert, violet, rose, jaune, bleu, rouge
    return kCol[(id - 1 + 8) % 8];
}

std::string NextName()
{
    std::set<std::string> names;
    for (const Group& g : All()) names.insert(g.name);
    for (int k = 1;; ++k)
    {
        const std::string n = "Link " + std::to_string(k);
        if (!names.count(n)) return n;
    }
}

int Create(const std::vector<MediaTrack*>& tracks, const std::string& name, unsigned params)
{
    if (tracks.size() < 2) return 0;
    const std::vector<MediaTrack*> all = Tracks();
    int id = 0;
    for (int k = 1; k <= kMaxGroups && !id; ++k) if (Free(k, all)) id = k;
    if (!id) return 0;
    Undo_BeginBlock2(nullptr);
    Unlink(tracks);   // une piste n'est que dans un Link
    WriteGroup(id, params, name.empty() ? NextName() : name);
    for (MediaTrack* tr : tracks)
    {
        ext::Set(tr, kMember, std::to_string(id));
        ApplyFlags(tr, id, params, true);
    }
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: link channels", -1);
    crash::Note("link: group %d created (%d tracks)", id, (int)tracks.size());
    return id;
}

void Edit(int id, const std::string& name, unsigned params)
{
    Group g;
    if (!Get(id, &g)) return;
    Undo_BeginBlock2(nullptr);
    WriteGroup(id, params & AllParams, name.empty() ? g.name : name);
    for (MediaTrack* tr : g.members) ApplyFlags(tr, id, params, true);
    Undo_EndBlock2(nullptr, "rvfCubaseLayout: link settings", -1);
}

void Unlink(const std::vector<MediaTrack*>& tracks)
{
    std::set<int> touched;
    for (MediaTrack* tr : tracks)
    {
        const int id = GroupOf(tr);
        if (!id) continue;
        ApplyFlags(tr, id, 0, false);
        ext::Set(tr, kMember, "");
        touched.insert(id);
    }
    // Un Link qui garde moins de deux pistes disparaît
    for (int id : touched)
    {
        std::vector<MediaTrack*> left;
        for (MediaTrack* tr : Tracks()) if (GroupOf(tr) == id) left.push_back(tr);
        if (left.size() >= 2) continue;
        for (MediaTrack* tr : left) { ApplyFlags(tr, id, 0, false); ext::Set(tr, kMember, ""); }
        ClearGroup(id);
    }
}

std::vector<MediaTrack*> Followers(MediaTrack* tr, const char* key)
{
    std::vector<MediaTrack*> out;
    const int id = GroupOf(tr);
    const unsigned p = ParamOfKey(key);
    if (!id || !p) return out;
    unsigned params = 0;
    std::string name;
    if (!ReadGroup(id, &params, &name) || !(params & p)) return out;
    for (MediaTrack* t : Tracks()) if (t != tr && GroupOf(t) == id) out.push_back(t);
    return out;
}

bool Shares(MediaTrack* a, MediaTrack* b, const char* key)
{
    const int id = GroupOf(a);
    if (!id || id != GroupOf(b)) return false;
    unsigned params = 0;
    std::string name;
    return ReadGroup(id, &params, &name) && (params & ParamOfKey(key)) != 0;
}

bool NativeKey(const char* key)
{
    return key && (!std::strcmp(key, "D_VOL") || !std::strcmp(key, "D_PAN") || !std::strcmp(key, "D_WIDTH"));
}

void Poll()
{
    // Selection : une piste liée qui vient d'être sélectionnée sélectionne les autres pistes du Link
    std::vector<MediaTrack*> sel;
    for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i) sel.push_back(GetSelectedTrack(nullptr, i));
    std::vector<MediaTrack*> added;
    for (MediaTrack* t : sel)
        if (std::find(s_prevSel.begin(), s_prevSel.end(), t) == s_prevSel.end()) added.push_back(t);
    s_prevSel = sel;
    if (added.empty()) return;
    bool changed = false;
    std::set<int> done;
    for (MediaTrack* t : added)
    {
        const int id = GroupOf(t);
        if (!id || !done.insert(id).second) continue;
        unsigned params = 0;
        std::string name;
        if (!ReadGroup(id, &params, &name) || !(params & Selection)) continue;
        for (MediaTrack* o : Tracks())
            if (o != t && GroupOf(o) == id && !IsTrackSelected(o)) { SetTrackSelected(o, true); changed = true; }
    }
    if (changed)
    {
        s_prevSel.clear();
        for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i) s_prevSel.push_back(GetSelectedTrack(nullptr, i));
        UpdateArrange();
    }
}

} // namespace rvf::link
