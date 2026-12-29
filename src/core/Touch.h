#pragma once
// Contrôles de piste « tenus » (fader, pan, largeur) pour l'automation Touch de REAPER : chaque vue
// appelle Hold() à chaque image tant que la souris tient le contrôle ; la surface de contrôle répond
// à GetTouchState. Lâché = plus de Hold depuis kReleaseMs (une image manquée ne relâche pas).
#include "core/ReaperApi.h"
#include <vector>

namespace rvf::touch {

enum What { Volume = 0, Pan = 1, Width = 2 };   // = isPan de GetTouchState

// Doit rester nettement au-dessus de l'intervalle de rendu au repos de DockWindow (kIdleMs = 250 ms) :
// souris immobile sur un fader tenu, la vue ne redessine (donc n'appelle Hold) que toutes les 250 ms
constexpr DWORD kReleaseMs = 400;

struct Held { MediaTrack* tr; int what; DWORD tick; };
inline std::vector<Held> g_held;

inline void Hold(MediaTrack* tr, int what)
{
    if (!tr) return;
    const DWORD now = GetTickCount();
    for (Held& h : g_held)
        if (h.tr == tr && h.what == what) { h.tick = now; return; }
    g_held.push_back({ tr, what, now });
}

inline bool IsHeld(MediaTrack* tr, int what)
{
    const DWORD now = GetTickCount();
    bool any = false;
    for (size_t i = g_held.size(); i-- > 0;)
    {
        if (now - g_held[i].tick > kReleaseMs) { g_held.erase(g_held.begin() + (long long)i); continue; }
        if (g_held[i].tr == tr && g_held[i].what == what) any = true;
    }
    return any;
}

} // namespace rvf::touch
