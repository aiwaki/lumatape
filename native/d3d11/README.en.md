# LumaTape for Direct3D 11 games

[Русский](README.md) · English

A game calls LumaTape after drawing the frame, just before `Present`. The
effect runs on the game's own back buffer. Integrating this library requires
access to the game's render loop. Ordinary window capture works without it.

## Integration

In your CMake project, add `native/d3d11` with `add_subdirectory` and link
your game to `lumatape_d3d11`. This static library targets Windows x64, C++17
and MSVC with `/MT` (`/MTd` for Debug). The target exposes
[`lumatape_d3d11.h`](lumatape_d3d11.h). CMake embeds the HLSL in the library.

Create one `LT11Effect` per window and swap chain. Make every call on the same
render thread, including destruction. This example uses SDR and lets the
LumaTape desktop app control the effect.

```cpp
#include "lumatape_d3d11.h"

LT11Effect* fx = nullptr;

HRESULT onDeviceCreated(ID3D11Device* device) {
    return LT11Create(device, &fx);
}

HRESULT presentFrame(IDXGISwapChain* chain, UINT syncInterval, UINT flags, float seconds) {
    if (!fx || (flags & DXGI_PRESENT_TEST))
        return chain->Present(syncInterval, flags);

    HRESULT effect = LT11RenderAuto(fx, chain, seconds);
    if (FAILED(effect)) OutputDebugStringW(L"LumaTape render failed");
    HRESULT shown = chain->Present(syncInterval, flags);
    LT11Presented(fx, chain, shown);
    return shown;
}

void onDeviceShutdown() {
    LT11Destroy(fx);
    fx = nullptr;
}
```

- `S_OK` means the effect processed the frame. `S_FALSE` leaves it unchanged,
  for example when the game loses focus or receives no command. Log the
  `HRESULT` on failure. Always call `Present` and pass its result to
  `LT11Presented` with the same swap chain, even on failure.
- For standalone use, replace `LT11RenderAuto` with
  `LT11Render(fx, chain, &settings)` and omit `LT11Presented`.
  `LT11Settings{}` selects VHS Tape on a flat screen. Update `seconds`
  each frame to animate the effect.
- Release the game's back-buffer references before `ResizeBuffers`.
  You can keep the effect across a resize. Call `onDeviceShutdown` before destroying the window. Recreate the effect if the device changes.

## Limits

The library needs D3D11 feature level 11.0 or above and a deferred context.
Devices created with `D3D11_CREATE_DEVICE_SINGLETHREADED` are unsupported.
Use an unprotected 2D back buffer with a single mip level, one array slice
and `D3D11_BIND_RENDER_TARGET`. Resolve MSAA before applying the effect.

Pass the actual encoding in `settings.color` or the fourth argument of
`LT11RenderAuto`. A 10-bit buffer can hold either SDR or HDR.

| Encoding | DXGI format without the `DXGI_FORMAT_` prefix |
|---|---|
| `LT11_SDR` | `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM`, `B8G8R8X8_UNORM`, `R10G10B10A2_UNORM` |
| `LT11_SCRGB` | `R16G16B16A16_FLOAT` |
| `LT11_HDR10` (PQ) | `R10G10B10A2_UNORM` |

Reference white (`whiteNits`) defaults to 203 nits. The game controls the
output color space and fullscreen mode. Desktop control requires the game
window in focus, In-game mode and a built-in preset at 100%. Protocol v2
supports all three screen shapes, including Curved CRT, 4:3, cropping and
stretching. The Windows cursor keeps its window coordinates. Custom shaders
require explicit Windows capture.

## Build and test

Use Visual Studio 2022, the Windows SDK and CMake 3.24 or newer. Run the
commands from the repository root on Windows.

```powershell
cmake -S . -B build/d3d11 -G "Visual Studio 17 2022" -A x64 -DLUMATAPE_BUILD_CAPTURE=OFF -DBUILD_TESTING=ON
cmake --build build/d3d11 --config Release --target lumatape_d3d11_testcard
ctest --test-dir build/d3d11 -C Release -R d3d11_windowed_smoke --output-on-failure
```

The ZIP includes the compiled [test card](../../scripts/d3d11-testcard/main.cpp)
at `tools\lumatape_d3d11_testcard.exe`. Use the repository sources to integrate
the library into a game. Run these commands from the extracted directory.

```powershell
.\tools\lumatape_d3d11_testcard.exe --smoke
.\tools\lumatape_d3d11_testcard.exe --controlled --seconds 45
.\tools\lumatape_d3d11_testcard.exe --exclusive
```

`--smoke` checks all five presets, output pixels, render state, invalid
parameters and resizing. The scRGB and HDR10 checks run offscreen. For
`--controlled`, start LumaTape and focus the test card. At least one frame
must display the effect.

The `--exclusive` flag requests [DXGI fullscreen](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-setfullscreenstate).
You can combine it with `--controlled`. The test checks DXGI state before and
after presentation and returns to windowed mode on Esc or after 15 seconds.
Exit code `77` means the check was unavailable. The `d3d11-fullscreen` status
reflects the result of `GetFullscreenState`. With [Windows fullscreen optimizations](https://devblogs.microsoft.com/directx/demystifying-full-screen-optimizations/)
a game can fill the screen without exclusive control of the display.
