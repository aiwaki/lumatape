#pragma once
#include <d3d11.h>

// One instance per window/swap chain. Create, use and destroy it on the
// owning render thread. Destroy before the HWND, never during a render.
// Neither the swap chain nor any of its buffers is retained between calls.
struct LT11Effect;
enum LT11Preset : int { LT11_SUBTLE_CRT, LT11_CRT_CLASSIC, LT11_SOFT_TV, LT11_VHS_LIGHT, LT11_VHS_TAPE };
enum LT11Color : int { LT11_SDR, LT11_SCRGB, LT11_HDR10 };
struct LT11Settings {
    LT11Preset preset = LT11_VHS_TAPE;
    float seconds = 0; // Finite, nonnegative animation clock
    bool rounded = false;
    LT11Color color = LT11_SDR; // Use the game's actual encoding. RGB10 can be SDR or PQ.
    float whiteNits = 203; // 1..10000
};

HRESULT LT11Create(ID3D11Device* device, LT11Effect** out);
void LT11Destroy(LT11Effect* fx);

// Call once after drawing the frame, immediately before Present. Always
// present the game's frame, even on error or S_FALSE (bypass).
HRESULT LT11Render(LT11Effect* fx, IDXGISwapChain* chain, const LT11Settings* settings);
// Plug-in hosts may revoke the frame while resources or shaders are being prepared.
HRESULT LT11RenderChecked(LT11Effect* fx, IDXGISwapChain* chain, const LT11Settings* settings,
                          bool (*stillActive)(void*), void* context);
HRESULT LT11RenderAuto(LT11Effect* fx, IDXGISwapChain* chain, float seconds,
                       LT11Color color = LT11_SDR, float whiteNits = 203);
// Pass the result of the corresponding non-test Present, even when it fails.
void LT11Presented(LT11Effect* fx, IDXGISwapChain* chain, HRESULT presentResult);

// For the add-on only. Keep the public settings layout stable.
namespace lt {
HRESULT render11Command(LT11Effect* fx, IDXGISwapChain* chain, unsigned flags,
                        float seconds, LT11Color color, bool (*stillActive)(void*), void* context);
}
