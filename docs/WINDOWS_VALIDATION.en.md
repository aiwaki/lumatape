# Windows validation

[Русский](WINDOWS_VALIDATION.md) | [English](WINDOWS_VALIDATION.en.md)

This protocol covers the current **Tauri tray and settings window**, plus the Go rendering engine.
It is a checklist, not a claim that every combination has passed. Record results
against the exact release, binary hashes and environment under test. Browser demos
and the retained React prototypes do not qualify the shipped interface.

## Candidate and environment

Use Windows 10 version 2004 (build 19041) or later, x64 binaries and an
OpenGL 3.3 or newer driver. The OpenGL add-on test requires OpenGL 4.3 or later.
Start with a disposable test profile and the bundled test scene.
Keep the normal profile and recovery records intact. Run GUI tests in an
interactive Windows session; Session 0 cannot qualify capture, focus or input.

Record the release/tag, ZIP or installer SHA256, EXE/DLL hashes, Windows build and
architecture, GPU/driver, monitor size/refresh/DPI and selected backend. Record
requested and actual processing separately. A present DLL or OpenGL extension is
not proof of working GPU interop. For installed updates, use the additional
[update qualification protocol](UPDATES.en.md).

For a portable candidate, extract to a new path containing spaces and non-ASCII
characters, such as `C:\LumaTape tests\Проверка`. Verify the checksum and archive
contents; repeat with writes beside the executable denied. Configuration, shader
library and logs must remain in the user profile. Do not infer exit code 0 from
`Finished=true`, a screenshot or a null `ExitCode`.

Before each mutation, identify only the test's own PID, executable path, process
creation time and HWND. Keep those identities in local evidence. Do not use a
blanket process-name kill or terminate the independent recovery watchdog together
with its owner. Local evidence can contain window titles and full paths; review
and redact it before sharing. It is not included in releases.

## Build and portable checks

A Windows build needs Go, Python, Node/npm, Rust MSVC, Visual Studio C++ tools and
Windows SDK 10.0.26100 or newer. That build SDK does not raise the runtime minimum.
Build steps are in the [desktop host guide](../desktop/src-tauri/README.en.md).

Run checks for changed components, preserving unrelated green results:

```sh
sh scripts/check.sh
(cd desktop && npm run test:settings && npm run test:host)
python3 -m unittest discover -s scripts -p 'test_package_desktop.py'
python3 -m unittest discover -s scripts -p 'test_prepare_update.py'
python3 -m unittest discover -s desktop/scripts -p 'test_*licenses.py'
```

The Cargo build uses `Cargo.lock` and `--locked`. Windows-only Go test executables
must also run on Windows with a separately recorded exit code. Native
`lumatape_capture_abi_smoke.exe` checks the capture ABI and error lifecycle; it
does not establish successful capture. The package validates required exports
including `open_ex`, `get_stats` and `can_reuse_idle`, rather than accepting an old GPU-only DLL.

Mac shader readback tests are separate from Windows driver, DWM and WGC tests.
The executable capability matrix and deterministic geometry/transition tests
cover rules, not thousands of real display or game sessions.

## Native tray and normal use

| Scenario | Required observation |
|---|---|
| First launch | Check for one Tauri tray icon and one engine. A new profile starts with Active window, In-game and VHS Tape selected. Focus an ordinary window without a LumaTape module. The engine should wait for a compatible source without starting window capture. |
| Second launch | The second instance exits without another engine, overlay or hotkey registration. |
| Menu | Left-click opens settings. Right-click opens the native menu. Settings… in the menu returns to the same window. Version appears immediately above Quit; About LumaTape opens the project GitHub URL. |
| Language | Russian Windows UI language selects RU; other UI languages select EN. Regions/date formats do not decide the language. Restart to apply a Windows UI language change. |
| Source | Game lists actual windows and distinguishes duplicate titles. A closed pinned window is not replaced by a different process with the same title. |
| Status | With the effect off, select a source and immediately open the tray. Neither the menu nor the tooltip should briefly claim Active. Repeat after a hotkey, focus loss and source closure; an enabled preference alone does not mean a visible effect. |
| Enable | Select Performance → Windows capture. Focus the ordinary test scene and check for fresh frames and working input without pressing a shortcut. Switch back to In-game and verify that capture stops. |
| Settings | Changes apply directly, checked choices match applied state, and invalid combinations explain why they are unavailable. No intensity slider or manual shader-parameter editor is expected. |
| Failure | Missing capture DLL, device/source failure or hotkey conflict leaves no opaque covering surface. An error must not claim that a previous working configuration was replaced successfully. |
| Disable/quit | Surface and projected cursor disappear; owned format changes are restored. Cleanup errors remain visible/recoverable. Restart must not silently repeat an emergency-disabled format change. |

With In-game selected, verify `capture.transfer=direct` and
`capture.allow_window_capture=false`. If a module is missing or rejects the
format, Windows Graphics Capture (WGC) must stay off. Only an explicit choice
of window capture (automatic, GPU or CPU) sets `capture.allow_window_capture=true`.
Restart and check that the choice persists. Older Full profiles without consent
should switch to In-game and retain their preset. Check separately that an
explicit Lightweight selection survives the upgrade.

Useful identity-bound native helpers, run from the repository root:

```powershell
# Set these to the current test bundle, retained process handle and evidence folder.
./scripts/windows-tray-only-smoke.ps1 -Bundle $Bundle -HostProcessId $App.Id -Output "$Evidence/inventory.json"
./scripts/windows-tray-menu-smoke.ps1 -Bundle $Bundle -HostProcessId $App.Id -Output "$Evidence/menu.json"
./scripts/windows-testcard-fullscreen-smoke.ps1 -Exe "$Bundle/engine/lumatape-testcard.exe" -Output "$Evidence/fullscreen.json"
# $TestExecutable is the current Rust test executable from cargo test --no-run.
./scripts/windows-testcard-close-smoke.ps1 -TestExecutable $TestExecutable -Output "$Evidence/delayed-close.json"
```

The last check creates its own hidden HWND after the first close attempt and
checks that `WM_CLOSE` is sent again. Also open the test scene and immediately
choose Quit: one command should close the app. If the scene fails to close, the
engine should remain available for another attempt.

Read each helper's parameters and scope first. Inventory is read-only; menu
inspection opens its own native menu; `-MenuPath` dispatches an actual command.
The fullscreen helper owns the testcard processes it creates and checks F11,
Alt+Enter, Escape, the native button and exact window restoration through Win32
messages. It does not prove delivery from a physical keyboard.

For isolated RU/EN menu checks, `windows-localization-smoke.ps1` expects an
**unconfigured portable** candidate and no running normal instance. It creates
its own temporary profiles and never enables an effect. Its test-only language
override does not change Windows preferences. Qualify ordinary system detection
separately. Do not run that helper unchanged against a configured update channel.

### Startup and Tools commands

Before testing, save the presence, type and data of only the `LumaTape` values in
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run` and
`HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run`.
Afterward, restore only entries changed by your test. Do not replace entire
registry branches or overwrite changes made by others.

1. After a clean NSIS installation, startup is off and the `Run` entry is absent.
   Enable and disable "Tools → Start with Windows". Check the menu and registry:
   the command contains the exact installed EXE path in quotes, including paths
   with spaces and Cyrillic characters. Disabling removes the entry.
2. Disable LumaTape in Task Manager. Reopening the menu and restarting the app
   must only read that choice. Startup may be enabled again only by an explicit
   user command; test that command separately.
3. Launch a portable ZIP copy and an installed folder copied elsewhere. The menu
   item explains the restriction. Neither copy may create startup registration
   or replace the installed app's entry.
4. Test updates with startup enabled and disabled, including a Task Manager
   override: the choice must survive. Normal uninstall removes the owned entry.
   A toggle queued when Quit is selected must be cancelled. If a registry write
   has already started, shutdown must wait for it to finish.
5. "Tools → Open effects folder" opens the current user's
   `%LOCALAPPDATA%\LumaTape\Shaders` in File Explorer. Match the path to the engine's
   library; opening it alone must not import or enable effects. "About LumaTape"
   opens `https://github.com/aiwaki/lumatape` in the default browser.

## Effects and custom shaders

Select **Performance → Windows capture** for the ordinary test card, custom
shaders and system cursor projection tests.

Check Subtle CRT, CRT Classic, Soft TV, VHS Light and VHS Tape at native image
scale. Use color boundaries, fine text, gray ramps, a circle, a grid, black/white,
a moving object and corner HUD targets. Subtle CRT is intentionally restrained;
the other presets should have distinct visible characteristics. A numeric PNG
difference alone cannot assess readability, flicker or the intended effect.

Compare Flat, Rounded CRT and Curved CRT. Corners must not reveal an unprocessed
rectangle. Disabling removes the frame and curvature. Source identity, chosen
format, shortcuts and enabled state survive effect selection; the tray uses full
shader strength. Legacy zero-intensity bypass belongs to engine tests, not a
control in the tray. Lightweight cannot provide full pixel processing.

Import both [example shaders](../examples/shaders/) using Add effect from file.
Check genuine GLSL compilation, activation, reselect/restart and preserved custom
values. Invalid UTF-8, metadata, GLSL, excessive file size and a read-only library
must report a useful error without replacing the last working program. The
[shader contract](SHADER_SPEC.en.md) defines supported inputs and limitations.

## Input, focus and geometry

The following checks use Windows capture.

**Screen → Scaling and aspect ratio → Image distortion → Accurate clicks** and **Allow arbitrary
distortion** both support keyboard and mouse. Accurate clicks keeps the image and
native interaction aligned; the built-in curved shape projects the cursor drawing
without moving Windows coordinates or injecting game input. Arbitrary distortion
permits Crop, Stretch, custom display aspect ratio and custom `warp` shaders,
whose visible targets may differ from their native clickable positions.

Check hover/click at all five testcard targets, held drag, wheel, loss of focus,
minimize/restore, close, resize, fullscreen and source movement. Verify no duplicate
click, stuck button or retained projected cursor after disable/quit/failure.
Changing focus must not steal it back. Test both sides of every window edge and
repeat on a physical Windows system; a VM screenshot may omit the host cursor.

With the curved screen enabled, switch from the arrow to text and resize
cursors, then back: the effect must stay enabled. Background-inverting cursors
use white pixels with a black outline; check light and dark backgrounds and
confirm that the click position does not move.
`go test ./internal/pointer -run TestNativeCursorShapesAndHotspot -v` checks
real HCURSOR rendering, buffer reuse and hotspots in a hidden HWND; it does not
replace testing the complete effect over a window.

Use the [dedicated input helpers](../scripts/windows-ui-smoke/README.en.md), which
pin the target identity, check actual testcard counters and release injected
holds on failure. Guest SendInput confirms Windows command handling, not physical
Mac keyboard delivery through Parallels. RegisterHotKey success and receipt of a
shortcut are separate assertions. Defaults are Ctrl+Shift+9 (toggle) and
Ctrl+Shift+0 (emergency off); existing bindings remain unchanged. Test a registration
conflict without losing the working emergency shortcut.

With Windows capture enabled, select Active window and VHS Tape. Focus the
test card. The effect should appear without selecting the card manually or
pressing a shortcut.
The `--case input` helper checks automatic activation, then sends Ctrl+Shift+9 three
times (off, on, off). The effect must still be off 650 ms after each off.

Check these additional transitions in Tauri.

1. Alt+Tab from the card to File Explorer and back. The effect should follow
   after 300 ms of stable focus. Skip the desktop and LumaTape settings.
   Automatically selected window titles must stay out of the saved profile.
2. Pin the card under Game. Alt+Tab should now keep the original source.
   Repeat with existing shortcuts and active 4:3. Other windows must keep
   their size. Restore the format and select Active window again.
3. Click Turn off (`emergency` with `session_only:true`) and close the card.
   Focus changes must leave the effect off. Open settings and click Turn on.
   Without a live source, `resume_auto` returns the engine to `waiting-source`.
   Focus an eligible window. Turn off again and restart LumaTape. Automatic
   selection should resume.
4. Use the emergency shortcut and restart. Check for `auto_window:false`,
   effect off and format restored. Replay old `apply` and `resume_auto`
   requests. Both must return `stale_emergency_sequence`.

## Fullscreen

Start the game in a window and select Go fullscreen under Game. Compare the
client area with the current monitor bounds, including the taskbar area.
Select Restore window under Screen. Check the frame, size, position and focus.
Repeat with a maximized window and the effect on. If the game already fills
the monitor without a frame, LumaTape should offer no frame restoration.
The [control smoke instructions](../scripts/windows-control-smoke/README.en.md)
explain how to run `--compare-borderless` on the test scene.

Go fullscreen expands a borderless window to the monitor bounds. For ordinary
WGC capture, test the game in windowed or borderless mode.

### Ordinary windows with WGC

The `-Api`, `-Desktop` and `-Sequence` runs explicitly enable WGC in an isolated
test profile (`capture.allow_window_capture=true`, `capture.transfer=auto`).
These tests do not represent first launch. Use an offline preview ZIP with
no update channel configured for `-Desktop`. The `-Direct` and `-VulkanLayer`
tests use the default In-game profile with WGC disabled.

Prepare an SDR build with `--api-testcard` and `--vulkan-testcard`. Close
LumaTape and set `$bundle` to the extracted folder. Run from the checkout
and keep the test scene in front.

```powershell
foreach ($api in 'd3d9','d3d11','d3d12','opengl','vulkan') {
    .\scripts\windows-api-smoke.ps1 -Bundle $bundle -Api $api
    .\scripts\windows-api-smoke.ps1 -Bundle $bundle -Api $api -Borderless
}
```

The script checks automatic PID selection and On → Off → On. Windows excludes
the overlay from screenshots, so a separate CLI run of the same engine saves
the pre-presentation frame to a temporary directory. The test checks color
patches and grain. Do not use the readback run for FPS measurements.

Run these checks sequentially on an unlocked desktop with LumaTape closed.

~~~powershell
.\scripts\windows-api-smoke.ps1 -Bundle $bundle -Desktop
.\scripts\windows-api-smoke.ps1 -Bundle $bundle -Sequence -Promote
~~~

The first check starts the packaged app once with an isolated profile, then
starts three separate Direct3D 9, 11 and 12 processes. Verify fresh frames
for each source, game focus and overlay order. The second runs the engine
directly and raises the borderless Direct3D 11 test window over the effect.
The overlay must return without taking focus. Neither check proves exclusive
fullscreen support.

### Fullscreen without the LumaTape SDK

On a local monitor run `tools\lumatape_api_testcard.exe --api d3d11 --fullscreen`
from the extracted bundle. Repeat with `d3d9` and `d3d12`. The scene requests
fullscreen, checks its state after each presentation and restores windowed
mode on exit. Remote sessions skip the test with exit code 77.

### In-game curvature and 4:3

Repeat these steps with compatible Direct3D 9, 11, 12 and Vulkan scenes.
The controller and modules must use the same protocol version (`.v2`).

The portable test `TestDirectV2AutomaticGeometryMatrix` checks 180 combinations
of five presets, three shapes, three scaling modes, two aspect ratios and two
input modes. The 105 valid combinations produce 90 distinct module commands.
The other 75 require permission for arbitrary distortion. Verify the actual
pixels on Windows.

1. Select Active window and In-game. Choose Curved CRT on the Game tab,
   then **Screen → In-game framing → Fit 4:3**. Start the scene after
   LumaTape. Check automatic selection and returning after Alt+Tab.
   Repeat with the launch order reversed.
2. Compare Original, Fit 4:3 and Crop 4:3 on a wide scene. For a 1920×1080
   buffer, Fit should produce a 1440×1080 image with 240-pixel bars on each
   side. Crop should remove 12.5% from the top and 12.5% from the bottom.
   Use Flat to check the edges. Expand Scaling and aspect ratio and select
   Stretch. The entire image should fill the buffer without bars.
3. Test Rounded CRT and Curved CRT with both 4:3 options. The corners
   should follow the image area. A cursor drawn by the game should move
   with the image. The Windows pointer should stay in place. Check for
   `runtime.pointer_projection="off"`, unchanged client size and Windows
   resolution, and `aspect.enabled=false`.
4. Switch presets rapidly. Check that the effect changes and the framing
   stays the same. A stale module reply must not confirm a new command.
   Turning the effect off should remove both curvature and bars. Closing
   the game must not start capture on another window when it gains focus.
5. Start with cursor projection under Windows capture and switch to In-game
   with Curved CRT. Check that the projection worker exits, the Windows
   pointer is visible and the image stays steady. When switching back with
   automatic selection enabled, LumaTape should prompt for a specific window.

### OpenGL, Direct3D 9 and 11 with the LumaTape add-on

Run the automated checks only on the bundled scenes. Third-party modules can result in
account bans in online games.

1. Close LumaTape and the test scenes. Extract an offline preview ZIP with the
   add-on, the API test card and no update channel configured to `$bundle`.
2. Create three isolated folders, `$dir9`, `$dir11` and `$dirGL`. Copy
   `tools\lumatape_api_testcard.exe` into each and place `add-ons\LumaTape.addon64`
   from the same ZIP next to each EXE. The scripts need these local copies
   to check both file hashes.
3. Configure the official [ReShade](https://reshade.me/) 6.9.1 x64 build
   with full add-on support for all three copies of the test card. Select
   Direct3D 9 for the first, Direct3D 11 for the second and OpenGL for the third. Run the following
   from the repository root in 64-bit PowerShell.

```powershell
.\scripts\windows-addon-smoke.ps1 -Bundle $bundle -D3D9Scene $dir9 -D3D11Scene $dir11
```

The script checks for grain in windowed D3D9 and borderless D3D11. The
original scenes without the add-on must show no grain. The entire run uses
In-game mode without DXVK or WGC.

Run the commands below to test toggling, all five presets with all three
screen shapes and the three scaling modes at 4:3. The script checks pixels
for each shape and scaling mode. Repeat each command with `-ControllerLoss`
to check that the original pixels return if the controller exits unexpectedly.

```powershell
.\scripts\windows-api-smoke.ps1 -Bundle $bundle -Addon d3d9 -AddonScene $dir9
.\scripts\windows-api-smoke.ps1 -Bundle $bundle -Addon d3d11 -AddonScene $dir11
.\scripts\windows-api-smoke.ps1 -Bundle $bundle -Addon opengl -AddonScene $dirGL
```

While the effect is active, expect `runtime.backend="opengl"` and a low byte
of `11` in `LumaTape.OpenGL.Result.v2`. This status does not establish exclusive
fullscreen. In a separate fresh ReShade profile, test the shared folder
without a local copy of the add-on. In the `[ADDON]` section of `ReShade.ini`,
set `AddonPath` to the absolute path of the extracted `add-ons` folder.
Preserve any existing add-on path. Start LumaTape with In-game and Active
window selected, then launch the configured `lumatape_api_testcard.exe --api opengl`.
Verify the add-on directory in `ReShade.log`. The effect should start
automatically. Restart the scene and check again. With Curved CRT or 4:3,
watch for buttons shifting away from the Windows pointer.

At the local console with a monitor attached, repeat the Direct3D test
`windows-addon-smoke.ps1` with
`-FullscreenPresentMon $presentMonExe`. PresentMon needs ETW access.
Use the display ownership criteria below and check the visible effect in
person. Over RDP this option returns exit code `77` (skipped).

### Direct3D 9 and 11 via DXVK

To check direct rendering with DXVK, close LumaTape and run the following
from the checkout. Use the x64 directory from the official
[DXVK 3.2.1](https://github.com/doitsujin/dxvk/releases/tag/v3.2.1) archive.
The test verifies library hashes and uses a temporary copy of the bundled
scene. It leaves game directories alone.

```powershell
.\scripts\windows-vulkan-smoke.ps1 -Bundle $bundle -DxvkApi d3d11 -DxvkX64 $dxvkX64 -FullscreenPresentMon $presentMonExe
```

Use `-DxvkApi d3d9` for D3D9. Omit the last option for a windowed tray
launch and shutdown test.

### Display ownership checks for the add-on and DXVK

Display ownership verification requires
[PresentMon 2.x CLI](https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md#presentmode)
with ETW access. While the module reports fresh frames, the test requires
one swap chain for the scene PID and at least 20 displayed frames, all
`Hardware: Legacy Flip` or `Hardware: Legacy Copy to front buffer`.
`Independent Flip` does not qualify. Also verify the visible effect in person.

### DXGI fullscreen in the SDK test scenes

Run this on a local monitor. Both scenes include a LumaTape module.
The test checks how each module handles a display mode change. It cannot
verify behavior in games without the module.
Select Active window and **Performance → In-game**. For the first run,
choose a stock preset, Flat and **In-game framing → Original**.
With LumaTape running,
run this command from the extracted preview folder.

```powershell
.\tools\lumatape_d3d11_testcard.exe --controlled --exclusive --seconds 15
```

Focus the scene. Check the visible effect, the `d3d11-fullscreen` backend and
the return from fullscreen. Exit code `77` means the test is unavailable.
Even a successful RDP run cannot verify physical display output. See
`native/d3d11/README.en.md` and `native/d3d12/README.en.md` in the repository for integration details.

To test from a checkout, close LumaTape and run
`scripts/windows-direct-smoke.ps1 -Bundle <extracted-folder>`. It checks actual
pixels under temporary profiles with both launch orders. In the second run
the scene has no window title. Use `-Api d3d12` for Direct3D 12. For a manual
test, run `lumatape_d3d12_testcard.exe` with the same arguments and look for
`d3d12-fullscreen`. Pass `-Exclusive` to the script to test the fullscreen transition.

Check how the engine handles an incompatible format without permission to use WGC.

```powershell
.\scripts\windows-api-smoke.ps1 -Bundle $bundle -D3D12Fallback
```

The scene requests scRGB on an SDR buffer. Expect exactly one
`direct_host_rejected` event with reason `windowed-incompatible`. The engine
must stay in `waiting-source` with the effect inactive for at least one second.
After the same process recreates its swap chain in SDR, verify the `d3d12`
backend and filtered pixels. Starting WGC at any point fails the test.

The `--exclusive` flag requests DXGI fullscreen. In Direct3D 11 the result
of `GetFullscreenState` alone cannot confirm exclusive control of the display.
[Direct3D 12 does not support exclusive fullscreen](https://learn.microsoft.com/en-us/windows/win32/direct3d12/swap-chains).

### Vulkan layer

Configure the x64 build with `-DLUMATAPE_BUILD_VULKAN=ON -DBUILD_TESTING=ON`.
Add `--vulkan-layer <path to lumatape_vulkan.dll>` and
`--vulkan-testcard <path to lumatape_vulkan_testcard.exe>` to the arguments
for `scripts/package-desktop.py`.

1. Extract the ZIP and run LumaTape without administrator privileges. Select
   Active window, **Performance → In-game** and VHS Tape. Keep a flat
   screen and the original proportions with format changes off.
2. Right-click the tray icon, choose **Tools → Launch with Vulkan…** and select
   `tools/lumatape_vulkan_testcard.exe`. While the scene has focus, check
   the grain, color trails and the `vulkan` backend. WGC can produce the
   same visible effect.
3. Repeat from the tray with Rounded CRT and Curved CRT. Check the
   other four presets, Fit 4:3 and Crop 4:3.
   Test turning the effect off and returning to the scene after Alt+Tab.
   Launch the EXE independently and confirm the layer no longer loads.

Test only unprotected offline, single-player x64 SDR games that allow third-party
layers. For Unity and Unreal Engine, test both declining and accepting the Vulkan
request. Check that `-force-vulkan` and `-vulkan`, respectively, require consent.
For Direct3D 9 and 11 games already running through [DXVK](https://github.com/doitsujin/dxvk/wiki/Windows),
check that LumaTape respects an explicit `dxvk.allowFse` in `DXVK_CONFIG` and test
Alt+Tab. Verify that LumaTape added no files to the game directory.

Record the actual backend for each launch. Neither the `vulkan` status nor
`dxvk.allowFse=True` confirms exclusive fullscreen.

## Format and recovery

First select **Performance → Windows capture**.
Select Windows capture and pin the window. Under Screen, check Make window 4:3,
Restore and Windows resolution.
Apply 4:3 with the effect off. Confirm the display mode if selected.
Turn on the effect from settings, then repeat from the tray. Check that the
format stays applied. Selecting another game must not transfer the change to it.
A second Turn on command while the tray refreshes must not disable the effect.

Window formatting must save restoration state, fit the client
and frame into the monitor work area, and verify the actual client size. It adds
no mask. Test game-enforced size limits, subsequent game resizes, explicit retry
and preset changes without repeated resizing. 1280×1024 is 5:4; the game still
controls internal resolution and FOV.

Apply windowed 4:3, minimize the window and undo the resize. The window must
stay minimized. Restore it and check the original frame, size and position.
Repeat after forcibly stopping the test engine and restarting it while the
window is minimized. The `--compare-borderless` test covers both cases.

Display changes use only Windows-listed modes and require preflight plus a
15-second confirmation. Settings opens before the change; Keep, Revert and the
countdown appear immediately afterwards. Unrelated modal actions are disabled.
Closing settings while confirmation is pending turns the effect off and restores
the owned change. Check confirm, timeout, late confirmation, emergency off, normal quit,
main-process termination and a subsequent external display change. Restore only
changes still owned by LumaTape. Test failure at preparation, application,
readback, rollback and recovery-journal writes. The watchdog must remain alive
when testing failure of the main process.

Run display-mutating cases only on a test display with a recovery path. The
`windows-display-smoke` helper is read-only without explicit case/device/watchdog
arguments. A fake driver or virtual display does not qualify physical restoration.

Geometry coverage includes 320×200 with display aspect 4:3, 640×480, 960×720,
1280×1024 and 1920×1080; framed/borderless windows; 100/125/150/200% DPI; negative
coordinates and monitor/adapter changes. Check game-enforced minimum sizes and
stale frames after every geometry transition.

## Sustained runs and evidence

For stutter reports, run the same moving scene at the same resolution and
refresh rate in three conditions. Start with the game alone, then load the
module with the effect off, then turn the effect on. Repeat in reverse order.
Mark level restarts, window switches and focus changes. Compare p95, p99 and
the longest frame intervals in PresentMon. On a local monitor, check actual
display intervals separately when available.

In Windows App, match those intervals to the same seconds in the
[RDP counters](https://learn.microsoft.com/en-us/azure/virtual-desktop/remotefx-graphics-performance-counters).
Record input and output frame rates, frames skipped due to network, client or
server limits, encoding time and RTT. Output FPS measures frames made available
to the client. It cannot tell you how many the player saw.

Measure after warm-up with PNG capture disabled. Save duration, fresh-frame count,
frame age distribution, transfer/submission timings, stalls, focus interruptions
and memory growth. GPU shader time alone is not total latency. Test GPU and CPU window capture
with the same moving source at 60 and 144 Hz if both modes are available.
Move the window to another display and verify that `refresh_hz` follows it.
Compare fresh frames with total presentations including repeats. Check frame
spacing during motion and after resuming.

Use a stationary source and deterministic pointer motion, then qualify real games
in windowed/borderless mode on physical hardware. Separate portable tests, Mac
shaders, Windows CPU compatibility, hardware GPU interop and installer updates in
the report. Mark unavailable equipment and unrun cases explicitly. Record
D3D11 and D3D12 results separately. Full monitor capture and bypassing anti-cheat
or capture protection remain unsupported.

## HDR and color management

Test **Window capture · GPU** and **Window capture · CPU** on a local HDR monitor.
Record the OS build, driver, display mode and SDR white level. RDP cannot verify physical HDR output.

1. Start the test card in SDR with automatic color management on. Check for normal
   brightness and no HDR warning.
2. Turn on Windows HDR. Use a windowed scRGB source with 200, 500 and 1,000 nit
   steps. Compare with the original within the display's range. In a graphics
   debugger check that the DXGI buffer is RGBA16F with G10/P709 color space and
   retains distinct values above SDR white. A PNG cannot verify this.
3. Check text orientation, clicks, opaque corners, all five presets, a custom
   `return ltSample(uv);` shader, minimize/restore and resize.
4. Move the window between SDR and HDR displays. Change SDR brightness in Windows.
   Wait for a new frame. Toggle the effect and close the source. Check for stale
   content on return to SDR.

## Regressions from the October 11, 2026 report

On the new candidate, check:

- Animate the test card, hold a static image for at least 5 seconds, then resume.
  An unchanged image alone must not hide the effect. Idle reuse requires the new
  capture DLL; loading an older DLL does not qualify this feature.
- Genuinely late frames, recovery through a series of fresh frames, then another
  stall. Repeated stalls should produce an explained pause rather than continuous
  flicker. A healthy capture with no new frames cannot reliably distinguish a
  static source from a silently stalled source; record this limitation.
- Alt+Tab, opening settings, minimize/restore, source closure and off/on. With a
  pinned game, unrelated foreground windows must remain uncovered.
- GPU and CPU window capture. Compare Game → Frame rate with `frame_rates.fresh_frame_fps`
  and Performance → Total presented with `present_fps`. Check repeated frames.
  With at least four intervals between fresh frames, verify p95 and the longest
  gap for that reading. Both should be unavailable with fewer intervals.
  Check the timestamp of `last_sample` after returning to settings; an old measurement must
  not be labelled current. A static source may produce no new frames.
- Format at 2560×1080, 3440×1440 and 5120×1440, including frames, DPI and negative
  coordinates. Verify actual client dimensions. These exercise the general
  calculation rather than special handling for one monitor.
- Keep, Revert, timeout, window close, late IPC responses and emergency off during
  application. An old response must not re-enable the effect.

The isolated animation/static/metrics scenario is described in
[windows-control-smoke](../scripts/windows-control-smoke/README.en.md).
Browser `?demo=1` validates only the interface. Release qualification still needs
real Windows WebView2, CPU measurements without PNG capture, and physical GPU
interop. The reported RTX 3070 is not currently available for testing.
