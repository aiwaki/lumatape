#include "lumatape_d3d9.h"
#include "../direct_frame.h"
#include "signal9.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

using Microsoft::WRL::ComPtr;

#define LT9_TRY(expr) do { HRESULT result_ = (expr); if (FAILED(result_)) return result_; } while (false)

namespace {
HRESULT compile(bool vertex, unsigned preset, ID3DBlob** code) {
    constexpr const char* names[] = {"0", "1", "2", "3", "4"};
    const D3D_SHADER_MACRO flags[] = {
        {"BUFFER_COLOR_SPACE", "1"}, {"LT_D3D9", "1"}, {"LTPreset", names[preset]}, {nullptr, nullptr}
    };
    ComPtr<ID3DBlob> errors;
    // FXC level 3 stalls the first draw for seconds with SM3 geometry branches.
    // Level 1 keeps the early exits for pixels outside the active picture.
    const auto hr = D3DCompile(signalHLSL, sizeof(signalHLSL)-1, "LumaTape.signal.hlsl",
        flags, nullptr, vertex ? "LTVertex" : "LTPixel", vertex ? "vs_3_0" : "ps_3_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, code, &errors);
    if (FAILED(hr) && errors)
        OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    return hr;
}

// Do not cache a captured state block. It holds references to game resources
// and would prevent a Reset even if our own texture had already been released.
struct SavedState {
    ComPtr<IDirect3DStateBlock9> block;
    ComPtr<IDirect3DSurface9> targets[4], depth;
    D3DVIEWPORT9 viewport{};
    RECT scissor{};
    DWORD srgbWrite = 0, srgbSample = 0;
    DWORD count = 0;

    HRESULT save(IDirect3DDevice9* dev, DWORD numTargets) {
        count = numTargets;
        LT9_TRY(dev->CreateStateBlock(D3DSBT_ALL, &block));
        LT9_TRY(block->Capture());
        LT9_TRY(dev->GetViewport(&viewport));
        LT9_TRY(dev->GetScissorRect(&scissor));
        LT9_TRY(dev->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgbWrite));
        LT9_TRY(dev->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgbSample));
        for (DWORD i = 0; i < count; ++i) {
            const auto hr = dev->GetRenderTarget(i, &targets[i]);
            if (FAILED(hr) && (i == 0 || hr != D3DERR_NOTFOUND)) return hr;
        }
        const auto hr = dev->GetDepthStencilSurface(&depth);
        return hr == D3DERR_NOTFOUND ? S_OK : hr;
    }

    HRESULT restore(IDirect3DDevice9* dev) {
        // Complete the remaining restoration even if a single call fails.
        HRESULT result = S_OK;
        auto restoreOne = [&](HRESULT hr) {
            if (FAILED(hr) && SUCCEEDED(result)) result = hr;
        };
        restoreOne(dev->SetTexture(0, nullptr));
        for (DWORD i = 0; i < count; ++i)
            restoreOne(dev->SetRenderTarget(i, targets[i].Get()));
        restoreOne(dev->SetDepthStencilSurface(depth.Get()));
        restoreOne(block->Apply());
        // Restore explicitly after re-binding RT0, which resets the viewport.
        restoreOne(dev->SetViewport(&viewport));
        restoreOne(dev->SetScissorRect(&scissor));
        restoreOne(dev->SetRenderState(D3DRS_SRGBWRITEENABLE, srgbWrite));
        restoreOne(dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, srgbSample));
        return result;
    }
};
}

struct LT9Effect {
    const DWORD thread = GetCurrentThreadId();
    ComPtr<IDirect3DDevice9> device;
    ComPtr<IDirect3DVertexDeclaration9> declaration;
    ComPtr<IDirect3DVertexShader9> vs;
    ComPtr<IDirect3DPixelShader9> ps[5];
    ComPtr<IDirect3DTexture9> copy;
    DWORD numTargets = 0;
    bool mixed = false;

    HRESULT setup(IDirect3DDevice9* dev) {
        D3DCAPS9 caps{};
        D3DDEVICE_CREATION_PARAMETERS cp{};
        LT9_TRY(dev->GetDeviceCaps(&caps));
        LT9_TRY(dev->GetCreationParameters(&cp));
        if ((cp.BehaviorFlags & (D3DCREATE_PUREDEVICE | D3DCREATE_SOFTWARE_VERTEXPROCESSING)) ||
            caps.VertexShaderVersion < D3DVS_VERSION(3,0) || caps.PixelShaderVersion < D3DPS_VERSION(3,0) ||
            !caps.NumSimultaneousRTs || caps.NumSimultaneousRTs > 4 ||
            !(caps.DevCaps2 & D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES))
            return DXGI_ERROR_UNSUPPORTED;
        mixed = (cp.BehaviorFlags & D3DCREATE_MIXED_VERTEXPROCESSING) != 0;
        numTargets = caps.NumSimultaneousRTs;
        device = dev;
        const D3DVERTEXELEMENT9 layout[] = {
            {0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
            D3DDECL_END()
        };
        LT9_TRY(dev->CreateVertexDeclaration(layout, &declaration));
        ComPtr<ID3DBlob> code;
        LT9_TRY(compile(true, 0, &code));
        return dev->CreateVertexShader(static_cast<const DWORD*>(code->GetBufferPointer()), &vs);
    }

    HRESULT prepare(unsigned preset, const D3DSURFACE_DESC& desc) {
        if (!ps[preset]) {
            ComPtr<ID3DBlob> code;
            LT9_TRY(compile(false, preset, &code));
            LT9_TRY(device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &ps[preset]));
        }
        if (copy) {
            D3DSURFACE_DESC d{};
            LT9_TRY(copy->GetLevelDesc(0, &d));
            if (d.Width == desc.Width && d.Height == desc.Height && d.Format == desc.Format) return S_OK;
        }
        ComPtr<IDirect3DTexture9> next;
        LT9_TRY(device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET,
                                     desc.Format, D3DPOOL_DEFAULT, &next, nullptr));
        copy = std::move(next);
        return S_OK;
    }

    HRESULT draw(IDirect3DSurface9* back, const D3DSURFACE_DESC& d, const lt::Frame& frame,
                 bool (*stillActive)(void*), void* context) {
        auto dev = device.Get();
        LT9_TRY(dev->SetDepthStencilSurface(nullptr));
        for (DWORD i = 1; i < numTargets; ++i)
            LT9_TRY(dev->SetRenderTarget(i, nullptr));
        LT9_TRY(dev->SetRenderTarget(0, back));
        const D3DVIEWPORT9 viewport{0, 0, d.Width, d.Height, 0.0f, 1.0f};
        LT9_TRY(dev->SetViewport(&viewport));
        constexpr DWORD rgb = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE;
        constexpr std::pair<D3DRENDERSTATETYPE, DWORD> states[] = {
            {D3DRS_ZENABLE, FALSE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
            {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE},
            {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_CLIPPING, TRUE},
            {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SCISSORTESTENABLE, FALSE},
            {D3DRS_DITHERENABLE, FALSE}, {D3DRS_SRGBWRITEENABLE, FALSE},
            {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_CULLMODE, D3DCULL_NONE},
            {D3DRS_COLORWRITEENABLE, rgb | D3DCOLORWRITEENABLE_ALPHA}, {D3DRS_MULTISAMPLEMASK, 0xffffffffu}
        };
        for (const auto& state : states)
            LT9_TRY(dev->SetRenderState(state.first, state.second));
        constexpr std::pair<D3DSAMPLERSTATETYPE, DWORD> sampler[] = {
            {D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP},
            {D3DSAMP_MINFILTER, D3DTEXF_LINEAR}, {D3DSAMP_MAGFILTER, D3DTEXF_LINEAR},
            {D3DSAMP_MIPFILTER, D3DTEXF_NONE}, {D3DSAMP_SRGBTEXTURE, FALSE},
            {D3DSAMP_MAXMIPLEVEL, 0}, {D3DSAMP_MIPMAPLODBIAS, 0}
        };
        for (const auto& state : sampler)
            LT9_TRY(dev->SetSamplerState(0, state.first, state.second));
        LT9_TRY(dev->SetTexture(0, copy.Get()));
        LT9_TRY(dev->SetStreamSourceFreq(0, 1));
        LT9_TRY(dev->SetVertexDeclaration(declaration.Get()));
        LT9_TRY(dev->SetVertexShader(vs.Get()));
        LT9_TRY(dev->SetPixelShader(ps[frame.preset].Get()));
        float constants[16];
        std::memcpy(constants, &frame, sizeof(frame));
        constants[3] = 0; // SM3 compiles each preset separately.
        LT9_TRY(dev->SetPixelShaderConstantF(0, constants, 4));

        // Top left at (-0.5,-0.5) in D3D9 screen coordinates. The shader
        // samples via VPOS so interpolation cannot shift the texture.
        const float x = -1.f - 1.f / frame.width, y = 1.f + 1.f / frame.height;
        const float triangle[] = {x, y, x + 4.f, y, x, y - 4.f};
        if (stillActive && !stillActive(context)) return S_FALSE;
        return dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, 2 * sizeof(float));
    }
};

HRESULT LT9Create(IDirect3DDevice9* dev, LT9Effect** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!dev) return E_POINTER;
    std::unique_ptr<LT9Effect> fx(new(std::nothrow) LT9Effect);
    if (!fx) return E_OUTOFMEMORY;
    LT9_TRY(fx->setup(dev));
    *out = fx.release();
    return S_OK;
}

void LT9Destroy(LT9Effect* fx) { delete fx; }

HRESULT LT9Render(LT9Effect* fx, IDirect3DSwapChain9* chain, unsigned preset,
                  bool rounded, float seconds, bool (*stillActive)(void*), void* context) {
    if (preset >= 5) return E_INVALIDARG;
    return lt::render9Command(fx, chain, (preset + 1) | (rounded ? lt::roundedCRT : 0u),
                              seconds, stillActive, context);
}

HRESULT lt::render9Command(LT9Effect* fx, IDirect3DSwapChain9* chain, unsigned flags,
                           float seconds, bool (*stillActive)(void*), void* context) {
    if (!fx || !chain) return E_POINTER;
    if (GetCurrentThreadId() != fx->thread) return RPC_E_WRONG_THREAD;
    if (!validFlags(flags) || !std::isfinite(seconds) || seconds < 0.f) return E_INVALIDARG;
    ComPtr<IDirect3DDevice9> dev;
    LT9_TRY(chain->GetDevice(&dev));
    if (dev.Get() != fx->device.Get()) return E_INVALIDARG;
    D3DPRESENT_PARAMETERS pp{};
    LT9_TRY(chain->GetPresentParameters(&pp));
    if (pp.Flags & (D3DPRESENTFLAG_RESTRICTED_CONTENT | D3DPRESENTFLAG_RESTRICT_SHARED_RESOURCE_DRIVER))
        return E_ACCESSDENIED;
    // A COPY chain may depend on the exact contents surviving Present.
    if (pp.SwapEffect == D3DSWAPEFFECT_COPY || pp.SwapEffect == D3DSWAPEFFECT_OVERLAY ||
        (fx->mixed && dev->GetSoftwareVertexProcessing())) return DXGI_ERROR_UNSUPPORTED;
    ComPtr<IDirect3DSurface9> back;
    LT9_TRY(chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back));
    D3DSURFACE_DESC desc{};
    LT9_TRY(back->GetDesc(&desc));
    if (desc.Usage & (D3DUSAGE_RESTRICTED_CONTENT | D3DUSAGE_RESTRICT_SHARED_RESOURCE |
                      D3DUSAGE_RESTRICT_SHARED_RESOURCE_DRIVER)) return E_ACCESSDENIED;
    if (!desc.Width || !desc.Height || desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
        !(desc.Usage & D3DUSAGE_RENDERTARGET) ||
        (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8))
        return DXGI_ERROR_UNSUPPORTED;
    const Frame frame = makeFrame(desc.Width, desc.Height, flags, seconds);
    LT9_TRY(fx->prepare(unsigned(frame.preset), desc));
    ComPtr<IDirect3DSurface9> scratch;
    LT9_TRY(fx->copy->GetSurfaceLevel(0, &scratch));
    LT9_TRY(dev->StretchRect(back.Get(), nullptr, scratch.Get(), nullptr, D3DTEXF_NONE));

    SavedState save;
    LT9_TRY(save.save(dev.Get(), fx->numTargets));
    const auto draw = fx->draw(back.Get(), desc, frame, stillActive, context);
    const auto restored = save.restore(dev.Get());
    return FAILED(restored) ? restored : draw;
}
