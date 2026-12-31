# LumaTape architecture

[Русский](ARCHITECTURE.md) | [English](ARCHITECTURE.en.md)

By default, LumaTape waits for a foreground game with a module that can
process frames in the game. Users can select Windows Graphics Capture (WGC)
or a lightweight overlay for regular windows. Games continue to receive
native keyboard and mouse input in all three modes.

The target is Windows x64, Windows 10 build 19041 or later and OpenGL 3.3.
Direct processing in OpenGL games through ReShade requires OpenGL 4.3 or later.
Development on macOS does not imply a macOS product.

## Tray, settings and engine

At startup, **Tauri 2** creates the native tray. Settings are created on demand
and load bundled HTML/CSS/JavaScript from `desktop/tray-assets/`. Closing the
window destroys its WebView; there is no localhost server. Rust owns the window,
menu, file dialogs, clipboard access and update coordination. Go/Win32 owns
capture, rendering, configuration, hotkeys and recovery. Retained React/Vite
sources are development history, not the shipped interface.

Settings call only `settings_snapshot` and `settings_action`. Allowed actions
share the tray's handler, lock and state checks; the page has no generic engine
RPC, process or filesystem access. Navigation is restricted to the local Tauri
origin. Closing cancels pending actions; if a display change is being prepared
or awaits confirmation, it performs an emergency off and restores changes. A
failed restoration keeps the window open with an error. Normal closure does not
turn off a running effect.

The host launches only the bundled engine at its fixed resource path and uses
private stdin/stdout JSONL pipes. The engine's hidden `LumaTape.Control` window
handles native messages without creating another tray icon. Requests carry
configuration revision and emergency sequence checks; stale applies cannot
re-enable an effect after emergency off. Requested settings, applied state and
backend capabilities remain separate. A timeout requires reading actual state,
without assuming a rollback.

New Tauri profiles enable `auto_window` and select VHS Tape. Older profiles
without that field default to following the active window unless an effect is
already enabled on a monitor. Explicit `false`, presets and shortcuts survive
migration. CLI defaults are independent.

| Processing | `mode` | `capture.transfer` | `capture.allow_window_capture` |
|---|---|---|---|
| In-game (default) | `full` | `direct` | `false` |
| Windows capture | `full` | `auto` | `true` |
| Window capture · GPU | `full` | `gpu` | `true` |
| Window capture · CPU | `full` | `compatibility` | `true` |
| Lightweight | `overlay` | `gpu` | `false` |

The Tauri profile records consent to capture only when the user explicitly
selects one of the three window capture options. Older Full profiles set to
`auto`, `gpu` or `compatibility` without consent migrate to `direct`.
So does the legacy `overlay` and `auto` combination that waited for a window.
Explicit Lightweight settings stay intact. Migration turns off any active
4:3 adjustment. The engine retains incompatible settings with the effect
turned off. Reading a profile leaves the file untouched.

In `direct` mode, startup, settings checks and rendering skip window capture.
When switching to WGC, the engine checks the capture library and attempts to
open capture for a live visible source if the effect is active. Failed checks
preserve the previous mode. Switching to `direct` closes capture even when
there is no compatible game module.

In `waiting-source`, the engine waits for an eligible foreground window.
The HWND, PID, process creation time and client bounds must remain stable for
300 ms. The engine rechecks them before committing the switch. In `direct`
mode it checks for module registration even if the game gained focus
before it created the graphics device. Alt+Tab can move the effect to
another compatible game. Selecting a window by name pins it. Window size or
display changes owned by LumaTape and pending recovery prevent switching.
Automatic profiles omit the window title on disk.

With Windows capture, automatic selection also includes regular windows.
On startup, automatic capture profiles replace a saved curved screen with
rounded corners. Selecting a curved screen in the menu pins the window.

If the game moves above the overlay, the engine can raise its own surface without
taking focus, at most three times in five seconds. A temporary loss of the
monitor list pauses presentation until Windows enumerates displays again.
After a transient capture failure and successful cleanup, the engine can
retry twice, after one and two seconds. Each attempt rechecks the source.
Turning the effect off cancels any pending retry.

Turn off sends `emergency` with `session_only:true` and pauses automatic
selection until the user turns the effect back on or restarts LumaTape.
With no live source, `resume_auto` resumes waiting. A live source uses `apply`.
The emergency shortcut and `emergency` without the flag disable `auto_window`
in the profile. See the [control protocol](../internal/control/README.en.md)
for command checks.

A second launch opens settings in the existing instance. Quit waits for acknowledged
engine cleanup and process exit. Losing the host pipe also initiates engine
cleanup. Errors remain accessible from the tray. Russian Windows UI language
selects RU; other UI languages select EN. That choice is passed to child engine
and testcard processes without changing stored user values or source titles.

Dependencies are locked with Cargo/npm lockfiles. Tauri embeds the local settings
assets; page code and styles are not downloaded at runtime. The window needs
WebView2 Runtime. NSIS uses `embedBootstrapper`: the bundled bootstrapper downloads
the runtime if needed; a portable ZIP expects it to be installed already. The package
includes license texts selected by verified manifests, public documentation and
example shaders. Local checkpoints, screenshots, logs and archived design
experiments are excluded.

## Window and rendering ownership

The initial Go goroutine is pinned to its OS thread. That thread owns GLFW,
OpenGL, rendering and native window messages. Configuration commands are bounded
and processed between frames; emergency commands take priority. No background
loop repeatedly raises or focuses the game.

An overlay remains hidden until shader, transparency, click-through and hotkey
setup succeeds. It follows the selected source's client bounds and focus. Menu
interaction can pause presentation; returning focus to the game is a user action.
Moving or resizing the source invalidates unstable geometry. A new frame must
match the current geometry before the surface returns.

Lightweight draws transparent scanlines/noise over the source without reading its
pixels. When the user selects window capture, the engine uses WGC to read
the selected HWND in windowed or borderless mode and render one opaque
GLSL pass. It does not capture whole monitors or bypass capture protection.

SDR uses the OpenGL window framebuffer. HDR uses RGBA16F for WGC, the OpenGL
texture, the render target and the DXGI swap chain. DirectComposition displays
linear scRGB on the same overlay window. GPU transfer keeps the frame on the
GPU. CPU transfer adds a readback from OpenGL. A mode or white level change
restarts capture. See the [capture bridge](../native/capture/README.en.md).

## In-game processing

In `direct` mode, the module processes the game's final frame before
presentation. It supports the five stock presets at 100% and all three
standard screen shapes. Custom shaders require window capture. Curvature
and framing both work with automatic game selection.

The module and controller publish numbers on their own windows. Version 2
uses `LumaTape.<API>.<field>.v2` for `D3D9`, `D3D11`, `D3D12`, `OpenGL` and `Vulkan`.
The module publishes `Host` and `Result`. The controller publishes `Target`
and `Command`. Update any module using `.v1` keys along with the app.

In both `Command` and `Result`, the upper 32 bits hold the Windows tick
count in milliseconds. The mask `0x7fffff00` selects the command generation.
Changing modules or settings advances the generation, so a late reply cannot
confirm a new effect. The low byte of a reply contains the module's status.
In a command, this byte describes the frame.

| Bits | Meaning |
|---|---|
| 0–2 | Preset number from 1 to 5 in `config.PresetNames` order |
| 3, 4 | Rounded CRT or Curved CRT. Both clear means Flat. |
| 5 | 4:3. When clear, keep the game's buffer aspect ratio. |
| 6, 7 | Crop or Stretch. Both clear means Fit. |

The two flags in each pair are mutually exclusive. All five APIs use
[direct_frame.h](https://github.com/aiwaki/lumatape/blob/main/native/direct_frame.h) to fit the image into the game's
buffer to the nearest pixel or crop the source around its center. The corner
radius is 4% of the shorter side of the resulting image area. Glass is 0.15,
and Curved CRT uses 0.18 curvature. Stretch fills the buffer. Neither the
window size nor the Windows resolution changes.

Commands and acknowledgements expire after 600 ms. The controller revokes
its command when the game loses focus. If a module reports an error, rejects
a format or fails to acknowledge a frame within 8 seconds, the controller
returns to `waiting-source`. It waits for a new module registration, a source
change or the user to restart the effect. Windows capture stays off.

### ReShade add-on

ZIP builds with add-on support include `add-ons/LumaTape.addon64`.
Users set it up once per x64 game with
[ReShade 6.9.1 with full add-on support](https://reshade.me/#download).
In a new game profile, `AddonPath` under `[ADDON]` in `ReShade.ini` points to
the absolute path of LumaTape’s `add-ons` folder. Updating LumaTape at that
path makes the new module available to all games sharing the folder on their next
launch. Preserve any existing add-on path. With Active window selected,
LumaTape connects automatically when a configured game gains focus.
**Some online games may ban accounts
for using ReShade.** Turning off the effect leaves ReShade loaded.

The module in `native/addon` handles ReShade's `present` and `finish_present`
events. It keeps separate state for each swap chain and processes a full
frame before presentation. On completion, it checks the device or context,
window and command. The `finish_present` event carries no HRESULT from
`Present`. The add-on skips protected content and partial frame updates.

* **OpenGL** uses `native/addon/opengl.cpp` and `signal_gl.h`. It requires a
  double-buffered OpenGL 4.3+ context with 8-bit SDR output and no stereo.
  The module checks the current WGL context’s window, copies `GL_BACK` into
  a private RGBA8 texture on the GPU, checks the command again before drawing
  and restores the OpenGL state. A low byte of `11` in `Result` means `opengl`.
  This status carries no information about display ownership.
* **Direct3D 9** uses `native/d3d9`, Shader Model 3 and SDR
  (`X8R8G8B8` or `A8R8G8B8`). The module reports `d3d9` or
  `d3d9-fullscreen` according to `D3DPRESENT_PARAMETERS.Windowed`.
* **Direct3D 11** uses `native/d3d11` and requires feature level 11.0
  or higher. Devices created with `D3D11_CREATE_DEVICE_SINGLETHREADED`
  are unsupported. For a compatible buffer format, the module selects SDR,
  scRGB or HDR10 based on the swap chain color space. It reports `d3d11`
  or `d3d11-fullscreen`.

Both Direct3D paths require frames without MSAA and work without DXVK.
The add-on does not support Direct3D 12
or 32-bit games. For setup and build instructions see `add-ons/README.en.md`
in the archive or `native/addon/README.en.md` in the source tree.

### Modules for game developers

A Direct3D 11 game can integrate LumaTape without ReShade by calling
`LT11RenderAuto` before `Present` and `LT11Presented` afterwards.
The Direct3D 12 module in `native/d3d12` appends commands to an open DIRECT
list. The game calls `LT12RenderAuto` before submitting that list and
`LT12Presented` after presentation. The module reports `d3d12` or
`d3d12-fullscreen`.

In Direct3D 11 and 12 the `-fullscreen` suffix reflects the DXGI
`GetFullscreenState` result. In Direct3D 11 this alone cannot confirm
exclusive control of the display.
[Direct3D 12 does not support exclusive fullscreen](https://learn.microsoft.com/en-us/windows/win32/direct3d12/swap-chains).

## Explicit Vulkan layer

With In-game and Active window selected, **Tools → Launch with Vulkan…** sets
`VK_ADD_LAYER_PATH` and `VK_INSTANCE_LAYERS`
for the new process only. The layer checks the executable path against the
user's selection. Before `vkQueuePresentKHR`, it copies the image on the GPU
and applies the SPIR-V shader compiled from `native/d3d11/signal.hlsl`.
This path needs neither WGC nor a separate overlay window.

Native Vulkan games need no API change. LumaTape first checks for
[DXVK](https://github.com/doitsujin/dxvk/wiki/Windows) markers inside `d3d9.dll`
or both `d3d11.dll` and `dxgi.dll` next to the executable. If detected, it passes
`dxvk.allowFse=True` through `DXVK_CONFIG` unless the variable already specifies
this option, `DXVK_CONFIG_FILE` is set or the directory contains `dxvk.conf`.
The game must already run through DXVK. LumaTape copies no files into its folder.

LumaTape checks for `UnityPlayer.dll` and a matching `<executable stem>_Data`
directory for Unity, or `*-Win64-Shipping.exe` in `Binaries/Win64` for Unreal Engine.
Only with user consent does it request Vulkan via `-force-vulkan` for Unity or
`-vulkan` for Unreal Engine. Support depends on the game build.
None of these options confirms exclusive fullscreen.

The same preset and geometry limits apply as for the Direct3D 11 module.
The Vulkan layer requires Windows x64, SDR (`VK_COLOR_SPACE_SRGB_NONLINEAR_KHR`),
one swapchain per present call and a presentation queue that supports graphics.
It accepts only 8-bit RGBA and BGRA in UNORM or SRGB formats. The SRGB shader
accounts for hardware color conversion when sampling and writing the result.

## Capture paths

GPU processing copies a fresh frame to an owned texture and uses
`WGL_NV_DX_interop2` for OpenGL access. The driver must successfully register and
lock a real compatible resource; extension names and DLL presence alone are not
sufficient. This path includes a GPU copy and is not described as zero-copy.

Window capture · CPU uses WGC → D3D11 staging → nonblocking Map → BGRA8 or RGBA16F upload to
OpenGL. There is at most one pending staging copy and a bounded pool of capture
frames. Row pitch and GL unpack state are handled explicitly. Upload can still
wait inside the driver. Both transfer modes target the game display's refresh
rate. The timer defaults to 60 Hz if Windows cannot report a valid rate.
CPU transfer always uses the timer. GPU transfer uses it if VSync is unavailable,
ineffective or disabled for diagnostics. The engine includes transfer and rendering in the
frame budget. It keeps the original timer schedule when a wake is late by up
to one quarter of a frame, at most 2 ms. Longer pauses restart the schedule.
A private high-resolution timer handles the remaining wait.
Windows messages can interrupt the wait. If the timer fails, the engine falls
back to the ordinary message timeout. Working VSync skips the extra wait.

GPU transfer checks two separate two-second windows. It tries timer pacing when
presentations fall below 80% of display refresh, at least 80% of presented
frames are fresh and driver calls take at least 40% of the time in both
windows. These calls include texture release and presentation, plus texture
acquisition for scRGB. The timer stays active until a pause or display change
only if fresh frames per second rise by at least 10% and the 95th percentile
of fresh frame intervals increases by at most 10%. Otherwise VSync resumes.
The trial leaves user preferences intact. The log records measurements under
`pacing_timer_trial`, `pacing_timer_retained` and `pacing_vsync_restored`.
The comparison helper sets `LUMATAPE_PACING_PROBE=off` in its child process to
keep each run on a single schedule.

Windows capture tries GPU transfer and allows CPU fallback only for
classified interop failures. An explicit GPU selection does not silently fall
back. Source, device and HDR failures retain their specific cause. Failed
transitions preserve the previous working state where possible; without one, the
tray remains available with the presentation surface hidden.

Freshness and geometry are checked before presentation. An empty WGC pool for a
static window is distinct from a slow transfer: only a frame previously accepted
fresh in that session can be reused, after native checks of the source, device,
and geometry. During a CPU copy, this also requires a newer WGC frame with the
same crop and an age below 100 ms. Neither frame's age is reset. Source closure,
capture loss and device errors do not permit continued display of an old texture.

A stale frame is hidden immediately. Resuming after that failure requires at
least three distinct fresh frames over at least 100 ms. A relapse within 10
seconds leaves presentation paused until an explicit retry; opening the tray
does not reset it. The engine reports the cause separately from focus loss.
Each new frame is processed independently.

## Effects, shape and clicks

Five presets are included: Subtle CRT, CRT Classic, Soft TV, VHS Light and VHS
Tape. Custom GLSL effects use the versioned [shader contract](SHADER_SPEC.en.md).
Import compiles before activation and stores an immutable local asset only after
validation. Selecting a preset preserves the source, format, processing
mode and enabled state. Users can switch from Lightweight to Windows capture
in Performance settings. The tray and settings use full shader strength and
have no manual parameter editor.

Screen shape is independent: Flat, Rounded CRT or Curved CRT. Rounded edges do
not displace pixels. The in-game module transforms a cursor already present
in the image. The system pointer stays in place and may miss buttons.
Switching to `direct` shuts down the projection worker, even if the new
profile also uses Curved CRT.

Only Windows capture can project the system cursor
appearance onto the image while leaving Windows coordinates, native mouse
messages, Raw Input and mouse capture unchanged. A separate worker restores the
ordinary cursor if its owner stops or the lease expires.

**Accurate clicks** permits the known built-in curvature mapping. **Allow
arbitrary distortion** also permits Crop, Stretch, custom aspect ratio and custom
`warp` shaders. Both modes support keyboard and mouse; arbitrary transformations
may misalign visible click targets. There is no general inverse mapping for an
arbitrary shader. The [pointer module](../internal/pointer/README.en.md) describes
cursor limitations and recovery.

## Format and recovery

The one-shot `fullscreen_window` command removes the selected window's frame
and fits it to the full monitor bounds. The video mode and profile stay intact.
Version 2 of the journal saves frame flags and `WINDOWPLACEMENT`. On undo the
engine checks frame and placement separately. If the player moved the window,
the engine restores the frame and leaves the new position alone. Recovery
resumes on the next launch after a crash.

`fullscreen_active` reports a borderless window covering its monitor.
`fullscreen_owned` indicates that LumaTape has a change to undo. Games that
already fill the monitor keep control of their windows.
This command does not request DXGI exclusive fullscreen.

Make window 4:3 resizes the client area once. Geometry uses physical pixels
and the monitor's work area, accounting for borders, menus, DPI, negative
coordinates and maximized windows. Borderless windows do not gain a border.
Recovery state is recorded before mutation, and actual geometry is checked
afterward. Partial failure rolls back; rollback errors are retained.

For windowed 4:3, the version 3 journal stores the placement before and after
resizing. For a minimized window, the engine compares the saved normal bounds
with `WINDOWPLACEMENT.rcNormalPosition`. Undo and crash recovery leave the window
minimized. The engine also reads version 1 (windowed 4:3) and version 2
(borderless fullscreen) records.

`format_active` is checked against the current client area, and `source_client`
contains its physical coordinates and size. If the game restores a wide window,
the format no longer counts as applied. Retrying requires explicit
`reapply_window_format` with both CAS preconditions; changing presets or the
same HWND/PID's title does not replay geometry changes. Restoration checks process
identity, a window nonce, outer bounds and client bounds to avoid overwriting
later changes.

Window and system methods do not add a 4:3 mask over the image. The legacy mask
method remains readable but is not offered in the interface. Neither window
resizing nor display-mode switching guarantees FOV, the game's internal render
size or monitor scaling; selecting 4:3 inside the game may still be necessary.

Windows modes must come from enumeration and pass candidate validation. Settings
open before the switch; afterward, a Keep/Revert prompt shows the time remaining.
The engine and independent watchdog enforce the 15-second deadline, not a
JavaScript timer. Confirmation belongs to a specific change; a stale response
or window closure cannot confirm a later change. Revert retains the effect's
enabled state after successful restoration; closing during confirmation performs
an emergency off. Restoration checks ownership; subsequent user display changes
are not overwritten. An unresolved rollback remains in the recovery journal.

## Updates and diagnostics

Updates use a dedicated LumaTape trust root, bounded HTTPS metadata/downloads,
immutable version identity and signature verification before cleanup and
replacement. Only a supported current-user NSIS installation can update in
place; a portable ZIP can check but must be replaced manually. The detailed
transaction and release protocol is in [UPDATES.md](UPDATES.en.md).

Structured logs use a bounded queue and continuous rotation: current file plus
three backups, each up to 4 MiB. Dropped events and write errors are counted.
Clipboard diagnostics omit full paths, foreign window titles and screenshots by
default and are never uploaded automatically. CPU submission, CPU work, GPU shader
time, CPU transfer and frame age are separate measurements. `present_fps` counts
completed presentations; `fresh_frame_fps` counts newly captured images that were
actually presented. Validity state, sample interval and observation time accompany
the rates; historical `last_sample` is separate from current values. These capture
metrics are unavailable for in-game processing. Shader time accounts for
only part of the total input-to-display latency.

Portable rules/geometry tests, Mac shader readback, Windows CPU compatibility,
hardware GPU interop, physical input and installer updates are distinct evidence
layers. Use the [Windows protocol](WINDOWS_VALIDATION.en.md) and
[Parallels protocol](PARALLELS_SMOKE.en.md); release checksums identify the tested
artifact. Passing unit tests does not qualify all games, drivers or displays.
