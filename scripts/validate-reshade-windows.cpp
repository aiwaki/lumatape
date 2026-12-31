// Offscreen D3D11 test. No swap chain, window or game process. From an x64
// Developer Command Prompt at the repo root, with ReShadeFXC 6.9.1:
// python scripts/package-reshade.py --compiler ReShadeFXC.exe --windows-fixtures artifacts/reshade
// cl /std:c++20 /EHsc /O2 /MT /Iartifacts/reshade scripts/validate-reshade-windows.cpp /Fe:artifacts/reshade/PixelCheck.exe /link d3d11.lib dxgi.lib d3dcompiler.lib windowsapp.lib
// artifacts\reshade\PixelCheck.exe
#include <d3d11.h>
#include <d3dcompiler.h>
#include <winrt/base.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>
#include "reshade-fixtures.h"

using winrt::check_hresult;
using winrt::com_ptr;
constexpr UINT W = 1920, H = 1080;
using Pixel = std::array<float, 4>;
using Samples = std::vector<float>;

static com_ptr<ID3DBlob> compile(const char* source, bool pixel) {
    com_ptr<ID3DBlob> code, errors;
    auto hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr,
        pixel ? "F__LTPixel" : "F__LTVertex", pixel ? "ps_5_0" : "vs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS, 0, code.put(), errors.put());
    if (errors) std::puts(static_cast<const char*>(errors->GetBufferPointer()));
    check_hresult(hr);
    return code;
}

static double difference(const Samples& a, const Samples& b) {
    double sum = 0;
    for (size_t i = 0; i < a.size(); ++i) sum += std::abs(a[i] - b[i]);
    return sum / a.size();
}

static void test(ID3D11Device* gpu, ID3D11DeviceContext* ctx, int mode) {
    auto v = compile(shaders[mode], false), p = compile(shaders[mode], true);
    com_ptr<ID3D11VertexShader> vs;
    com_ptr<ID3D11PixelShader> ps;
    check_hresult(gpu->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, vs.put()));
    check_hresult(gpu->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, ps.put()));
    ctx->VSSetShader(vs.get(), nullptr, 0);
    ctx->PSSetShader(ps.get(), nullptr, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D11_VIEWPORT viewport{0, 0, W, H, 0, 1};
    ctx->RSSetViewports(1, &viewport);
    // ReShade disables backface culling for its fullscreen triangle.
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    com_ptr<ID3D11RasterizerState> state;
    check_hresult(gpu->CreateRasterizerState(&raster, state.put()));
    ctx->RSSetState(state.get());

    // Flat luminance staircase above a color pattern, with varying alpha.
    // scRGB and PQ rows encode 10, 200, 500, 1000 nits respectively.
    static constexpr float values[][4] = {
        { .08f, .3f, .55f, .85f }, { .125f, 2.5f, 6.25f, 12.5f },
        { .299699f, .579133f, .676585f, .751827f }
    };
    std::vector<Pixel> input(W*H);
    for (UINT y=0; y<H; ++y) for (UINT x=0; x<W; ++x) {
        const float value = values[mode][x * 4 / W];
        auto& c = input[y*W+x];
        c = {value, value, value, (y % 4) * .25f};
        if (y >= H/2) c[(x/16)%3] *= .5f;
    }

    // FP32 avoids masking non-finite/out-of-range values through UNORM clamping.
    com_ptr<ID3D11Texture2D> in, out, read;
    D3D11_TEXTURE2D_DESC desc{W,H,1,1,DXGI_FORMAT_R32G32B32A32_FLOAT,{1,0},
        D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
    D3D11_SUBRESOURCE_DATA data{input.data(), W*sizeof(Pixel), 0};
    check_hresult(gpu->CreateTexture2D(&desc, &data, in.put()));
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    check_hresult(gpu->CreateTexture2D(&desc, nullptr, out.put()));
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check_hresult(gpu->CreateTexture2D(&desc, nullptr, read.put()));
    com_ptr<ID3D11ShaderResourceView> srv;
    com_ptr<ID3D11RenderTargetView> rtv;
    com_ptr<ID3D11SamplerState> sampler;
    com_ptr<ID3D11Buffer> globals;
    D3D11_BUFFER_DESC cb{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SAMPLER_DESC ss{};
    ss.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    ss.AddressU = ss.AddressV = ss.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    ss.ComparisonFunc = D3D11_COMPARISON_NEVER;
    ss.MaxAnisotropy = 1;
    check_hresult(gpu->CreateShaderResourceView(in.get(), nullptr, srv.put()));
    check_hresult(gpu->CreateRenderTargetView(out.get(), nullptr, rtv.put()));
    check_hresult(gpu->CreateBuffer(&cb, nullptr, globals.put()));
    check_hresult(gpu->CreateSamplerState(&ss, sampler.put()));
    auto screen = rtv.get(); auto frame = srv.get();
    auto constants = globals.get(); auto filter = sampler.get();
    ctx->OMSetRenderTargets(1, &screen, nullptr);
    ctx->PSSetShaderResources(0, 1, &frame);
    ctx->PSSetConstantBuffers(0, 1, &constants);
    ctx->PSSetSamplers(0, 1, &filter);

    Samples original;
    for (UINT y=0; y<H; y+=7) for (UINT x=0; x<W; x+=7)
        original.push_back(input[y*W+x][1]);
    std::array<Samples,5> presets;
    for (int i=0; i<=5; ++i) {
        struct { int preset; float ms; int pad[2]; } cfg{i==5 ? 4 : i, i==5 ? 1500.f : 0.f, {}};
        ctx->UpdateSubresource(constants, 0, nullptr, &cfg, 0, 0);
        const float clear[4]={-100,-100,-100,-100};
        ctx->ClearRenderTargetView(screen, clear);
        ctx->Draw(3,0);
        ctx->CopyResource(read.get(), out.get());
        D3D11_MAPPED_SUBRESOURCE map{};
        check_hresult(ctx->Map(read.get(), 0, D3D11_MAP_READ, 0, &map));
        Samples result;
        double mean[4]={};
        bool valid=true;
        for (UINT y=0; y<H; ++y) {
            auto row = reinterpret_cast<const Pixel*>(static_cast<const char*>(map.pData)+y*map.RowPitch);
            for (UINT x=0; x<W; ++x) {
                const auto& c = row[x];
                if (std::abs(c[3]-input[y*W+x][3])>.001f || !std::isfinite(c[3])) valid=false;
                for (int k=0; k<3; ++k)
                    if (!std::isfinite(c[k]) || (mode!=1 && (c[k]<0 || c[k]>1.001f))) valid=false;
                if (y<H/2) mean[x*4/W]+=c[1]/double(W/4 * (H/2));
                if (x%7==0 && y%7==0) result.push_back(c[1]);
            }
        }
        ctx->Unmap(read.get(), 0);
        double delta = difference(result,original);
        for (int j=0; j<i; ++j) delta = (std::min)(delta,difference(result,presets[j]));
        if (i<5) presets[i]=result;
        valid = valid && delta>.0001 && mean[0]<mean[1] && mean[1]<mean[2] && mean[2]<mean[3] &&
            (mode!=1 || mean[3]>8) && (mode!=2 || mean[3]>.69);
        std::printf("%s space=%d preset=%d time=%.0f minDiff=%.6f peak=%.4f\n",
            valid?"PASS":"FAIL",mode+1,cfg.preset,cfg.ms,delta,mean[3]);
        if (!valid) throw std::runtime_error("Incorrect shader readback");
    }
    ctx->ClearState();
}

int main() try {
    com_ptr<IDXGIFactory1> factory;
    check_hresult(CreateDXGIFactory1(__uuidof(IDXGIFactory1),factory.put_void()));
    for (UINT i=0;;++i) {
        com_ptr<IDXGIAdapter1> adapter;
        check_hresult(factory->EnumAdapters1(i, adapter.put()));
        DXGI_ADAPTER_DESC1 desc{};
        check_hresult(adapter->GetDesc1(&desc));
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        com_ptr<ID3D11Device> gpu;
        com_ptr<ID3D11DeviceContext> ctx;
        constexpr D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(D3D11CreateDevice(adapter.get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&level,1,
            D3D11_SDK_VERSION,gpu.put(),nullptr,ctx.put()))) continue;
        std::printf("Adapter: %s\n",winrt::to_string(desc.Description).c_str());
        for (int mode=0; mode<3; ++mode) test(gpu.get(),ctx.get(),mode);
        return 0;
    }
} catch (const winrt::hresult_error& e) {
    std::fprintf(stderr,"D3D error: %s\n",winrt::to_string(e.message()).c_str());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
