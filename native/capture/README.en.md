# LumaTape Windows capture bridge

[Русский](README.md) · English

`lumatape_capture.dll` is an optional x64 C++/WinRT bridge. The host uses Go/OpenGL
3.3. Build it through the root CMake project with Visual Studio 2022 C++ desktop
tools and Windows SDK **10.0.26100 or newer**, using C++20. Windows 10 version 2004, build
19041, is the minimum runtime because captured-cursor suppression first appears
there. The static MSVC runtime avoids a separate redistributable DLL dependency.

## Capture and GPU transfer

The bridge captures a top-level window in SDR or HDR. GPU transfer requires
`WGL_NV_DX_interop` and `WGL_NV_DX_interop2`. The bridge tests registration,
locking and dimensions using the actual texture format. HDR also requires a
separate FP16 render target. In Automatic mode the engine can retry with CPU
transfer when the driver cannot share these textures.
For SDR this includes drivers that advertise both WGL extensions but reject
opening the device or registering the test texture on every working adapter.
Failures during allocation, locking or cleanup do not qualify for that retry.

WGC copies the client crop into a private GPU texture. HDR adds a second
GPU copy from the render target to the DXGI back buffer.
WGL lock/unlock transfers ownership and synchronizes GPU access; therefore a
lock can wait for the GPU even though `TryGetNextFrame` never waits for a frame.
The frame pool has two buffers and each host acquire drains at most two frames,
discarding the older one. No additional frame queue, rendering thread or
DispatcherQueue is created by this library. The WGC internal worker uses the
multithread-protected D3D immediate context.

## CPU transfer

`vhs_capture_open_ex` selects the transfer method explicitly without changing ABI
version 1 or the 56-byte frame. Transfer `0` is the default GPU path (also used
by the original `vhs_capture_open`); transfer `1` is **Compatibility (CPU)**.
Only the host can select a fallback. Compatibility captures the selected HWND
through WGC, but copies its client crop into a `D3D11_USAGE_STAGING` texture,
maps it for CPU reading and uploads the pixels to OpenGL. SDR uses BGRA8 and
GL RGBA8. HDR uses RGBA16F throughout and adds a GL readback and CPU transfer
to DXGI. The `cpu_transfer_100ns` metric covers input only. Output costs count
toward Release and Present.

Compatibility retains at most one WGC frame while a staging copy is pending.
`Map(READ, DO_NOT_WAIT)` is tried once per acquire stage and does not wait for a
busy GPU; a still-busy copy returns no frame or reuses the prior uploaded frame.
The WGC frame stays checked out until the copy is ready. Row pitch is respected
with `GL_UNPACK_ROW_LENGTH`; unpack/PBO and texture bindings are restored after
the upload. The upload call itself can wait inside the driver. The host paces
frames to the display refresh rate and measures transfer time separately.

Each acquire uploads at most one compatibility image. When its entry Map
completes a previous copy, the next copy may be submitted, but its Map/upload
waits for the next acquire. This avoids uploading two full images into the same
GL texture before either has been presented. It is a transfer-work bound, not a
claim that the virtual driver always meets the host's frame-age deadline.

The additional `vhs_capture_get_stats` export takes a 40-byte `VhsCaptureStats`.
For the most recent uploaded compatibility frame it reports readback wait
(copy submission to successful Map, including polling/scheduling), upload-call
wall time, successful Map-through-Unmap wall time, and client pixel bytes.
These are not GPU timings or CPU profiler samples. GPU mode and startup report
zero transfer metrics. The acquire/release pairing remains required in both
modes; compatibility uses a logical ownership guard instead of an NV lock.

## Telemetry

Before starting Full capture, the bridge requests a 1 ms minimum update
interval when Windows supports `GraphicsCaptureSession.MinUpdateInterval`.
This lets WGC deliver frames more often than its default interval allows.
The source, compositor and display pacing still determine actual frame rates.
For a control run, launch the engine with `LUMATAPE_WGC_INTERVAL=system` to
keep the system setting. This applies to both GPU and CPU transfer.

The optional `vhs_capture_interval_us` export returns the session's pre-start
readback in whole microseconds, including zero. A value of `-1` means no data
is available. A value of `-2` means Windows rejected
the interval request. Capture startup continues in either case.

The optional `vhs_capture_get_telemetry_v1` export accepts the separate 136-byte
`VhsCaptureTelemetryV1`; the existing ABI version, frame and stats layouts do
not change. It describes the most recent **Acquire call**, including a call
that returned no usable frame or an error. CPU phases distinguish the Map
call, GL state preparation, upload, GL state restoration/error check, Unmap,
source-frame close, copy submission and Flush. Phase wall times are summed
within an acquire and reset on the next call. `uploads_this_acquire` and the
cumulative `uploads_total` make redundant transfers observable. The acquire
sequence is cumulative; source serial counts successfully uploaded frames.
`incoming_age_100ns` is the dequeued WGC frame's age before readback (-1 when
none was dequeued). `source_idle_100ns` measures time since the latest WGC
dequeue (-1 before any frame), while `pending_age_100ns` measures the currently
pending readback's age. These distinguish upstream inactivity from a pending
copy, but do not prove why a source stopped producing content. GPU mode also tracks incoming
age, source idle time, copy submission, Flush and frame close. CPU phases
remain zero or unavailable. Hosts
must treat a missing optional export as unavailable diagnostics for old DLLs.

## ABI and resource ownership

The host must use per-monitor DPI awareness and keep every bridge call on its
initial rendering thread with the original WGL context current. Close capture
before destroying that context. See [capture.h](https://github.com/aiwaki/lumatape/blob/main/native/capture/capture.h) for the C ABI. It is
designed for Go's Windows DLL calls without cgo. The internal `vhs_capture_*`
export names remain stable across the LumaTape rename. The frame struct is 56
bytes; the host sets `struct_size` before acquiring. Successful acquire returns an
owned GL lock, including when reusing the previous frame. Release after drawing.
On an error, stop presenting and close the bridge. Closing a null handle is safe.
Close attempts to stop acquisition and clean every safely releasable resource,
and reports its first error. If GPU unlock/unregister/device-close fails, it
retains those resources and the capture handle; the host must report the error
and exit without unloading the active DLL or destroying its GL context first.
The same rule applies if Open reports an error but returns a non-null handle:
that means partial-initialization cleanup failed. The handle stays alive for a
Close retry; it must not be silently discarded by the language binding.

Before stopping WGC, the engine flushes D3D11 work and releases any frame
awaiting CPU readback. `GraphicsCaptureSession.Close` can block when the game
window closes. A separate MTA thread closes the session and frame pool while
the owner handles synchronous window messages for up to 1.5 seconds. On timeout,
Close reports an error. A retry polls the same thread. If cleanup is still
pending, the engine retains the DLL and capture objects until process exit.
The bridge blocks nested calls on the same handle. Once shutdown starts,
only a Close retry may access that handle.

## Geometry, color and source state

Textures are client-area crops in physical pixels. WGC's captured extent must
match either the current client area or DWM's extended frame bounds; arbitrary
offsets are never guessed. During resize/DPI transitions mismatched frames are
dropped and the pool is recreated. Persistent unresolvable geometry becomes an
explicit error. Texture row `v=0` is the image's **top** row. In SDR, sampling returns
normal RGBA channels from BGRA storage. Values are sRGB-encoded UNORM, not an
sRGB GL texture; the shader must explicitly decode for linear-light processing
and encode on output. Alpha should not mix Full output with the original game.

`timestamp_100ns` is the compositor's QPC timestamp; `age_100ns` compares it with
QPC at acquire completion. It is the age of captured content, not total
input-to-photon latency. `updated` and `serial` distinguish repeated textures.
No performance or compatibility measurements are claimed by this source build.

An empty WGC pool is normal: unchanged content may not produce new frames. The
age of an already accepted texture therefore does not disable the effect by
itself. The optional `vhs_capture_can_reuse_idle` export checks source identity,
D3D11 device health and current geometry. During CPU readback the previous
texture may stay visible only if the incoming WGC frame is newer, matches the
same crop and is less than 100 ms old. WGC timestamps can lead the local QPC
clock in an RDP session. The check tolerates up to 40 ms of lead and starts the
100 ms budget at the earlier of the WGC timestamp and the local submission time.
Polling does not restart this interval.
The host reuses only a `serial` previously accepted fresh in the same session. Older
DLLs without this export retain the age limit for every frame.

A newly received frame older than 500 ms is hidden. Automatic recovery needs
three distinct fresh frames spanning at least 100 ms, with frame ages and gaps
no greater than 250 ms. Another stall within 10 seconds of recovery leaves the
effect paused until an explicit off/on or source, backend or geometry change.
Focus loss, source closure, API failure and device loss still hide the surface.
An empty pool and healthy device cannot prove that WGC has not silently stalled:
the API provides no separate signal to distinguish that condition from static
content. This limitation remains.

Captured cursors are explicitly disabled and read back. The capture bridge does not
hide the system cursor. The OS capture border is left under system control.
Current-process windows are rejected. Closing/reusing a source HWND is detected
with the WGC Closed event and original PID/thread identity. Minimized/hidden
sources do not produce a usable texture. The bridge checks the active color mode
of each display the client area intersects. Windows can use Advanced Color for SDR
with automatic color management. On older Windows versions the bridge checks the
matching DXGI output if the result is ambiguous. Unknown modes stop capture.
LumaTape leaves Windows display settings unchanged.

## Full HDR

`vhs_capture_open_color` sets `white_milli` to zero for SDR. If any display uses
HDR, the value gives SDR white in thousandths of 80 nits for the HDR display with
the largest overlap. It defaults to 1000 if Windows cannot report the level.
Legacy entry points support SDR only. A change to mode or white level makes
`acquire` return 2 without a lock. Hide the overlay, close the session and reopen.
Checks run on geometry changes and once a second.

After acquiring scRGB, call `vhs_capture_begin_hdr`, render with the top row at
y=0, call `vhs_capture_release`, then validate frame freshness.
`vhs_capture_present_hdr` submits linear scRGB to DirectComposition via DXGI on
the same overlay window. RGB values outside 0…1 survive the transport.

With `BUILD_TESTING=ON`, run `lumatape_capture_hdr_smoke.exe` from the build
directory on a Windows desktop. It exercises CPU and GPU FP16 presentation,
resize and reopen on a hidden window. Brightness still requires a
[physical HDR display](../../docs/WINDOWS_VALIDATION.en.md).

## Validation and recorded results

### Cross-builds

The complete root CMake Release project was cross-compiled and linked on the
macOS development machine with clang-cl/LLD 22.1.8, target
`x86_64-pc-windows-msvc`, Microsoft's SDK 10.0.26100.4654 and MSVC 14.44
CRT/STL, using C++20, `/EHsc`, `/MT`, `/permissive-` and `/W4` for the bridge.
All 27 build steps completed with zero compiler/linker diagnostics, producing
AMD64 PE `lumatape_capture.dll`, pinned GLFW 3.4 `glfw3.dll` and
`lumatape_capture_abi_smoke.exe`.
PE inspection confirms the original five C ABI exports and no separate MSVC runtime DLL
imports. Logs, exact commands, COFF objects, PE inspection and SHA256 hashes are
in the local development artifacts `artifacts/native-cross-build`.
This is **not** a Windows execution, native MSVC build or GPU runtime test.
The older SDK19041's bundled C++/WinRT headers failed inside their
coroutine/strict-lookup support; the modern **build SDK** requirement is separate
from the 19041 runtime floor.

The compatibility extension and its expanded ABI smoke were separately
cross-compiled and linked with the same toolchain, four incremental steps with
zero diagnostics. That DLL build has seven exports (the five original functions plus
`open_ex` and `get_stats`). Logs, source hashes and PE inspection for this
extension are in `artifacts/full-validation/native`; runtime evidence is kept
separately in the validation document.

### ABI and Windows validation

With `BUILD_TESTING=ON`, `ctest --test-dir build/native -C Release` runs
`capture_abi_smoke` on Windows: DLL loading/exports, frame field offsets, null
close idempotence, failed-open cleanup and bounded error buffers. It creates no
window or GPU device and cannot establish capture, color or gameplay support.
This cross-build compiled and linked the EXE without executing it. Separate
Windows/VM results are recorded in [Windows validation](../../docs/WINDOWS_VALIDATION.en.md).
The C++ bridge needs Windows CI and build checks, plus real hardware tests:
BGRA/color/orientation, hybrid adapters, bounded frame age, resize/DPI, capture
failure, Alt+Tab, source close, cursor, and repeated open/close. Devices without
the required interop must produce the explicit availability error. Verify the
driver behavior before treating Full mode as qualified for gameplay.

## API references

- [Windows Graphics Capture and frame ownership](https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture)
- [CreateForWindow](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nf-windows-graphics-capture-interop-igraphicscaptureiteminterop-createforwindow)
- [CreateFreeThreaded](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframepool.createfreethreaded)
- [IsCursorCaptureEnabled and minimum Windows build](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.graphicscapturesession.iscursorcaptureenabled)
- [Compositor QPC timestamp](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframe.systemrelativetime)
- [D3D11 immediate-context thread protection](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_4/nn-d3d11_4-id3d11multithread)
- [WGL_NV_DX_interop2 resource rules](https://registry.khronos.org/OpenGL/extensions/NV/WGL_NV_DX_interop2.txt)
- [WGL_NV_DX_interop ownership and synchronization](https://registry.khronos.org/OpenGL/extensions/NV/WGL_NV_DX_interop.txt)
- [Advanced Color and HDR considerations](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/high-dynamic-range)
- [D3D11 staging resource usage](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_usage)
- [Map and DXGI_ERROR_WAS_STILL_DRAWING](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-map)
- [Nonblocking Map flag](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_map_flag)
- [OpenGL upload and PBO pointer semantics](https://registry.khronos.org/OpenGL-Refpages/gl4/html/glTexSubImage2D.xhtml)
- [OpenGL unpack row length and alignment](https://registry.khronos.org/OpenGL-Refpages/gl4/html/glPixelStore.xhtml)
