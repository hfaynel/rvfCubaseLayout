#pragma once
#include <d3d11.h>

namespace rvf::d3d {

// Un seul device D3D11 partagé par toutes les fenêtres rvfCubaseLayout.
bool Init();
void Shutdown();
ID3D11Device*        Device();
ID3D11DeviceContext* Context();
IDXGIFactory*        Factory();

// Swap chain + render target d'une fenêtre.
struct Surface
{
    IDXGISwapChain*         swapChain = nullptr;
    ID3D11RenderTargetView* rtv       = nullptr;
    UINT width = 0, height = 0;   // 0 : dernier redimensionnement raté (à refaire)

    bool Create(HWND hwnd);
    void Resize(UINT w, UINT h);
    void Destroy();
};

} // namespace rvf::d3d
