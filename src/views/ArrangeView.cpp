#include "views/ArrangeView.h"
#include "core/ExtData.h"
#include "core/MidiCache.h"
#include "core/Prof.h"
#include "core/ShapeStore.h"
#include "core/AutoItems.h"
#include "views/ShapeDrag.h"
#include "platform/NativeMenu.h"
#include "core/Deferred.h"
#include "core/CrashLog.h"
#include "core/Settings.h"
#include "core/Hitpoints.h"
#include "core/VariAudio.h"
#include "views/LowerZone.h"
#include "views/TrackUtil.h"
#include "core/MouseTools.h"
#include "platform/ReaperWindows.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/IconsData.h"
#include "ui/EditorToolbar.h"   // DrawGlyphCentered

#include "imgui_internal.h"   // ImLerp

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rvf {

using namespace rvf::theme;

namespace {

// REAPER (Preferences > Appearance > Media item labels) : bit 8 de « labelitems2 » = noms des items
// dessinés AU-DESSUS de l'item quand la piste est assez haute. L'item réel commence alors 24 px sous le
// haut de la piste (mesuré : 4 px sinon), et ses zones de souris (fondus, volume, bords) ne
// correspondent plus à notre dessin, qui met le nom dans l'item comme Cubase. Coupé tant que la vue
// est ouverte ; noté dans l'ExtState pour être rétabli à la fermeture, même après un redémarrage.
constexpr int kLabelsAbove = 8;
constexpr const char* kKeyLabels = "arrange_labels_above";

int* LabelItemsVar()
{
    int sz = 0;
    int* v = (int*)get_config_var("labelitems2", &sz);
    return v && sz == (int)sizeof(int) ? v : nullptr;
}

void SuspendLabelsAbove()
{
    if (int* v = LabelItemsVar(); v && (*v & kLabelsAbove))
    {
        *v &= ~kLabelsAbove;
        SetExtState("rvfStudio", kKeyLabels, "1", true);
        UpdateArrange();
    }
}

void RestoreLabelsAbove()
{
    const char* was = GetExtState("rvfStudio", kKeyLabels);
    if (!was || was[0] != '1') return;
    if (int* v = LabelItemsVar()) *v |= kLabelsAbove;
    DeleteExtState("rvfStudio", kKeyLabels, true);
    UpdateArrange();
}

// Marge haute / basse de l'item dans sa piste, comme REAPER le dessine (I_LASTY, sinon 4 px mesurés)
float ItemMargin(MediaItem* item, float h)
{
    const double y = GetMediaItemInfo_Value(item, "I_LASTY");
    return (y >= 0.0 && y < h * 0.25f && y <= 8.0) ? (float)y : 4.f;
}

ImDrawList* DL() { return ImGui::GetWindowDrawList(); }

ImU32 Mix(ImU32 a, ImU32 b, float t)
{
    return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), t));
}

ImU32 NativeToU32(int native)
{
    int r = 0, g = 0, b = 0;
    ColorFromNative(native & 0xFFFFFF, &r, &g, &b);
    return IM_COL32(r, g, b, 255);
}

// Couleur d'un item : item > prise > piste (comme REAPER)
ImU32 ItemColor(MediaItem* item, MediaItem_Take* take, MediaTrack* tr)
{
    const int ic = (int)GetMediaItemInfo_Value(item, "I_CUSTOMCOLOR");
    if (ic & 0x1000000) return NativeToU32(ic);
    if (take)
    {
        const int tc = (int)GetMediaItemTakeInfo_Value(take, "I_CUSTOMCOLOR");
        if (tc & 0x1000000) return NativeToU32(tc);
    }
    const int trc = GetTrackColor(tr);
    if (trc & 0x1000000) return NativeToU32(trc);
    if (trk::HasMidiItems(tr)) return theme::col::MidiTrackColor;   // piste MIDI sans couleur (Settings)
    return IM_COL32(0x5A, 0x8F, 0xB5, 255);   // bleu neutre pour les pistes sans couleur
}

void TextClip(ImVec2 pos, ImU32 color, const char* t, float right, ImFont* font = nullptr)
{
    if (right <= pos.x + 4.f) return;
    const float fs = ImGui::GetFontSize();
    const ImVec4 clip(pos.x, pos.y - 2.f, right, pos.y + fs + 2.f);
    DL()->AddText(font ? font : theme::Regular(), fs, pos, color, t, nullptr, 0.f, &clip);
}

using trk::FadeGain;   // forme des fondus de REAPER (TrackUtil)

// Valeur d'enveloppe ramenée à 0..1 pour l'affichage (volume sur la courbe de fader, FX sur leur plage)
float EnvelopeNorm(TrackEnvelope* env, double raw, const char* name)
{
    const double v = ScaleFromEnvelopeMode(GetEnvelopeScalingMode(env), raw);
    if (std::strstr(name, "Volume") || std::strstr(name, "Trim"))
        return v > 1e-9 ? std::clamp(trk::DbToPos((float)(20.0 * std::log10(v))), 0.f, 1.f) : 0.f;
    if (std::strstr(name, "Pan") || std::strstr(name, "Width"))
        return std::clamp((float)((v + 1.0) * 0.5), 0.f, 1.f);
    int fx = -1, param = -1;
    if (MediaTrack* tr = Envelope_GetParentTrack(env, &fx, &param); tr && fx >= 0 && param >= 0)
    {
        double mn = 0.0, mx = 1.0;
        TrackFX_GetParam(tr, fx, param, &mn, &mx);
        if (mx > mn) return std::clamp((float)((v - mn) / (mx - mn)), 0.f, 1.f);
    }
    return std::clamp((float)v, 0.f, 1.f);
}
} // namespace

// =============================================================================================
ArrangeView::ArrangeView() = default;

bool ArrangeView::OverlayRect(RECT* out) const { return rw::ArrangeAreaInMain(out); }

// Dossiers repliés façon Cubase : les enfants disparaissent complètement. REAPER, lui, les garde
// visibles en tout petit (« tiny children », I_FOLDERCOMPACT = 2), ce qui donnait une bande de
// lignes écrasées. On masque donc dans la liste (B_SHOWINTCP = 0) les pistes sous un dossier replié,
// marquées pour les réafficher au dépliage ; une piste masquée par l'utilisateur n'est jamais touchée.
// Le mixer (B_SHOWINMIXER) n'est pas concerné. Marche aussi quand REAPER replie un dossier lui-même.
void ArrangeView::SyncFolderVisibility()
{
    // Cache : le passage complet lit jusqu'à trois P_EXT par piste (chaînes) à chaque image, coûteux
    // avec des centaines de pistes. On calcule d'abord une empreinte des entrées numériques (compteur
    // d'état du projet, pistes, I_FOLDERDEPTH, I_FOLDERCOMPACT, B_SHOWINTCP) ; si elle n'a pas bougé,
    // le résultat serait le même (aucun changement à poster) et on s'arrête là.
    // Les P_EXT (rvf_outfold surtout, basculé d'un clic sur l'icône d'un instrument) peuvent changer sans
    // toucher au compteur d'état : relecture complète forcée pendant 0,5 s après tout clic dans la vue,
    // et au moins toutes les 500 ms quoi qu'il arrive (scripts, autres extensions).
    {
        const double now = ImGui::GetTime();
        ImGuiIO& io = ImGui::GetIO();
        for (int b = 0; b < 3; ++b)
            if (io.MouseClicked[b] || io.MouseReleased[b]) m_folderForceUntil = now + 0.5;
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
        mix((uint64_t)GetProjectStateChangeCount(nullptr));
        const int n = CountTracks(nullptr);
        mix((uint64_t)n);
        for (int i = 0; i < n; ++i)
        {
            MediaTrack* tr = GetTrack(nullptr, i);
            mix((uint64_t)(uintptr_t)tr);
            mix((uint64_t)(int64_t)GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH"));
            mix((uint64_t)(int64_t)GetMediaTrackInfo_Value(tr, "I_FOLDERCOMPACT"));
            mix((uint64_t)(GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0));
        }
        const unsigned long tick = GetTickCount();
        if (h == m_folderSig && now >= m_folderForceUntil && tick - m_folderTick < 500) return;
        m_folderSig = h;
        m_folderTick = tick;
    }

    std::vector<std::pair<MediaTrack*, bool>> changes;   // piste, afficher
    std::vector<bool> folded;   // dossiers ouverts au-dessus : replié ?
    int foldedCount = 0;
    char guid[64];
    std::string foldedInst;   // instrument dont les sorties sont repliées (elles le suivent)
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const std::string outOf = ext::Get(tr, "P_EXT:rvf_outof");
        const bool foldedOutput = !outOf.empty() && outOf == foldedInst;
        if (outOf.empty())
        {
            foldedInst.clear();
            guid[0] = 0;
            if (ext::Flag(tr, "P_EXT:rvf_outfold"))
                if (GetSetMediaTrackInfo_String(tr, "GUID", guid, false)) foldedInst = guid;
        }
        const bool hide = foldedCount > 0 || foldedOutput;
        const bool shown = GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0;
        if (hide && shown) changes.push_back({ tr, false });
        else if (!hide && !shown)
        {
            if (ext::Flag(tr, "P_EXT:rvf_foldhid"))
                changes.push_back({ tr, true });
        }
        const int fd = (int)GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH");
        if (fd == 1)
        {
            const bool f = GetMediaTrackInfo_Value(tr, "I_FOLDERCOMPACT") == 2.0;
            folded.push_back(f);
            if (f) ++foldedCount;
        }
        else
            for (int k = 0; k < -fd && !folded.empty(); ++k)
            {
                if (folded.back()) --foldedCount;
                folded.pop_back();
            }
    }
    if (changes.empty()) return;
    deferred::Post([changes] {
        for (const auto& c : changes)
        {
            if (!ValidatePtr2(nullptr, c.first, "MediaTrack*")) continue;
            char mark[4] = { c.second ? '\0' : '1', 0 };
            GetSetMediaTrackInfo_String(c.first, "P_EXT:rvf_foldhid", mark, true);
            SetMediaTrackInfo_Value(c.first, "B_SHOWINTCP", c.second ? 1.0 : 0.0);
        }
        TrackList_AdjustWindows(false);
        UpdateArrange();
    });
}

void ArrangeView::OnOpen()
{
    SuspendLabelsAbove();
    rw::SetClipSiblings(true, m_host);
    // Dès que REAPER change la disposition (docker redimensionné, fenêtre...), on suit
    // immédiatement : repositionnement + rendu, sans attendre le timer.
    rw::Watch([this] {
        rw::SetClipSiblings(true, m_host);   // nouvelles fenêtres voisines éventuelles
        if (m_renderNow) m_renderNow();
    });
    rw::WatchPaint([this] { if (m_renderIfNeeded) m_renderIfNeeded(); });   // curseur synchrone avec la règle
    // Double-clic sur un point de la lane de tempo : notre éditeur au lieu du geste de REAPER
    rw::SetDblClickHook([this](POINT pt) {
        const POINT o = rw::ClientOrigin(m_host);
        const float x = (float)(pt.x - o.x), y = (float)(pt.y - o.y);
        // Appelé par le hook de la fenêtre de REAPER, hors de notre contexte ImGui : échelle de la dernière image
        const float tol = 6.f * m_uiS;
        int best = -1;
        float bestD = tol + 1.f;
        for (const ImVec4& p : m_tempoPts)
            if (y >= p.y && y <= p.z && std::fabs(x - p.x) <= tol && std::fabs(x - p.x) < bestD) { bestD = std::fabs(x - p.x); best = (int)p.w; }
        if (best < 0) return false;
        m_tempoEdit = best;
        m_tempoOpen = true;
        m_tempoAt = ImVec2(x, y);
        crash::Note("ArrangeView: tempo point %d edit", best);
        if (m_renderNow) m_renderNow();
        return true;
    });
}

void ArrangeView::OnClose()
{
    RestoreLabelsAbove();
    rw::WatchPaint({});
    rw::SetDblClickHook({});
    rw::Unwatch();
    rw::SetClipSiblings(false);
    m_peaks.Clear();
}

// Glisser de pistes (en-têtes) près du haut ou du bas de la zone qui défile : les pistes défilent, de
// plus en plus vite en approchant du bord (et au-delà, souris hors de la fenêtre), comme dans Cubase.
// La cible du dépôt suit, puisqu'elle est recalculée à chaque image sous la souris.
void ArrangeView::DragTracksAutoScroll(const Geometry& g)
{
    const ImGuiPayload* p = ImGui::GetDragDropPayload();
    if (!p || !p->IsDataType("RVF_TRACKS")) { m_dragScrollAcc = 0.f; return; }
    const float s = ui::S();
    // Position et bouton lus directement (Windows), pas par ImGui : REAPER, qui défile sous notre fenêtre,
    // peut lui prendre la capture de la souris (comme pour nos barres de défilement) ; ImGui ne voyait plus
    // bouger le pointeur et le défilement s'arrêtait en route. On les redonne à ImGui pour que la cible du
    // dépôt suive, et le relâchement pour que le dépôt ait lieu.
    POINT cp{};
    GetCursorPos(&cp);
    ScreenToClient(m_host, &cp);
    ImGuiIO& io = ImGui::GetIO();
    if (io.MousePos.x != (float)cp.x || io.MousePos.y != (float)cp.y) io.AddMousePosEvent((float)cp.x, (float)cp.y);
    const int vkLeft = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    if (!(GetAsyncKeyState(vkLeft) & 0x8000)) { if (io.MouseDown[0]) io.AddMouseButtonEvent(0, false); m_dragScrollAcc = 0.f; return; }
    const float my = (float)cp.y, band = 36.f * s;
    const float top = std::min(g.lanesTop + m_pinEnd, g.lanesBottom), bottom = g.lanesBottom;
    if (bottom - top < 3.f * band) { m_dragScrollAcc = 0.f; return; }   // zone trop petite pour une bande
    float v = 0.f;   // -1..-3 vers le haut, 1..3 vers le bas
    if (my < top + band) v = -std::min(3.f, (top + band - my) / band);
    else if (my > bottom - band) v = std::min(3.f, (my - (bottom - band)) / band);
    if (v == 0.f) { m_dragScrollAcc = 0.f; return; }
    m_dragScrollAcc += v * 700.f * s * std::min(ImGui::GetIO().DeltaTime, 0.1f);   // pixels par seconde
    const int step = (int)m_dragScrollAcc;
    if (step == 0) return;
    m_dragScrollAcc -= (float)step;
    SCROLLINFO si{};
    if (!rw::ArrangeScrollInfo(SB_VERT, &si)) return;
    const int to = si.nPos + step;
    deferred::Post([to] { rw::SetArrangeScroll(SB_VERT, to); });
}

bool ArrangeView::IsAnimating() const
{
    // Pendant un glisser (géré par REAPER sous notre vue), on redessine en continu pour suivre
    // les items déplacés, rognés, etc.
    const bool mouseDown = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    return (GetPlayState() & 1) != 0 || m_headers.MetersActive() || ImGui::GetTime() < m_animUntil || (mouseDown && m_host && IsWindowVisible(m_host)) ||
           shapedrag::Get().active;   // forme glissée depuis la fenêtre Automation Shapes
}

// Timeline, règle, séparateur et barres de défilement : la souris va à REAPER (comportement natif)
bool ArrangeView::PassThrough(POINT pt) const
{
    if (!m_geoValid) return false;
    const Geometry& g = m_geo;
    const float x = (float)pt.x, y = (float)pt.y;
    const bool inArrange = x >= g.tlX0 && x < g.awX1 && y >= g.lanesTop && y < g.awY1;
    const bool inRuler   = x >= g.rulerX0 && x < g.rulerX1 && y >= g.rulerY0 && y < g.rulerH;
    const bool inDivider = x >= g.listX1 && x < g.tlX0 && y >= g.listY0 && y < g.listY1;
    // Nos propres contrôles posés sur la timeline restent cliquables
    for (const VolIcon& v : m_volIcons)
        if (x >= v.a.x && x < v.b.x && y >= v.a.y && y < v.b.y) return false;
    for (const ImVec4& z : m_zones)
        if (x >= z.x && x < z.z && y >= z.y && y < z.w) return false;
    // Automation items : barres de titre, badges, poignées (et tout geste en cours)
    if (m_aiDrag.mode) return false;
    for (const AiZone& z : m_aiZones)
        if (x >= z.r.x && x < z.r.z && y >= z.r.y && y < z.r.w) return false;
    for (const ImVec4& z : m_popupZones)
        if (x >= z.x && x < z.z && y >= z.y && y < z.w) return false;
    if (m_volItem && x >= m_volPos.x && x < m_volPos.x + m_volSize.x && y >= m_volPos.y && y < m_volPos.y + m_volSize.y)
        return false;
    // Enveloppes de volume des items : points (et toute la surface de l'item avec l'outil Draw)
    const float pr = 7.f * ui::S();
    for (const EnvPt& e : m_envPts)
        if (std::fabs(x - e.p.x) <= pr && std::fabs(y - e.p.y) <= pr) return false;
    if (m_envDrag.mode) return false;
    if (tools::Current() == tools::Object)
        for (const EnvSeg& seg : m_envSegs)
            if (SegmentHit(seg, ImVec2(x, y))) return false;
    for (const DrawZone& z : m_drawZones)
        if (x >= z.a.x && x < z.b.x && y >= z.a.y && y < z.b.y) return false;
    return inArrange || inRuler || inDivider;
}

// Redessine quand REAPER change quelque chose sans passer par nous : zoom/défilement au clavier,
// modification du projet (undo, actions), déplacement du curseur d'édition.
bool ArrangeView::NeedsRender()
{
    // Formes d'onde récentes : redessinées chaque seconde le temps que REAPER finisse leurs crêtes
    if (m_peaks.HasYoung() && GetTickCount() - m_youngTick > 1000) { m_youngTick = GetTickCount(); return true; }
    double s = 0.0, e = 0.0;
    GetSet_ArrangeView2(nullptr, false, 0, 0, &s, &e);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix((uint64_t)(s * 1e6)); mix((uint64_t)(e * 1e6));
    mix((uint64_t)GetProjectStateChangeCount(nullptr));
    mix((uint64_t)(GetCursorPosition() * 1e6));
    // Sélection d'items (rectangle au clic droit : REAPER la finit au relâchement, sans changer le
    // compteur d'état du projet ; sans ça, l'affichage restait sur une sélection partielle) : items des
    // pistes visibles seulement (GetSelectedMediaItem parcourt tout le projet à chaque appel : avec une
    // grande sélection, des millions d'opérations par seconde)
    const int viewH = m_geoValid ? (int)(m_geo.awY1 - m_geo.lanesTop) + 64 : 4096;
    const double hzoom = GetHZoomLevel();   // lu une fois (et non pour chaque piste visible)
    // Fin de la partie réellement dessinée par REAPER : la vue annoncée dépasse un peu à droite, et un item qui
    // commence dans ce bout n'est jamais dessiné (repeint pour rien)
    double drawnEnd = e;
    if (HWND arr = rw::Arrange(); arr && hzoom > 0.0)
    {
        RECT ar{};
        GetClientRect(arr, &ar);
        if (ar.right > 1) drawnEnd = std::min(e, s + (ar.right - 1) / hzoom);
    }
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)   // défilement vertical, hauteurs
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        const int y = (int)GetMediaTrackInfo_Value(tr, "I_TCPY"), th = (int)GetMediaTrackInfo_Value(tr, "I_WNDH");
        mix((uint64_t)y);
        mix((uint64_t)th);
        if (y + th < 0 || y > viewH) continue;
        // Pistes normales (ni lanes fixes ni positionnement libre) : la place de l'item retenue par REAPER
        // doit couvrir la piste, sinon il ne trouve plus l'item au clic (seule la bande du haut répondait)
        const int tcph = (int)GetMediaTrackInfo_Value(tr, "I_TCPH");
        const bool plain = tcph > 0 && GetMediaTrackInfo_Value(tr, "I_FREEMODE") == 0.0;
        const double pps = plain ? hzoom : 0.0;
        for (int k = 0, m = CountTrackMediaItems(tr); k < m; ++k)
        {
            MediaItem* it = GetTrackMediaItem(tr, k);
            if (GetMediaItemInfo_Value(it, "B_UISEL") != 0.0) mix((uint64_t)(uintptr_t)it);
            if (!plain || m_staleRepaintPosted) continue;
            const double pos = GetMediaItemInfo_Value(it, "D_POSITION"), len = GetMediaItemInfo_Value(it, "D_LENGTH");
            if (pos >= drawnEnd || pos + len < s || len * pps < 3.0) continue;   // hors de la vue, ou trop étroit pour être dessiné
            const int ly = (int)GetMediaItemInfo_Value(it, "I_LASTY"), lh = (int)GetMediaItemInfo_Value(it, "I_LASTH");
            const bool stale = lh <= 0 || ly + lh < tcph - 12 || ly + lh > tcph + 2;
            if (!stale)
            {
                // Place de nouveau juste : l'item est oublié, pour pouvoir le corriger encore s'il redevient
                // périmé à la même hauteur (après un Duplicate track, la piste d'origine gardait des places
                // fausses et on ne la repeignait plus : « déjà fait pour cette hauteur »)
                if (!m_staleFixed.empty()) m_staleFixed.erase(it);
                continue;
            }
            // Jusqu'à 4 essais par hauteur, espacés de 150 ms : un repeint fait avant que REAPER ait appliqué
            // les nouvelles hauteurs (boutons « toutes les pistes à la hauteur minimale / normale ») ne
            // corrigeait rien, et l'item restait marqué « déjà fait » : REAPER gardait des places fausses et
            // ne trouvait plus l'item sous la souris. Au-delà : REAPER le dessine ainsi, on n'insiste plus.
            StaleTry& f = m_staleFixed[it];
            if (f.h != tcph) { f.h = tcph; f.tries = 0; }
            if (f.tries >= 4) continue;
            if (GetTickCount() - m_staleLastTick < 150) { m_animUntil = ImGui::GetTime() + 0.2; continue; }   // réessai bientôt
            ++f.tries;
            m_staleLastTick = GetTickCount();
            m_staleRepaintPosted = true;
            crash::Note("ArrangeView: stale item layout (track %d, item h %d, track h %d): repaint", i + 1, lh, tcph);
            deferred::Post([this] {
                m_staleRepaintPosted = false;
                rw::RepaintArrangeUnclipped();
                if (m_host) InvalidateRect(m_host, nullptr, FALSE);   // notre vue repasse par-dessus
                m_animUntil = ImGui::GetTime() + 0.2;
            });
        }
    }
    if (m_staleFixed.size() > 4096) m_staleFixed.clear();
    // Sélection de temps / boucle
    {
        double ts0 = 0.0, ts1 = 0.0, lp0 = 0.0, lp1 = 0.0;
        GetSet_LoopTimeRange2(nullptr, false, false, &ts0, &ts1, false);
        GetSet_LoopTimeRange2(nullptr, false, true, &lp0, &lp1, false);
        mix((uint64_t)(ts0 * 1e6)); mix((uint64_t)(ts1 * 1e6)); mix((uint64_t)(lp0 * 1e6)); mix((uint64_t)(lp1 * 1e6));
    }
    mix((uint64_t)(uintptr_t)m_volItem);
    if (MediaItem* it = lowerzone::OpenItem()) mix(hp::Signature(GetActiveTake(it)));   // lignes de threshold en direct
    const bool changed = h != m_lastSig;
    m_lastSig = h;
    return changed;
}

ArrangeView::TimeView ArrangeView::ReadReaperView(float x0) const
{
    TimeView tv;
    tv.x0 = x0;
    double s = 0.0, e = 0.0;
    GetSet_ArrangeView2(nullptr, false, 0, 0, &s, &e);
    // Zoom exact de REAPER (pixels par seconde) : déduit de largeur / durée visible, il dérivait de
    // quelques pixels vers la droite (items décalés par rapport à la règle, aux régions, aux coupes)
    const double z = GetHZoomLevel();
    const double w = rw::ArrangeClientWidth();
    tv.start = s;
    tv.pps = z > 0.0 ? z : ((e > s) ? w / (e - s) : 100.0);
    return tv;
}

// =============================================================================================
void ArrangeView::Draw(float)
{
    const float s = ui::S();
    m_uiS = s;
    const ImVec2 ws = ImGui::GetWindowSize();
    m_peaks.BeginFrame(ImGui::GetTime());
    m_headers.BeginFrame();

    // Géométrie : celle des fenêtres natives que nous recouvrons, au pixel près
    rw::NativeRects nr;
    if (!m_host || !rw::GetNativeRects(&nr))
    {
        m_geoValid = false;
        ImGui::Dummy(ImVec2(0, 20.f * s));
        ui::HintText("REAPER arrange view not found");
        return;
    }
    const POINT o = rw::ClientOrigin(m_host);
    auto X = [&](LONG v) { return (float)(v - o.x); };
    auto Y = [&](LONG v) { return (float)(v - o.y); };

    Geometry g{};
    g.width = ws.x; g.height = ws.y;
    g.tlX0 = X(nr.arrangeClient.left);  g.tlX1 = X(nr.arrangeClient.right);
    g.lanesTop = Y(nr.arrangeClient.top); g.lanesBottom = Y(nr.arrangeClient.bottom);
    g.awX1 = X(nr.arrangeWnd.right);    g.awY1 = Y(nr.arrangeWnd.bottom);
    if (nr.hasRuler) { g.rulerX0 = X(nr.ruler.left); g.rulerX1 = X(nr.ruler.right); g.rulerY0 = Y(nr.ruler.top); g.rulerH = Y(nr.ruler.bottom); }
    else             { g.rulerX0 = g.tlX0; g.rulerX1 = g.tlX1; g.rulerY0 = 0.f; g.rulerH = g.lanesTop; }
    if (nr.hasTcp)   { g.listX0 = X(nr.tcp.left); g.listX1 = X(nr.tcp.right); g.listY0 = Y(nr.tcp.top); g.listY1 = Y(nr.tcp.bottom); }
    else             { g.listX0 = g.listX1 = 0.f; g.listY0 = g.lanesTop; g.listY1 = g.lanesBottom; }
    m_geo = g;
    m_geoValid = true;

    { RVF_PROF("arr.syncfolders"); SyncFolderVisibility(); }

    float contentH = 0.f;
    crash::Phase phLayout("ArrangeView: track layout");
    { RVF_PROF("arr.layout"); m_rows = BuildTrackLayout(s, &contentH); }
    // Hauteur minimale imposée (une ligne : icône, M S, nom) : REAPER peut descendre plus bas
    // (zoom vertical, « minimiser les pistes ») ; on remonte ces pistes juste à ce minimum.
    {
        // Piste master = pistes globales : minimum = hauteur du drapeau de signature.
        // Une seule tentative par piste : REAPER peut garder une piste plus basse (enfants d'un dossier
        // en mode « petit », thème...) ; réessayer à chaque image tournait en boucle.
        const float minH = TrackHeaders::MinTrackHeight();
        const float globalMinH = TrackHeaders::GlobalTrackMinHeight();
        std::vector<std::pair<MediaTrack*, float>> tooSmall;
        for (const TrackRow& r : m_rows)
            if (const float rowMin = r.master ? globalMinH : minH;
                r.h > 0.f && r.h < rowMin - 0.5f &&
                GetMediaTrackInfo_Value(r.tr, "I_HEIGHTOVERRIDE") < rowMin - 0.5f &&
                std::find(m_minTried.begin(), m_minTried.end(), r.tr) == m_minTried.end())
            {
                tooSmall.emplace_back(r.tr, r.master ? globalMinH : minH);
                m_minTried.push_back(r.tr);
            }
        if (m_minTried.size() > 4096) m_minTried.clear();
        // Dossier en mode « petit » de REAPER (I_FOLDERCOMPACT = 1) : il impose une petite hauteur à ses
        // enfants, qu'on ne peut plus agrandir. Comme Cubase, nos dossiers sont ouverts ou fermés : on
        // le repasse en ouvert.
        // Une seule tentative par dossier (comme pour les hauteurs) : si REAPER le garde « petit », on
        // ne reposte pas un changement à chaque image (rendu continu, travail inutile)
        std::vector<MediaTrack*> smallFolders;
        for (const TrackRow& r : m_rows)
            if (r.folder && r.compact == 1 && std::find(m_compactTried.begin(), m_compactTried.end(), r.tr) == m_compactTried.end())
            {
                smallFolders.push_back(r.tr);
                m_compactTried.push_back(r.tr);
            }
        if (m_compactTried.size() > 4096) m_compactTried.clear();
        if (!smallFolders.empty()) m_minTried.clear();   // leurs enfants pourront être remis au minimum
        if (!smallFolders.empty())
            deferred::Post([smallFolders] {
                for (MediaTrack* t : smallFolders)
                    if (ValidatePtr2(nullptr, t, "MediaTrack*")) SetMediaTrackInfo_Value(t, "I_FOLDERCOMPACT", 0);
                TrackList_AdjustWindows(false);
            });
        if (!tooSmall.empty())
            deferred::Post([tooSmall] {
                for (const auto& [t, h] : tooSmall)
                    if (ValidatePtr2(nullptr, t, "MediaTrack*")) SetMediaTrackInfo_Value(t, "I_HEIGHTOVERRIDE", h);
                TrackList_AdjustWindows(false);
            });
    }
    m_volIcons.clear();
    m_envPts.clear();
    m_envSegs.clear();
    m_drawZones.clear();
    m_zones.clear();
    m_holes.clear();
    m_laneHits.clear();
    m_tempoPts.clear();
    // Règle et lanes d'automation sont des trous : REAPER les peint, notre dessin ne se voit que sous
    // un menu ou le fader posés par-dessus (zones pleines de l'image précédente)
    m_drawHoled = m_popupSolids;   // les barres des automation items ne comptent pas (toujours là)
    m_aiBars.clear();
    m_aiHits.clear();
   // positions de REAPER (I_TCPY : défilement compris)
    const TimeView tv = ReadReaperView(g.tlX0);

    DL()->AddRectFilled(ImVec2(0.f, 0.f), ws, col::Border);   // fond (séparateur, coins)

    // Pistes épinglées (B_TCPPIN) : REAPER les garde en haut, les autres défilent dessous (leurs
    // I_TCPY passent alors sous la zone épinglée). On dessine les deux zones séparément.
    float pinBottom = 0.f;   // bas de la dernière piste épinglée
    m_pinEnd = 0.f;          // début de la zone qui défile (séparateur compris)
    {
        bool any = false;
        const TrackRow* first = nullptr;
        for (const TrackRow& r : m_rows)
        {
            // La master peut être épinglée seule (B_TCPPIN, projet importé...) : REAPER la fige en haut et
            // fait passer les pistes dessous, comme avec des pistes épinglées
            if (r.pinned || (r.master && GetMediaTrackInfo_Value(r.tr, "B_TCPPIN") != 0.0))
                { any = true; pinBottom = std::max(pinBottom, r.y + r.wndH); }
            else if (!r.master && !first) first = &r;
        }
        if (!any) m_masterFixTried = false;   // plus d'épinglée : la prochaine fois, on refigera la master
        if (any)
        {
            // Dès qu'une piste est épinglée, REAPER fixe aussi la piste master (pistes globales
            // Signature / Tempo) tout en haut, au-dessus des épinglées : elle ne défile plus.
            for (TrackRow& r : m_rows)
                if (r.master)
                {
                    r.pinned = true;
                    pinBottom = std::max(pinBottom, r.y + r.wndH);
                    // REAPER donne une hauteur fixe aux pistes qu'on épingle, pas à la master : la sienne
                    // (automatique) rétrécit quand la zone épinglée grandit. On la fige à sa hauteur actuelle.
                    if (GetMediaTrackInfo_Value(r.tr, "I_HEIGHTOVERRIDE") <= 0.0 && r.h > 0.f && !m_masterFixTried)
                    {
                        m_masterFixTried = true;   // une fois (REAPER peut refuser : pas à chaque image)
                        deferred::Post([h = r.h] {
                            MediaTrack* m = GetMasterTrack(nullptr);
                            if (m && GetMediaTrackInfo_Value(m, "I_HEIGHTOVERRIDE") <= 0.0)
                            {
                                SetMediaTrackInfo_Value(m, "I_HEIGHTOVERRIDE", h);
                                TrackList_AdjustWindows(false);
                            }
                        });
                    }
                }
            SCROLLINFO si{};
            const int pos = rw::ArrangeScrollInfo(SB_VERT, &si) ? si.nPos : 0;
            // Zone qui défile = bas des épinglées + séparateur de REAPER. Par précaution (position de
            // défilement en retard d'une image sur les I_TCPY), on garde le dernier séparateur plausible.
            const float sep = first ? first->y + (float)pos - pinBottom : 0.f;
            if (sep >= 0.f && sep <= 16.f * s) m_pinSep = sep;
            m_pinEnd = pinBottom + m_pinSep;
        }
    }
    DragTracksAutoScroll(g);
    auto visible = [](const TrackRow& r, float y0, float y1) { return r.y + r.wndH > y0 && r.y < y1; };

    // --- Timeline ---------------------------------------------------------------------------
    ImGui::PushClipRect(ImVec2(g.tlX0, g.lanesTop), ImVec2(g.tlX1, g.lanesBottom), false);
    DL()->AddRectFilled(ImVec2(g.tlX0, g.lanesTop), ImVec2(g.tlX1, g.lanesBottom), col::LaneBg);
    DrawGrid(g, tv);
    crash::Phase phLanes("ArrangeView: lanes (items, peaks, envelopes)");
    const float laneH = g.lanesBottom - g.lanesTop;
    const float split = std::min(g.lanesTop + m_pinEnd, g.lanesBottom);
    m_clipTop = split; m_clipBottom = g.lanesBottom;
    ImGui::PushClipRect(ImVec2(g.tlX0, split), ImVec2(g.tlX1, g.lanesBottom), true);
    for (const TrackRow& r : m_rows)
        if (!r.pinned && visible(r, m_pinEnd, laneH)) DrawTrackLane(g, tv, r, g.lanesTop + r.y);
    ImGui::PopClipRect();
    if (m_pinEnd > 0.f)
    {
        m_clipTop = g.lanesTop; m_clipBottom = split;
        ImGui::PushClipRect(ImVec2(g.tlX0, g.lanesTop), ImVec2(g.tlX1, split), true);
        DL()->AddRectFilled(ImVec2(g.tlX0, g.lanesTop), ImVec2(g.tlX1, split), col::LaneBg);
        DrawGrid(g, tv);
        for (const TrackRow& r : m_rows)
            if (r.pinned) DrawTrackLane(g, tv, r, g.lanesTop + r.y);
        // Séparateur sous les pistes épinglées (REAPER y garde sa poignée de redimensionnement)
        DL()->AddRectFilled(ImVec2(g.tlX0, g.lanesTop + pinBottom), ImVec2(g.tlX1, split), col::Border);
        ImGui::PopClipRect();
    }
    m_clipTop = g.lanesTop; m_clipBottom = g.lanesBottom;
    DrawMarquee(g, tv);
    ImGui::PopClipRect();

    // --- Règle ------------------------------------------------------------------------------
    // Laissée à REAPER (trou dans notre vue) : marqueurs, régions, lanes de la règle, boucle et
    // sélection y sont dessinés et édités par REAPER lui-même, exactement là où ils sont.
    // Notre dessin ne sert que pendant qu'un menu est ouvert (les trous sont alors rebouchés).
    if (nr.hasRuler && g.rulerH > g.rulerY0)
        m_holes.push_back(RECT{ (LONG)g.rulerX0, (LONG)g.rulerY0, (LONG)std::ceil(g.rulerX1), (LONG)std::ceil(g.rulerH) });
    if (m_drawHoled || !nr.hasRuler)
    {
        ImGui::PushClipRect(ImVec2(g.rulerX0, g.rulerY0), ImVec2(g.rulerX1, g.rulerH), false);
        DrawRuler(g, tv);
        ImGui::PopClipRect();
    }

    // --- Curseurs (règle + pistes) -----------------------------------------------------------
    ImGui::PushClipRect(ImVec2(g.tlX0, g.rulerY0), ImVec2(g.tlX1, g.lanesBottom), false);
    DrawCursors(g, tv);
    ImGui::PopClipRect();

    DrawScrollbars(g);

    // --- Barre d'outils (au-dessus de la liste) et liste de pistes ----------------------------
    const ImGuiWindowFlags childFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    const float listW = g.listX1 - g.listX0;
    if (listW > 20.f)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(col::WindowBg));
        if (g.listY0 > 4.f)
        {
            ImGui::SetCursorScreenPos(ImVec2(g.listX0, 0.f));
            ImGui::BeginChild("##toolbar", ImVec2(listW, g.listY0), ImGuiChildFlags_None, childFlags);
            m_headers.DrawToolbar(g.listY0, listW);
            ImGui::EndChild();
        }
        ImGui::SetCursorScreenPos(ImVec2(g.listX0, g.listY0));
        ImGui::BeginChild("##list", ImVec2(listW, g.listY1 - g.listY0), ImGuiChildFlags_None, childFlags);
        crash::Phase phList("ArrangeView: track headers");
        const float listH0 = g.listY1 - g.listY0;
        const float lsplit = g.listY0 + std::min(m_pinEnd, listH0);
        ImGui::PushClipRect(ImVec2(g.listX0, lsplit), ImVec2(g.listX1, g.listY1), true);
        for (const TrackRow& r : m_rows)
        {
            if (r.pinned || !visible(r, m_pinEnd, listH0)) continue;
            ImGui::PushID(r.tr);
            { RVF_PROF("arr.header"); m_headers.DrawRow(r, listW); }
            ImGui::PopID();
        }
        ImGui::PopClipRect();
        if (m_pinEnd > 0.f)
        {
            // Zone épinglée : fond opaque par-dessus les pistes qui sont passées dessous
            ImGui::PushClipRect(ImVec2(g.listX0, g.listY0), ImVec2(g.listX1, lsplit), true);
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(g.listX0, g.listY0), ImVec2(g.listX1, lsplit), col::WindowBg);
            for (const TrackRow& r : m_rows)
            {
                if (!r.pinned) continue;
                ImGui::PushID(r.tr);
                m_headers.DrawRow(r, listW);
                ImGui::PopID();
            }
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(g.listX0, g.listY0 + pinBottom), ImVec2(g.listX1, lsplit), col::Border);
            ImGui::PopClipRect();
        }
        // Double-clic sous la dernière piste : nouvelle piste
        const float endY = contentH;
        const float listH = g.listY1 - g.listY0;
        if (endY < listH - 4.f * s)
        {
            ImGui::SetCursorScreenPos(ImVec2(g.listX0, g.listY0 + std::max(endY, 0.f)));
            ImGui::InvisibleButton("##below", ImVec2(listW, listH - std::max(endY, 0.f)));
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                deferred::Post([] { trk::AddTrackAtEnd(); });
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click: add track");
        }
        // Molette au-dessus de la liste : défilement vertical de REAPER
        const ImGuiIO& io = ImGui::GetIO();
        if (io.MouseWheel != 0.f && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !m_headers.OverFader())
            rw::ScrollTracks(io.MouseWheel, io.KeyCtrl, io.KeyShift, io.KeyAlt);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
    HandleTakeEnvMouse();
    DrawItemVolumePopup(g);
    if (ImGui::BeginPopup("##sigedit"))
    {
        tempo::SignatureMenu(m_sigEdit, true);
        ImGui::EndPopup();
    }
    if (m_tempoOpen)
    {
        m_tempoOpen = false;
        ImGui::OpenPopup("##tempoedit");
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetMainViewport()->Pos.x + m_tempoAt.x + 8.f * s, ImGui::GetMainViewport()->Pos.y + m_tempoAt.y + 8.f * s));
    }
    if (ImGui::BeginPopup("##tempoedit"))
    {
        tempo::TempoPointMenu(m_tempoEdit);
        ImGui::EndPopup();
    }
    DragShapeGhost(g, tv);
    HandleAutoItems(g, tv);
    // Zones des menus (et sous-menus) affichés : la souris doit y arriver chez nous, pas à REAPER,
    // et ils restent visibles par-dessus les trous (règle, lanes d'automation) sans reboucher ceux-ci
    m_popupZones.clear();
    m_solids.clear();
    for (ImGuiWindow* w : GImGui->Windows)
        if (w->Active && (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_ChildMenu | ImGuiWindowFlags_Tooltip)))
        {
            const bool tip = (w->Flags & ImGuiWindowFlags_Tooltip) != 0;
            if (!tip) m_popupZones.push_back(ImVec4(w->Pos.x, w->Pos.y, w->Pos.x + w->Size.x, w->Pos.y + w->Size.y));
            m_solids.push_back(RECT{ (LONG)std::floor(w->Pos.x), (LONG)std::floor(w->Pos.y),
                                     (LONG)std::ceil(w->Pos.x + w->Size.x), (LONG)std::ceil(w->Pos.y + w->Size.y) });
        }
    // Le fader de volume d'item aussi
    if (m_volItem)
        m_solids.push_back(RECT{ (LONG)m_volPos.x, (LONG)m_volPos.y, (LONG)std::ceil(m_volPos.x + m_volSize.x), (LONG)std::ceil(m_volPos.y + m_volSize.y) });
    // Le fantôme d'une forme glissée : visible par-dessus la lane (qui est un trou)
    if (m_ghostOn) m_solids.push_back(m_ghostRect);
    m_popupSolids = !m_solids.empty();
    // Barres de titre des automation items (visibles par-dessus les lanes)
    m_solids.insert(m_solids.end(), m_aiBars.begin(), m_aiBars.end());
}

// Barres de titre des automation items d'une lane : forme (mini-courbe si le nom est celui d'une forme
// de la bibliothèque), nom du pool, longueur, badge « Pool A ×3 » si l'item a des copies. Le corps de
// l'item reste à REAPER (trou) ; la souris traverse la barre (édition native de REAPER).
void ArrangeView::DrawAutoItemBars(const TimeView& tv, TrackEnvelope* env, float ly, float lh, float hy0, float hy1, float x0, float x1)
{
    const float s = ui::S();
    const float barH = std::floor(16.f * s);
    if (lh < barH * 2.2f) return;   // lane trop basse : on laisse REAPER seul
    const float laneY = ly, laneH = lh;   // ly / lh deviennent ceux de la rangée de chaque item
    const int psc = GetProjectStateChangeCount(nullptr);

    // Copies de chaque pool dans tout le projet (une passe par état du projet)
    if (psc != m_poolPsc)
    {
        m_poolPsc = psc;
        m_pools.clear();
        std::vector<int> ids;
        auto scan = [&](MediaTrack* tr) {
            for (int e = 0, ne = CountTrackEnvelopes(tr); e < ne; ++e)
                if (TrackEnvelope* en = GetTrackEnvelope(tr, e))
                    for (int i = 0, ni = CountAutomationItems(en); i < ni; ++i)
                    {
                        const int id = (int)GetSetAutomationItemInfo(en, i, "D_POOL_ID", 0.0, false);
                        if (m_pools[id].count++ == 0) ids.push_back(id);
                    }
        };
        scan(GetMasterTrack(nullptr));
        for (int t = 0, nt = CountTracks(nullptr); t < nt; ++t) scan(GetTrack(nullptr, t));
        std::sort(ids.begin(), ids.end());
        for (size_t k = 0; k < ids.size(); ++k) m_pools[ids[k]].letter = (int)k;
    }
    // Items de cette lane (relus quand le projet change). Le cache est vidé AVANT d'y prendre la référence :
    // vidé après, la référence c pointait dans une entrée libérée (lecture de mémoire libérée)
    if (m_aiCache.size() > 512 && m_aiCache.find(env) == m_aiCache.end()) m_aiCache.clear();   // lanes disparues : on repart de zéro
    AiCache& c = m_aiCache[env];
    if (c.psc != psc || (int)c.items.size() != CountAutomationItems(env))
    {
        c.psc = psc;
        c.items.clear();
        static std::vector<char> nameBuf(1 << 16);   // la valeur est copiée sans limite de taille
        for (int i = 0, n = CountAutomationItems(env); i < n; ++i)
        {
            AiItem it;
            it.pos = GetSetAutomationItemInfo(env, i, "D_POSITION", 0.0, false);
            it.len = GetSetAutomationItemInfo(env, i, "D_LENGTH", 0.0, false);
            it.pool = (int)GetSetAutomationItemInfo(env, i, "D_POOL_ID", 0.0, false);
            it.loop = GetSetAutomationItemInfo(env, i, "D_LOOPSRC", 0.0, false) != 0.0;
            nameBuf[0] = 0;
            if (GetSetAutomationItemInfo_String(env, i, "P_POOL_NAME", nameBuf.data(), false)) it.name = nameBuf.data();
            // Forme de la bibliothèque : par le nom du pool, sinon par les points (une copie collée dans
            // REAPER reçoit un nouveau pool nommé par un numéro, mais garde la même courbe)
            for (const shapes::Shape& cand : shapes::All()) if (cand.name == it.name) { it.shapeId = cand.id; break; }
            if (it.shapeId.empty())
            {
                shapes::Shape mine;
                if (autoitems::ItemShape(env, i, &mine))
                    for (const shapes::Shape& cand : shapes::All())
                    {
                        if (cand.pts.size() != mine.pts.size()) continue;
                        bool same = true;
                        for (size_t k = 0; same && k < cand.pts.size(); ++k)
                            same = std::fabs(cand.pts[k].t - mine.pts[k].t) < 0.02 && std::fabs(cand.pts[k].v - mine.pts[k].v) < 0.02 &&
                                   cand.pts[k].shape == mine.pts[k].shape;
                        if (same) { it.shapeId = cand.id; break; }
                    }
            }
            c.items.push_back(std::move(it));
        }
    }

    ImDrawList* dl = DL();
    // Position et longueur lues en direct : un réglage par nos poignées (ou par REAPER) ne change pas
    // toujours l'état du projet avant la fin du geste ; nom et pool restent en cache
    for (size_t i = 0; i < c.items.size(); ++i)
    {
        c.items[i].pos = GetSetAutomationItemInfo(env, (int)i, "D_POSITION", 0.0, false);
        c.items[i].len = GetSetAutomationItemInfo(env, (int)i, "D_LENGTH", 0.0, false);
    }
    // Items qui se chevauchent : REAPER les range en rangées, par groupe de chevauchement (le groupe
    // partage la hauteur de la lane, chaque item garde sa rangée sur toute sa longueur ; un item seul
    // prend toute la hauteur). Rangée = la première libre, dans l'ordre des positions.
    std::vector<int> rowOf(c.items.size(), 0), rowsOf(c.items.size(), 1);
    {
        std::vector<size_t> order(c.items.size());
        for (size_t k = 0; k < order.size(); ++k) order[k] = k;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return c.items[a].pos < c.items[b].pos; });
        size_t g0 = 0;
        while (g0 < order.size())
        {
            double groupEnd = c.items[order[g0]].pos + c.items[order[g0]].len;
            std::vector<double> rowEnd;
            size_t g1 = g0;
            for (; g1 < order.size(); ++g1)
            {
                const AiItem& it = c.items[order[g1]];
                if (g1 > g0 && it.pos >= groupEnd - 1e-9) break;   // ne chevauche plus le groupe
                groupEnd = std::max(groupEnd, it.pos + it.len);
                int r = 0;
                while (r < (int)rowEnd.size() && rowEnd[(size_t)r] > it.pos + 1e-9) ++r;
                if (r == (int)rowEnd.size()) rowEnd.push_back(0.0);
                rowEnd[(size_t)r] = it.pos + it.len;
                rowOf[order[g1]] = r;
            }
            for (size_t k = g0; k < g1; ++k) rowsOf[order[k]] = (int)rowEnd.size();
            g0 = g1;
        }
    }
    for (size_t i = 0; i < c.items.size(); ++i)
    {
        AiItem& it = c.items[i];
        const float ix0 = std::max(tv.X(it.pos), x0), ix1 = std::min(tv.X(it.pos + it.len), x1);
        if (ix0 > x1 || ix1 - ix0 < 8.f * s) continue;
        // Rangée de l'item dans la lane
        lh = laneH / (float)rowsOf[i];
        ly = laneY + lh * (float)rowOf[i];
        if (lh < barH * 2.2f) continue;   // rangée trop basse pour une barre
        const float by0 = ly + 1.f, by1 = by0 + barH;
        if (by1 <= hy0 || by0 >= hy1) continue;
        const bool sel = GetSetAutomationItemInfo(env, (int)i, "D_UISEL", 0.0, false) != 0.0;   // en direct
        const ImVec2 a(ix0, by0), b(ix1, by1);
        dl->PushClipRect(ImVec2(ix0, std::max(by0, hy0)), ImVec2(ix1, std::min(by1, hy1)), true);
        dl->AddRectFilled(a, b, sel ? IM_COL32(0x3A, 0x48, 0x38, 245) : IM_COL32(0x26, 0x28, 0x2B, 240));
        dl->AddRectFilled(a, ImVec2(a.x + 3.f * s, b.y), col::ShapeAccent);
        float x = a.x + 6.f * s;
        // Mini-courbe de la forme du même nom (bibliothèque), sinon icône générique
        const shapes::Shape* sh = nullptr;
        if (!it.shapeId.empty()) sh = shapes::Find(it.shapeId);
        const float iw = 18.f * s;
        if (sh && b.x - x > iw + 4.f * s)
        {
            std::vector<ImVec2> pts;
            const float t0 = a.y + 3.f * s, t1 = b.y - 3.f * s;
            for (int k = 0; k <= 12; ++k)
                pts.push_back(ImVec2(x + iw * k / 12.f, t1 - (float)shapes::Evaluate(*sh, k / 12.0) * (t1 - t0)));
            dl->AddPolyline(pts.data(), (int)pts.size(), col::ShapeAccent, ImDrawFlags_None, std::max(1.f, 1.2f * s));
            x += iw + 5.f * s;
        }
        else
        {
            dl->AddText(ImVec2(x, std::floor(a.y + (barH - ImGui::GetFontSize()) * 0.5f)), col::ShapeAccent, ICON_SPLINE);
            x += ImGui::CalcTextSize(ICON_SPLINE).x + 5.f * s;
        }
        // À droite : longueur et badge du pool
        char right[64];
        const double qn = TimeMap2_timeToQN(nullptr, it.pos + it.len) - TimeMap2_timeToQN(nullptr, it.pos);
        char lq[32];
        if (qn >= 3.999 && std::fabs(qn / 4.0 - std::round(qn / 4.0)) < 1e-3)
            std::snprintf(lq, sizeof(lq), "%d bar%s", (int)std::lround(qn / 4.0), std::lround(qn / 4.0) > 1 ? "s" : "");
        else std::snprintf(lq, sizeof(lq), "%.2g beats", qn);
        const PoolInfo pi = m_pools.count(it.pool) ? m_pools[it.pool] : PoolInfo{};
        char letter[4] = { 0 };
        if (pi.letter < 26) letter[0] = (char)('A' + pi.letter);
        else { letter[0] = (char)('A' + pi.letter / 26 - 1); letter[1] = (char)('A' + pi.letter % 26); }
        // Longueur et badge ; trop étroit pour les deux : le badge du pool d'abord (copies liées)
        char badge[32] = "";
        if (pi.count > 1) std::snprintf(badge, sizeof(badge), "Pool %s \xC3\x97%d", letter, pi.count);
        if (badge[0]) std::snprintf(right, sizeof(right), "%s   %s", lq, badge);
        else std::snprintf(right, sizeof(right), "%s", lq);
        float rw = ImGui::CalcTextSize(right).x;
        if (badge[0] && b.x - x <= rw + 40.f * s)
        {
            std::snprintf(right, sizeof(right), "%s", badge);
            rw = ImGui::CalcTextSize(right).x;
        }
        const float ty = std::floor(a.y + (barH - ImGui::GetFontSize()) * 0.5f);
        const bool roomRight = b.x - x > rw + 40.f * s;
        dl->PushClipRect(ImVec2(x, a.y), ImVec2(roomRight ? b.x - rw - 10.f * s : b.x - 3.f * s, b.y), true);
        dl->AddText(ImVec2(x, ty), col::Text, it.name.empty() ? "Automation item" : it.name.c_str());
        dl->PopClipRect();
        if (roomRight) dl->AddText(ImVec2(b.x - rw - 5.f * s, ty), col::TextDim, right);
        if (sel) dl->AddRect(a, b, col::ShapeAccent, 0.f, 0, 1.f * s);
        dl->PopClipRect();
        m_aiBars.push_back(RECT{ (LONG)std::floor(ix0), (LONG)std::floor(std::max(by0, hy0)), (LONG)std::ceil(ix1), (LONG)std::ceil(std::min(by1, hy1)) });
        // Pour les gestes (HandleAutoItems) : barre, corps de l'item, badge
        AiHit h;
        h.env = env; h.idx = (int)i; h.pool = it.pool; h.pos = it.pos; h.len = it.len;
        h.x0 = ix0; h.x1 = ix1; h.ly = ly; h.lh = lh; h.by0 = by0; h.by1 = by1; h.clipTop = hy0; h.clipBottom = hy1; h.sel = sel;
        if (roomRight && badge[0])
        {
            const float bw = ImGui::CalcTextSize(badge).x;
            h.badge = ImVec4(b.x - bw - 8.f * s, by0, b.x, by1);
        }
        m_aiHits.push_back(h);
    }
}

// Forme glissée depuis la fenêtre Automation Shapes : lane sous la souris, position calée sur la grille
// (si le magnétisme est actif), longueur de la forme (un cycle ; une mesure au moins pour une forme
// bouclée), Alt = étirée à la sélection de temps. Écrit la cible pour ShapesView et dessine le fantôme.
void ArrangeView::DragShapeGhost(const Geometry& g, const TimeView& tv)
{
    m_ghostOn = false;
    shapedrag::State& d = shapedrag::Get();
    if (!d.active || !m_host) return;
    d.valid = false;
    d.tick = GetTickCount();
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(m_host, &pt);
    const float mx = (float)pt.x, my = (float)pt.y;
    if (mx < g.tlX0 || mx >= g.tlX1) return;
    const LaneHit* hit = nullptr;
    for (const LaneHit& h : m_laneHits)
        if (my >= h.y0 && my < h.y1) { hit = &h; break; }
    const shapes::Shape* sh = shapes::Find(d.shapeId);
    if (!hit || !sh || !ValidatePtr2(nullptr, hit->env, "TrackEnvelope*")) return;

    double t = std::max(0.0, tv.T(mx));
    const bool snap = GetToggleCommandState(1157) == 1;   // Options: Toggle snapping
    if (snap) t = std::max(0.0, SnapToGrid(nullptr, t));
    const double qn0 = TimeMap2_timeToQN(nullptr, t);
    double cycle = TimeMap2_QNToTime(nullptr, qn0 + sh->lengthQN) - t;
    double len = sh->loop ? TimeMap2_QNToTime(nullptr, qn0 + std::max(sh->lengthQN, 4.0)) - t : cycle;
    bool stretched = false;
    if (GetAsyncKeyState(VK_MENU) & 0x8000)
    {
        double a = 0.0, b = 0.0;
        GetSet_LoopTimeRange2(nullptr, false, false, &a, &b, false);
        if (b > a)
        {
            t = a;
            len = b - a;
            if (!sh->loop) cycle = len;   // une forme non bouclée est étirée ; bouclée, elle se répète
            else cycle = TimeMap2_QNToTime(nullptr, TimeMap2_timeToQN(nullptr, a) + sh->lengthQN) - a;
            stretched = true;
        }
    }
    if (len <= 0.0 || cycle <= 0.0) return;
    d.valid = true;
    d.env = hit->env;
    d.pos = t;
    d.len = len;
    d.cycle = std::min(cycle, len);
    d.loop = sh->loop;
    d.stretched = stretched;

    // Fantôme : rectangle en pointillés, courbe (répétée si bouclée), étiquette
    const float s = ui::S();
    const float x0 = std::max(tv.X(t), g.tlX0), x1 = std::min(tv.X(t + len), g.tlX1);
    const float y0 = hit->y0 + 1.f, y1 = hit->y1 - 1.f;
    if (x1 - x0 < 2.f || y1 - y0 < 4.f) return;
    ImDrawList* dl = DL();
    dl->PushClipRect(ImVec2(g.tlX0, hit->y0), ImVec2(g.tlX1, hit->y1), false);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(0x18, 0x1A, 0x1C, 235));
    const ImU32 acc = col::ShapeAccent;
    {
        const float cx0 = tv.X(t), cw = std::max(1.f, tv.X(t + d.cycle) - cx0);
        const float top = y0 + 3.f * s, bot = y1 - 3.f * s;
        std::vector<ImVec2> pts;
        for (float x = x0; x <= x1; x += 2.f)
        {
            const double ph = std::fmod((x - cx0) / cw, 1.0 + 1e-12);
            const double v = (!d.loop && x - cx0 > cw) ? shapes::Evaluate(*sh, 1.0) : shapes::Evaluate(*sh, ph < 0.0 ? 0.0 : ph);
            pts.push_back(ImVec2(x, bot - (float)v * (bot - top)));
        }
        if (pts.size() >= 2) dl->AddPolyline(pts.data(), (int)pts.size(), acc, ImDrawFlags_None, std::max(1.f, 1.5f * s));
    }
    // Bord en pointillés
    auto dashed = [&](ImVec2 a, ImVec2 b) {
        const float L = std::hypot(b.x - a.x, b.y - a.y), step = 6.f * s;
        for (float u = 0.f; u < L; u += step * 2.f)
        {
            const float u1 = std::min(L, u + step);
            dl->AddLine(ImVec2(a.x + (b.x - a.x) * u / L, a.y + (b.y - a.y) * u / L),
                        ImVec2(a.x + (b.x - a.x) * u1 / L, a.y + (b.y - a.y) * u1 / L), acc, 1.f * s);
        }
    };
    dashed(ImVec2(x0, y0), ImVec2(x1, y0));
    dashed(ImVec2(x1, y0), ImVec2(x1, y1));
    dashed(ImVec2(x1, y1), ImVec2(x0, y1));
    dashed(ImVec2(x0, y1), ImVec2(x0, y0));
    // Étiquette : « Pump 1/4 · 1 bar · snaps to grid »
    {
        const double lenQN = TimeMap2_timeToQN(nullptr, t + len) - TimeMap2_timeToQN(nullptr, t);
        char lab[200], lq[40];
        if (lenQN >= 3.999 && std::fabs(lenQN / 4.0 - std::round(lenQN / 4.0)) < 1e-3)
            std::snprintf(lq, sizeof(lq), "%d bar%s", (int)std::lround(lenQN / 4.0), std::lround(lenQN / 4.0) > 1 ? "s" : "");
        else std::snprintf(lq, sizeof(lq), "%.2f beats", lenQN);
        std::snprintf(lab, sizeof(lab), "%s  \xC2\xB7  %s  \xC2\xB7  %s", sh->name.c_str(), lq,
                      stretched ? "stretched to the time selection" : (snap ? "snaps to grid" : "Alt: fit to time selection"));
        const ImVec2 ts = ImGui::CalcTextSize(lab);
        const float lx = x0 + 4.f * s, ly = y0 + 3.f * s;
        dl->AddRectFilled(ImVec2(lx - 3.f * s, ly - 1.f * s), ImVec2(lx + ts.x + 3.f * s, ly + ts.y + 1.f * s), IM_COL32(0x10, 0x11, 0x12, 220), 2.f * s);
        dl->AddText(ImVec2(lx, ly), acc, lab);
    }
    dl->PopClipRect();
    m_ghostOn = true;
    m_ghostRect = RECT{ (LONG)std::floor(x0) - 1, (LONG)std::floor(hit->y0), (LONG)std::ceil(x1) + 1, (LONG)std::ceil(hit->y1) };
}

// =============================================================================================
// Règle : mesures, bande de cycle, marqueurs et régions
void ArrangeView::DrawRuler(const Geometry& g, const TimeView& tv)
{
    const float s = ui::S();
    DL()->AddRectFilled(ImVec2(g.tlX0, 0.f), ImVec2(g.tlX1, g.rulerH), col::RulerBg);

    // Disposition : la bande des mesures garde une hauteur fixe, en bas. Si REAPER agrandit sa
    // règle (lanes de régions / marqueurs), l'espace au-dessus reçoit des lanes fines, comme Cubase.
    const float bandH = std::min(g.rulerH, 26.f * s);
    const float bandTop = g.rulerH - bandH;
    const float laneH = 16.f * s;
    const bool lanes = bandTop >= laneH;

    // Bande du cycle (boucle) dans la moitié haute
    double ls = 0.0, le = 0.0;
    GetSet_LoopTimeRange2(nullptr, false, true, &ls, &le, false);
    if (le > ls)
        DL()->AddRectFilled(ImVec2(std::max(g.tlX0, tv.X(ls)), bandTop), ImVec2(std::min(g.tlX1, tv.X(le)), bandTop + bandH * 0.55f), col::RulerCycle);

    // Mesures : numéro + trait ; temps : petits traits
    int measure = 0;
    TimeMap2_timeToBeats(nullptr, tv.start, &measure, nullptr, nullptr, nullptr);
    measure = std::max(0, measure);
    // Pas d'étiquettes : au moins ~44 px entre deux numéros
    double qs = 0.0, qe = 0.0;
    int num = 4, den = 4;
    double tempo = 120.0;
    const double t0 = TimeMap_GetMeasureInfo(nullptr, measure, &qs, &qe, &num, &den, &tempo);
    const double t1 = TimeMap_GetMeasureInfo(nullptr, measure + 1, nullptr, nullptr, nullptr, nullptr, nullptr);
    const float measW = std::max(1.f, (float)((t1 - t0) * tv.pps));
    int step = 1;
    while (measW * step < 44.f * s && step < 4096) step *= 2;

    const float fs = ImGui::GetFontSize();
    for (int m = measure; m < measure + 10000; ++m)
    {
        double q0 = 0.0, q1 = 0.0;
        int n = 4, d = 4;
        const double t = TimeMap_GetMeasureInfo(nullptr, m, &q0, &q1, &n, &d, nullptr);
        const float x = std::floor(tv.X(t)) + 0.5f;
        if (x > g.tlX1) break;
        const bool labeled = (m % step) == 0;
        DL()->AddLine(ImVec2(x, labeled ? bandTop + bandH * 0.18f : bandTop + bandH * 0.62f), ImVec2(x, g.rulerH), col::TextDim, 1.f);
        if (labeled)
        {
            char label[16];
            std::snprintf(label, sizeof(label), "%d", m + 1);
            DL()->AddText(theme::Bold(), fs, ImVec2(x + 3.f * s, bandTop + bandH * 0.12f), col::RulerText, label);
        }
        // Temps de la mesure si la place le permet
        const double beatQN = 4.0 / std::max(1, d);
        const float beatW = (float)((TimeMap2_QNToTime(nullptr, q0 + beatQN) - t) * tv.pps);
        if (beatW >= 12.f * s)
            for (int b = 1; b < n; ++b)
            {
                const float bx = std::floor(tv.X(TimeMap2_QNToTime(nullptr, q0 + b * beatQN))) + 0.5f;
                DL()->AddLine(ImVec2(bx, bandTop + bandH * 0.78f), ImVec2(bx, g.rulerH), col::ButtonOffHover, 1.f);
            }
    }

    // Marqueurs (petit drapeau + nom) et régions (barre colorée en bas de la règle)
    for (int i = 0;; ++i)
    {
        bool isRgn = false;
        double pos = 0.0, end = 0.0;
        const char* name = nullptr;
        int idx = 0, color = 0;
        if (!EnumProjectMarkers3(nullptr, i, &isRgn, &pos, &end, &name, &idx, &color)) break;
        const ImU32 c = (color & 0x1000000) ? NativeToU32(color) : (isRgn ? IM_COL32(0x8A, 0x6F, 0xC8, 255) : IM_COL32(0xE0, 0x5A, 0x5A, 255));
        const float x = std::floor(tv.X(pos));
        if (isRgn)
        {
            const float x1 = tv.X(end);
            if (x1 < g.tlX0 || x > g.tlX1) continue;
            // Barre fine (lane du haut), ou bas de la bande des mesures si la règle est basse
            const float y0 = lanes ? 1.f * s : bandTop + bandH * 0.62f;
            const float y1 = lanes ? y0 + laneH : g.rulerH - 1.f;
            DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x1, y1), c);
            DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + 1.f, g.rulerH), c);   // repère de début
            TextClip(ImVec2(x + 3.f * s, y0 + (y1 - y0 - fs) * 0.5f), ContrastText(c), name && *name ? name : "", x1 - 2.f * s);
        }
        else
        {
            if (x < g.tlX0 - 200.f * s || x > g.tlX1) continue;
            // Deuxième lane si la place le permet, sinon dans la bande des mesures
            const float y0 = (lanes && bandTop >= 2.f * laneH + 2.f * s) ? laneH + 2.f * s
                                                                           : (lanes ? 1.f * s : bandTop + bandH * 0.55f);
            char label[160];
            std::snprintf(label, sizeof(label), "%d %s", idx, name ? name : "");
            const ImVec2 ts = ImGui::CalcTextSize(label);
            DL()->AddRectFilled(ImVec2(x, y0), ImVec2(x + ts.x + 8.f * s, y0 + fs + 2.f * s), c, 2.f * s);
            DL()->AddText(ImVec2(x + 4.f * s, y0 + 1.f * s), ContrastText(c), label);
        }
    }
    if (lanes) DL()->AddRectFilled(ImVec2(g.tlX0, bandTop), ImVec2(g.tlX1, bandTop + 1.f), col::Border);
    DL()->AddRectFilled(ImVec2(g.tlX0, g.rulerH - 1.f), ImVec2(g.tlX1, g.rulerH), col::Border);

}

// Grille verticale (mesures / temps) et bande de cycle sur toute la hauteur
void ArrangeView::DrawGrid(const Geometry& g, const TimeView& tv)
{
    const float s = ui::S();
    double ls = 0.0, le = 0.0;
    GetSet_LoopTimeRange2(nullptr, false, true, &ls, &le, false);
    if (le > ls)
        DL()->AddRectFilled(ImVec2(std::max(g.tlX0, tv.X(ls)), g.lanesTop), ImVec2(std::min(g.tlX1, tv.X(le)), g.lanesBottom), col::LaneCycle);

    int measure = 0;
    TimeMap2_timeToBeats(nullptr, tv.start, &measure, nullptr, nullptr, nullptr);
    // Pas minimal entre deux traits de mesure : très dézoomé, des milliers de mesures tiendraient dans
    // la largeur (traits collés, des milliers d'appels à la carte de tempo par image). On saute alors
    // des mesures par multiples de 2 (1, 2, 4, 8...), alignés sur des numéros de mesure fixes pour que
    // la grille ne « scintille » pas pendant le défilement. Le nombre de traits reste ainsi borné par
    // largeur / pas minimal.
    const float minBarPx = 4.f * s;
    int m = std::max(0, measure);
    for (int guard = 0; guard < 10000; ++guard)
    {
        double q0 = 0.0, q1 = 0.0;
        int n = 4, d = 4;
        const double t = TimeMap_GetMeasureInfo(nullptr, m, &q0, &q1, &n, &d, nullptr);
        const float x = std::floor(tv.X(t));
        if (x > g.tlX1) break;
        // Largeur de cette mesure à l'écran : pas suivant (puissance de 2, au plus 2^20 mesures)
        const float barW = (float)((TimeMap2_QNToTime(nullptr, q1) - t) * tv.pps);
        int stride = 1;
        while (stride < (1 << 20) && barW * (float)stride < minBarPx) stride *= 2;
        const int next = (m / stride + 1) * stride;   // prochain multiple du pas
        const double beatQN = 4.0 / std::max(1, d);
        const float beatW = (float)((TimeMap2_QNToTime(nullptr, q0 + beatQN) - t) * tv.pps);
        if (beatW >= 16.f * s)
            for (int b = 1; b < n; ++b)
            {
                const float bx = std::floor(tv.X(TimeMap2_QNToTime(nullptr, q0 + b * beatQN)));
                DL()->AddRectFilled(ImVec2(bx, g.lanesTop), ImVec2(bx + 1.f, g.lanesBottom), col::GridBeat);
            }
        DL()->AddRectFilled(ImVec2(x, g.lanesTop), ImVec2(x + 1.f, g.lanesBottom), col::GridBar);
        m = next;
    }

    // Sélection temporelle
    double ts = 0.0, te = 0.0;
    GetSet_LoopTimeRange2(nullptr, false, false, &ts, &te, false);
    if (te > ts)
        DL()->AddRectFilled(ImVec2(std::max(g.tlX0, tv.X(ts)), g.lanesTop), ImVec2(std::min(g.tlX1, tv.X(te)), g.lanesBottom), col::TimeSelection);
}

// =============================================================================================
void ArrangeView::DrawTrackLane(const Geometry& g, const TimeView& tv, const TrackRow& r, float y)
{
    const float s = ui::S();
    if (IsTrackSelected(r.tr))
        DL()->AddRectFilled(ImVec2(g.tlX0, y), ImVec2(g.tlX1, y + r.h), IM_COL32(255, 255, 255, 9));
    // Piste gelée : toute la lane teintée « glace », avec de fines hachures diagonales
    if (!r.master && trk::IsFrozen(r.tr))
    {
        const ImU32 ice = col::FrozenTint & 0x00FFFFFFu;
        DL()->AddRectFilled(ImVec2(g.tlX0, y), ImVec2(g.tlX1, y + r.h), ice | (0x26u << IM_COL32_A_SHIFT));
        DL()->PushClipRect(ImVec2(g.tlX0, y), ImVec2(g.tlX1, y + r.h), true);
        const float step = 14.f * s;
        for (float hx = g.tlX0 - r.h; hx < g.tlX1; hx += step)
            DL()->AddLine(ImVec2(hx, y + r.h), ImVec2(hx + r.h, y), ice | (0x22u << IM_COL32_A_SHIFT), 1.f);
        DL()->PopClipRect();
    }

    // Une piste dossier garde ses propres items (comme dans REAPER) ; sans items, on montre un
    // aperçu des pistes qu'elle contient (comme les dossiers de Cubase).
    if (!r.master)
    {
        RVF_PROF("arr.items");
        if (r.folder && CountTrackMediaItems(r.tr) == 0) DrawFolderSummary(tv, r, y, g.tlX0, g.tlX1);
        else DrawItems(tv, r.tr, y, r.h, g.tlX0, g.tlX1);
    }
    else DrawSignatureLane(tv, y, r.h, g.tlX0, g.tlX1);   // pistes globales
    DL()->AddRectFilled(ImVec2(g.tlX0, y + r.h - 1.f), ImVec2(g.tlX1, y + r.h), col::LaneSeparator);

    // Lanes d'automation
    for (const EnvLane& l : r.lanes)
    {
        const float ly = y + (l.y - r.y);
        // Les lanes d'automation sont laissées à REAPER (trou dans notre fenêtre) : points, courbes,
        // gestes de souris et réglages d'enveloppe sont exactement les siens.
        const float hy0 = std::max(ly, m_clipTop), hy1 = std::min(ly + l.h - 1.f, m_clipBottom);
        if (hy1 > hy0) m_laneHits.push_back(LaneHit{ l.env, hy0, hy1 });   // cibles d'un dépôt de forme
        if (r.master && hy1 > hy0 && l.env == GetTrackEnvelopeByName(r.tr, "Tempo map"))
            for (int k = 0, nk = CountTempoTimeSigMarkers(nullptr); k < nk; ++k)
            {
                double t = 0.0;
                GetTempoTimeSigMarker(nullptr, k, &t, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
                const float px = tv.X(t);
                if (px >= g.tlX0 - 8.f && px <= g.tlX1 + 8.f) m_tempoPts.push_back(ImVec4(px, hy0, hy1, (float)k));
            }
        if (hy1 > hy0)
            m_holes.push_back(RECT{ (LONG)g.tlX0, (LONG)std::floor(hy0), (LONG)std::ceil(g.tlX1), (LONG)std::ceil(hy1) });
        if (m_drawHoled || hy1 <= hy0)   // sinon entièrement peinte par REAPER
        {
            DL()->AddRectFilled(ImVec2(g.tlX0, ly), ImVec2(g.tlX1, ly + l.h), IM_COL32(0, 0, 0, 40));
            DrawEnvelopeLane(tv, l.env, ly, l.h, g.tlX0, g.tlX1);
            DL()->AddRectFilled(ImVec2(g.tlX0, ly + l.h - 1.f), ImVec2(g.tlX1, ly + l.h), col::LaneSeparator);
        }
            if (hy1 > hy0) DrawAutoItemBars(tv, l.env, ly, l.h, hy0, hy1, g.tlX0, g.tlX1);
    }
    (void)s;
}

// Dossier : aperçu des items des pistes contenues (une fine bande par piste, comme Cubase)
void ArrangeView::DrawFolderSummary(const TimeView& tv, const TrackRow& r, float y, float x0, float x1)
{
    const float s = ui::S();
    if (r.childFirst < 0 || r.childLast < r.childFirst) return;
    const int count = r.childLast - r.childFirst + 1;
    const float top = y + 4.f * s, avail = r.h - 8.f * s;
    const float bandH = std::clamp(avail / count, 1.f, 6.f * s);
    for (int i = 0; i < count; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, r.childFirst + i);
        if (!tr) continue;
        const float by = top + i * bandH;
        if (by + bandH > y + r.h - 2.f * s) break;
        for (int k = 0, n = CountTrackMediaItems(tr); k < n; ++k)
        {
            MediaItem* it = GetTrackMediaItem(tr, k);
            const double pos = GetMediaItemInfo_Value(it, "D_POSITION"), len = GetMediaItemInfo_Value(it, "D_LENGTH");
            const float ix0 = tv.X(pos), ix1 = tv.X(pos + len);
            if (ix0 > x1) break;   // items triés par position : les suivants sont hors de la vue
            if (ix1 < x0) continue;
            DL()->AddRectFilled(ImVec2(ix0, by), ImVec2(std::max(ix0 + 1.f, ix1), by + std::max(1.f, bandH - 1.f)),
                                ItemColor(it, GetActiveTake(it), tr));
        }
    }
}

void ArrangeView::DrawItems(const TimeView& tv, MediaTrack* tr, float y, float h, float x0, float x1)
{
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    const double now = ImGui::GetTime();
    const int n = CountTrackMediaItems(tr);
    const bool frozen = trk::IsFrozen(tr);
    const bool disabledTrack = trk::IsDisabled(tr);
    // Crossfades (comme Cubase) : dans la zone où un item chevauche le précédent, l'item du dessus est
    // translucide (l'onde de celui du dessous reste visible) et la courbe de fondu sortant de celui du
    // dessous est retracée par-dessus (les deux courbes se croisent). Seulement sur les pistes normales :
    // en lanes fixes / positionnement libre, les items ne sont pas l'un sur l'autre.
    const bool overlapMode = GetMediaTrackInfo_Value(tr, "I_FREEMODE") == 0.0;
    // Lanes fixes / positionnement libre : chaque item a sa bande (I_LASTY / I_LASTH, pixels de REAPER
    // relatifs au haut de la piste), ramenée à notre hauteur de piste par le rapport h / I_TCPH
    const double tcph = overlapMode ? 0.0 : GetMediaTrackInfo_Value(tr, "I_TCPH");
    MediaItem* under = nullptr;     // item qui s'étend le plus loin à droite parmi les précédents
    double underEnd = -1e300;
    struct XFade { MediaItem* low; double t0, t1; };
    static std::vector<XFade> xfades;
    xfades.clear();
    for (int i = 0; i < n; ++i)
    {
        MediaItem* item = GetTrackMediaItem(tr, i);
        const double pos = GetMediaItemInfo_Value(item, "D_POSITION"), len = GetMediaItemInfo_Value(item, "D_LENGTH");
        // Chevauchement avec un item précédent (même hors de la vue : sa fin peut y être)
        double ovEnd = pos;
        if (overlapMode && under && underEnd > pos + 1e-9)
        {
            ovEnd = std::min(underEnd, pos + len);
            xfades.push_back({ under, pos, ovEnd });
        }
        if (pos + len > underEnd) { underEnd = pos + len; under = item; }
        const float ix0 = tv.X(pos), ix1 = tv.X(pos + len);
        if (ix0 > x1) break;   // items triés par position : les suivants sont hors de la vue
        if (ix1 < x0) continue;
        MediaItem_Take* take = GetActiveTake(item);
        const bool sel = GetMediaItemInfo_Value(item, "B_UISEL") != 0.0;
        const bool mute = GetMediaItemInfo_Value(item, "B_MUTE") != 0.0;
        ImU32 color = ItemColor(item, take, tr);
        if (mute) color = col::ItemMuted;   // muet : couleur réglable (Settings > Timeline), celle de la piste est ignorée
        else if (frozen) color = Mix(color, col::FrozenTint, 0.45f);   // piste gelée : items tirés vers la teinte glace
        if (disabledTrack) color = Mix(color, IM_COL32(0x48, 0x49, 0x4B, 255), 0.85f);   // piste désactivée : items gris
        const ImU32 body = sel ? Lighten(color, 0.18f) : color;
        // onde / notes / nom : teinte sombre de la couleur (opaque, même sur un item muet translucide)
        // Piste gelée : onde et nom en blanc (repère d'un coup d'œil)
        const ImU32 ink  = disabledTrack ? IM_COL32(0x80, 0x81, 0x84, 255)
                         : frozen ? IM_COL32(255, 255, 255, 235) : Mix(body | IM_COL32_A_MASK, IM_COL32(0, 0, 0, 255), 0.62f);

        // Même place que l'item de REAPER (ses zones de souris : fondus, volume, bords)
        float top = y + ItemMargin(item, h), bottom = y + h - ItemMargin(item, h);
        float ih = h;   // hauteur de la bande de l'item (la piste entière hors lanes)
        if (!overlapMode)
        {
            const double ly = GetMediaItemInfo_Value(item, "I_LASTY"), lh = GetMediaItemInfo_Value(item, "I_LASTH");
            if (lh <= 0.0 || tcph <= 0.0) continue;   // lane masquée (non jouée) : REAPER ne la dessine pas
            const float k = h / (float)tcph;
            top = y + std::clamp((float)ly * k, 0.f, h);
            bottom = y + std::clamp((float)(ly + lh) * k, 0.f, h);
            if (bottom - top < 2.f) continue;
            ih = bottom - top;
        }
        const float bx0 = std::max(ix0, x0 - 2.f), bx1 = std::min(std::max(ix0 + 2.f, ix1), x1 + 2.f);
        if (ovEnd > pos)
        {
            // Zone de crossfade : fond à moitié transparent par-dessus l'item du dessous
            const float ox = std::clamp(tv.X(ovEnd), bx0, bx1);
            const ImU32 a = (ImU32)(((body >> IM_COL32_A_SHIFT) & 0xFF) * 0.55f);
            if (ox > bx0) DL()->AddRectFilled(ImVec2(bx0, top), ImVec2(ox, bottom), (body & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT));
            if (bx1 > ox) DL()->AddRectFilled(ImVec2(ox, top), ImVec2(bx1, bottom), body);
        }
        else DL()->AddRectFilled(ImVec2(bx0, top), ImVec2(bx1, bottom), body);   // coins droits, comme Cubase

        // Nom en haut à gauche (si la piste est assez haute)
        float contentTop = top;
        if (ih >= 30.f * s)
        {
            const char* name = take ? GetTakeName(take) : "";
            TextClip(ImVec2(std::max(ix0, x0) + 4.f * s, top + 1.f * s), ink, name ? name : "", bx1 - 4.f * s, theme::Bold());
            contentTop = top + fs + 2.f * s;
        }
        // Corrections PitchLab : petite icône blanche en bas à droite (estompée si Bypass All)
        if (take && !TakeIsMIDI(take) && ix1 - ix0 > 24.f * s && bottom - top > fs)
            if (const int pl = vari::CorrectionState(take))
            {
                const float isz = std::floor(fs * 0.8f * 0.7f);
                const ImVec2 c(std::min(ix1, x1) - 6.f * s - isz * 0.5f, bottom - 5.f * s - isz * 0.5f);
                if (c.x - isz * 0.5f > std::max(ix0, x0) + 4.f * s)
                {
                    // Pastille gris sombre : lisible quelle que soit la couleur de l'item
                    const float hb = std::floor(isz * 0.5f + 2.f * s);
                    DL()->AddRectFilled(ImVec2(c.x - hb, c.y - hb), ImVec2(c.x + hb, c.y + hb), IM_COL32(0x2A, 0x2B, 0x2E, 230), 3.f * s);
                    ui::DrawGlyphCentered(DL(), c, pl == 2 ? IM_COL32(255, 255, 255, 90) : IM_COL32(255, 255, 255, 235), ICON_AUDIO_LINES, isz);
                }
            }
        const float ch = bottom - contentTop - 2.f * s;

        // Contenu : notes MIDI ou forme d'onde
        if (take && ch > 4.f)
        {
            if (TakeIsMIDI(take))
            {
                const midicache::Data& md = midicache::Notes(take);   // lu une fois tant que la prise ne change pas
                int lo = md.lo, hi = md.hi;
                if (!md.notes.empty())
                {
                    lo -= 2; hi += 2;
                    // Comme Cubase : plage d'au moins 4 octaves, centrée sur les notes ; sinon une seule
                    // hauteur de note (hitpoints -> MIDI) remplissait toute la hauteur de l'item
                    if (hi - lo + 1 < 48) { const int mid = (lo + hi) / 2; lo = mid - 24; hi = lo + 47; }
                    const float rowH = std::max(1.f, ch / (float)(hi - lo + 1));
                    for (const midicache::Note& nt : md.notes)
                    {
                        const float nx0 = tv.X(nt.t0);
                        const float nx1 = tv.X(nt.t1);
                        if (nx1 < x0 || nx0 > x1) continue;
                        const float ny = contentTop + (hi - nt.pitch) * rowH;
                        DL()->AddRectFilled(ImVec2(std::max(nx0, ix0), ny), ImVec2(std::min(std::max(nx0 + 1.f, nx1 - 1.f), ix1), ny + std::max(1.f, rowH - 1.f)),
                                            nt.muted ? Mix(ink, body, 0.6f) : ink);
                    }
                }
            }
            else
            {
                // Forme d'onde : un pic par pixel sur la partie visible de l'item
                const double vt0 = std::max(pos, tv.T(x0)), vt1 = std::min(pos + len, tv.T(x1));
                // On demande un peu plus large que la zone visible pour éviter de recalculer à chaque défilement
                const double margin = (x1 - x0) / tv.pps;
                const double rt0 = std::max(pos, vt0 - margin), rt1 = std::min(pos + len, vt1 + margin);
                // L'onde suit le volume de l'item et de la prise (comme Cubase et REAPER). Les pics de
                // REAPER l'incluent déjà : on n'applique que le rapport au volume du calcul (pendant un
                // réglage, avant que les pics soient recalculés). Avant, il était appliqué deux fois
                // dès le recalcul (au zoom, par exemple) : la hauteur de l'onde sautait.
                const double vol = GetMediaItemInfo_Value(item, "D_VOL") * std::fabs(GetMediaItemTakeInfo_Value(take, "D_VOL"));
                RVF_PROF("arr.wave");
                if (const PeaksCache::Peaks* pk = m_peaks.Get(take, rt0, rt1, tv.pps, vol, now))
                {
                    const int chn = pk->channels;
                    const double gain = pk->vol > 1e-9 ? vol / pk->vol : 1.0;
                    const float laneH = ch / chn;
                    const float px0 = std::floor(std::max(ix0, x0)), px1 = std::min(ix1, x1);
                    // Multicanal : un trait discret entre les canaux, comme Cubase
                    if (chn > 1 && laneH >= 4.f)
                        for (int c = 1; c < chn; ++c)
                        {
                            const float ly = std::floor(contentTop + laneH * c) + 0.5f;
                            DL()->AddLine(ImVec2(px0, ly), ImVec2(px1, ly), (ink & 0x00FFFFFF) | (60u << 24), 1.f);
                        }
                    // Contour façon Cubase : intérieur de la couleur de l'item en plus vif, bords presque noirs.
                    // Pistes gelées / désactivées : leurs teintes à elles (onde blanche, grise)
                    const bool outline = settings::WaveformOutline();
                    const bool tinted = frozen || disabledTrack;
                    const ImU32 fill = !outline ? ink : tinted ? Mix(body, ink, 0.18f) : theme::WaveFill(body);
                    const ImU32 edge = tinted ? ink : Mix(body | IM_COL32_A_MASK, IM_COL32(0, 0, 0, 255), 0.88f);
                    for (int c = 0; c < chn; ++c)
                    {
                        const float mid = contentTop + laneH * (c + 0.5f), amp = laneH * 0.5f;
                        if (PeaksCache::SampleLevel(take, tv.pps))
                        {
                            // Niveau de l'échantillon : courbe passant par les points (pas de traits vers 0)
                            ImVec2 prev{};
                            bool hp = false;
                            for (float x = px0; x < px1; x += 1.f)
                            {
                                const int idx = (int)std::floor((tv.T(x) - pk->start) * pk->pps);
                                if (idx < 0 || idx >= pk->count) { hp = false; continue; }
                                const float v = (float)std::clamp(PeaksCache::PointValue(*pk, idx, c) * gain, -1.0, 1.0);
                                const ImVec2 pt(x + 0.5f, mid - v * amp);
                                if (hp) DL()->AddLine(prev, pt, ink, 1.5f * s);
                                prev = pt;
                                hp = true;
                            }
                            continue;
                        }
                        // Contour : bords haut et bas tracés en une polyligne par segment continu (une
                        // ligne anti-aliasée par pixel coûtait cher), début d'un segment = bord vertical
                        static std::vector<ImVec2> hiPts, loPts;
                        hiPts.clear();
                        loPts.clear();
                        auto flush = [&] {
                            if (hiPts.size() >= 2)
                            {
                                DL()->AddPolyline(hiPts.data(), (int)hiPts.size(), edge, ImDrawFlags_None, 1.f);
                                DL()->AddPolyline(loPts.data(), (int)loPts.size(), edge, ImDrawFlags_None, 1.f);
                            }
                            hiPts.clear();
                            loPts.clear();
                        };
                        float prevHiV = 0.f, prevLoV = 0.f;
                        bool haveCol = false;
                        for (float x = px0; x < px1; x += 1.f)
                        {
                            const int idx = (int)std::floor((tv.T(x) - pk->start) * pk->pps);
                            if (idx < 0 || idx >= pk->count) { if (outline) flush(); haveCol = false; continue; }
                            float hiV = (float)std::clamp(pk->Max(idx, c) * gain, -1.0, 1.0);
                            float loV = (float)std::clamp(pk->Min(idx, c) * gain, -1.0, 1.0);
                            // Fort zoom : colonne reliée à la précédente (trait continu, pas des pointillés)
                            if (haveCol) { const float h0 = hiV, l0 = loV; hiV = std::max(hiV, prevLoV); loV = std::min(loV, prevHiV); prevHiV = h0; prevLoV = l0; }
                            else { prevHiV = hiV; prevLoV = loV; }
                            haveCol = true;
                            const float yHi = mid - hiV * amp, yLo = mid - loV * amp + 1.f;
                            DL()->AddRectFilled(ImVec2(x, yHi), ImVec2(x + 1.f, yLo), fill);
                            if (outline)
                            {
                                const ImVec2 ph(x + 0.5f, yHi), pl(x + 0.5f, yLo - 0.5f);
                                if (hiPts.empty()) DL()->AddLine(ph, pl, edge, 1.f);   // début d'un segment : bord vertical
                                hiPts.push_back(ph);
                                loPts.push_back(pl);
                            }
                        }
                        if (outline) flush();
                    }
                    // Hitpoints en traits discrets sur tous les items qui en ont (aperçu en direct pendant
                    // un réglage) ; les lignes de threshold restent dans le rvf Editor
                    // Threshold à 0 % (Off, défaut) : rien sur l'item
                    if ((GetNumTakeMarkers(take) > 0 || hp::IsLive(take)) && hp::Get(take).threshold > 0.f)
                    {
                        {
                            // Réglage en cours dans l'Inspector : aperçu en direct, sinon les marqueurs « HP »
                            std::vector<hp::Marker> hits;
                            const bool live = hp::IsLive(take);
                            for (const hp::Marker& m : hp::Markers(take)) if (!live || m.manual) hits.push_back(m);
                            if (live) for (const double t : hp::Preview(take)) hits.push_back({ -1, t, false });
                            for (const hp::Marker& hm : hits)
                            {
                                const float hx = std::floor(tv.X(pos + hm.t)) + 0.5f;
                                if (hx >= px0 && hx <= px1)
                                    DL()->AddLine(ImVec2(hx, contentTop), ImVec2(hx, contentTop + laneH * chn),
                                                  ((hm.manual ? col::HitpointManual : col::Hitpoint) & 0x00FFFFFF) | (95u << 24), 1.f);   // discrets
                            }
                        }
                    }
                }
            }
        }

        // Fondus : zone assombrie au-dessus d'une ligne diagonale
        // Fondus : vraie forme REAPER (C_FADE*SHAPE + courbure), zone assombrie au-dessus de la courbe
        auto fade = [&](double flen, bool in, int shape, double curv)
        {
            if (flen <= 0.0) return;
            const float fx0 = in ? ix0 : tv.X(pos + len - flen), fx1 = in ? tv.X(pos + flen) : ix1;
            if (fx1 < x0 || fx0 > x1 || fx1 - fx0 < 1.f) return;
            const float a = std::max(fx0, x0 - 1.f), b = std::min(fx1, x1 + 1.f);
            ImVec2 prev{};
            bool first = true;
            for (float x = a; x <= b + 0.5f; x += 1.f)
            {
                const float u = (x - fx0) / (fx1 - fx0);                 // 0..1 dans la zone du fondu
                const float gain = FadeGain(shape, curv, in ? u : 1.f - u);
                const float cy = bottom - gain * (bottom - top);
                DL()->AddRectFilled(ImVec2(x, top), ImVec2(x + 1.f, cy), IM_COL32(0, 0, 0, 80));
                const ImVec2 p(x, cy);
                if (!first) DL()->AddLine(prev, p, IM_COL32(255, 255, 255, 150), 1.f * s);
                prev = p;
                first = false;
            }
        };
        auto curvature = [&](const char* newer, const char* older)
        {
            const double c = GetMediaItemInfo_Value(item, newer);   // REAPER 7.81+
            return c != 0.0 ? c : GetMediaItemInfo_Value(item, older);
        };
        const double fin = GetMediaItemInfo_Value(item, "D_FADEINLEN_AUTO") > 0.0 ? GetMediaItemInfo_Value(item, "D_FADEINLEN_AUTO")
                                                                                 : GetMediaItemInfo_Value(item, "D_FADEINLEN");
        const double fout = GetMediaItemInfo_Value(item, "D_FADEOUTLEN_AUTO") > 0.0 ? GetMediaItemInfo_Value(item, "D_FADEOUTLEN_AUTO")
                                                                                   : GetMediaItemInfo_Value(item, "D_FADEOUTLEN");
        fade(fin, true, (int)GetMediaItemInfo_Value(item, "C_FADEINSHAPE"), curvature("D_FADEINDIR_NEW", "D_FADEINDIR"));
        fade(fout, false, (int)GetMediaItemInfo_Value(item, "C_FADEOUTSHAPE"), curvature("D_FADEOUTDIR_NEW", "D_FADEOUTDIR"));

        if (take && !TakeIsMIDI(take)) DrawTakeEnvelope(item, take, ix0, ix1, top, bottom, x0, x1);

        if (sel) DL()->AddRect(ImVec2(bx0, top), ImVec2(bx1, bottom), IM_COL32(255, 255, 255, 200), 0.f, 0, 1.5f * s);
        else     DL()->AddRect(ImVec2(bx0, top), ImVec2(bx1, bottom), Mix(body, IM_COL32(0, 0, 0, 255), 0.35f));

        // Icône de volume (items sélectionnés ou survolés, s'il y a la place)
        // Icône de volume : zone toujours là, dessinée seulement quand la souris est dessus
        if (ih >= 26.f * s && std::min(ix1, x1) - std::max(ix0, x0) > 26.f * s)
            DrawItemVolumeIcon(item, body, ink, std::max(ix0, x0) + 3.f * s, bottom - 3.f * s);
    }

    // Crossfades : courbe de fondu sortant de l'item du dessous (croise le fondu entrant déjà dessiné)
    // et deux traits fins aux bords de la zone
    for (const XFade& xf : xfades)
    {
        const float zx0 = tv.X(xf.t0), zx1 = tv.X(xf.t1);
        if (zx1 < x0 || zx0 > x1 || zx1 - zx0 < 2.f) continue;
        MediaItem* low = xf.low;
        const double lpos = GetMediaItemInfo_Value(low, "D_POSITION"), llen = GetMediaItemInfo_Value(low, "D_LENGTH");
        const double fa = GetMediaItemInfo_Value(low, "D_FADEOUTLEN_AUTO");
        const double flen = fa > 0.0 ? fa : GetMediaItemInfo_Value(low, "D_FADEOUTLEN");
        const float im = ItemMargin(low, h);
        const float top = y + im, bottom = y + h - im;
        const ImU32 edge = IM_COL32(255, 255, 255, 70);
        DL()->AddLine(ImVec2(std::floor(zx0) + 0.5f, top), ImVec2(std::floor(zx0) + 0.5f, bottom), edge, 1.f);
        DL()->AddLine(ImVec2(std::floor(zx1) + 0.5f, top), ImVec2(std::floor(zx1) + 0.5f, bottom), edge, 1.f);
        if (flen <= 0.0) continue;   // pas de fondu sortant : coupe franche, pas de courbe
        const float fx0 = tv.X(lpos + llen - flen), fx1 = tv.X(lpos + llen);
        if (fx1 - fx0 < 1.f) continue;
        const int shape = (int)GetMediaItemInfo_Value(low, "C_FADEOUTSHAPE");
        double curv = GetMediaItemInfo_Value(low, "D_FADEOUTDIR_NEW");   // REAPER 7.81+
        if (curv == 0.0) curv = GetMediaItemInfo_Value(low, "D_FADEOUTDIR");
        const float a = std::max(fx0, x0 - 1.f), b = std::min(fx1, x1 + 1.f);
        ImVec2 prev{};
        bool first = true;
        for (float x = a; x <= b + 0.5f; x += 1.f)
        {
            const float u = (x - fx0) / (fx1 - fx0);
            const float cy = bottom - FadeGain(shape, curv, 1.f - u) * (bottom - top);
            const ImVec2 pt(x, cy);
            if (!first) DL()->AddLine(prev, pt, IM_COL32(255, 255, 255, 150), 1.f * s);
            prev = pt;
            first = false;
        }
    }
}

// =============================================================================================
// Enveloppe de volume de la prise (Cubase : courbe de volume d'un event audio, dessinée au crayon)
// Échelle de REAPER : de -inf (bas de l'item) à +6 dB (haut) ; temps des points = temps de la prise
// (depuis le début de l'item, multiplié par la vitesse de lecture).
// =============================================================================================
namespace {
constexpr ImU32 kEnvLine = IM_COL32(0xF2, 0xE8, 0x2A, 255);
constexpr ImU32 kEnvFill = IM_COL32(0xD8, 0xD0, 0x40, 70);

// Action « Take: Toggle take volume envelope » sur l'item seul, sélection rétablie. Elle crée
// l'enveloppe ; si elle existe, elle la masque et la désactive (REAPER la garde dans la prise), ou
// l'inverse
bool ToggleTakeVolumeEnvelope(MediaItem* item)
{
    constexpr int kToggleTakeVolEnv = 40693;
    const char* nm = kbd_getTextFromCmd(kToggleTakeVolEnv, nullptr);
    if (!nm || !std::strstr(nm, "volume envelope")) return false;   // identifiant inattendu : on ne lance rien
    std::vector<MediaItem*> sel;
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i) sel.push_back(GetSelectedMediaItem(nullptr, i));
    SelectAllMediaItems(nullptr, false);
    SetMediaItemSelected(item, true);
    Main_OnCommand(kToggleTakeVolEnv, 0);
    SelectAllMediaItems(nullptr, false);
    for (MediaItem* it : sel) if (ValidatePtr2(nullptr, it, "MediaItem*")) SetMediaItemSelected(it, true);
    UpdateArrange();
    return true;
}

// Courbe affichée et active (après « Remove Volume Curve », REAPER la garde masquée et inactive)
bool EnvShown(TrackEnvelope* env)
{
    char v[8] = {}, a[8] = {};
    GetSetEnvelopeInfo_String(env, "VISIBLE", v, false);
    GetSetEnvelopeInfo_String(env, "ACTIVE", a, false);
    return v[0] != '0' && a[0] != '0';
}

// Crée l'enveloppe, ou la rétablit si elle a été retirée
TrackEnvelope* EnsureTakeVolumeEnvelope(MediaItem* item)
{
    MediaItem_Take* take = item ? GetActiveTake(item) : nullptr;
    if (!take) return nullptr;
    if (TrackEnvelope* e = GetTakeEnvelopeByName(take, "Volume"); e && EnvShown(e)) return e;
    if (!ToggleTakeVolumeEnvelope(item)) return nullptr;
    TrackEnvelope* e = GetTakeEnvelopeByName(take, "Volume");
    return e && EnvShown(e) ? e : nullptr;
}

// Courbe de volume affichée de l'item (nullptr si absente ou retirée)
TrackEnvelope* TakeVolumeEnvelope(MediaItem* item)
{
    if (!item || !ValidatePtr2(nullptr, item, "MediaItem*")) return nullptr;
    MediaItem_Take* take = GetActiveTake(item);
    TrackEnvelope* e = take ? GetTakeEnvelopeByName(take, "Volume") : nullptr;
    return e && EnvShown(e) ? e : nullptr;
}

double TakeTimeAt(MediaItem* item, float ix0, float ix1, float x)
{
    MediaItem_Take* take = GetActiveTake(item);
    const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
    const double rate = take ? std::max(1e-6, GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")) : 1.0;
    return std::clamp((double)(x - ix0) / std::max(1.0, (double)(ix1 - ix0)), 0.0, 1.0) * len * rate;
}

// Valeur de l'enveloppe (unités de REAPER) pour une hauteur 0..1 de l'item
double EnvValueAt(TrackEnvelope* env, double n) { return std::clamp(n, 0.0, 1.0) * ScaleToEnvelopeMode(GetEnvelopeScalingMode(env), 2.0); }

// Retire les points du dessin presque alignés avec leurs voisins (écart < tol, en part de la hauteur),
// strictement entre t0 et t1
void SimplifyEnvelope(TrackEnvelope* env, double t0, double t1, double tol)
{
    const double maxV = ScaleToEnvelopeMode(GetEnvelopeScalingMode(env), 2.0);
    for (bool changed = true; changed;)
    {
        changed = false;
        const int n = CountEnvelopePoints(env);
        for (int i = 1; i + 1 < n; ++i)
        {
            double ta = 0, va = 0, tb = 0, vb = 0, tc = 0, vc = 0;
            GetEnvelopePoint(env, i - 1, &ta, &va, nullptr, nullptr, nullptr);
            GetEnvelopePoint(env, i, &tb, &vb, nullptr, nullptr, nullptr);
            GetEnvelopePoint(env, i + 1, &tc, &vc, nullptr, nullptr, nullptr);
            // Seulement l'intérieur du tracé : son premier et son dernier point restent (un clic seul aussi)
            if (tb <= t0 + 1e-9 || tb >= t1 - 1e-9) continue;
            const double mid = va + (vc - va) * (tb - ta) / std::max(1e-12, tc - ta);
            if (std::fabs(vb - mid) / maxV < tol) { DeleteEnvelopePointRange(env, tb - 1e-9, tb + 1e-9); changed = true; break; }
        }
    }
}

void EnvUndo() { Undo_BeginBlock2(nullptr); Undo_EndBlock2(nullptr, "rvfCubaseLayout: item volume envelope", -1); }

// Courbe de volume de la prise remise à zéro (un seul point à 0 dB, comme à sa création) ou retirée
// de l'item (« Remove Volume Curve » de Cubase : l'action de REAPER qui l'a créée la retire)
void ResetTakeVolume(MediaItem* item, bool remove)
{
    TrackEnvelope* env = TakeVolumeEnvelope(item);
    if (!env) return;
    Undo_BeginBlock2(nullptr);
    DeleteEnvelopePointRange(env, -1e12, 1e12);
    InsertEnvelopePoint(env, 0.0, ScaleToEnvelopeMode(GetEnvelopeScalingMode(env), 1.0), 0, 0.0, false, nullptr);
    Envelope_SortPoints(env);
    if (remove) ToggleTakeVolumeEnvelope(item);   // masquée et inactive : l'item retrouve son volume
    UpdateArrange();
    Undo_EndBlock2(nullptr, remove ? "rvfCubaseLayout: remove volume curve" : "rvfCubaseLayout: reset volume curve", -1);
}
} // namespace

void ArrangeView::DrawTakeEnvelope(MediaItem* item, MediaItem_Take* take, float ix0, float ix1, float top, float bottom, float x0, float x1)
{
    const float s = ui::S();
    const float et = top + 3.f * s, eb = bottom - 2.f * s;
    if (eb - et < 10.f * s || ix1 - ix0 < 4.f) return;
    const float xa = std::max(ix0, x0), xb = std::min(ix1, x1);
    if (tools::Current() == tools::Draw) m_drawZones.push_back({ ImVec2(xa, et), ImVec2(xb, eb), item, ix0, ix1, et, eb });
    TrackEnvelope* env = GetTakeEnvelopeByName(take, "Volume");
    if (!env || !EnvShown(env)) return;
    const int mode = GetEnvelopeScalingMode(env);
    const double maxV = ScaleToEnvelopeMode(mode, 2.0);
    const double len = GetMediaItemInfo_Value(item, "D_LENGTH");
    const double rate = std::max(1e-6, GetMediaItemTakeInfo_Value(take, "D_PLAYRATE"));
    auto Y = [&](double v) { return eb - (float)std::clamp(v / maxV, 0.0, 1.0) * (eb - et); };
    auto X = [&](double t) { return ix0 + (float)(t / rate / std::max(1e-9, len)) * (ix1 - ix0); };

    std::vector<ImVec2> line;
    std::vector<int> idx;   // indice du point d'enveloppe de chaque sommet (-1 = prolongement)
    const int n = CountEnvelopePoints(env);
    if (n == 0)
    {
        const float y = Y(ScaleToEnvelopeMode(mode, 1.0));
        line = { ImVec2(ix0, y), ImVec2(ix1, y) };
        idx = { -1, -1 };
    }
    else
    {
        for (int i = 0; i < n; ++i)
        {
            double t = 0.0, v = 0.0;
            GetEnvelopePoint(env, i, &t, &v, nullptr, nullptr, nullptr);
            line.push_back(ImVec2(X(t), Y(v)));
            idx.push_back(i);
        }
        if (line.front().x > ix0) { line.insert(line.begin(), ImVec2(ix0, line.front().y)); idx.insert(idx.begin(), -1); }
        if (line.back().x < ix1) { line.push_back(ImVec2(ix1, line.back().y)); idx.push_back(-1); }
    }
    ImDrawList* dl = DL();
    dl->PushClipRect(ImVec2(xa, top), ImVec2(xb, bottom), true);
    for (size_t i = 0; i + 1 < line.size(); ++i)
    {
        const ImVec2 q[4] = { line[i], line[i + 1], ImVec2(line[i + 1].x, eb), ImVec2(line[i].x, eb) };
        if (q[1].x > q[0].x) dl->AddConvexPolyFilled(q, 4, kEnvFill);
        // Segment (outil Object : glisser = monter / descendre ses deux points, comme Cubase)
        if (n > 0 && (idx[i] >= 0 || idx[i + 1] >= 0) && line[i + 1].x > xa && line[i].x < xb)
            m_envSegs.push_back({ line[i], line[i + 1], item, idx[i], idx[i + 1], ix0, ix1, et, eb });
    }
    // Segment survolé / glissé : trait plus épais
    const ImVec2 m = ImGui::GetIO().MousePos;
    dl->AddPolyline(line.data(), (int)line.size(), kEnvLine, 0, std::max(1.f, 1.5f * s));
    const EnvSeg* hotSeg = nullptr;
    for (size_t k = m_envSegs.size(); k-- > 0 && m_envSegs[k].item == item;)
    {
        const EnvSeg& g = m_envSegs[k];
        const bool dragged = m_envDrag.mode == 3 && m_envDrag.item == item && m_envDrag.idx == g.ia && m_envDrag.idxB == g.ib;
        if (dragged || (tools::Current() == tools::Object && m_envDrag.mode == 0 && SegmentHit(g, m))) { hotSeg = &g; break; }
    }
    if (hotSeg) dl->AddLine(hotSeg->a, hotSeg->b, kEnvLine, std::max(2.f, 3.f * s));

    // Point sélectionné : suivi pendant son déplacement ; ailleurs, s'il n'est plus à son indice
    // (annulation, autre modification), la sélection est abandonnée (Suppr ne vise jamais un autre point)
    if (m_envSel.item == item)
    {
        double t = 0.0;
        const bool there = m_envSel.idx >= 0 && m_envSel.idx < CountEnvelopePoints(env) &&
                           GetEnvelopePoint(env, m_envSel.idx, &t, nullptr, nullptr, nullptr, nullptr);
        if (there && m_envDrag.mode == 2 && m_envDrag.item == item && m_envDrag.idx == m_envSel.idx) m_envSel.t = t;
        else if (!there || std::fabs(t - m_envSel.t) > 1e-6) m_envSel = EnvSel{};
    }
    const float hs = std::floor(4.f * s);
    for (size_t i = 0; i < line.size(); ++i)
    {
        if (idx[i] < 0) continue;
        const ImVec2 p = line[i];
        const bool sel = m_envSel.item == item && m_envSel.idx == idx[i];
        const bool hot = (m_envDrag.mode == 2 && m_envDrag.item == item && m_envDrag.idx == idx[i]) ||
                         (std::fabs(m.x - p.x) <= hs + 3.f * s && std::fabs(m.y - p.y) <= hs + 3.f * s);
        const float k = hot ? hs + 1.5f * s : hs;
        dl->AddRectFilled(ImVec2(p.x - k, p.y - k), ImVec2(p.x + k, p.y + k), sel ? kEnvLine : IM_COL32(255, 255, 255, 255));
        dl->AddRect(ImVec2(p.x - k, p.y - k), ImVec2(p.x + k, p.y + k), sel ? IM_COL32(255, 255, 255, 255) : kEnvLine, 0.f, 0, std::max(1.f, 1.2f * s));
        if (p.x >= xa - hs && p.x <= xb + hs) m_envPts.push_back({ p, item, idx[i], ix0, ix1, et, eb });
    }
    dl->PopClipRect();
}

bool ArrangeView::SegmentHit(const EnvSeg& g, ImVec2 m) const
{
    const float s = ui::S(), r = 4.f * s, pr = 7.f * s;
    if (m.x < std::min(g.a.x, g.b.x) - r || m.x > std::max(g.a.x, g.b.x) + r) return false;
    // Pas sur un point (le point a la priorité)
    for (const EnvPt& e : m_envPts)
        if (e.item == g.item && std::fabs(m.x - e.p.x) <= pr && std::fabs(m.y - e.p.y) <= pr) return false;
    const float dx = g.b.x - g.a.x, dy = g.b.y - g.a.y, len2 = dx * dx + dy * dy;
    const float t = len2 > 0.f ? std::clamp(((m.x - g.a.x) * dx + (m.y - g.a.y) * dy) / len2, 0.f, 1.f) : 0.f;
    const float px = g.a.x + t * dx - m.x, py = g.a.y + t * dy - m.y;
    return px * px + py * py <= r * r;
}

void ArrangeView::HandleTakeEnvMouse()
{
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 m = io.MousePos;
    const float s = ui::S(), pr = 7.f * s;
    const tools::Tool tool = tools::Current();
    if (m_envSel.item && !ValidatePtr2(nullptr, m_envSel.item, "MediaItem*")) m_envSel = EnvSel{};

    // Suppr / Retour arrière : supprimer le point sélectionné (touches gardées par la vue : WantsKey)
    if (m_envSel.item && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
    {
        const EnvSel sel = m_envSel;
        m_envSel = EnvSel{};
        deferred::Post([sel] {
            // Le point est repéré par son temps (pas par son indice, qui change après une annulation)
            TrackEnvelope* env = TakeVolumeEnvelope(sel.item);
            if (!env) return;
            const int before = CountEnvelopePoints(env);
            DeleteEnvelopePointRange(env, sel.t - 1e-7, sel.t + 1e-7);
            if (CountEnvelopePoints(env) != before) EnvUndo();
        });
    }

    // Fin du geste : dessin simplifié (points alignés retirés), un seul point d'annulation
    if (m_envDrag.mode && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        const EnvDrag d = m_envDrag;
        m_envDrag = EnvDrag{};
        deferred::Post([d] {
            if (d.mode == 1)
                if (TrackEnvelope* env = TakeVolumeEnvelope(d.item)) SimplifyEnvelope(env, d.t0, d.t1, 0.015);
            EnvUndo();
        });
        return;
    }
    if (m_envDrag.mode == 1)   // dessin à main levée : un point tous les quelques pixels, points traversés remplacés
    {
        const EnvDrag d = m_envDrag;
        if (!ValidatePtr2(nullptr, d.item, "MediaItem*")) { m_envDrag = EnvDrag{}; return; }
        if (std::fabs(m.x - d.lastX) >= 5.f * s)
        {
            const double t = TakeTimeAt(d.item, d.ix0, d.ix1, m.x);
            const double nv = (d.eb - m.y) / std::max(1.f, d.eb - d.et);
            MediaItem* it = d.item;
            const double last = d.lastT;
            deferred::Post([it, t, nv, last] {
                TrackEnvelope* env = TakeVolumeEnvelope(it);
                if (!env) return;
                const double lo = std::min(last, t), hi = std::max(last, t);
                if (t >= last) DeleteEnvelopePointRange(env, lo + 1e-7, hi + 1e-7);
                else           DeleteEnvelopePointRange(env, lo - 1e-7, hi - 1e-7);
                DeleteEnvelopePointRange(env, t - 1e-7, t + 1e-7);   // jamais deux points au même instant
                InsertEnvelopePoint(env, t, EnvValueAt(env, nv), 0, 0.0, false, nullptr);
                Envelope_SortPoints(env);
            });
            m_envDrag.lastT = t;
            m_envDrag.lastX = m.x;
            m_envDrag.t0 = std::min(m_envDrag.t0, t);
            m_envDrag.t1 = std::max(m_envDrag.t1, t);
        }
        return;
    }
    if (m_envDrag.mode == 2)   // point déplacé, gardé entre ses voisins
    {
        const EnvDrag d = m_envDrag;
        if (!ValidatePtr2(nullptr, d.item, "MediaItem*")) { m_envDrag = EnvDrag{}; return; }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.f))
        {
            const double t = TakeTimeAt(d.item, d.ix0, d.ix1, m.x);
            const double nv = (d.eb - m.y) / std::max(1.f, d.eb - d.et);
            MediaItem* it = d.item;
            const int i = d.idx;
            deferred::Post([it, i, t, nv] {
                TrackEnvelope* env = TakeVolumeEnvelope(it);
                if (!env || i < 0 || i >= CountEnvelopePoints(env)) return;
                double lo = -1e9, hi = 1e9;
                if (i > 0) GetEnvelopePoint(env, i - 1, &lo, nullptr, nullptr, nullptr, nullptr);
                if (i + 1 < CountEnvelopePoints(env)) GetEnvelopePoint(env, i + 1, &hi, nullptr, nullptr, nullptr, nullptr);
                double pt = std::clamp(t, lo + 1e-6, hi - 1e-6);
                double v = EnvValueAt(env, nv);
                SetEnvelopePoint(env, i, &pt, &v, nullptr, nullptr, nullptr, nullptr);
            });
        }
        return;
    }
    if (m_envDrag.mode == 3)   // segment : ses deux points montent / descendent ensemble
    {
        const EnvDrag d = m_envDrag;
        if (!ValidatePtr2(nullptr, d.item, "MediaItem*")) { m_envDrag = EnvDrag{}; return; }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.f))
        {
            const double dn = (d.startY - m.y) / std::max(1.f, d.eb - d.et);
            MediaItem* it = d.item;
            const int ia = d.idx, ib = d.idxB;
            const double na = d.nA + dn, nb = d.nB + dn;
            deferred::Post([it, ia, ib, na, nb] {
                TrackEnvelope* env = TakeVolumeEnvelope(it);
                if (!env) return;
                const int n = CountEnvelopePoints(env);
                if (ia >= 0 && ia < n) { double v = EnvValueAt(env, na); SetEnvelopePoint(env, ia, nullptr, &v, nullptr, nullptr, nullptr, nullptr); }
                if (ib >= 0 && ib < n) { double v = EnvValueAt(env, nb); SetEnvelopePoint(env, ib, nullptr, &v, nullptr, nullptr, nullptr, nullptr); }
            });
        }
        return;
    }

    // Clic droit sur la courbe (point, segment, ou item avec l'outil Draw) : menu de la courbe
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !ImGui::IsAnyItemHovered())
    {
        MediaItem* target = nullptr;
        for (const EnvPt& e : m_envPts)
            if (std::fabs(m.x - e.p.x) <= pr && std::fabs(m.y - e.p.y) <= pr) { target = e.item; break; }
        if (!target && tool == tools::Object)
            for (const EnvSeg& g : m_envSegs)
                if (SegmentHit(g, m)) { target = g.item; break; }
        if (!target && tool == tools::Draw)
            for (const DrawZone& z : m_drawZones)
                if (m.x >= z.a.x && m.x < z.b.x && m.y >= z.a.y && m.y < z.b.y) { target = z.item; break; }
        if (target && TakeVolumeEnvelope(target))
        {
            m_envSel = EnvSel{};
            std::vector<ui::MenuItem> items;
            items.push_back({ "Reset Volume Curve", false, [target] {
                if (ValidatePtr2(nullptr, target, "MediaItem*")) ResetTakeVolume(target, false); } });
            items.push_back({ "Remove Volume Curve", false, [target] {
                if (ValidatePtr2(nullptr, target, "MediaItem*")) ResetTakeVolume(target, true); } });
            ui::NativeMenu(m_host, std::move(items));
        }
        return;
    }

    // Début d'un geste (la souris n'arrive ici que sur nos zones : voir PassThrough)
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsAnyItemHovered()) return;
    const EnvPt* hit = nullptr;
    for (const EnvPt& e : m_envPts)
        if (std::fabs(m.x - e.p.x) <= pr && std::fabs(m.y - e.p.y) <= pr) { hit = &e; break; }
    if (hit)
    {
        if (io.KeyAlt || tool == tools::Erase)   // Alt+clic ou gomme : supprimer le point
        {
            MediaItem* it = hit->item;
            const int i = hit->idx;
            m_envSel = EnvSel{};
            deferred::Post([it, i] {
                TrackEnvelope* env = TakeVolumeEnvelope(it);
                if (!env || i < 0 || i >= CountEnvelopePoints(env)) return;
                double t = 0.0;
                GetEnvelopePoint(env, i, &t, nullptr, nullptr, nullptr, nullptr);
                DeleteEnvelopePointRange(env, t - 1e-7, t + 1e-7);
                EnvUndo();
            });
            return;
        }
        double pt = 0.0;
        if (TrackEnvelope* env = TakeVolumeEnvelope(hit->item)) GetEnvelopePoint(env, hit->idx, &pt, nullptr, nullptr, nullptr, nullptr);
        m_envSel = EnvSel{ hit->item, hit->idx, pt };   // sélectionné (Suppr l'efface) et déplaçable
        EnvDrag d;
        d.mode = 2; d.item = hit->item; d.idx = hit->idx;
        d.ix0 = hit->ix0; d.ix1 = hit->ix1; d.et = hit->et; d.eb = hit->eb;
        m_envDrag = d;
        return;
    }
    if (tool == tools::Object)
        for (const EnvSeg& g : m_envSegs)
            if (SegmentHit(g, m))
            {
                EnvDrag d;
                d.mode = 3; d.item = g.item; d.idx = g.ia; d.idxB = g.ib;
                d.ix0 = g.ix0; d.ix1 = g.ix1; d.et = g.et; d.eb = g.eb;
                d.startY = m.y;
                d.nA = (g.eb - g.a.y) / std::max(1.f, g.eb - g.et);
                d.nB = (g.eb - g.b.y) / std::max(1.f, g.eb - g.et);
                m_envDrag = d;
                m_envSel = EnvSel{};
                return;
            }
    if (tool != tools::Draw) return;
    for (const DrawZone& z : m_drawZones)
        if (m.x >= z.a.x && m.x < z.b.x && m.y >= z.a.y && m.y < z.b.y)
        {
            const double t = TakeTimeAt(z.item, z.ix0, z.ix1, m.x);
            const double nv = (z.eb - m.y) / std::max(1.f, z.eb - z.et);
            MediaItem* it = z.item;
            deferred::Post([it, t, nv] {
                TrackEnvelope* env = EnsureTakeVolumeEnvelope(it);
                if (!env) return;
                DeleteEnvelopePointRange(env, t - 1e-7, t + 1e-7);
                InsertEnvelopePoint(env, t, EnvValueAt(env, nv), 0, 0.0, false, nullptr);
                Envelope_SortPoints(env);
            });
            EnvDrag d;
            d.mode = 1; d.item = z.item; d.lastT = t; d.lastX = m.x; d.t0 = t; d.t1 = t;
            d.ix0 = z.ix0; d.ix1 = z.ix1; d.et = z.et; d.eb = z.eb;
            m_envDrag = d;
            m_envSel = EnvSel{};
            return;
        }
}

bool ArrangeView::WantsKey(int vk) const
{
    // Point d'enveloppe sélectionné : Suppr / Retour arrière l'effacent (sinon REAPER supprimerait l'item)
    return (vk == VK_DELETE || vk == VK_BACK) && m_envSel.item != nullptr;
}

// Zone des pistes : molette et bouton du milieu toujours à REAPER (défilement, zooms, glisser au
// milieu), même au-dessus de nos zones (outil Draw, points d'enveloppe) ; pas sur nos menus et fader
HWND ArrangeView::MouseWheelTarget(POINT pt) const
{
    if (!m_geoValid) return nullptr;
    const Geometry& g = m_geo;
    const float x = (float)pt.x, y = (float)pt.y;
    if (!(x >= g.tlX0 && x < g.awX1 && y >= g.lanesTop && y < g.awY1)) return nullptr;
    for (const ImVec4& z : m_popupZones)
        if (x >= z.x && x < z.z && y >= z.y && y < z.w) return nullptr;
    if (m_volItem && x >= m_volPos.x && x < m_volPos.x + m_volSize.x && y >= m_volPos.y && y < m_volPos.y + m_volSize.y)
        return nullptr;
    return rw::Arrange();
}

HCURSOR ArrangeView::CustomCursor(POINT pt) const
{
    const float x = (float)pt.x, y = (float)pt.y, pr = 7.f * ui::S();
    // Automation items : curseur de la poignée (pendant le geste : celui du geste)
    {
        auto cur = [](int k) -> HCURSOR {
            switch (k)
            {
            case 1: return LoadCursor(nullptr, IDC_SIZEALL);
            case 2: return LoadCursor(nullptr, IDC_SIZEWE);
            case 3: return LoadCursor(nullptr, IDC_SIZENS);
            case 4: return LoadCursor(nullptr, IDC_SIZENWSE);
            case 5: return LoadCursor(nullptr, IDC_HAND);
            default: return nullptr;
            }
        };
        static const int kModeCursor[] = { 0, 1, 2, 2, 3, 3, 4 };
        if (m_aiDrag.mode > 0 && m_aiDrag.mode <= 6) return cur(m_aiDrag.mode == 1 && !m_aiDrag.moved ? 0 : kModeCursor[m_aiDrag.mode]);
        for (const AiZone& z : m_aiZones)
            if (x >= z.r.x && x < z.r.z && y >= z.r.y && y < z.r.w) return cur(z.cursor);
    }
    const tools::Tool tool = tools::Current();
    for (const EnvPt& e : m_envPts)
        if (std::fabs(x - e.p.x) <= pr && std::fabs(y - e.p.y) <= pr)
            return (tool == tools::Erase || (GetKeyState(VK_MENU) & 0x8000)) ? tools::ToolCursor(tools::Erase) : LoadCursor(nullptr, IDC_SIZEALL);
    if (m_envDrag.mode == 3) return LoadCursor(nullptr, IDC_SIZENS);
    if (tool == tools::Object)
        for (const EnvSeg& g : m_envSegs)
            if (SegmentHit(g, ImVec2(x, y))) return LoadCursor(nullptr, IDC_SIZENS);
    if (m_envDrag.mode == 1 || tool == tools::Draw)
        for (const DrawZone& z : m_drawZones)
            if (m_envDrag.mode == 1 || (x >= z.a.x && x < z.b.x && y >= z.a.y && y < z.b.y)) return tools::ToolCursor(tools::Draw);
    return nullptr;
}

void ArrangeView::DrawEnvelopeLane(const TimeView& tv, TrackEnvelope* env, float y, float h, float x0, float x1)
{
    const float s = ui::S();
    char name[128] = {};
    GetEnvelopeName(env, name, sizeof(name));
    char act[8] = {};
    GetSetEnvelopeInfo_String(env, "ACTIVE", act, false);
    const bool active = act[0] != '0';
    const ImU32 lineC = active ? IM_COL32(0xF2, 0xC1, 0x4A, 255) : IM_COL32(0x80, 0x80, 0x80, 255);
    const float top = y + 4.f * s, bottom = y + h - 4.f * s;
    auto Y = [&](float n) { return bottom - n * (bottom - top); };

    // Courbe : on échantillonne l'enveloppe tous les 3 px (formes et tensions comprises)
    ImVec2 prev{};
    bool first = true;
    for (float x = x0; x <= x1 + 3.f; x += 3.f)
    {
        double v = 0.0;
        Envelope_Evaluate(env, tv.T(x), 0.0, 0, &v, nullptr, nullptr, nullptr);
        const ImVec2 p(x, Y(EnvelopeNorm(env, v, name)));
        if (!first) DL()->AddLine(prev, p, lineC, 1.5f * s);
        prev = p;
        first = false;
    }
    // Points
    const int n = CountEnvelopePoints(env);
    for (int i = 0; i < n; ++i)
    {
        double t = 0.0, v = 0.0;
        bool sel = false;
        GetEnvelopePoint(env, i, &t, &v, nullptr, nullptr, &sel);
        const float x = tv.X(t);
        if (x < x0 - 4.f || x > x1 + 4.f) continue;
        const float py = Y(EnvelopeNorm(env, v, name));
        const float r = 3.f * s;
        DL()->AddRectFilled(ImVec2(x - r, py - r), ImVec2(x + r, py + r), sel ? IM_COL32(255, 255, 255, 255) : lineC);
    }
}

// =============================================================================================
void ArrangeView::DrawCursors(const Geometry& g, const TimeView& tv)
{
    const float s = ui::S();
    const float ec = std::floor(tv.X(GetCursorPosition()));
    DL()->AddRectFilled(ImVec2(ec, g.rulerY0), ImVec2(ec + 1.f, g.lanesBottom), col::EditCursor);
    if (GetPlayState() & 1)
    {
        // Position ENTENDUE (corrigée de la latence audio), comme le curseur de REAPER dans ses
        // lanes d'automation ; GetPlayPosition2 est en avance de la latence de la carte son.
        const float px = std::floor(tv.X(GetPlayPosition()));
        DL()->AddRectFilled(ImVec2(px, g.rulerY0), ImVec2(px + 1.5f * s, g.lanesBottom), col::PlayCursor);
    }
    // Triangle du curseur d'édition dans la règle
    DL()->AddTriangleFilled(ImVec2(ec - 5.f * s, g.rulerY0), ImVec2(ec + 6.f * s, g.rulerY0), ImVec2(ec + 0.5f, g.rulerY0 + 7.f * s), col::EditCursor);
}

// Barres de défilement : dessinées à l'identique de celles de REAPER (qui restent dessous et
// reçoivent les clics, puisque la zone est transparente à la souris).
void ArrangeView::DrawScrollbars(const Geometry& g)
{
    const float s = ui::S();
    auto bar = [&](int which, ImVec2 a, ImVec2 b)
    {
        if (b.x - a.x < 2.f || b.y - a.y < 2.f) return;
        DL()->AddRectFilled(a, b, col::ScrollTrack);
        SCROLLINFO si{};
        if (!rw::ArrangeScrollInfo(which, &si) || si.nMax <= si.nMin) return;
        const bool horiz = which == SB_HORZ;
        const float len = horiz ? b.x - a.x : b.y - a.y;
        const float range = (float)(si.nMax - si.nMin + 1);
        const float thumb = std::max(20.f * s, len * std::min(1.f, (float)si.nPage / range));
        const float pos = len > thumb ? (len - thumb) * (float)(si.nPos - si.nMin) / std::max(1.f, range - (float)si.nPage) : 0.f;
        const float m = 3.f * s;

        // Souris : la barre est à nous (pas transparente). Clic sur le curseur = glisser depuis le point
        // de prise ; clic à côté = une page dans ce sens (comme Windows) ; molette laissée à REAPER.
        m_zones.push_back(ImVec4(a.x, a.y, b.x, b.y));
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton(horiz ? "##hscroll" : "##vscroll", ImVec2(b.x - a.x, b.y - a.y));
        const float mouse = horiz ? ImGui::GetIO().MousePos.x - a.x : ImGui::GetIO().MousePos.y - a.y;
        // Pendant le glisser : position et bouton lus directement (Windows), pas par ImGui. REAPER, qui
        // défile sous notre fenêtre, peut lui prendre la capture de la souris : ImGui ne voyait plus
        // bouger le pointeur dès qu'il sortait de la barre et le glisser s'arrêtait après quelques pixels.
        POINT cp{};
        GetCursorPos(&cp);
        ScreenToClient(m_host, &cp);
        const float mouseNow = horiz ? (float)cp.x - a.x : (float)cp.y - a.y;
        const int vkLeft = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        const float span = std::max(1.f, range - (float)si.nPage);
        if (ImGui::IsItemActivated())
        {
            if (mouse >= pos && mouse < pos + thumb) { m_sbDrag = which; m_sbGrab = mouse - pos; }
            else { const int to = si.nPos + (mouse < pos ? -1 : 1) * (int)si.nPage; deferred::Post([which, to] { rw::SetArrangeScroll(which, to); }); }
        }
        if (m_sbDrag == which)
        {
            if (!(GetAsyncKeyState(vkLeft) & 0x8000)) m_sbDrag = -1;
            else if (len > thumb)
            {
                const float t = std::clamp((mouseNow - m_sbGrab) / (len - thumb), 0.f, 1.f);
                // Après la frame : REAPER se redessine aussitôt et relancerait notre rendu en plein dessin
                const int to = si.nMin + (int)std::lround(t * span);
                if (to != si.nPos) deferred::Post([which, to] { rw::SetArrangeScroll(which, to); });
            }
        }
        const bool hot = m_sbDrag == which || (ImGui::IsItemHovered() && mouse >= pos && mouse < pos + thumb);
        const ImU32 tc = hot ? Lighten(col::ScrollThumb, 0.15f) : col::ScrollThumb;
        if (horiz) DL()->AddRectFilled(ImVec2(a.x + pos, a.y + m), ImVec2(a.x + pos + thumb, b.y - m), tc, 3.f * s);
        else       DL()->AddRectFilled(ImVec2(a.x + m, a.y + pos), ImVec2(b.x - m, a.y + pos + thumb), tc, 3.f * s);
    };
    bar(SB_VERT, ImVec2(g.tlX1, g.lanesTop), ImVec2(g.awX1, g.lanesBottom));
    bar(SB_HORZ, ImVec2(g.tlX0, g.lanesBottom), ImVec2(g.tlX1, g.awY1));
    if (g.awX1 > g.tlX1 && g.awY1 > g.lanesBottom)
        DL()->AddRectFilled(ImVec2(g.tlX1, g.lanesBottom), ImVec2(g.awX1, g.awY1), col::ScrollTrack);
}

// Sélection au rectangle (clic droit glissé dans REAPER par défaut) : REAPER la dessine dans
// son arrange, recouvert par notre vue ; on trace donc le rectangle nous-mêmes.
void ArrangeView::DrawMarquee(const Geometry& g, const TimeView& tv)
{
    const float s = ui::S();
    // Sélection de la fin du rectangle : réappliquée pendant quelques images, après celle de REAPER
    if (m_marqueeApply > 0)
    {
        --m_marqueeApply;
        deferred::Post([sel = m_marqueeSel, add = m_marqueeAdd] {
            if (!add) SelectAllMediaItems(nullptr, false);
            for (MediaItem* it : sel)
                if (ValidatePtr2(nullptr, it, "MediaItem*")) SetMediaItemSelected(it, true);
            UpdateArrange();
        });
    }
    POINT cp{};
    GetCursorPos(&cp);
    const POINT o = rw::ClientOrigin(m_host);
    const ImVec2 m((float)(cp.x - o.x), (float)(cp.y - o.y));
    const bool down = (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_LBUTTON : VK_RBUTTON) & 0x8000) != 0;
    const bool inside = m.x >= g.tlX0 && m.x < g.tlX1 && m.y >= g.lanesTop && m.y < g.lanesBottom;
    // Le clic doit tomber sur notre vue ou l'arrange de REAPER, pas sur une fenêtre posée par-dessus
    // (plugin flottant, autre fenêtre) : sinon la sélection d'items serait remplacée
    auto onArrange = [this, cp] {
        HWND under = WindowFromPoint(cp);
        HWND arr = rw::Arrange();
        return under && (under == m_host || under == arr || (m_host && IsChild(m_host, under)) || (arr && IsChild(arr, under)));
    };
    // Clic commencé dans une autre fenêtre puis glissé sur l'arrange : pas de rectangle jusqu'au relâchement
    static bool s_pressElsewhere = false;
    if (!down) s_pressElsewhere = false;
    if (down && !m_marquee && inside && !s_pressElsewhere)
    {
        if (onArrange())
        {
            m_marquee = true;
            m_marqueeMoved = false;
            m_marqueePress = m_marqueeStart = m_marqueeEnd = m;
            // Départ attaché au contenu (temps, piste) : il suit le défilement pendant le glisser
            m_marqueeT = tv.T(m.x);
            m_marqueePinned = m.y < g.lanesTop + m_pinEnd;
            m_marqueeTr = nullptr;
            m_marqueeDy = 0.f;
            const float y = std::max(m.y, g.lanesTop + m_pinEnd) - g.lanesTop;
            for (const TrackRow& r : m_rows)
                if (!r.pinned && r.tr && (!m_marqueeTr || r.y <= y)) { m_marqueeTr = r.tr; m_marqueeDy = y - r.y; }
        }
        else s_pressElsewhere = true;
    }
    if (!m_marquee) return;
    MarqueeAnchor(g, tv);
    if (!down)
    {
        // Fin du rectangle : sélection façon Cubase
        if (m_marqueeMoved) MarqueeSelect(g, tv);
        m_marquee = false;
        return;
    }
    // Au-delà du bord (défilement automatique) : on s'arrête à ce qui est visible
    m_marqueeEnd = ImVec2(std::clamp(m.x, g.tlX0, std::max(g.tlX0, g.tlX1)), std::clamp(m.y, g.lanesTop, std::max(g.lanesTop, g.lanesBottom)));
    // Seuil mesuré sur la souris seule : un simple clic pendant que la vue défile reste un clic
    if (std::fabs(m.x - m_marqueePress.x) >= 4.f * s || std::fabs(m.y - m_marqueePress.y) >= 4.f * s) m_marqueeMoved = true;
    if (!m_marqueeMoved) return;
    const float pinY = g.lanesTop + m_pinEnd;
    const float startY = m_marqueePinned ? m_marqueePress.y : m_marqueeStart.y;
    const ImVec2 a(std::min(m_marqueeEnd.x, m_marqueeStart.x), std::min(m_marqueeEnd.y, startY));
    const ImVec2 b(std::max(m_marqueeEnd.x, m_marqueeStart.x), std::max(m_marqueeEnd.y, startY));
    // Départ défilé sous les pistes épinglées : le rectangle ne les recouvre pas (elles ne sont pas prises)
    const bool overPins = m_marqueePinned || m_marqueeEnd.y < pinY;
    ImGui::PushClipRect(ImVec2(g.tlX0, overPins ? g.lanesTop : pinY), ImVec2(g.tlX1, g.lanesBottom), true);
    DL()->AddRectFilled(a, b, IM_COL32(0x5E, 0xB5, 0xE8, 40));
    DL()->AddRect(a, b, col::EditCursor, 0.f, 0, 1.f * s);
    ImGui::PopClipRect();
}

// Position actuelle à l'écran du point de départ : il peut être sorti de la vue
void ArrangeView::MarqueeAnchor(const Geometry& g, const TimeView& tv)
{
    m_marqueeStart.x = tv.X(m_marqueeT);
    for (const TrackRow& r : m_rows)
        if (r.tr == m_marqueeTr) { m_marqueeStart.y = g.lanesTop + r.y + m_marqueeDy; break; }
}

// Comme Cubase : un item est pris dès que le rectangle le touche, même en partie (REAPER, lui,
// demande qu'il soit entièrement dedans), y compris sur les pistes sorties de l'écran depuis le
// début du glisser. Maj : ajoute à la sélection ; Ctrl / Alt : geste de REAPER laissé tel quel.
void ArrangeView::MarqueeSelect(const Geometry& g, const TimeView& tv)
{
    m_marqueeSel.clear();
    const float pinY = g.lanesTop + m_pinEnd;
    const bool endPinned = m_marqueeEnd.y < pinY;
    const float x0 = std::min(m_marqueeStart.x, m_marqueeEnd.x), x1 = std::max(m_marqueeStart.x, m_marqueeEnd.x);
    for (const TrackRow& r : m_rows)
    {
        if (r.master || !r.tr) continue;
        // Épinglées et pistes qui défilent : deux zones, chacune avec sa partie du rectangle
        if (r.pinned ? (!m_marqueePinned && !endPinned) : (m_marqueePinned && endPinned)) continue;
        const float from = r.pinned ? (m_marqueePinned ? m_marqueePress.y : pinY) : m_marqueeStart.y;
        const float to = r.pinned ? m_marqueeEnd.y : std::max(m_marqueeEnd.y, pinY);
        const float y = g.lanesTop + r.y;
        if (y + r.h - 2.f < std::min(from, to) || y + 1.f > std::max(from, to)) continue;
        for (int i = 0; i < CountTrackMediaItems(r.tr); ++i)
        {
            MediaItem* item = GetTrackMediaItem(r.tr, i);
            const double pos = GetMediaItemInfo_Value(item, "D_POSITION"), len = GetMediaItemInfo_Value(item, "D_LENGTH");
            const float ix0 = tv.X(pos), ix1 = tv.X(pos + len);
            if (x1 >= ix0 && x0 <= ix1) m_marqueeSel.push_back(item);   // touché, même en partie
        }
    }
    // Ctrl + glisser : autre geste de REAPER (région, sélection de temps...), on n'y touche pas
    if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 || (GetAsyncKeyState(VK_MENU) & 0x8000) != 0) { m_marqueeSel.clear(); return; }
    m_marqueeAdd = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    m_marqueeApply = 3;   // cette image et les deux suivantes (REAPER applique la sienne au relâchement)
    crash::Note("ArrangeView: marquee selection (%d items)", (int)m_marqueeSel.size());
}

// =============================================================================================
// Volume d'item : icône en bas à gauche (comme Cubase) + mini-fader vertical au clic
void ArrangeView::DrawItemVolumeIcon(MediaItem* item, ImU32 body, ImU32 ink, float x, float bottom)
{
    const float s = ui::S();
    const float d = 11.f * s;
    const ImVec2 a(std::floor(x), std::floor(bottom - d)), b(a.x + d, a.y + d);
    ImGui::PushID(item);
    ImGui::SetCursorScreenPos(a);
    if (ImGui::InvisibleButton("##itemvol", ImVec2(d, d))) m_volItem = (m_volItem == item) ? nullptr : item;
    const bool hov = ImGui::IsItemHovered();
    ImGui::PopID();
    m_volIcons.push_back({ a, b, item });   // zone cliquable même invisible
    if (!hov && m_volItem != item) return;   // invisible au repos
    if (hov && m_volItem != item) ImGui::SetTooltip("Item volume");

    const ImU32 bg = (hov || m_volItem == item) ? Lighten(body, 0.30f) : Lighten(body, 0.15f);
    DL()->AddRectFilled(a, b, bg);
    DL()->AddRect(a, b, Mix(ink, bg, 0.3f));
    DL()->AddTriangleFilled(ImVec2(a.x + 2.f * s, b.y - 2.f * s), ImVec2(b.x - 2.f * s, b.y - 2.f * s),
                            ImVec2(b.x - 2.f * s, a.y + 3.f * s), ink);
}

void ArrangeView::DrawItemVolumePopup(const Geometry& g)
{
    if (!m_volItem) return;
    if (!ValidatePtr2(nullptr, m_volItem, "MediaItem*")) { m_volItem = nullptr; return; }
    const VolIcon* icon = nullptr;
    for (const VolIcon& v : m_volIcons) if (v.item == m_volItem) icon = &v;
    if (!icon) { m_volItem = nullptr; return; }   // item sorti de la vue

    const float s = ui::S();
    m_volSize = ImVec2(30.f * s, 150.f * s);
    ImVec2 at(icon->a.x - 2.f * s, icon->a.y - m_volSize.y - 4.f * s);
    if (at.y < g.lanesTop + 2.f * s) at.y = icon->b.y + 4.f * s;   // pas la place au-dessus : en dessous
    at.x = std::clamp(at.x, g.tlX0 + 2.f * s, std::max(g.tlX0 + 2.f * s, g.tlX1 - m_volSize.x - 2.f * s));
    at.y = std::min(at.y, std::max(g.lanesTop, g.lanesBottom - m_volSize.y - 2.f * s));
    m_volPos = at;

    // Fermeture : clic ailleurs (même sur l'arrange de REAPER, que nous ne voyons pas) ou Échap
    POINT cp;
    GetCursorPos(&cp);
    ScreenToClient(m_host, &cp);
    const float mx = (float)cp.x, my = (float)cp.y;
    const bool inPopup = mx >= at.x && mx < at.x + m_volSize.x && my >= at.y && my < at.y + m_volSize.y;
    const bool inIcon  = mx >= icon->a.x && mx < icon->b.x && my >= icon->a.y && my < icon->b.y;
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool pressed = down && !m_volPrevDown;
    m_volPrevDown = down;
    if ((pressed && !inPopup && !inIcon) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { m_volItem = nullptr; return; }

    ImGui::SetNextWindowPos(at);
    ImGui::SetNextWindowSize(m_volSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::Begin("##itemvolpopup", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b(at.x + m_volSize.x, at.y + m_volSize.y);
    dl->AddRectFilled(at, b, IM_COL32(0x22, 0x23, 0x25, 245), 3.f * s);
    dl->AddRect(at, b, IM_COL32(0x5A, 0x5B, 0x5D, 255), 3.f * s);

    // Course : même courbe que les faders de REAPER (0 dB vers les 3/4, +12 dB en haut)
    const float knobH = 10.f * s, knobW = 18.f * s;
    const float t0 = at.y + 8.f * s + knobH * 0.5f, t1 = b.y - 8.f * s - knobH * 0.5f;
    const float cx = std::floor((at.x + b.x) * 0.5f);
    dl->AddRectFilled(ImVec2(cx - 1.5f * s, t0 - knobH * 0.5f), ImVec2(cx + 1.5f * s, t1 + knobH * 0.5f), IM_COL32(0x0D, 0x0D, 0x0D, 255), 1.5f * s);
    const float zeroY = t1 - trk::DbToPos(0.f) * (t1 - t0);
    dl->AddLine(ImVec2(cx - 6.f * s, zeroY), ImVec2(cx - 3.f * s, zeroY), IM_COL32(0x80, 0x81, 0x83, 255), 1.f);
    dl->AddLine(ImVec2(cx + 3.f * s, zeroY), ImVec2(cx + 6.f * s, zeroY), IM_COL32(0x80, 0x81, 0x83, 255), 1.f);

    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton("##fader", m_volSize);
    const ImGuiIO& io = ImGui::GetIO();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const double vol = GetMediaItemInfo_Value(m_volItem, "D_VOL");
    float pos = trk::VolToPos(vol);
    bool changed = false;
    if (hov && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    { pos = trk::DbToPos(0.f); changed = true; }
    else if (act && io.MouseDelta.y != 0.f)
    { pos = std::clamp(pos - io.MouseDelta.y / std::max(1.f, t1 - t0) * (io.KeyShift ? 0.1f : 1.f), 0.f, 1.f); changed = true; }
    // Molette seule (Shift = fin) : volume. Ctrl / Alt + molette restent des zooms (raccourcis de REAPER) :
    // un Ctrl+molette pour zoomer, souris sur le fader, changeait le volume d'un coup.
    else if (hov && io.MouseWheel != 0.f && !io.KeyCtrl && !io.KeyAlt)
    { pos = std::clamp(pos + io.MouseWheel * (io.KeyShift ? 0.002f : 0.01f), 0.f, 1.f); changed = true; }
    if (changed)
    {
        deferred::Post([item = m_volItem, v = trk::PosToVol(pos)] {   // après la frame
            if (!ValidatePtr2(nullptr, item, "MediaItem*")) return;
            SetMediaItemInfo_Value(item, "D_VOL", v);
            UpdateArrange();
        });
        ImGui::MarkItemEdited(ImGui::GetItemID());
    }
    if (ImGui::IsItemDeactivatedAfterEdit() || (changed && !act))   // après le changement de volume différé
        deferred::Post([] { trk::UndoPoint("rvfCubaseLayout: item volume", 4); });

    // Curseur : rectangle clair avec un trait, comme Cubase
    const float ky = t1 - pos * (t1 - t0);
    const ImVec2 k0(cx - knobW * 0.5f, std::floor(ky - knobH * 0.5f)), k1(cx + knobW * 0.5f, k0.y + knobH);
    dl->AddRectFilled(k0, k1, (hov || act) ? IM_COL32(0xFF, 0xFF, 0xFF, 255) : IM_COL32(0xE8, 0xE8, 0xE8, 255), 2.f * s);
    dl->AddLine(ImVec2(k0.x + 3.f * s, std::floor(ky) + 0.5f), ImVec2(k1.x - 3.f * s, std::floor(ky) + 0.5f), IM_COL32(0x20, 0x20, 0x20, 255), 1.5f * s);
    ImGui::End();

    // Valeur à côté du fader : « 0.00 dB »
    const double nv = changed ? trk::PosToVol(pos) : vol;   // valeur appliquée après la frame
    char t[32];
    if (nv < 1e-8) std::snprintf(t, sizeof(t), "-inf dB");
    else std::snprintf(t, sizeof(t), "%.2f dB", 20.0 * std::log10(nv));
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const ImVec2 ts = ImGui::CalcTextSize(t);
    const ImVec2 p0(b.x + 4.f * s, std::floor(ky - ts.y * 0.5f - 2.f * s));
    fg->AddRectFilled(p0, ImVec2(p0.x + ts.x + 8.f * s, p0.y + ts.y + 4.f * s), IM_COL32(0x22, 0x23, 0x25, 230), 2.f * s);
    fg->AddText(ImVec2(p0.x + 4.f * s, p0.y + 2.f * s), col::Text, t);
}


// =============================================================================================
// Pistes globales : drapeaux de signature (comme la piste Signature de Cubase). Clic = changer.
void ArrangeView::DrawSignatureLane(const TimeView& tv, float y, float h, float x0, float x1)
{
    const float s = ui::S();
    const float fs = ImGui::GetFontSize();
    DL()->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), IM_COL32(0x2A, 0x2B, 0x2D, 255));
    const ImU32 flagC = IM_COL32(0xA5, 0xB4, 0xC3, 255), ink = IM_COL32(0x10, 0x10, 0x10, 255);
    const std::vector<tempo::Signature> sigs = tempo::Signatures();
    for (size_t i = 0; i < sigs.size(); ++i)
    {
        const tempo::Signature& sg = sigs[i];
        const float fx = std::floor(tv.X(sg.time));
        if (fx > x1 || (i + 1 < sigs.size() && tv.X(sigs[i + 1].time) < x0)) continue;
        char t[16];
        std::snprintf(t, sizeof(t), "%d/%d", sg.num, sg.den);
        const ImVec2 ts = theme::Bold()->CalcTextSizeA(fs, FLT_MAX, 0.f, t);
        const float fy = y + 4.f * s, fh = fs + 6.f * s, fw = ts.x + 18.f * s;
        // Drapeau : rectangle au bord droit biseauté + hampe
        const ImVec2 pts[4] = { ImVec2(fx, fy), ImVec2(fx + fw, fy), ImVec2(fx + fw - 8.f * s, fy + fh), ImVec2(fx, fy + fh) };
        DL()->AddConvexPolyFilled(pts, 4, flagC);
        DL()->AddLine(ImVec2(fx + 0.5f, fy), ImVec2(fx + 0.5f, y + h - 1.f), flagC, 1.f);
        DL()->AddText(theme::Bold(), fs, ImVec2(fx + 5.f * s, fy + 3.f * s), ink, t);

        ImGui::PushID((int)i);
        ImGui::SetCursorScreenPos(ImVec2(fx, fy));
        const bool clicked = ImGui::InvisibleButton("##sig", ImVec2(fw, fh));
        const bool movable = sg.marker >= 0;   // la signature du début du projet ne se déplace pas
        const float dragX = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.f).x;
        const bool dragging = movable && ImGui::IsItemActive() && std::fabs(dragX) > 3.f * s;
        // Destination : début de mesure le plus proche (comme la piste Signature de Cubase)
        auto snapped = [&](int* measureOut) {
            int measure = 0;
            const double beats = TimeMap2_timeToBeats(nullptr, tv.T(fx + dragX), &measure, nullptr, nullptr, nullptr);
            int num = 4, den = 4;
            TimeMap_GetMeasureInfo(nullptr, measure, nullptr, nullptr, &num, &den, nullptr);
            if (beats > num * 0.5) ++measure;
            measure = std::max(1, measure);
            if (measureOut) *measureOut = measure;
            return TimeMap_GetMeasureInfo(nullptr, measure, nullptr, nullptr, nullptr, nullptr, nullptr);
        };
        if (ImGui::IsItemHovered() && !dragging)
        {
            ImGui::SetTooltip(movable ? "Click: change or remove\nDrag: move to another bar" : "Click: change the project time signature");
            DL()->AddPolyline(pts, 4, IM_COL32(255, 255, 255, 255), ImDrawFlags_Closed, 1.f);
        }
        if (dragging)
        {
            const float gx = std::floor(tv.X(snapped(nullptr)));
            const ImVec2 g4[4] = { ImVec2(gx, fy), ImVec2(gx + fw, fy), ImVec2(gx + fw - 8.f * s, fy + fh), ImVec2(gx, fy + fh) };
            DL()->AddPolyline(g4, 4, IM_COL32(255, 255, 255, 220), ImDrawFlags_Closed, 1.5f * s);
            DL()->AddLine(ImVec2(gx + 0.5f, fy), ImVec2(gx + 0.5f, y + h - 1.f), IM_COL32(255, 255, 255, 160), 1.f);
            m_animUntil = ImGui::GetTime() + 0.2;
        }
        bool moved = false;
        if (movable && ImGui::IsItemDeactivated() && std::fabs(dragX) > 3.f * s)
        {
            int measure = 0;
            snapped(&measure);
            const tempo::Signature sgc = sg;
            deferred::Post([sgc, measure] { tempo::MoveToMeasure(sgc, measure); });
            moved = true;
        }
        ImGui::PopID();
        if (clicked && !moved && std::fabs(dragX) <= 3.f * s) { m_sigEdit = sg; ImGui::OpenPopup("##sigedit"); }   // même pile d'ID que BeginPopup
        m_zones.push_back(ImVec4(fx, fy, fx + fw, fy + fh));
    }
}

} // namespace rvf
