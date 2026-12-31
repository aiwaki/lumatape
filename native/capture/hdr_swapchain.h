#pragma once

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <winrt/base.h>
#include <stdexcept>

namespace lumatape {

// The original window continues to own input passthrough, Z order, exclusion
// from capture and visibility. DWM composites this opaque scRGB visual above
// its WGL client area. Never expose a new swap chain before the first present.
class HdrSwapchain {
    winrt::com_ptr<IDCompositionDevice> compositor;
    winrt::com_ptr<IDCompositionTarget> target;
    winrt::com_ptr<IDCompositionVisual> visual;
    winrt::com_ptr<IDXGISwapChain3> chain;
    HWND hwnd = nullptr;
    UINT width = 0, height = 0;
    bool attached = false;

    void check_color_space() {
        constexpr auto linear = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
        UINT flags = 0;
        winrt::check_hresult(chain->CheckColorSpaceSupport(linear, &flags));
        if (!(flags & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
            throw std::runtime_error("Display driver cannot present linear scRGB");
        winrt::check_hresult(chain->SetColorSpace1(linear));
    }

public:
    void prepare(ID3D11Device* device, HWND overlay, UINT w, UINT h) {
        if (!w || !h || w > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || h > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
            throw std::runtime_error("Invalid HDR output size");
        if (chain) {
            if (overlay != hwnd) throw std::runtime_error("HDR target window changed");
            if (width == w && height == h) return;
            // No outstanding references to a back buffer outside present().
            winrt::check_hresult(chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0));
        } else {
            winrt::com_ptr<IDXGIDevice> dxgi;
            winrt::check_hresult(device->QueryInterface(__uuidof(IDXGIDevice), dxgi.put_void()));
            winrt::com_ptr<IDXGIAdapter> adapter;
            winrt::check_hresult(dxgi->GetAdapter(adapter.put()));
            winrt::com_ptr<IDXGIFactory2> factory;
            winrt::check_hresult(adapter->GetParent(__uuidof(IDXGIFactory2), factory.put_void()));
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = w;
            desc.Height = h;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = 2;
            desc.Scaling = DXGI_SCALING_STRETCH;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED; // Full writes alpha=1
            winrt::com_ptr<IDXGISwapChain1> created;
            winrt::check_hresult(factory->CreateSwapChainForComposition(device, &desc, nullptr, created.put()));
            chain = created.as<IDXGISwapChain3>();
            winrt::check_hresult(DCompositionCreateDevice(dxgi.get(), __uuidof(IDCompositionDevice), compositor.put_void()));
            winrt::check_hresult(compositor->CreateTargetForHwnd(overlay, TRUE, target.put()));
            winrt::check_hresult(compositor->CreateVisual(visual.put()));
            hwnd = overlay;
        }
        check_color_space();
        width = w;
        height = h;
    }

    void present(ID3D11DeviceContext* context, ID3D11Texture2D* gpu, const void* cpu, bool vsync) {
        if (!chain || (!!gpu == !!cpu)) throw std::runtime_error("Invalid scRGB presentation source");
        {
            winrt::com_ptr<ID3D11Texture2D> back;
            winrt::check_hresult(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), back.put_void()));
            if (gpu) context->CopyResource(back.get(), gpu);
            else context->UpdateSubresource(back.get(), 0, nullptr, cpu, width * 8, 0);
        }
        const auto status = chain->Present(vsync ? 1 : 0, 0);
        winrt::check_hresult(status);
        if (status != S_OK) throw std::runtime_error("HDR frame was not presented");
        if (!attached) {
            winrt::check_hresult(visual->SetContent(chain.get()));
            winrt::check_hresult(target->SetRoot(visual.get()));
            winrt::check_hresult(compositor->Commit());
            attached = true;
            winrt::check_hresult(compositor->WaitForCommitCompletion());
        }
    }

    void close() {
        // Release the HWND layer even after a device-loss failure. A new
        // capture or the SDR path must not inherit a stale visual.
        HRESULT status = S_OK;
        if (attached) {
            status = target->SetRoot(nullptr);
            if (SUCCEEDED(status)) status = compositor->Commit();
            if (SUCCEEDED(status)) status = compositor->WaitForCommitCompletion();
        }
        attached = false;
        target = nullptr;
        visual = nullptr;
        chain = nullptr;
        compositor = nullptr;
        hwnd = nullptr;
        width = height = 0;
        winrt::check_hresult(status);
    }
};
} // namespace lumatape
