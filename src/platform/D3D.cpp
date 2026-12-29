#include "platform/D3D.h"
#include <dxgi.h>

namespace rvf::d3d {

namespace {
ID3D11Device*        g_device  = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGIFactory*        g_factory = nullptr;

int                  g_surfaces = 0;   // swap chains ouvertes

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// Images en attente côté GPU : la limite est commune à TOUTES les fenêtres du device. À 1, chaque Present
// attendait que le GPU ait fini l'image d'une autre fenêtre (~2 ms perdues par fenêtre et par image, sur
// le thread de l'interface). Une image par fenêtre, plus une : personne n'attend, et le curseur suit
// toujours REAPER sans retard visible (3 images en attente par défaut pour une seule fenêtre).
void UpdateLatency()
{
    IDXGIDevice1* dxgi1 = nullptr;
    if (!g_device || FAILED(g_device->QueryInterface(__uuidof(IDXGIDevice1), (void**)&dxgi1))) return;
    const int n = g_surfaces + 1;
    dxgi1->SetMaximumFrameLatency((UINT)(n < 2 ? 2 : n > 16 ? 16 : n));   // 16 : maximum de DXGI
    dxgi1->Release();
}
}

bool Init()
{
    if (g_device) return true;

    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                   levels, 2, D3D11_SDK_VERSION, &g_device, &got, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED) // pas de GPU utilisable : rendu logiciel
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                               levels, 2, D3D11_SDK_VERSION, &g_device, &got, &g_context);
    if (FAILED(hr)) return false;

    UpdateLatency();

    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    if (SUCCEEDED(g_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice)) &&
        SUCCEEDED(dxgiDevice->GetAdapter(&adapter)))
        adapter->GetParent(__uuidof(IDXGIFactory), (void**)&g_factory);
    SafeRelease(adapter);
    SafeRelease(dxgiDevice);
    return g_factory != nullptr;
}

void Shutdown()
{
    SafeRelease(g_factory);
    SafeRelease(g_context);
    SafeRelease(g_device);
}

ID3D11Device*        Device()  { return g_device; }
ID3D11DeviceContext* Context() { return g_context; }
IDXGIFactory*        Factory() { return g_factory; }

bool Surface::Create(HWND hwnd)
{
    RECT rc{}; GetClientRect(hwnd, &rc);
    width  = (UINT)(rc.right  > 1 ? rc.right  : 1);
    height = (UINT)(rc.bottom > 1 ? rc.bottom : 1);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount       = 2;
    sd.BufferDesc.Width  = width;
    sd.BufferDesc.Height = height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow      = hwnd;
    sd.SampleDesc.Count  = 1;
    sd.Windowed          = TRUE;
    // DISCARD (bitblt) : le plus robuste quand REAPER re-parente la fenêtre dans un docker.
    sd.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;

    if (FAILED(Factory()->CreateSwapChain(Device(), &sd, &swapChain))) return false;
    ++g_surfaces;
    UpdateLatency();
    Factory()->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    Resize(width, height);
    return true;
}

void Surface::Resize(UINT w, UINT h)
{
    if (!swapChain) return;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    SafeRelease(rtv);
    if (w != width || h != height)
    {
        // Aucune cible ne doit rester liée au contexte (sinon ResizeBuffers échoue et l'image reste
        // à l'ancienne taille, étirée / floue)
        Context()->OMSetRenderTargets(0, nullptr, nullptr);
        Context()->Flush();
        if (SUCCEEDED(swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) { width = w; height = h; }
        else width = height = 0;   // réessayé au prochain redimensionnement / rendu
    }

    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)))
    {
        Device()->CreateRenderTargetView(back, nullptr, &rtv);
        back->Release();
    }
}

void Surface::Destroy()
{
    SafeRelease(rtv);
    if (swapChain) { --g_surfaces; UpdateLatency(); }
    SafeRelease(swapChain);
}

} // namespace rvf::d3d
