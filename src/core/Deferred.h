#pragma once
// Actions différées : tout ce qui change la structure du projet (supprimer, insérer, déplacer
// des pistes, commandes natives qui peuvent ouvrir une boîte de dialogue) est exécuté APRÈS la
// frame ImGui, jamais au milieu. Sinon la suite de la frame dessine des pistes / enveloppes
// déjà détruites (plantage), et une boîte modale ouverte en plein rendu bloque la fenêtre.
#include <functional>
#include <utility>
#include <vector>

namespace rvf::deferred {

inline std::vector<std::function<void()>>& Queue()
{
    static std::vector<std::function<void()>> q;
    return q;
}

// À appeler pendant Draw()
inline void Post(std::function<void()> fn) { Queue().push_back(std::move(fn)); }

// Appelé par DockWindow une fois la frame terminée et présentée
inline bool Run()
{
    if (Queue().empty()) return false;
    std::vector<std::function<void()>> q;
    q.swap(Queue());   // une action peut en poster d'autres (ou déclencher un rendu) : file vidée d'abord
    for (auto& fn : q) fn();
    return true;
}

} // namespace rvf::deferred
