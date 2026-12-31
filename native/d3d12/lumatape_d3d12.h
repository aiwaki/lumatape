#pragma once
#include <d3d12.h>
#include <dxgi1_4.h>
#include "lumatape_d3d11.h" // Shared presets, color spaces and settings.

struct LT12Effect;
// One per swap chain. All calls on its render thread. The app owns the queue,
// command list and fences. Wait for GPU completion before reset or destruction.
HRESULT LT12Create(ID3D12Device* device, LT12Effect** out);
void LT12Reset(LT12Effect* fx); // Before ResizeBuffers or changing the chain.
void LT12Destroy(LT12Effect* fx);

// Append to an open DIRECT list after the final transition to PRESENT, outside
// render passes. Submit in frame order on the same graphics queue. Leaves the
// buffer in PRESENT, changes command list bindings. Do not retain/replay lists.
// S_FALSE means bypass. On error the caller can still present the original.
HRESULT LT12Render(LT12Effect* fx, IDXGISwapChain3* chain, ID3D12GraphicsCommandList* list,
                   const LT11Settings* settings);
HRESULT LT12RenderAuto(LT12Effect* fx, IDXGISwapChain3* chain, ID3D12GraphicsCommandList* list,
                       float seconds, LT11Color color=LT11_SDR, float whiteNits=203);
// Report the corresponding non-test Present, or a failure if submission failed.
void LT12Presented(LT12Effect* fx, IDXGISwapChain3* chain, HRESULT presentResult);
