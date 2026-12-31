#include "lumatape_d3d12.h"
#include "direct_host.h"
#include "direct_signal.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <new>

using Microsoft::WRL::ComPtr;
#define LT_TRY(expr) do { HRESULT result_ = (expr); if (FAILED(result_)) return result_; } while (false)

namespace {
D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                  D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return b;
}

// Single queue, recorded in submission order. Immutable SRV and a single
// scratch image are shared across frames. No CPU readback or per-frame fences.
struct Output {
    ComPtr<ID3D12Resource> image;
    ComPtr<ID3D12DescriptorHeap> srv, rtv;
    ComPtr<ID3D12PipelineState> pipelines[3];
    IDXGISwapChain3* owner = nullptr;
    D3D12_RESOURCE_DESC size{};

    HRESULT prepare(ID3D12Device* device, IDXGISwapChain3* chain, const D3D12_RESOURCE_DESC& d) {
        if (owner) {
            // Callers must explicitly drain the queue and reset on resize. Never
            // replace resources which a previous command list may still read.
            if (owner!=chain || size.Width!=d.Width || size.Height!=d.Height || size.Format!=d.Format)
                return DXGI_ERROR_INVALID_CALL;
            return S_OK;
        }
        auto texture = d;
        texture.Flags = D3D12_RESOURCE_FLAG_NONE;
        texture.Alignment = 0;
        texture.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        LT_TRY(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&texture,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(image.ReleaseAndGetAddressOf())));
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        desc.NumDescriptors = 1;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        LT_TRY(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(srv.ReleaseAndGetAddressOf())));
        device->CreateShaderResourceView(image.Get(),nullptr,srv->GetCPUDescriptorHandleForHeapStart());
        desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        LT_TRY(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(rtv.ReleaseAndGetAddressOf())));
        size = d;
        owner = chain;
        return S_OK;
    }
};
}

struct LT12Effect {
    lt::Host host{lt::d3d12};
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3DBlob> vs, ps[3];
    Output output;

    HRESULT setup() {
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable = {1,&range};
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants = {0,0,sizeof(lt::Frame)/4};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxAnisotropy = 1;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC layout{2,params,1,&sampler,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> signature;
        LT_TRY(D3D12SerializeRootSignature(&layout,D3D_ROOT_SIGNATURE_VERSION_1,&signature,nullptr));
        LT_TRY(device->CreateRootSignature(0,signature->GetBufferPointer(),signature->GetBufferSize(),IID_PPV_ARGS(&root)));
        LT_TRY(lt::compile(LT11_SDR,true,&vs));
        return lt::compile(LT11_SDR,false,&ps[LT11_SDR]);
    }

    HRESULT pipeline(LT11Color color) {
        if (output.pipelines[color]) return S_OK;
        if (!ps[color]) LT_TRY(lt::compile(color,false,&ps[color]));
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root.Get();
        p.VS = {vs->GetBufferPointer(),vs->GetBufferSize()};
        p.PS = {ps[color]->GetBufferPointer(),ps[color]->GetBufferSize()};
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.NumRenderTargets = 1;
        p.RTVFormats[0] = output.size.Format;
        p.SampleMask = UINT_MAX;
        p.SampleDesc.Count = 1;
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable = TRUE;
        auto& rt = p.BlendState.RenderTarget[0];
        rt.SrcBlend = rt.SrcBlendAlpha = D3D12_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D12_BLEND_ZERO;
        rt.BlendOp = rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        rt.LogicOp = D3D12_LOGIC_OP_NOOP;
        rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        return device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&output.pipelines[color]));
    }
};

HRESULT LT12Create(ID3D12Device* device, LT12Effect** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!device) return E_POINTER;
    if (device->GetNodeCount()!=1) return DXGI_ERROR_UNSUPPORTED;
    std::unique_ptr<LT12Effect> fx(new(std::nothrow) LT12Effect);
    if (!fx) return E_OUTOFMEMORY;
    fx->device = device;
    LT_TRY(fx->setup());
    *out = fx.release();
    return S_OK;
}

void LT12Destroy(LT12Effect* fx) { delete fx; }

void LT12Reset(LT12Effect* fx) {
    if (!fx || fx->host.thread!=GetCurrentThreadId()) return;
    fx->host.detach();
    fx->output = Output{};
}

static HRESULT record(LT12Effect* fx, IDXGISwapChain3* chain, ID3D12GraphicsCommandList* list,
                      const LT11Settings& s, uintptr_t ticket) {
    if (!fx || !chain || !list) return E_POINTER;
    if (fx->host.thread!=GetCurrentThreadId()) return RPC_E_WRONG_THREAD;
    if (unsigned(s.preset)>LT11_VHS_TAPE || unsigned(s.color)>LT11_HDR10 ||
        !std::isfinite(s.seconds) || s.seconds<0 || !std::isfinite(s.whiteNits) ||
        s.whiteNits<1 || s.whiteNits>10000 || list->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT)
        return E_INVALIDARG;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    LT_TRY(chain->GetDesc1(&desc));
    if (desc.Flags & (DXGI_SWAP_CHAIN_FLAG_HW_PROTECTED | DXGI_SWAP_CHAIN_FLAG_RESTRICTED_CONTENT |
                      DXGI_SWAP_CHAIN_FLAG_DISPLAY_ONLY)) return E_ACCESSDENIED;
    ComPtr<ID3D12Resource> back;
    LT_TRY(chain->GetBuffer(chain->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&back)));
    ComPtr<ID3D12Device> owner, recorder;
    LT_TRY(back->GetDevice(IID_PPV_ARGS(&owner)));
    LT_TRY(list->GetDevice(IID_PPV_ARGS(&recorder)));
    auto device = fx->device.Get();
    if (owner.Get()!=device || recorder.Get()!=device) return E_INVALIDARG;
    LT_TRY(device->GetDeviceRemovedReason());
    const auto d = back->GetDesc();
    if (!lt::supported(d.Format,s.color) || d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        d.SampleDesc.Count!=1 || d.DepthOrArraySize!=1 || d.MipLevels!=1 ||
        !(d.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) return DXGI_ERROR_UNSUPPORTED;
    auto& out = fx->output;
    LT_TRY(out.prepare(device,chain,d));
    LT_TRY(fx->pipeline(s.color));
    if (ticket && DWORD(fx->host.command())!=DWORD(ticket)) return S_FALSE;

    const auto target = out.rtv->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(back.Get(),nullptr,target);
    const auto src = out.image.Get();
    const auto dst = back.Get();
    const auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const auto write = D3D12_RESOURCE_STATE_RENDER_TARGET;
    const auto present = D3D12_RESOURCE_STATE_PRESENT;
    const auto from = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const auto to = D3D12_RESOURCE_STATE_COPY_DEST;
    auto begin = transition(dst,present,from);
    list->ResourceBarrier(1,&begin);
    list->CopyResource(src,dst);
    const D3D12_RESOURCE_BARRIER draw[] = {transition(dst,from,write),transition(src,to,read)};
    list->ResourceBarrier(2,draw);
    const float w = float(d.Width), h = float(d.Height);
    const D3D12_VIEWPORT viewport{0,0,w,h,0,1};
    const D3D12_RECT rect{0,0,LONG(d.Width),LONG(d.Height)};
    const unsigned flags = ticket ? unsigned(ticket & lt::commandMask)
                                  : (unsigned(s.preset) + 1) | (s.rounded ? lt::roundedCRT : 0u);
    const lt::Frame frame = lt::makeFrame(uint32_t(d.Width), d.Height, flags, s.seconds, s.whiteNits);
    list->SetPipelineState(out.pipelines[s.color].Get());
    list->SetGraphicsRootSignature(fx->root.Get());
    list->SetDescriptorHeaps(1,out.srv.GetAddressOf());
    list->SetGraphicsRootDescriptorTable(0,out.srv->GetGPUDescriptorHandleForHeapStart());
    list->SetGraphicsRoot32BitConstants(1,sizeof(frame)/4,&frame,0);
    list->RSSetViewports(1,&viewport);
    list->RSSetScissorRects(1,&rect);
    list->OMSetRenderTargets(1,&target,FALSE,nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3,1,0,0);
    const D3D12_RESOURCE_BARRIER end[] = {transition(dst,write,present),transition(src,read,to)};
    list->ResourceBarrier(2,end);
    return S_OK;
}

HRESULT LT12Render(LT12Effect* fx, IDXGISwapChain3* chain, ID3D12GraphicsCommandList* list,
                   const LT11Settings* settings) {
    return record(fx,chain,list,settings ? *settings : LT11Settings{},0);
}

HRESULT LT12RenderAuto(LT12Effect* fx, IDXGISwapChain3* chain, ID3D12GraphicsCommandList* list,
                       float seconds, LT11Color color, float whiteNits) {
    if (!fx || !chain || !list) return E_POINTER;
    if (fx->host.thread!=GetCurrentThreadId()) return RPC_E_WRONG_THREAD;
    fx->host.cancel();
    HWND hwnd = nullptr;
    LT_TRY(chain->GetHwnd(&hwnd));
    LT_TRY(fx->host.attach(hwnd));
    const auto command = fx->host.command();
    if (!command) return S_FALSE;
    const LT11Settings s{LT11Preset((command & lt::presetMask)-1),seconds,(command & lt::roundedCRT)!=0,color,whiteNits};
    HRESULT hr = record(fx,chain,list,s,command);
    fx->host.rendered(chain,command,hr);
    return hr;
}

void LT12Presented(LT12Effect* fx, IDXGISwapChain3* chain, HRESULT presentResult) {
    if (fx && fx->host.thread==GetCurrentThreadId()) fx->host.presented(chain,presentResult);
}
