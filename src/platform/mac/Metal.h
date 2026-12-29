#pragma once
// macOS : rendu Metal des fenêtres ImGui (équivalent de platform/D3D.h). Chaque fenêtre SWELL (une NSView)
// reçoit une sous-vue dont la couche est une CAMetalLayer, transparente à la souris : les clics et le
// clavier restent à la fenêtre SWELL, qui les passe à DockWindow comme des messages Win32.
#include <windows.h>
#include <vector>

struct ImDrawData;

namespace rvf::metal {

// Un seul device Metal (et sa file de commandes) partagé par toutes les fenêtres.
bool Init();
void Shutdown();

// Backend ImGui (par contexte ImGui, comme ImGui_ImplDX11_*)
bool ImGuiInit();
void ImGuiShutdown();
void ImGuiInvalidate();   // atlas de polices refait au prochain NewFrame

struct Surface
{
    void* view = nullptr;       // RvfMetalView (retenue)
    void* drawable = nullptr;   // image en cours (entre BeginFrame et EndFrame)
    void* pass = nullptr;       // MTLRenderPassDescriptor de l'image en cours
    UINT width = 0, height = 0; // taille en points
    float backing = 1.f;        // pixels par point (2 sur un écran Retina)
    std::vector<RECT> holes, solids;   // derniers trous (masque refait à chaque changement de taille)

    bool Create(HWND hwnd);
    void Resize(UINT w, UINT h);
    void Destroy();
    bool Ready() const { return view != nullptr; }

    // Image suivante : false s'il n'y en a pas (fenêtre cachée, taille nulle). Appelle
    // ImGui_ImplMetal_NewFrame : à faire avant ImGui::NewFrame.
    bool BeginFrame();
    // Dessine les données ImGui sur le fond donné, puis présente l'image
    void EndFrame(ImDrawData* data, const float clear[4]);
    // Trous (coordonnées clientes, points) : l'image y est transparente, REAPER se voit dessous
    // (masque de la couche, rôle de SetWindowRgn). Les zones pleines restent visibles même dans un trou.
    void SetHoles(const RECT* holes, int nHoles, const RECT* solids, int nSolids);
};

// La souris traverse la fenêtre là où elle répond HTTRANSPARENT à WM_NCHITTEST (trous des vues posées
// sur l'arrange) : SWELL ne le fait pas pour une vue enfant. Classe de la vue remplacée par une
// sous-classe dont hitTest: renvoie nil à ces endroits.
void EnablePassThrough(HWND hwnd);

// Facteur Retina de l'écran d'une fenêtre (1 ou 2)
float BackingScale(HWND hwnd);

// Position de la souris dans la vue (points, origine en haut à gauche), lue directement dans Cocoa :
// GetCursorPos + ScreenToClient de SWELL ne donnent pas les mêmes coordonnées que ses messages souris
void CursorInView(HWND hwnd, float* x, float* y);

} // namespace rvf::metal
