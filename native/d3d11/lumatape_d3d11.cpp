#include "lumatape_d3d11.h"
#include "direct_host.h"
#include "direct_signal.h"
#include <wrl/client.h>
#include <cmath>
#include <new>
#include <algorithm>
#include <memory>

using Microsoft::WRL::ComPtr;

using lt::compile;
using lt::supported;
using lt::Frame;
#define LT_TRY(expr) do { HRESULT result_ = (expr); if (FAILED(result_)) return result_; } while (false)

struct LT11Effect {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate, commands;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps[3];
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> params;
    ComPtr<ID3D11Texture2D> copy;
    ComPtr<ID3D11ShaderResourceView> source;
    lt::Host host{lt::d3d11};
    HRESULT setup(ID3D11Device* dev) {
        device = dev;
        dev->GetImmediateContext(&immediate);
        LT_TRY(dev->CreateDeferredContext(0,&commands));
        ComPtr<ID3DBlob> code;
        LT_TRY(compile(LT11_SDR,true,&code));
        LT_TRY(dev->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
        D3D11_SAMPLER_DESC ss{};
        ss.AddressU = ss.AddressV = ss.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ss.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        ss.ComparisonFunc = D3D11_COMPARISON_NEVER;
        ss.MaxAnisotropy = 1;
        LT_TRY(dev->CreateSamplerState(&ss,&sampler));
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = sizeof(Frame);
        b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        b.Usage = D3D11_USAGE_DYNAMIC;
        b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        LT_TRY(dev->CreateBuffer(&b,nullptr,&params));
        return prepare(LT11_SDR);
    }
    HRESULT prepare(LT11Color color) {
        if (ps[color]) return S_OK;
        ComPtr<ID3DBlob> code;
        LT_TRY(compile(color,false,&code));
        return device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps[color]);
    }
    HRESULT buffer(const D3D11_TEXTURE2D_DESC& desc) {
        if (copy) {
            D3D11_TEXTURE2D_DESC old{};
            copy->GetDesc(&old);
            if (old.Width == desc.Width && old.Height == desc.Height && old.Format == desc.Format)
                return S_OK;
        }
        auto d = desc;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.CPUAccessFlags = d.MiscFlags = 0;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> tmp;
        ComPtr<ID3D11ShaderResourceView> view;
        LT_TRY(device->CreateTexture2D(&d,nullptr,&tmp));
        LT_TRY(device->CreateShaderResourceView(tmp.Get(),nullptr,&view));
        copy = std::move(tmp);
        source = std::move(view);
        return S_OK;
    }
};

HRESULT LT11Create(ID3D11Device* dev, LT11Effect** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!dev) return E_POINTER;
    if (dev->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0 ||
        (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) return DXGI_ERROR_UNSUPPORTED;
    std::unique_ptr<LT11Effect> fx(new(std::nothrow) LT11Effect);
    if (!fx) return E_OUTOFMEMORY;
    LT_TRY(fx->setup(dev));
    *out=fx.release();
    return S_OK;
}

void LT11Destroy(LT11Effect* fx) { delete fx; }

static HRESULT render(LT11Effect* fx, IDXGISwapChain* chain, const LT11Settings* settings, uintptr_t ticket,
                      bool (*stillActive)(void*) = nullptr, void* context = nullptr, unsigned flags = 0) {
    if (!fx || !chain) return E_POINTER;
    if (GetCurrentThreadId()!=fx->host.thread) return RPC_E_WRONG_THREAD;
    if (!fx->commands) return E_UNEXPECTED;
    const LT11Settings s = settings ? *settings : LT11Settings{};
    if (unsigned(s.preset)>LT11_VHS_TAPE || unsigned(s.color)>LT11_HDR10 ||
        !std::isfinite(s.seconds) || s.seconds < 0 ||
        !std::isfinite(s.whiteNits) || s.whiteNits<1 || s.whiteNits>10000) return E_INVALIDARG;
    ComPtr<ID3D11Texture2D> back;
    LT_TRY(chain->GetBuffer(0,IID_PPV_ARGS(&back)));
    ComPtr<ID3D11Device> owner;
    back->GetDevice(&owner);
    if (owner.Get()!=fx->device.Get()) return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC d{};
    back->GetDesc(&d);
    if (d.MiscFlags & (D3D11_RESOURCE_MISC_RESTRICTED_CONTENT|D3D11_RESOURCE_MISC_HW_PROTECTED)) return E_ACCESSDENIED;
    if (!supported(d.Format,s.color) || d.SampleDesc.Count!=1 || d.ArraySize!=1 || d.MipLevels!=1 ||
        !(d.BindFlags & D3D11_BIND_RENDER_TARGET))
        return DXGI_ERROR_UNSUPPORTED;
    LT_TRY(fx->prepare(s.color));
    LT_TRY(fx->buffer(d));
    ComPtr<ID3D11RenderTargetView> target;
    LT_TRY(fx->device->CreateRenderTargetView(back.Get(),nullptr,&target));
    const auto w = float(d.Width), h = float(d.Height);
    if (!flags) flags = (unsigned(s.preset) + 1) | (s.rounded ? lt::roundedCRT : 0u);
    const Frame frame = lt::makeFrame(d.Width, d.Height, flags, s.seconds, s.whiteNits);
    auto ctx = fx->commands.Get();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    LT_TRY(ctx->Map(fx->params.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
    memcpy(mapped.pData,&frame,sizeof(frame));
    ctx->Unmap(fx->params.Get(),0);
    ctx->CopyResource(fx->copy.Get(),back.Get());
    ctx->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
    const D3D11_VIEWPORT viewport{0,0,w,h,0,1};
    ctx->RSSetViewports(1,&viewport);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(fx->vs.Get(),nullptr,0);
    ctx->PSSetShader(fx->ps[s.color].Get(),nullptr,0);
    ctx->PSSetConstantBuffers(0,1,fx->params.GetAddressOf());
    ctx->PSSetShaderResources(0,1,fx->source.GetAddressOf());
    ctx->PSSetSamplers(0,1,fx->sampler.GetAddressOf());
    ctx->Draw(3,0);
    // Finish(FALSE) resets our context. Execute(TRUE) preserves the game's
    // state, including viewports and RTV. Drop all backbuffer references.
    ComPtr<ID3D11CommandList> list;
    HRESULT hr = ctx->FinishCommandList(FALSE,&list);
    if (FAILED(hr)) {
        fx->commands.Reset();
        LT_TRY(fx->device->CreateDeferredContext(0,&fx->commands));
        return hr;
    }
    // Compilation and resizing can outlive a controller lease. Once the list
    // is executed, it is too late to cancel without rewriting the game frame.
    if (ticket && DWORD(fx->host.command())!=DWORD(ticket)) return S_FALSE;
    if (stillActive && !stillActive(context)) return S_FALSE;
    fx->immediate->ExecuteCommandList(list.Get(),TRUE);
    return fx->device->GetDeviceRemovedReason();
}

HRESULT LT11Render(LT11Effect* fx, IDXGISwapChain* chain, const LT11Settings* settings) {
    return render(fx,chain,settings,0);
}

HRESULT LT11RenderChecked(LT11Effect* fx, IDXGISwapChain* chain, const LT11Settings* settings,
                          bool (*stillActive)(void*), void* context) {
    if (!stillActive) return E_INVALIDARG;
    return render(fx,chain,settings,0,stillActive,context);
}

HRESULT lt::render11Command(LT11Effect* fx, IDXGISwapChain* chain, unsigned flags,
                            float seconds, LT11Color color, bool (*stillActive)(void*), void* context) {
    if (!stillActive || !validFlags(flags)) return E_INVALIDARG;
    const LT11Settings settings{LT11Preset((flags & presetMask)-1), seconds, (flags & roundedCRT)!=0, color};
    return render(fx,chain,&settings,0,stillActive,context,flags);
}

HRESULT LT11RenderAuto(LT11Effect* fx, IDXGISwapChain* chain, float seconds, LT11Color color, float whiteNits) {
    if (!fx || !chain) return E_POINTER;
    if (GetCurrentThreadId()!=fx->host.thread) return RPC_E_WRONG_THREAD;
    fx->host.cancel();
    DXGI_SWAP_CHAIN_DESC desc{};
    LT_TRY(chain->GetDesc(&desc));
    if (desc.Flags & (DXGI_SWAP_CHAIN_FLAG_HW_PROTECTED | DXGI_SWAP_CHAIN_FLAG_RESTRICTED_CONTENT |
                      DXGI_SWAP_CHAIN_FLAG_DISPLAY_ONLY)) return E_ACCESSDENIED;
    LT_TRY(fx->host.attach(desc.OutputWindow));
    auto command = fx->host.command();
    if (!command) return S_FALSE;
    const unsigned flags = unsigned(command & lt::commandMask);
    const LT11Settings s{LT11Preset((flags & lt::presetMask)-1),seconds,(flags & lt::roundedCRT)!=0,color,whiteNits};
    HRESULT hr = render(fx,chain,&s,command,nullptr,nullptr,flags);
    fx->host.rendered(chain,command,hr);
    return hr;
}

void LT11Presented(LT11Effect* fx, IDXGISwapChain* chain, HRESULT result) {
    if (fx && GetCurrentThreadId()==fx->host.thread) fx->host.presented(chain,result);
}
