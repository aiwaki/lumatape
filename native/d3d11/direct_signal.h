#pragma once
#include "lumatape_d3d11.h"
#include "signal.h"
#include "../direct_frame.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>

namespace lt {
using Microsoft::WRL::ComPtr;
static_assert(sizeof(void*) == 8);

inline HRESULT compile(LT11Color color, bool vertex, ID3DBlob** code) {
    const char* spaces[] = {"1", "2", "3"};
    const D3D_SHADER_MACRO flags[] = {{"BUFFER_COLOR_SPACE", spaces[color]}, {nullptr,nullptr}};
    ComPtr<ID3DBlob> errors;
    HRESULT hr = D3DCompile(signalHLSL, sizeof(signalHLSL)-1, "LumaTape.signal.hlsl",
          flags, nullptr, vertex ? "LTVertex" : "LTPixel", vertex ? "vs_5_0" : "ps_5_0",
          D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, &errors);
    if (FAILED(hr) && errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    return hr;
}

inline bool supported(DXGI_FORMAT format, LT11Color color) {
    switch (color) {
        case LT11_SDR:
            return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                   format == DXGI_FORMAT_B8G8R8X8_UNORM || format == DXGI_FORMAT_R10G10B10A2_UNORM;
        case LT11_SCRGB: return format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        case LT11_HDR10: return format == DXGI_FORMAT_R10G10B10A2_UNORM;
        default: return false;
    }
}
}
