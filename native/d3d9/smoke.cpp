#include "lumatape_d3d9.h"
#include "../direct_frame.h"
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
using Pixels = std::vector<DWORD>;
void require(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        throw 1;
    }
}
void check(HRESULT result, const char* message) {
    if (result != S_OK) {
        std::fprintf(stderr, "FAIL %s hr=%08lx\n", message, static_cast<unsigned long>(result));
        throw 1;
    }
}
#define CHECK(expr) check((expr), #expr)

void exercise(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT format) {
    ComPtr<IDirect3DSwapChain9> chain;
    ComPtr<IDirect3DSurface9> back, staging, selected, depth;
    CHECK(dev->GetSwapChain(0, &chain));
    CHECK(chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back));
    CHECK(dev->CreateOffscreenPlainSurface(w, h, format, D3DPOOL_SYSTEMMEM, &staging, nullptr));
    CHECK(dev->CreateRenderTarget(w, h, format, D3DMULTISAMPLE_NONE, 0, FALSE, &selected, nullptr));
    CHECK(dev->CreateDepthStencilSurface(w, h, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, nullptr));
    LT9Effect* handle = nullptr;
    CHECK(LT9Create(dev, &handle));
    std::unique_ptr<LT9Effect, decltype(&LT9Destroy)> effect(handle, LT9Destroy);
    require(LT9Render(handle, chain.Get(), 5, false, 0) == E_INVALIDARG, "invalid preset");
    for (unsigned flags : {1u | lt::crop | lt::stretch, 1u | lt::convexCRT | lt::roundedCRT})
        require(lt::render9Command(handle, chain.Get(), flags, 0, nullptr, nullptr) == E_INVALIDARG,
                "conflicting flags");
    HRESULT wrong = S_OK;
    std::thread([&] { wrong = LT9Render(handle, chain.Get(), 0, false, 0); }).join();
    require(wrong == RPC_E_WRONG_THREAD, "wrong thread");

    const auto read = [&] {
        Pixels pixels(w*h);
        CHECK(dev->GetRenderTargetData(back.Get(), staging.Get()));
        D3DLOCKED_RECT bits{};
        CHECK(staging->LockRect(&bits, nullptr, D3DLOCK_READONLY));
        for (UINT y = 0; y != h; ++y)
            std::memcpy(&pixels[y*w], static_cast<const BYTE*>(bits.pBits) + y*bits.Pitch, w*sizeof(DWORD));
        CHECK(staging->UnlockRect());
        return pixels;
    };

    // This game renders to a different target and leaves state that would
    // black out or crop the filter if inherited by its fullscreen pass.
    const D3DVIEWPORT9 vp{5, 6, w-15, h-16, 0.125f, 0.75f};
    const RECT scissor{7, 9, 15, 16};
    D3DMATRIX world{};
    world._11 = 2.f;
    world._22 = world._33 = world._44 = 1.f;
    world._41 = 13.f;
    CHECK(dev->SetRenderTarget(0, selected.Get()));
    CHECK(dev->SetDepthStencilSurface(depth.Get()));
    CHECK(dev->SetTransform(D3DTS_WORLD, &world));
    CHECK(dev->SetViewport(&vp));
    CHECK(dev->SetScissorRect(&scissor));
    CHECK(dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE));
    CHECK(dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0));
    CHECK(dev->SetRenderState(D3DRS_SRGBWRITEENABLE, TRUE));
    CHECK(dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, TRUE));
    CHECK(dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP));
    CHECK(dev->SetFVF(D3DFVF_XYZ));
    ComPtr<IDirect3DVertexDeclaration9> decl;
    CHECK(dev->GetVertexDeclaration(&decl));
    ComPtr<IDirect3DVertexBuffer9> vertex;
    CHECK(dev->CreateVertexBuffer(48, 0, D3DFVF_XYZ, D3DPOOL_DEFAULT, &vertex, nullptr));
    CHECK(dev->SetStreamSource(0, vertex.Get(), 0, 12));
    const auto verifyState = [&] {
        ComPtr<IDirect3DSurface9> rt, ds;
        CHECK(dev->GetRenderTarget(0, &rt));
        CHECK(dev->GetDepthStencilSurface(&ds));
        require(rt.Get() == selected.Get() && ds.Get() == depth.Get(), "target or depth");
        D3DVIEWPORT9 actual{};
        RECT rect{};
        D3DMATRIX transform{};
        CHECK(dev->GetViewport(&actual));
        CHECK(dev->GetScissorRect(&rect));
        CHECK(dev->GetTransform(D3DTS_WORLD, &transform));
        require(!std::memcmp(&actual, &vp, sizeof(vp)) && EqualRect(&rect, &scissor), "viewport or scissor");
        require(!std::memcmp(&transform, &world, sizeof(world)), "world transform");
        DWORD value;
        CHECK(dev->GetRenderState(D3DRS_SCISSORTESTENABLE, &value));
        require(value == TRUE, "scissor enable");
        CHECK(dev->GetRenderState(D3DRS_SRGBWRITEENABLE, &value));
        require(value == TRUE, "sRGB write");
        CHECK(dev->GetRenderState(D3DRS_COLORWRITEENABLE, &value));
        require(value == 0, "write mask");
        CHECK(dev->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &value));
        require(value == TRUE, "sRGB sample");
        CHECK(dev->GetSamplerState(0, D3DSAMP_ADDRESSU, &value));
        require(value == D3DTADDRESS_WRAP, "sampler address");
        ComPtr<IDirect3DVertexDeclaration9> current;
        CHECK(dev->GetVertexDeclaration(&current));
        require(current.Get() == decl.Get(), "vertex declaration");
        ComPtr<IDirect3DVertexBuffer9> bound;
        UINT offset = 0, stride = 0;
        CHECK(dev->GetStreamSource(0, &bound, &offset, &stride));
        require(bound.Get() == vertex.Get() && offset == 0 && stride == 12, "vertex stream");
    };
    const RECT right{LONG(w/2), 0, LONG(w), LONG(h)};
    const auto fill = [&] {
        CHECK(dev->ColorFill(back.Get(), nullptr, 0x43181818));
        CHECK(dev->ColorFill(back.Get(), &right, 0xbae8e8e8));
    };
    fill();
    const Pixels raw = read();
    const auto render = [&](unsigned preset, bool rounded, float seconds, bool cancel = false) {
        fill();
        CHECK(dev->BeginScene());
        const auto hr = LT9Render(handle, chain.Get(), preset, rounded, seconds,
            [](void* p) { return !*static_cast<bool*>(p); }, &cancel);
        CHECK(dev->EndScene());
        if (cancel) require(hr == S_FALSE, "cancellation");
        else check(hr, "LT9Render");
        verifyState();
        return read();
    };
    require(render(4, false, 0.f, true) == raw, "cancel modified pixels");

    Pixels previous;
    for (unsigned i = 0; i != 5; ++i) {
        const auto flat = render(i, false, 0.f);
        const auto rounded = render(i, true, 0.f);
        size_t changed = 0;
        for (size_t j = 0; j != raw.size(); ++j) {
            if (format == D3DFMT_A8R8G8B8)
                require(!(((flat[j] ^ raw[j]) | (rounded[j] ^ raw[j])) & 0xff000000u), "alpha");
            changed += (flat[j] & 0xffffff) != (raw[j] & 0xffffff);
        }
        require(changed > raw.size()/100 && previous != flat, "preset output");
        require((flat[w-1] & 255) > 80 && (rounded[w-1] & 0xffffff) == 0, "rounded corner");
        const auto edge = (h/2)*w + w/2;
        if (i < 2)
            require((flat[edge-1] & 255) < 70 && (flat[edge] & 255) > 140, "misaligned center boundary");
        if (i == 4) require(flat != render(i, false, 1.f), "static VHS grain");
        previous = flat;
    }

    // The top stripe disappears only with a real, vertically centred crop
    // from 4:3 to the wider second swap chain. A black mask would fail.
    const auto mapped = [&](unsigned flags) {
        CHECK(dev->ColorFill(back.Get(), nullptr, 0x43e8e8e8));
        const RECT top{0, 0, LONG(w), LONG(h/20)};
        CHECK(dev->ColorFill(back.Get(), &top, 0x43181818));
        CHECK(dev->BeginScene());
        const auto hr = lt::render9Command(handle, chain.Get(), flags | 1u, 0, nullptr, nullptr);
        CHECK(dev->EndScene());
        check(hr, "mapped LT9Render");
        verifyState();
        return read();
    };
    const auto flat = mapped(0);
    const auto convex = mapped(lt::convexCRT);
    const auto mid = (h/2)*w;
    require((convex[mid] & 0xffffff) == 0 && (flat[mid] & 255) > 160 &&
            (convex[mid + w/2] & 255) > 160, "convex edges");
    if (w == 321 && h == 201) {
        const auto fit = mapped(lt::dar43);
        const auto crop = mapped(lt::dar43 | lt::crop);
        const auto stretch = mapped(lt::dar43 | lt::stretch);
        const auto combined = mapped(lt::dar43 | lt::convexCRT);
        // 268 visible pixels, with 26 black on the left and 27 on the right.
        for (unsigned x = 0; x < w; ++x) {
            if (x < 26 || x >= 294)
                require(fit[mid+x] == 0xff000000, "opaque 4:3 pillarbox");
            else
                require((fit[mid+x] & 255) > 160, "4:3 fit width");
        }
        require((combined[mid+26] & 0xffffff) == 0 && (combined[mid+30] & 255) > 160,
                "curve relative to 4:3 area");
        require((crop[w/2] & 255) > 160 && (crop[mid] & 255) > 160, "crop");
        require((stretch[w/2] & 255) < 70 && flat == stretch, "stretch");
    }
    CHECK(dev->SetDepthStencilSurface(nullptr));
    CHECK(dev->SetRenderTarget(0, back.Get()));
    CHECK(dev->SetStreamSource(0, nullptr, 0, 0));
    std::printf("PASS D3D9 %ux%u format=%d five presets, rounded, convex, cancellation, pixel alignment, state\n",
                w, h, int(format));
}
}

int main() {
    ComPtr<IDirect3D9> factory;
    factory.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (!factory) return 77;
    const auto window = CreateWindowExW(0, L"STATIC", L"LumaTape D3D9 smoke", WS_POPUP,
                                        0, 0, 640, 480, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 77;
    int result = 0;
    try {
        D3DPRESENT_PARAMETERS pp{};
        pp.hDeviceWindow = window;
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferWidth = 640;
        pp.BackBufferHeight = 480;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        ComPtr<IDirect3DDevice9> dev;
        const auto hr = factory->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
        if (FAILED(hr)) {
            std::fprintf(stderr, "UNAVAILABLE D3D9 HAL %08lx\n", static_cast<unsigned long>(hr));
            throw 77;
        }
        exercise(dev.Get(), 640, 480, D3DFMT_X8R8G8B8);
        pp.BackBufferWidth = 321;
        pp.BackBufferHeight = 201;
        pp.BackBufferFormat = D3DFMT_A8R8G8B8;
        CHECK(dev->Reset(&pp));
        exercise(dev.Get(), 321, 201, D3DFMT_A8R8G8B8);
        std::puts("PASS D3D9 device reset, alpha and 4:3 fit/crop/stretch");
    } catch (int status) { result = status; }
    DestroyWindow(window);
    return result;
}
