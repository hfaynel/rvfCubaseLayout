#include "views/TrackLayout.h"
#include "core/ExtData.h"
#include "views/TrackUtil.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace rvf {

namespace {
// Lanes d'automation : on reprend la mise en page de REAPER (seulement les lanes séparées,
// pas les enveloppes dessinées par-dessus le média).
void AddLanes(TrackRow& r)
{
    const int n = CountTrackEnvelopes(r.tr);
    for (int e = 0; e < n; ++e)
    {
        TrackEnvelope* env = GetTrackEnvelope(r.tr, e);
        const float ey = (float)GetEnvelopeInfo_Value(env, "I_TCPY");
        const float eh = (float)GetEnvelopeInfo_Value(env, "I_TCPH");
        if (eh <= 0.f || ey < r.h - 1.f) continue;
        // Une enveloppe masquée garde ses anciens I_TCPY / I_TCPH : on vérifie qu'elle est bien
        // visible, et qu'elle tient dans la hauteur totale de la piste (I_WNDH, lanes comprises).
        char vis[8] = {};
        if (GetSetEnvelopeInfo_String(env, "VISIBLE", vis, false) && vis[0] == '0') continue;
        if (ey + eh > r.wndH + 1.f) continue;
        EnvLane lane;
        lane.env = env;
        lane.y = r.y + ey;
        lane.h = eh;
        r.lanes.push_back(lane);
    }
}

bool ReaperRow(TrackRow& r)
{
    r.h = (float)GetMediaTrackInfo_Value(r.tr, "I_TCPH");
    if (r.h <= 0.f) return false;   // masquée, ou enfant d'un dossier replié
    r.y = (float)GetMediaTrackInfo_Value(r.tr, "I_TCPY");
    r.wndH = std::max(r.h, (float)GetMediaTrackInfo_Value(r.tr, "I_WNDH"));
    r.pinned = !r.master && GetMediaTrackInfo_Value(r.tr, "B_TCPPIN") != 0.0;
    AddLanes(r);
    return true;
}
} // namespace

std::vector<TrackRow> BuildTrackLayout(float /*scale*/, float* totalHeight)
{
    std::vector<TrackRow> rows;
    float bottom = 0.f;

    if (GetMasterTrackVisibility() & 1)
    {
        TrackRow r;
        r.tr = GetMasterTrack(nullptr);
        r.master = true;
        if (ReaperRow(r)) { bottom = std::max(bottom, r.y + r.wndH); rows.push_back(std::move(r)); }
    }

    struct Open { MediaTrack* tr; int row; };
    std::vector<Open> stack;   // dossiers ouverts au-dessus de la piste courante
    // Dernière piste « normale » : ses pistes de sortie (instrument multi-sorties) qui la suivent sont
    // dessinées comme ses enfants, sans être un dossier REAPER (le routage resterait faux)
    struct Inst { std::string guid; int depth = 0; std::vector<ImU32> ancestors; ImU32 color = 0; int row = -1; } inst;
    char guid[64];
    const int n = CountTracks(nullptr);
    for (int i = 0; i < n; ++i)
    {
        MediaTrack* tr = GetTrack(nullptr, i);
        TrackRow r;
        r.tr = tr;
        r.index = i;
        r.depth = (int)stack.size();
        for (const Open& o : stack) r.ancestors.push_back(trk::Color(o.tr));
        const std::string outOf = ext::Get(tr, "P_EXT:rvf_outof");
        if (!outOf.empty() && outOf == inst.guid)
        {
            r.depth = inst.depth + 1;
            r.ancestors = inst.ancestors;
            r.ancestors.push_back(inst.color);
            r.outputOf = true;
        }
        else
        {
            inst.guid.clear();
            guid[0] = 0;
            if (GetSetMediaTrackInfo_String(tr, "GUID", guid, false)) inst.guid = guid;
            inst.depth = r.depth;
            inst.ancestors = r.ancestors;
            inst.color = trk::Color(tr);
        }
        const int fd = (int)GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH");
        r.folder = fd == 1;   // dans REAPER, n'importe quelle piste peut être parente d'un dossier
        r.compact = r.folder ? (int)GetMediaTrackInfo_Value(tr, "I_FOLDERCOMPACT") : 0;
        if (r.folder) r.childFirst = i + 1;

        int rowIndex = -1;
        if (GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0 && ReaperRow(r))
        {
            bottom = std::max(bottom, r.y + r.wndH);
            rowIndex = (int)rows.size();
            rows.push_back(r);
        }

        if (fd == 1) stack.push_back({ tr, rowIndex });
        else
            for (int k = 0; k < -fd && !stack.empty(); ++k)
            {
                if (stack.back().row >= 0) rows[stack.back().row].childLast = i;   // fin du dossier
                stack.pop_back();
            }
    }
    for (const Open& o : stack) if (o.row >= 0) rows[o.row].childLast = n - 1;   // dossiers non refermés

    if (totalHeight) *totalHeight = bottom;
    return rows;
}

} // namespace rvf
