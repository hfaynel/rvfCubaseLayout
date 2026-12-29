#pragma once
// Couleurs du thème surchargées le temps d'un dessin (tranches teintées de la MixConsole), et leur
// retour momentané autour d'un widget qui les enregistre.
#include "imgui.h"

#include <utility>

namespace rvf {

class ThemeTint
{
public:
    ThemeTint() : m_previous(s_now) { s_now = this; }
    ~ThemeTint()
    {
        while (m_n) { --m_n; *m_saved[m_n].c = m_saved[m_n].v; }
        s_now = m_previous;
    }
    ThemeTint(const ThemeTint&) = delete;
    ThemeTint& operator=(const ThemeTint&) = delete;

protected:
    // Une couleur ne doit être surchargée qu'une fois par teinte
    void Set(ImU32& c, ImU32 v) { IM_ASSERT(m_n < kMax); m_saved[m_n++] = { &c, c }; c = v; }

private:
    friend struct Untinted;
    // Échange couleurs teintées et vraies couleurs ; un second appel remet la teinte
    void Swap() { for (int i = 0; i < m_n; ++i) std::swap(*m_saved[i].c, m_saved[i].v); }

    static constexpr int kMax = 32;
    struct Saved { ImU32* c; ImU32 v; };
    Saved m_saved[kMax];
    int m_n = 0;
    ThemeTint* const m_previous;
    static inline ThemeTint* s_now = nullptr;   // teinte en cours
};

// Vraies couleurs du thème le temps de sa portée (sans effet hors d'une teinte). À poser autour de tout
// widget qui peut appeler theme::SaveSettings() : sinon les couleurs teintées partent dans l'ExtState
// et reviennent à chaque démarrage.
struct Untinted
{
    Untinted() : m_tint(ThemeTint::s_now) { if (m_tint) m_tint->Swap(); }
    ~Untinted() { if (m_tint) m_tint->Swap(); }
    Untinted(const Untinted&) = delete;
    Untinted& operator=(const Untinted&) = delete;

private:
    ThemeTint* const m_tint;
};

} // namespace rvf
