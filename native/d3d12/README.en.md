# LumaTape for Direct3D 12

[Русский](README.md) · English

Games with access to their own render loop can apply the effect just before
presentation. The game records commands on its Direct3D 12 list. This path
does not use Windows Graphics Capture.

## Integration

Add `native/d3d12` with `add_subdirectory` and link to `lumatape_d3d12`
(Windows x64, C++17, MSVC, /MT). Keep the adjacent `native/d3d11` folder for
shared types, HLSL and controller code. The [test scene](../../scripts/d3d12-testcard/main.cpp)
includes a complete example with resize handling.

1. Call `LT12Create(device, &fx)` once per window and DXGI swap chain.
   Make all calls on one render thread.
2. End the game's render pass and transition the current back buffer to
   `PRESENT`. Call `LT12RenderAuto(fx, chain, list, seconds)` at the end of
   an open `DIRECT` list. The effect makes one GPU copy, returns the buffer
   to `PRESENT` and changes resource bindings and pipeline state. Rebind
   state before any further drawing.
3. Close and submit the list once on the same queue, in frame order.
   Call `LT12Presented(fx, chain, hr)` with the result of the corresponding
   `Present`, or a failure code if submission failed. Skip both calls for
   `DXGI_PRESENT_TEST`. A render result of `S_FALSE` leaves the image
   unchanged. The game can still present its frame if effect setup fails.
4. Before `ResizeBuffers`, wait for all GPU work to finish, call
   `LT12Reset(fx)` and release the game's buffer references. On shutdown
   wait for GPU completion and call `LT12Destroy(fx)` before destroying the window.

For standalone rendering use `LT12Render` with `LT11Settings`. These types are
shared with [Direct3D 11](../d3d11/README.en.md). The game must specify its
actual color space. SDR is the default. Use RGBA16F for scRGB and RGB10A2
with PQ for HDR10. SDR tests do not verify HDR output.

## Limits

Use one single-node device, one DIRECT queue, full-frame updates and a
single-sample back buffer. Protected and stereo buffers are unsupported.
In-game mode supports five presets, three screen shapes, 4:3, cropping and
stretching over protocol v2. If a buffer is incompatible, LumaTape waits
for a replacement. Window capture requires an explicit selection.

The `d3d12-fullscreen` status reflects the DXGI `GetFullscreenState` result.
[Direct3D 12 does not support exclusive fullscreen](https://learn.microsoft.com/en-us/windows/win32/direct3d12/swap-chains).

Build `lumatape_d3d12_testcard` with `BUILD_TESTING=ON`. Run `--smoke` to
check pixels and resizing. Use `--controlled --fallback --seconds 10` to test
buffer rejection and recovery after a reset without starting window capture.
See [physical display testing](../../docs/WINDOWS_VALIDATION.en.md).
