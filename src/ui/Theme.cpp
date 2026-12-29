#include "ui/Theme.h"
#include "imgui_internal.h"   // ImLerp
#include "ui/IconsData.h"
#include "ui/RvfIconsData.h"
#include <cstring>
#include "core/ReaperApi.h"
#include "core/Host.h"
#include <vector>
#include <unordered_map>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace rvf::theme {

namespace {
std::string WindowsFont(const char* file)
{
#ifdef _WIN32
    char dir[MAX_PATH]{};
    GetWindowsDirectoryA(dir, MAX_PATH);
    std::string path = std::string(dir) + "\\Fonts\\" + file;
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES ? path : std::string();
#else
    // macOS : pas de Segoe UI ; Arial (toujours installée, un seul fichier .ttf) la remplace
    const bool bold = std::strcmp(file, "segoeuib.ttf") == 0;
    const std::string path = bold ? "/System/Library/Fonts/Supplemental/Arial Bold.ttf" : "/System/Library/Fonts/Supplemental/Arial.ttf";
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES ? path : std::string();
#endif
}

ImVec4 V(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }
}

// =============================================================================================
// Réglages
namespace {
unsigned s_generation = 1;
}

std::vector<ColorSetting>& ColorSettings()
{
    // Construit au premier appel : les valeurs courantes (avant chargement) sont les défauts
    static std::vector<ColorSetting> v = [] {
        std::vector<ColorSetting> t;
        auto add = [&](const char* key, const char* label, const char* group, ImU32& c) { t.push_back({ key, label, group, &c, c }); };
        add("WindowBg",     "Window background",        "Panels", col::WindowBg);
        add("PanelBg",      "Panel background",         "Panels", col::PanelBg);
        add("SectionBg",    "Section header",           "Panels", col::SectionBg);
        add("SectionHover", "Section header (hover)",   "Panels", col::SectionHover);
        add("SectionBevel", "Section header top line",  "Panels", col::SectionBevel);
        add("SectionOpen",  "Section body",             "Panels", col::SectionOpen);
        add("FieldBg",      "Field background",         "Panels", col::FieldBg);
        add("FieldBorder",  "Field border",             "Panels", col::FieldBorder);
        add("OutputMaster", "Output to Master", "Panels", col::OutputMaster);
        add("ShapeAccent",  "Automation Shapes accent", "Panels", col::ShapeAccent);
        add("Text",         "Text",                     "Panels", col::Text);
        add("TextDim",      "Text (dim)",               "Panels", col::TextDim);
        add("VolumeBlue",   "Volume slider fill",       "Panels", col::VolumeBlue);
        add("SlotOn",       "Active insert / send",     "Inserts & sends", col::SlotOn);
        add("SlotRack",     "Active M/S Inserts",          "Inserts & sends", col::SlotRack);
        add("ExportButton", "Toolbar Export button",       "Buttons",         col::ExportButton);
        add("SlotOff",      "Bypassed insert / send",   "Inserts & sends", col::SlotOff);
        add("SlotEmpty",    "Empty slot",               "Inserts & sends", col::SlotEmpty);
        add("SendPost",     "Send, post-fader",         "Inserts & sends", col::SendPost);
        add("SendPostBar",  "Send level, post-fader",   "Inserts & sends", col::SendPostBar);
        add("SendPre",      "Send, pre-fader",          "Inserts & sends", col::SendPre);
        add("SendPreBar",   "Send level, pre-fader",    "Inserts & sends", col::SendPreBar);
        add("GlobalOn",     "Global switch on",         "Inserts & sends", col::GlobalOn);
        add("Freeze",       "Freeze button on",         "Buttons", col::Freeze);
        add("FrozenTint",   "Frozen track tint",        "Track list", col::FrozenTint);
        add("DisabledVeil", "Disabled track veil",      "Track list", col::DisabledVeil);
        add("TrackBody",    "Track",                    "Track list", col::TrackBody);
        add("NoTrackColor", "Track without color",      "Track list", col::NoTrackColor);
        add("MidiTrackColor","MIDI track (default color)","Track list", col::MidiTrackColor);
        add("TrackSelected","Selected track",           "Track list", col::TrackSelected);
        add("TrackSeparator","Track separator",         "Track list", col::TrackSeparator);
        add("GlobalBlock",  "Global tracks block",      "Track list", col::GlobalBlock);
        add("Mute",         "Mute",                     "Buttons", col::Mute);
        add("Solo",         "Solo",                     "Buttons", col::Solo);
        add("MuteDefeat",   "Solo defeat (Alt+click on S)", "Buttons", col::MuteDefeat);
        add("Monitor",      "Input monitoring",         "Buttons", col::Monitor);
        add("MasterFaderCap","Master fader (MixConsole)", "Buttons", col::MasterFaderCap);
        add("Arm",          "Record",                   "Buttons", col::Arm);
        add("Read",         "Read",                     "Buttons", col::Read);
        add("Write",        "Write",                    "Buttons", col::Write);
        add("LaneBg",       "Timeline background",      "Timeline", col::LaneBg);
        add("ItemMuted",    "Muted item",               "Timeline", col::ItemMuted);
        add("LaneSeparator","Lane separator",           "Timeline", col::LaneSeparator);
        add("GridBar",      "Bar lines",                "Timeline", col::GridBar);
        add("GridBeat",     "Beat lines",               "Timeline", col::GridBeat);
        add("LaneCycle",    "Cycle zone",               "Timeline", col::LaneCycle);
        add("EditCursor",   "Edit cursor",              "Timeline", col::EditCursor);
        add("PlayCursor",   "Play cursor",              "Timeline", col::PlayCursor);
        add("Hitpoint",     "Hitpoint (detected)",      "Editor", col::Hitpoint);
        add("HitpointManual","Hitpoint (manual)",       "Editor", col::HitpointManual);
        add("HitThreshold", "Hitpoint threshold lines", "Editor", col::HitThreshold);
        return t;
    }();
    return v;
}

std::vector<MetricSetting>& MetricSettings()
{
    static std::vector<MetricSetting> v = [] {
        std::vector<MetricSetting> t;
        t.push_back({ "SectionHeight", "Section header height", &metric::SectionHeight, metric::SectionHeight, 14.f, 30.f });
        t.push_back({ "TitleHeight",   "Track title height",    &metric::TitleHeight,   metric::TitleHeight,   16.f, 40.f });
        t.push_back({ "RowHeight",     "Field / slot height",   &metric::RowHeight,     metric::RowHeight,     16.f, 32.f });
        return t;
    }();
    return v;
}

void LoadSettings()
{
    auto& colors = ColorSettings();
    auto& metrics = MetricSettings();
    // « clé=RRGGBBAA;... » et « clé=valeur;... »
    if (const char* v = GetExtState(host::Section(), "theme_colors"); v && *v)
    {
        std::string all(v);
        size_t p = 0;
        while (p < all.size())
        {
            const size_t e = all.find(';', p), q = all.find('=', p);
            const std::string item = all.substr(p, (e == std::string::npos ? all.size() : e) - p);
            if (q != std::string::npos && q < (e == std::string::npos ? all.size() : e))
            {
                const std::string key = all.substr(p, q - p), hex = all.substr(q + 1, item.size() - (q - p) - 1);
                const unsigned long rgba = std::strtoul(hex.c_str(), nullptr, 16);
                for (ColorSetting& c : colors)
                    if (key == c.key)
                        *c.value = col::rgb((rgba >> 24) & 255, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255);
            }
            if (e == std::string::npos) break;
            p = e + 1;
        }
    }
    if (const char* v = GetExtState(host::Section(), "theme_metrics"); v && *v)
    {
        std::string all(v);
        for (MetricSetting& m : metrics)
        {
            const std::string k = std::string(m.key) + "=";
            const size_t at = all.find(k);
            if (at != std::string::npos)
                *m.value = std::clamp((float)std::atof(all.c_str() + at + k.size()), m.min, m.max);
        }
    }
    // « dB,RRGGBB,RRGGBB;... » (couleur en dessous, au-dessus)
    if (const char* v = GetExtState(host::Section(), "meter_stops"); v && *v)
    {
        std::vector<MeterStop> st;
        std::string all(v);
        size_t p = 0;
        while (p < all.size())
        {
            float db = 0.f;
            unsigned b = 0, a = 0;
            if (std::sscanf(all.c_str() + p, "%f,%x,%x", &db, &b, &a) == 3)
                st.push_back({ db, col::rgb((b >> 16) & 255, (b >> 8) & 255, b & 255), col::rgb((a >> 16) & 255, (a >> 8) & 255, a & 255) });
            const size_t e = all.find(';', p);
            if (e == std::string::npos) break;
            p = e + 1;
        }
        if (st.size() >= 2) MeterStops() = st;
    }
    ++s_generation;
}

void SaveSettings()
{
    std::string c, m;
    char buf[64];
    for (const ColorSetting& s : ColorSettings())
        if (*s.value != s.def)
        {
            const ImU32 v = *s.value;
            std::snprintf(buf, sizeof(buf), "%s=%02X%02X%02X%02X;", s.key, v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255);
            c += buf;
        }
    for (const MetricSetting& s : MetricSettings())
        if (*s.value != s.def)
        {
            std::snprintf(buf, sizeof(buf), "%s=%.1f;", s.key, *s.value);
            m += buf;
        }
    SetExtState(host::Section(), "theme_colors", c.c_str(), true);
    SetExtState(host::Section(), "theme_metrics", m.c_str(), true);
    std::string ms;
    auto hex = [](ImU32 v) { return (unsigned)(((v & 255) << 16) | (((v >> 8) & 255) << 8) | ((v >> 16) & 255)); };
    for (const MeterStop& st : MeterStops())
    {
        std::snprintf(buf, sizeof(buf), "%.2f,%06X,%06X;", st.db, hex(st.below), hex(st.above));
        ms += buf;
    }
    SetExtState(host::Section(), "meter_stops", ms.c_str(), true);
}

std::vector<MeterStop> DefaultMeterStops()
{
    // Dégradé cyan de Cubase 15 jusqu'à 0 dB, rouge au-dessus
    return { { -60.f, col::MeterCyanLow, col::MeterCyanLow },
             {   0.f, col::MeterCyanHigh, col::MeterClip },
             {   6.f, col::MeterClip, col::MeterClip } };
}

std::vector<MeterStop>& MeterStops()
{
    static std::vector<MeterStop> v = DefaultMeterStops();
    return v;
}

ImU32 MeterColorAt(float db)
{
    const auto& st = MeterStops();
    if (st.empty()) return col::MeterCyanLow;
    if (db <= st.front().db) return st.front().below;
    if (db >= st.back().db) return st.back().above;
    for (size_t i = 0; i + 1 < st.size(); ++i)
        if (db >= st[i].db && db <= st[i + 1].db)
        {
            const float t = (db - st[i].db) / std::max(1e-6f, st[i + 1].db - st[i].db);
            return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(st[i].above),
                                                         ImGui::ColorConvertU32ToFloat4(st[i + 1].below), t));
        }
    return st.back().above;
}

unsigned Generation() { return s_generation; }
void Touch() { ++s_generation; }

namespace {
// Fichiers de polices lus une seule fois et gardés en mémoire (chaque fenêtre recharge ses polices à
// chaque changement de taille : plus d'accès disque)
const std::vector<char>* FontBytes(const std::string& path)
{
    static std::unordered_map<std::string, std::vector<char>> files;
    if (path.empty()) return nullptr;
    auto it = files.find(path);
    if (it == files.end())
    {
        std::vector<char> data;
        if (FILE* f = nullptr; fopen_s(&f, path.c_str(), "rb") == 0 && f)
        {
            std::fseek(f, 0, SEEK_END);
            const long n = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (n > 0) { data.resize((size_t)n); if (std::fread(data.data(), 1, (size_t)n, f) != (size_t)n) data.clear(); }
            std::fclose(f);
        }
        it = files.emplace(path, std::move(data)).first;
    }
    return it->second.empty() ? nullptr : &it->second;
}

// Police depuis la mémoire (données gardées par FontBytes : l'atlas ne les libère pas)
ImFont* AddFontFile(ImGuiIO& io, const std::string& path, float size, ImFontConfig cfg, const ImWchar* ranges)
{
    const std::vector<char>* bytes = FontBytes(path);
    if (!bytes) return nullptr;
    cfg.FontDataOwnedByAtlas = false;
    return io.Fonts->AddFontFromMemoryTTF((void*)bytes->data(), (int)bytes->size(), size, &cfg, ranges);
}

FontFile s_regular, s_bold;   // vides : Segoe UI
unsigned s_fontGeneration = 1;

// Hauteurs d'une police au-dessus et au-dessous de la ligne de base, en cadratins (tables head et hhea)
struct Heights { float up = 0.f, down = 0.f; };
bool ReadHeights(const FontFile& file, Heights& h)
{
    const std::vector<char>* b = FontBytes(file.path);
    if (!b || file.index < 0) return false;
    const auto u8  = [&](size_t i) { return i < b->size() ? (unsigned)(unsigned char)(*b)[i] : 0u; };
    const auto u16 = [&](size_t i) { return u8(i) << 8 | u8(i + 1); };
    const auto u32 = [&](size_t i) { return u16(i) << 16 | u16(i + 2); };
    size_t at = 0;
    if (u32(0) == 0x74746366u)   // « ttcf » : plusieurs polices dans le fichier
    {
        if ((unsigned)file.index >= u32(8)) return false;
        at = u32(12 + 4 * (size_t)file.index);
    }
    else if (file.index) return false;
    size_t head = 0, hhea = 0;
    bool shapes = false, map = false;
    for (unsigned i = 0, n = u16(at + 4); i < n; ++i)
    {
        const size_t e = at + 12 + 16 * (size_t)i;
        const unsigned tag = u32(e);
        if (tag == 0x68656164u) head = u32(e + 8);
        if (tag == 0x68686561u) hhea = u32(e + 8);
        shapes |= tag == 0x676C7966u || tag == 0x43464620u;   // glyf, ou CFF
        map |= tag == 0x636D6170u;
    }
    const float em = head ? (float)u16(head + 18) : 0.f;
    if (!hhea || !shapes || !map || em <= 0.f) return false;
    h.up = (float)(short)u16(hhea + 4) / em;
    h.down = -(float)(short)u16(hhea + 6) / em;
    return h.up > 0.3f && h.up + h.down > 0.5f && h.up + h.down < 5.f;
}
} // namespace

bool FontUsable(const FontFile& file) { Heights h; return ReadHeights(file, h); }

void SetFonts(const FontFile& regular, const FontFile& bold)
{
    s_regular = regular;
    s_bold = bold.path.empty() ? regular : bold;
    ++s_fontGeneration;
}
unsigned FontGeneration() { return s_fontGeneration; }

void LoadFonts(ImGuiIO& io, float scale)
{
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.OversampleH = 3;
    cfg.OversampleV = 2;
    cfg.PixelSnapH  = false;

    const float size = 13.5f * scale;
    // Plage Latin-1 étendue : accents français dans les noms de pistes et de plugins.
    static const ImWchar ranges[] = { 0x0020, 0x017F, 0x2010, 0x2027, 0x2190, 0x21FF, 0 };

    const std::string regular = WindowsFont("segoeui.ttf");
    const std::string bold    = WindowsFont("segoeuib.ttf");

    // Icônes Lucide fusionnées dans chaque police : on écrit ICON_POWER " Inserts" directement.
    auto mergeIcons = [&](float shift = 0.f)
    {
        static const ImWchar iconRanges[] = { ICON_MIN, ICON_MAX, 0 };
        ImFontConfig ic;
        ic.MergeMode            = true;
        ic.FontDataOwnedByAtlas = false;   // données statiques dans la DLL
        ic.PixelSnapH           = true;
        ic.GlyphMinAdvanceX     = size;    // icônes à chasse fixe : alignements propres
        ic.GlyphOffset          = ImVec2(0.f, 1.5f * scale + shift);
        io.Fonts->AddFontFromMemoryTTF((void*)kIconsFont, (int)kIconsFontSize, size * 0.95f, &ic, iconRanges);
    };

    // Une autre police : lettres à l'échelle de Segoe UI, sur la même ligne de base et dans des lignes de même
    // hauteur, pour que rien ne change de place
    bool other = false;
    const float line = std::trunc(size);   // ImGui arrondit ainsi la taille des polices
    const auto add = [&](const FontFile& file, float k = 1.f, const ImWchar* only = nullptr)   // k, only : titre du Hub
    {
        constexpr float up = 2210.f / 2048.f, down = 514.f / 2048.f;   // Segoe UI
        Heights h;
        if (file.path.empty() || !ReadHeights(file, h)) return false;
        ImFontConfig c = cfg;
        const float ln = line * k;
        const float own = ln / (up + down) * (h.up + h.down);
        const float shift = std::ceil(ln * up / (up + down)) - std::ceil(own * h.up / (h.up + h.down));
        c.FontNo = file.index;
        c.GlyphOffset.y = shift;
        if (!AddFontFile(io, file.path, std::max(1.f, own), c, only ? only : ranges)) return false;
        io.Fonts->Sources.back().SizePixels = own;   // la taille exacte, pas l'arrondi
        if (!only) mergeIcons(shift);
        other = true;
        return true;
    };
    // Fonts[0] = normale, Fonts[1] = grasse (en-têtes de section, noms de pistes)
    if (!add(s_regular))
    {
        if (!AddFontFile(io, regular, size, cfg, ranges)) io.Fonts->AddFontDefault();
        mergeIcons();
    }
    if (!add(s_bold) && !add(s_regular))
    {
        if (!AddFontFile(io, bold, size, cfg, ranges) && !AddFontFile(io, regular, size, cfg, ranges)) io.Fonts->AddFontDefault();
        mergeIcons();
    }
    // Fonts[2] = police d'icônes rvf, à part : ses codes privés recouvrent ceux de Lucide
    static const ImWchar extRanges[] = { 0xE000, 0xF8FF, 0 };
    ImFontConfig ec;
    ec.PixelSnapH = true;
    ec.FontDataOwnedByAtlas = false;   // données statiques dans la DLL
    io.Fonts->AddFontFromMemoryTTF((void*)kRvfIconsFont, (int)kRvfIconsFontSize, size, &ec, extRanges);
    // Fonts[3] = titre du Hub à sa vraie taille (agrandir la grasse la rend floue)
    static const ImWchar titleRanges[] = { 'A', 'A', 'E', 'E', 'P', 'P', 'R', 'R', 0 };
    if (!add(s_bold, kTitleScale, titleRanges) && !add(s_regular, kTitleScale, titleRanges) &&
        !AddFontFile(io, bold, line * kTitleScale, cfg, titleRanges))
        AddFontFile(io, regular, line * kTitleScale, cfg, titleRanges);
    const bool built = io.Fonts->Build();
    if (!other) return;
    if (!built)   // fichier abîmé : celle d'avant
    {
        s_regular = s_bold = {};
        LoadFonts(io, scale);
        return;
    }
    for (int i = 0; i < 2; ++i) io.Fonts->Fonts[i]->FontSize = line;
    if (io.Fonts->Fonts.Size > 3) io.Fonts->Fonts[3]->FontSize = line * kTitleScale;
}

void ApplyStyle(ImGuiStyle& style, float scale)
{
    style = ImGuiStyle();
    style.WindowPadding     = ImVec2(6, 6);
    style.FramePadding      = ImVec2(6, 3);
    style.ItemSpacing       = ImVec2(metric::Gap, metric::Gap);
    style.ItemInnerSpacing  = ImVec2(4, 3);
    style.ScrollbarSize     = 10;
    style.GrabMinSize       = 8;
    style.WindowRounding    = 0;
    style.FrameRounding     = metric::Rounding;
    style.PopupRounding     = metric::Rounding;
    style.ScrollbarRounding = 4;
    style.GrabRounding      = metric::Rounding;
    style.WindowBorderSize  = 0;
    style.PopupBorderSize   = 1;
    style.FrameBorderSize   = 0;
    style.ScaleAllSizes(scale);

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text]                 = V(col::Text);
    c[ImGuiCol_TextDisabled]         = V(col::TextDim);
    c[ImGuiCol_WindowBg]             = V(col::WindowBg);
    c[ImGuiCol_ChildBg]              = V(col::PanelBg);
    c[ImGuiCol_PopupBg]              = V(col::PanelBg);
    c[ImGuiCol_Border]               = V(col::Border);
    c[ImGuiCol_FrameBg]              = V(col::Groove);
    c[ImGuiCol_FrameBgHovered]       = V(col::SlotHover);
    c[ImGuiCol_FrameBgActive]        = V(col::SlotHover);
    c[ImGuiCol_Button]               = V(col::ButtonOff);
    c[ImGuiCol_ButtonHovered]        = V(col::ButtonOffHover);
    c[ImGuiCol_ButtonActive]         = V(col::Accent);
    c[ImGuiCol_Header]               = V(col::SectionBg);
    c[ImGuiCol_HeaderHovered]        = V(col::SectionHover);
    c[ImGuiCol_HeaderActive]         = V(col::SectionHover);
    c[ImGuiCol_ScrollbarBg]          = V(col::WindowBg);
    c[ImGuiCol_ScrollbarGrab]        = V(col::ButtonOff);
    c[ImGuiCol_ScrollbarGrabHovered] = V(col::ButtonOffHover);
    c[ImGuiCol_ScrollbarGrabActive]  = V(col::Accent);
    c[ImGuiCol_CheckMark]            = V(col::Accent);
    c[ImGuiCol_SliderGrab]           = V(col::FaderCap);
    c[ImGuiCol_SliderGrabActive]     = V(col::Accent);
    c[ImGuiCol_TextSelectedBg]       = ImVec4(0.83f, 0.83f, 0.83f, 0.30f);
    c[ImGuiCol_DragDropTarget]       = V(col::Accent);
    c[ImGuiCol_NavCursor]            = V(col::Accent);
}

// =============================================================================================
// Police d'icônes rvf : tailles réglables
namespace {
float s_iconScale = -1.f, s_letterScale = -1.f;   // < 0 : pas encore lu

float ReadScale(const char* key, float def)
{
    const char* v = GetExtState(host::Section(), key);
    const float k = v && *v ? (float)std::atof(v) : 0.f;
    return k > 0.f ? std::clamp(k, 0.5f, 1.5f) : def;
}

void WriteScale(const char* key, float k)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.3f", k);
    SetExtState(host::Section(), key, buf, true);
}
}

float IconScale()
{
    if (s_iconScale < 0.f) s_iconScale = ReadScale("icon_scale", 1.f);
    return s_iconScale;
}

void SetIconScale(float k)
{
    s_iconScale = std::clamp(k, 0.5f, 1.5f);
    WriteScale("icon_scale", s_iconScale);
    Touch();   // les fenêtres se redessinent
}

float LetterScale()
{
    if (s_letterScale < 0.f) s_letterScale = ReadScale("icon_letters", kDefaultLetterScale);
    return s_letterScale;
}

void SetLetterScale(float k)
{
    s_letterScale = std::clamp(k, 0.5f, 1.5f);
    WriteScale("icon_letters", s_letterScale);
    Touch();
}

ImFont* ExternalIcons()
{
    ImFontAtlas* a = ImGui::GetIO().Fonts;
    return a->Fonts.Size > 2 ? a->Fonts[2] : nullptr;
}

bool IsRvfIconFont()
{
    ImFont* f = ExternalIcons();
    return f && f->FindGlyphNoFallback((ImWchar)0xEF00) != nullptr;
}

unsigned ExternalGlyph(const char* key)
{
    if (!key || !ExternalIcons()) return 0;
    // Correspondances avec la police « Steinberg Icons » (Cubase), codes relevés sur la police
    struct Map { const char* key; unsigned cp; };
    static const Map kMap[] = {
        // libellés de boutons
        { "M", 0xE006 }, { "S", 0xE007 }, { "R", 0xE021 }, { "W", 0xE022 }, { "", 0xE010 }, { "e", 0xE009 },
        // formes dessinées à la main
        { "#play", 0xE000 }, { "#stop", 0xE001 }, { "#record", 0xE002 }, { "#cycle", 0xE005 },
        { "#pan", 0xE019 }, { "#volume", 0xE337 }, { "#locatorL", 0xE091 }, { "#locatorR", 0xE092 },
        { "#punchIn", 0xE117 }, { "#punchOut", 0xE118 }, { "#preroll", 0xE119 }, { "#metronome", 0xE098 },
        { "#tempo", 0xE094 }, { "#signature", 0xE107 }, { "#automation", 0xE111 }, { "#aq", 0xE411 },
        { "#time", 0xE058 }, { "#delay", 0xE116 }, { "#cdc", 0xE232 }, { "#palette", 0xE060 }, { "#expandAll", 0xE270 }, { "#export", 0xE156 }, { "#collapseAll", 0xE271 }, { "#insertsSec", 0xE064 }, { "#sendsSec", 0xE066 }, { "#preSec", 0xE248 }, { "#autoFollow", 0xE410 }, { "#hubDoc", 0xE079 }, { "#hubTemplate", 0xE100 }, { "#hubFolder", 0xE011 }, { "#hubFolderOpen", 0xE315 }, { "#hubImport", 0xE145 }, { "#hubGuide", 0xE103 }, { "#hubPrefs", 0xE109 }, { "#hubGear", 0xE026 }, { "#hubPlus", 0xE030 },   // Constrain Delay Compensation (horloge + flèche)
        // icônes de piste selon le contexte (canaux Folder ouvert / fermé, FX, Group de Cubase)
        { "#folderClosed", 0xE521 }, { "#folderOpen", 0xE522 }, { "#fxChannel", 0xE071 }, { "#groupChannel", 0xE070 },
        // icônes Lucide -> Steinberg
        { ICON_POWER, 0xE135 }, { ICON_VOLUME_2, 0xE012 }, { ICON_FOLDER, 0xE011 }, { ICON_FOLDER_OPEN, 0xE315 },
        { ICON_LOCK, 0xE028 }, { ICON_LOCK_OPEN, 0xE029 }, { ICON_PLUS, 0xE030 }, { ICON_TRASH_2, 0xE031 },
        { ICON_SEARCH, 0xE027 }, { ICON_SETTINGS, 0xE026 }, { ICON_LOG_IN, 0xE145 }, { ICON_LOG_OUT, 0xE144 },
        { ICON_MUSIC, 0xE094 }, { ICON_TIMER, 0xE058 }, { ICON_AUDIO_WAVEFORM, 0xE067 }, { ICON_KEYBOARD_MUSIC, 0xE068 },
        { ICON_PIANO, 0xE069 }, { ICON_HEADPHONES, 0xE331 }, { ICON_LINK, 0xE035 }, { ICON_REFRESH_CW, 0xE084 },
        { ICON_LAYERS, 0xE088 }, { ICON_X, 0xE142 }, { ICON_CHEVRON_DOWN, 0xE140 }, { ICON_SPLINE, 0xE111 },
        { ICON_SLIDERS_HORIZONTAL, 0xE109 }, { ICON_EYE, 0xE519 }, { ICON_EYE_OFF, 0xE520 }, { ICON_ROUTE, 0xE259 },
        { ICON_CROSSHAIR, 0xE173 },   // hitpoint (section Hitpoints de l'Inspector)
        { ICON_TRIANGLE, 0xE265 }, { ICON_SETTINGS_2, 0xE115 }, { ICON_ELLIPSIS, 0xE049 }, { ICON_REPEAT, 0xE084 },   // Definition, AudioWarp, Ranges, Process
        { "#erase", 0xE040 },
        { "#velocity", 0xE181 },       // lane de vélocité (barres)
        { "#toolSelect", 0xE046 }, { "#toolRange", 0xE049 }, { "#toolZoom", 0xE050 }, { "#toolDraw", 0xE043 }, { "#toolMute", 0xE042 }, { "#toolTrim", 0xE045 }, { "#toolSplit", 0xE039 }, { "#toolGlue", 0xE041 }, { "#toolLine", 0xE282 }, { "#toolDrumstick", 0xE056 }, { "#noteLength", 0xE393 }, { "#noteLengthOn", 0xE295 },
        { "#quantize", 0xE024 }, { "#feedback", 0xE012 }, { "#moveUp", 0xE168 }, { "#moveDown", 0xE169 }, { "#moveUpMore", 0xE184 }, { "#moveDownMore", 0xE185 }, { "#snap", 0xE113 },
        // Toolbar du haut (Cubase) : annuler / rétablir, grille, zones et fenêtres
        { "#home", 0xE032 }, { "#undo", 0xE037 }, { "#redo", 0xE038 }, { "#grid", 0xE190 }, { "#zoneLeft", 0xE080 }, { "#zoneLower", 0xE083 },
        { "#zoneTop", 0xE082 }, { "#zoneBottom", 0xE083 }, { "#editorWin", 0xE395 }, { "#mixer", 0xE100 }, { "#audioConn", 0xE144 }, { "#settings", 0xE026 },   // éditeur MIDI          // gomme (Alt dans le rvf Editor : supprimer un hitpoint)
    };
    // Police rvf (reconnue à son glyphe U+EF00) : les icônes qui partageaient un code Cubase avec une
    // autre ont leur propre code. Avec une police Cubase, ces entrées n'existent pas.
    static const Map kRvf[] = {
        { "#hubTemplate", 0xEF01 }, { ICON_ELLIPSIS, 0xEF02 }, { "#zoneLower", 0xEF03 }, { "#xfade", 0xEF04 }, { "#fit", 0xEF00 }, { "#phase", 0xEF05 }, { "#playRate", 0xEF06 },
        { "#modulators", 0xEF09 },                  // fenêtre Modulators (Toolbar)
        { "#bundle", 0xEF0D },                      // Project Bundle (Toolbar, à côté d'Export)
        { "#rmSilence", 0xEF0E },                   // Remove Silence (Toolbar, à côté des outils)
    };
    ImFont* f = ExternalIcons();
    if (IsRvfIconFont())
        for (const Map& m : kRvf)
            if (!std::strcmp(m.key, key)) return f->FindGlyphNoFallback((ImWchar)m.cp) ? m.cp : 0;
    for (const Map& m : kMap)
        if (!std::strcmp(m.key, key)) return f->FindGlyphNoFallback((ImWchar)m.cp) ? m.cp : 0;
    return 0;
}

ImFont* Regular()
{
    ImFontAtlas* a = ImGui::GetIO().Fonts;
    return a->Fonts.Size > 0 ? a->Fonts[0] : ImGui::GetFont();
}

ImFont* Bold()
{
    ImFontAtlas* a = ImGui::GetIO().Fonts;
    return a->Fonts.Size > 1 ? a->Fonts[1] : Regular();
}

ImFont* TitleFont()
{
    ImFontAtlas* a = ImGui::GetIO().Fonts;
    return a->Fonts.Size > 3 ? a->Fonts[3] : Bold();
}

ImU32 ContrastText(ImU32 bg)
{
    if (bg == col::Solo || bg == col::MuteDefeat) return col::TextDark;   // S / D : texte noir, comme Cubase
    const float r = ((bg >> 0) & 0xFF) / 255.f, g = ((bg >> 8) & 0xFF) / 255.f, b = ((bg >> 16) & 0xFF) / 255.f;
    const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    return lum > 0.55f ? col::TextDark : col::Text;
}

ImU32 Lighten(ImU32 c, float amount)
{
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    auto f = [&](float x) { return amount >= 0 ? x + (1.f - x) * amount : x * (1.f + amount); };
    v.x = f(v.x); v.y = f(v.y); v.z = f(v.z);
    return ImGui::ColorConvertFloat4ToU32(v);
}

ImU32 WaveFill(ImU32 body)
{
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(body);
    float h, sat, val;
    ImGui::ColorConvertRGBtoHSV(v.x, v.y, v.z, h, sat, val);
    // Gris, ou couleur déjà vive : la saturation ne suffit pas à détacher l'onde, on fonce davantage
    const float sat2 = std::min(1.f, sat * 1.6f);
    const float gain = std::min(1.f, (sat2 - sat) / 0.25f);
    val *= 0.74f + 0.21f * gain;
    ImGui::ColorConvertHSVtoRGB(h, sat2, val, v.x, v.y, v.z);
    v.w = 1.f;
    return ImGui::ColorConvertFloat4ToU32(v);
}

} // namespace rvf::theme
