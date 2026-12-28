# LumaTape documentation

[About LumaTape](../README.en.md) · [Русский](README.md) · English

## First launch

1. Download `LumaTape_<version>_x64-setup.exe` from the
   [latest release](https://github.com/aiwaki/lumatape/releases/latest) and run the
   installer. For a portable copy, extract the entire ZIP and open `lumatape.exe`;
   keep the `engine` folder and all its files beside it.
2. Open a game in windowed or borderless mode.
3. Left-click the LumaTape icon by the Windows clock to open settings. Right-click for quick actions.
   If Windows hides the icon, open the tray's overflow menu.
4. Under "Game", choose a window and effect, select "Turn on", and return to the game.
   Try VHS Tape first. You can change effects while playing; your choice takes effect immediately.

For a fullscreen effect, select "Borderless fullscreen" in the game. LumaTape
processes the selected window's contents: when it fills the screen, so does the
effect. A small window is not enlarged automatically; whole-desktop capture is
not supported.

"Turn off" removes the effect and restores window or display-mode changes
made by LumaTape. "Quit" closes the application. Quick actions remain in the tray;
a separate window brings together game, effect and format choices with performance
readings. The first launch creates only the tray; launching again opens settings
in the existing instance. Closing settings normally releases that window without
turning the effect off. An unconfirmed Windows resolution change is the exception:
closing settings cancels it and turns the effect off.

LumaTape is free and open source.

Requires Windows 10 version 2004 or later, x64, OpenGL 3.3, and SDR.
Settings use Microsoft Edge WebView2 Runtime. The installer includes a bootstrapper
that downloads and installs the runtime if needed; portable ZIP users need it
installed separately. Development tools are not required. HDR and exclusive
fullscreen are unsupported.

This is a preview. Earlier builds were tested in Parallels. Frame pacing
on physical GPUs and compatibility with individual games still need testing.

## Test scene and custom effects

On the Game tab, click **Compare** and drag the divider across the sample.
Use the button in the corner for a larger view. The sample is a still image
for the selected preset and screen shape. You can try it before starting a game.

To see the effect in motion or test a custom shader, click **Test scene**,
select it in the window list, turn on the effect and switch back to the scene.
Press F11 or Alt+Enter for fullscreen and Escape to return to a window.

The "Effect" menu includes five presets. To add your own shader, choose
"Add effect from file…" and open a `.lumatape.glsl` file. Once checked, the effect
appears in the menu. The [guide](shaders/README.en.md) has examples and a ready-to-use AI prompt.

## Updates

Check for a new version through "Tools → Check for updates…". Installation requires
confirmation. Update a portable ZIP copy by extracting the new package separately.

## Start with Windows

"Tools → Start with Windows" launches LumaTape in the tray when the current user
signs in. The option requires installation through `LumaTape_<version>_x64-setup.exe`
and cannot be enabled in a portable ZIP copy. It is off by default. This setting does
not turn on the effect.

If you disable LumaTape in Task Manager's Startup apps, it stays disabled until you
explicitly enable startup again. Updates preserve the setting; uninstalling
LumaTape removes its startup entry.

## Image settings

### Processing

New profiles use automatic processing: GPU first, then compatible CPU processing
only for a recognized driver incompatibility with texture sharing between Direct3D
and OpenGL (GPU interop).
Having the capture DLL is not enough: the driver needs `WGL_NV_DX_interop2`.
Other capture errors do not trigger a switch. Saved manual choices stay unchanged.

Both modes target the refresh rate of the display showing the game. For example,
a 144 Hz display sets a target of 144 FPS. The game, Windows capture and
processing time determine how many new frames reach the screen. LumaTape
does not generate intermediate frames.

In Full mode, "Game → Frame rate" shows how many fresh captures reached the
screen per second. Under "Performance", choose a processing mode and compare
"New frames" with "Total presented". The latter includes repeats. When you
return from the game, check the time and processing mode of the last reading.
With at least four intervals between new frames, you can also see the longest
gap and the 95th percentile (p95) for that reading.

On ultrawide displays, capture area also
affects the workload; a smaller window reduces transfer volume. Lightweight supports only overlay effects;
full color processing requires Full mode.

### Screen shape

Flat adds no frame. Rounded CRT adds antialiased opaque corners,
edge shading and glass while preserving pixel positions. Curved CRT warps the
image and requires Full. The radius is relative to the shorter image dimension.
Turning the effect off also removes its screen shape.

### Image distortion

Keyboard and mouse input work in both modes.
"Accurate clicks" allows the built-in curvature: its known geometry is used to
project the system cursor's image. Windows coordinates, button events, the wheel,
Raw Input and mouse capture remain unchanged. This is not general game-input
remapping. Crop/Stretch, custom DAR and a custom `warp` shader require an explicit
choice of "Allow arbitrary distortion". System-cursor projection is disabled for
a custom `warp`; an author's `preserve` declaration alone does not prove that
clicks align.

If part of the window extends beyond the displays, the curved effect with cursor
projection pauses: the normal Windows cursor cannot reach the offscreen part.
Move the window fully on screen to resume the effect without turning it on again.

### Scaling and older games' aspect ratios

Fit preserves the whole frame; Crop
fills the area by trimming edges; Stretch stretches the image. Usually keep the
source aspect ratio. "Legacy game aspect ratio" (DAR) corrects image proportions,
for example a 320×200 frame intended for a 4:3 display with non-square pixels.
It does not resize the window or change how the game renders. It cannot make any
game render in 4:3: applying it to a correct 16:9 image squeezes the image, turning
circles into ovals. 1280×1024 is 5:4, not 4:3. Fitting 16:9 inside a 4:3 area still
displays a 16:9 image.

### 4:3 format

Click **Make 4:3** next to the window size on the Game tab. The same action
is available on the Screen tab. LumaTape resizes the selected window's
client area once, fitting it into the monitor's work area with room for borders,
the title bar and DPI scaling. On a wide display, the window is centered; Windows
resolution stays unchanged. The result is verified, and a failed change is rolled
back. This method does not mask the edges or add artificial bars to the image.
It resizes the window itself: a borderless fullscreen window will also become
smaller and stop filling a widescreen display.

The game decides how to render into its resized window. If it stretches a wide
image, select 4:3 in the game's settings too. If the game changes the size back,
LumaTape reports that the format is no longer applied; use the same button to
retry. It does not repeatedly resize against the game. "Restore"
undoes LumaTape's changes while retaining the effect's enabled state; "Turn off"
also disables the effect. Later user or game window changes are not overwritten.
Masking remains only for compatibility with older JSON/CLI profiles.

"Screen → Windows resolution → Try 4:3 on this display…" uses only modes enumerated by Windows, tests the candidate
and applies it temporarily without writing to the registry. Settings open before
the switch and immediately show a countdown with "Keep" and "Revert". Confirmation
is required within 15 seconds. "Revert" retains the effect's enabled state if
restoration succeeds; closing the window while confirmation is pending performs
an emergency off. A separate watchdog restores the
mode on timeout, exit or main-process crash. A later detected user change is not
overwritten. Win32 has no atomic compare-and-set: a short race or a change and
reversal between polls cannot be ruled out. The watchdog does not cover both
processes terminating together or an OS/driver failure. A GPU/display may stretch
4:3; there is no universal GPU-scaling control.

## Shortcuts, language and storage

| New-profile shortcut | Action |
|---|---|
| Ctrl+Shift+9 | Turn the effect on / off |
| Ctrl+Shift+0 | Emergency off and restore changes |

Existing shortcuts are preserved and listed under "More → Hotkeys".
The alternative pair is Ctrl+Alt+F9 / Ctrl+Alt+F10. A registration conflict leaves the working pair in
place. The menu's shortcut test distinguishes registration from actual receipt;
the commands continue to act while the test is open.

On a Mac, Alt is Option ⌥ and Control is not Command. Function keys may need Fn;
delivery depends on Parallels. LumaTape does not change host settings.
[Windows keys on a Mac](https://support.apple.com/guide/mac-help/windows-keys-on-a-mac-keyboard-cpmh0152/mac),
[Parallels keyboard settings](https://kb.parallels.com/en/114309).
If changing focus in Parallels changes mouse speed or button state, check Smart
Mouse: **Don't optimize for games** resolved this in the tested configuration.
That is a VM setting, not a LumaTape setting.

The Windows display language determines the language at startup: RU selects
Russian, and other languages select English. Regional formats do not affect it; restart the application
after changing the Windows language. Game, preset and custom-shader names are not
translated. Technical OS/driver messages may remain in their original language.

Settings and logs: `%APPDATA%\LumaTape`. Shader library:
`%LOCALAPPDATA%\LumaTape\Shaders`. Saved JSON/CLI profiles continue to work:
intensity 0 bypasses the filter and shape while retaining independent 4:3.
The tray and settings use 100% when an effect is explicitly selected or enabled; simply
reading an older profile does not overwrite its values.

## Diagnostics and limitations

If something goes wrong, open "Tools → Last error…".
[Report an issue](https://github.com/aiwaki/lumatape/issues).

"Performance → Copy diagnostics" excludes screenshots, full paths, shader code and other
windows' titles; nothing is sent automatically. The local JSON log uses a bounded
queue and continuous rotation: the current file and three backups, each up to
4 MiB. Dropped events and write failures are counted.

Measurements separate CPU command submission, GPU shader time, CPU frame transfer
and captured-frame age. Newly captured image rate and presentation rate are
measured separately; neither is the game's internal FPS or monitor refresh rate.
Measurements carry an observation time and validity state. Current rates are
unavailable while paused; a previous reading, when available, is stored separately
with its timestamp. None of these measures total input-to-display latency. `null` means a
measurement is unavailable. Saving a diagnostic PNG synchronizes the GPU and is
not suitable for performance measurement.

Full works in SDR and rejects active HDR/Advanced Color. Exclusive fullscreen,
protected windows/DRM, anti-cheat, whole-monitor Full capture and compatibility
with every game are not claimed. Windows may display a capture-indicator border.
During movement, resizing or focus loss, the effect may temporarily hide and
reveal the original. WGC may stop sending frames for a static image: an already
validated frame can be reused only after source, device and geometry checks.
When motion resumes in CPU mode, the previous image can remain visible for
up to 100 ms while the new frame transfers.
After a capture failure, presentation resumes only after a series of fresh
frames. If the failure quickly recurs, the effect stays paused; turn it off and
on to retry. This does not establish a fix on any particular physical GPU;
that runtime check is still needed.

The system cursor is projected only for the known built-in geometry. XOR-inverting
pixels use a white shape with a black outline, preserving visibility and the
hotspot without reproducing background inversion. Animated system-cursor timing
is not reproduced.
A cursor drawn by a game stays part of its frame. A separate watchdog restores
the normal cursor after failure or more than 500 ms without frames. If the engine
fully hangs, the frozen image itself may remain until the engine resumes or
terminates. The fix for a doubled cursor at Parallels window boundaries has not
yet been confirmed by physical observation.

## Technical documentation

| Task | Document |
|---|---|
| Write a shader using the v1 contract | [Specification](SHADER_SPEC.en.md), [examples](../examples/shaders) |
| Build the application | [Tauri host](../desktop/src-tauri/README.en.md) |
| Prepare a signed update | [Updates](UPDATES.en.md) |
| Understand capture and rendering | [Architecture](ARCHITECTURE.en.md), [capture library](../native/capture/README.en.md) |
| Validate a game, geometry and recovery | [Windows protocol](WINDOWS_VALIDATION.en.md), [Parallels](PARALLELS_SMOKE.en.md) |
| Understand cursor projection | [Cursor projection](../internal/pointer/README.en.md) |
| Understand display-mode changes | [Display modes](../internal/display/README.en.md) |
| Check licenses | [MIT](../LICENSE), [component licenses](../third_party/README.en.md) |

## Building and validation

The current application uses a native Tauri tray and local HTML/CSS/JavaScript
settings loaded on demand. The repository retains React prototypes and a
standalone Go/Win32 interface, but neither is part of the current UI.

Build Windows x64 with locked dependencies. Requirements: Go ≥1.23, Rust,
Node/npm for the Tauri CLI, Python ≥3.11, Git, CMake ≥3.24 and Visual Studio 2022
Build Tools with **Desktop development with C++**, C++20 and Windows SDK ≥10.0.26100.
The build SDK is newer than the minimum runtime OS; the APIs used are limited to
build 19041. The commands below use `0.3.1` as an example version. Substitute the
version from `desktop/package.json`, `Cargo.toml` and `tauri.conf.json`;
it must match across all three files.

```powershell
.\scripts\build-desktop.ps1 -Version 0.3.1
```

The script builds the native DLLs, Go engine/testcard/watchdog, resources and
Tauri host, then creates a clean ZIP, SHA256, metadata and licenses. React/Vite
is not built. Signed NSIS packages are built separately using the
[update instructions](UPDATES.en.md).

Cross-building on macOS/Linux needs the `x86_64-pc-windows-msvc` target,
`cargo-xwin`, LLVM and an explicitly prepared native CMake install directory:

```sh
scripts/build-desktop.sh /absolute/native-install 0.3.1
```

See the [Tauri host guide](../desktop/src-tauri/README.en.md) for resource preparation
and local startup.

```sh
sh scripts/check.sh                        # Go unit/race/vet + Windows cross-build
sh scripts/validate-shaders-macos.sh        # built-in shaders, Mac CGL/OpenGL
sh scripts/validate-custom-shaders-macos.sh # custom shaders, Mac CGL/OpenGL
cd desktop && npm run test:host            # Rust host/menu/updater
npm run test:settings                      # current settings-window model
```

These are separate validation layers: portable logic, Mac CGL, Windows CPU
compatibility and physical Windows GPU. Passing unit tests or a cross-build does
not prove image quality, real-click alignment or a particular game's compatibility.
For Windows checks, use the [protocol](WINDOWS_VALIDATION.en.md) and the bundled test
scene. `lumatape-testcard.exe --fullscreen --pointer-test` starts the cursor-test
scene without a border; `--color-field` helps assess noise and chroma.

The separate `scripts/build-windows.ps1` builds the legacy/CLI Go application with
Win32 UI, not the main Tauri host. Its `--snapshot` is for diagnostics, not gaming.
Tests of the retained `desktop/ui` and prototypes do not validate the current tray or settings.

Portable settings and geometry are in `internal/config`, `internal/geometry` and
`internal/display`; shaders are in `internal/render/shaders`, and the platform
layer is in `internal/platform`. The tray model is
`desktop/src-tauri/src/tray_model.rs`, dispatch is in `tray.rs`, and native dialogs
are in `native_dialog.rs`. The settings window is in `settings.rs` and
`desktop/tray-assets/`.
