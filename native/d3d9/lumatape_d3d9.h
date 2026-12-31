#pragma once
#include <d3d9.h>

// One instance per device on its render thread. Destroy before Reset,
// ResetEx or device release, then recreate after a successful reset.
struct LT9Effect;
HRESULT LT9Create(IDirect3DDevice9* device, LT9Effect** out);
void LT9Destroy(LT9Effect* effect);

// Render inside the host's active BeginScene, once before the corresponding
// EndScene and Present. SDR, SM3, preset 0..4 in the same order as LT11Preset.
// stillActive is optional and must not change device state or throw.
// S_OK means submitted, S_FALSE means cancelled. Always present the game.
HRESULT LT9Render(LT9Effect* effect, IDirect3DSwapChain9* chain, unsigned preset,
                  bool rounded, float seconds, bool (*stillActive)(void*) = nullptr,
                  void* context = nullptr);

// For the add-on only. The command byte contains the preset and geometry.
namespace lt {
HRESULT render9Command(LT9Effect* effect, IDirect3DSwapChain9* chain, unsigned flags,
                       float seconds, bool (*stillActive)(void*), void* context);
}
