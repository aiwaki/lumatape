# LumaTape documentation

[About LumaTape](../README.en.md) · [Русский](README.md) · English

## First launch

For updates from the tray, download the [Windows x64 installer](https://github.com/aiwaki/lumatape/releases/latest)
(`LumaTape_<version>_x64-setup.exe`). For the portable version, extract the entire
ZIP and run `lumatape.exe`. Keep the `engine` folder next to it.
Click the icon by the Windows clock to open settings. Right-click for quick actions.

Under **Performance → Processing**, choose where to apply the effect.

| What you want to do | What to select |
|---|---|
| Play a compatible game, including in exclusive fullscreen | **In-game**. For OpenGL, Direct3D 9 and 11, [set up the module](#opengl-direct3d-9-and-11-games) once per game. Vulkan has a [separate launch option](#launch-with-vulkan). |
| Try an effect on the test scene, a regular window or a borderless game | **Windows capture**. This option also supports custom shaders. No ReShade setup needed. |
| Add scanlines, vignetting and noise without reading the window's pixels | **Lightweight · no color shaders**. |

New profiles start with In-game, Active window and **VHS Tape**.
"Waiting for a compatible game" means LumaTape has yet to hear from a
game module. It won't start capturing a window on its own. If you previously
used Full, select Windows capture again after updating. LumaTape remembers
your choice and keeps your preset and [shortcuts](#shortcuts-language-and-storage).

To keep the game fullscreen and fit the picture into a 4:3 frame, choose
**Screen → [In-game framing](#43-format) → Fit 4:3**. For a curved screen,
choose **Game → Screen shape → Curved CRT**.

## OpenGL, Direct3D 9 and 11 games

The ReShade add-on works with 64-bit OpenGL, Direct3D 9 and 11 games without DXVK.
It doesn't support 32-bit games or Direct3D 12.

**Some online games may ban your account for using ReShade.** Check the
game's rules before installing it. Turning off the effect in LumaTape leaves
ReShade loaded. For windowed games you can use Windows capture without
installing any add-ons.

For a default installation, open `%LOCALAPPDATA%\LumaTape\add-ons` in File Explorer
and copy the expanded path from the address bar.

1. Close the game. Download [ReShade with full add-on support](https://reshade.me/#download).
   Select the game's executable and its graphics API. For Geometry Dash, choose OpenGL.
2. If the game has no other add-ons, set `AddonPath` in the `[ADDON]` section of
   `ReShade.ini` to the full path of LumaTape's `add-ons` folder. For example,
   `AddonPath=C:\Games\LumaTape\add-ons`. When you update LumaTape in place,
   each game using that folder loads the new module on its next launch.
   If you use other add-ons, keep their current path. See the
   [setup instructions](../native/addon/README.en.md).
3. If LumaTape resized the window or changed the Windows resolution,
   click **Restore** first. Select **Performance → In-game**, **Game →
   Active window** and one of the five built-in presets.
   If the effect is off, click **Turn on**.
4. Launch the game as usual. On subsequent runs, just open LumaTape and the
   game. You can skip the executable picker and keyboard shortcuts.

If LumaTape keeps waiting, look for LumaTape on the Add-ons tab in ReShade.
Restart the game after changing the path. OpenGL requires version 4.3 or later
and 8-bit SDR. Disable MSAA on Direct3D. Direct3D 9 also requires SDR.
See the [module details](ARCHITECTURE.en.md#reshade-add-on).

Enable exclusive fullscreen in the game itself. Support depends on the game
and driver. **Go fullscreen** in LumaTape expands a borderless window.

## Choosing a window

On the Game tab, choose an effect and optionally pin a window by name.
If the effect is off, click **Turn on**. To select **Active window** again,
restore any changes to the window size or Windows resolution first.

After Alt+Tab, In-game mode follows only games with a compatible module.
Windows capture can follow you to a browser or File Explorer too.
LumaTape skips its own windows and the desktop. It leaves automatically
selected window titles out of your saved profile.

If the game has no borderless mode, start it in a window. Select that window
on the Game tab and click **Go fullscreen**. LumaTape removes the frame and
fits the window to its current monitor without changing the Windows resolution.
**Restore window** returns the frame and previous placement. Turning off the
effect or quitting also restores the window. If LumaTape resized the window
or changed the Windows resolution, click **Restore** first. You can keep
in-game 4:3 enabled. Some games enforce a fixed window size.
If the game refuses the change, LumaTape rolls it back.

Windows capture works in windowed or borderless mode. If your game has no
compatible module, switch it from exclusive fullscreen to a window or
borderless mode and select Windows capture.

If Alt+Tab minimizes the game, you can still select its window in the list
and click "Turn on". The effect appears when you return to that same window.
It resumes automatically each time you switch back.

"Turn off" removes the effect and restores window or display-mode changes
made by LumaTape. In Active window mode, automatic selection resumes when
you click "Turn on" or restart LumaTape. "Quit" closes the application.
Use the tray for quick actions. In settings, you can choose a game, effect and
format or check frame rates. The first launch creates only the tray. Launching
again opens settings in the existing instance. Closing settings leaves the
effect on unless a Windows resolution change is pending. In that case,
closing settings cancels the change and turns the effect off.

## Requirements

LumaTape is free and open source. It requires Windows 10 version 2004
or later, x64 and OpenGL 3.3.
Settings use Microsoft Edge WebView2 Runtime. The installer includes a bootstrapper
that downloads and installs the runtime if needed; portable ZIP users need it
installed separately. Development tools are not required.

Frame pacing depends on the game and GPU. Streaming through Windows App can
introduce additional delays.

## Launch with Vulkan

The Vulkan layer processes frames inside x64 SDR games. Check whether the
game allows third-party graphics layers. In online games, using a layer
may put your account at risk.

1. Run LumaTape without administrator privileges. Select **Active window**,
   **Performance → In-game** and one of the five built-in effects. You can
   change the screen shape and aspect ratio as you play.
2. Each time you play, right-click the tray icon and choose **Tools → Launch with Vulkan…**.
   Select the trusted game executable itself on a local drive. If the game is
   already running, close it first.

If the game already uses Vulkan, keep its current graphics settings.
For some Unity and Unreal Engine games, LumaTape offers to request Vulkan
at launch. Declining cancels the launch. If the game cannot start with Vulkan,
launch it normally.

If the game already uses [DXVK](https://github.com/doitsujin/dxvk/wiki/Windows),
you can try launching it with Vulkan. LumaTape does not install DXVK.
Windows support in DXVK is unofficial, and Alt+Tab may cause problems.
For OpenGL, Direct3D 9 or 11, use the [ReShade add-on](#opengl-direct3d-9-and-11-games).

## Test scene and custom effects

On the Game tab, click **Compare** and drag the divider across the sample.
Use the button in the corner for a larger view. The sample is a still image
for the selected preset and screen shape. You can try it before starting a game.

For a moving image, select **Performance → Windows capture**.
On the Game tab click **Test scene**, then switch to its window.
If you pinned a different window, select the scene in the window list
and turn on the effect. Press F11 or Alt+Enter for fullscreen and Escape
to return to a window.

Windows capture also supports custom shaders. Select **Add effect from file…**
on the Game tab or in the tray, then open a `.lumatape.glsl` file.
Once LumaTape checks the file, the effect appears in the list.
The [guide](shaders/README.en.md) includes examples and a ready-to-use AI prompt.

## Updates

Check for a new version through "Tools → Check for updates…". Installation requires
confirmation. Update a portable ZIP copy by extracting the new package separately.

## Start with Windows

"Tools → Start with Windows" launches LumaTape in the tray when the current user
signs in. The option requires installation through `LumaTape_<version>_x64-setup.exe`
and cannot be enabled in a portable ZIP copy. It is off by default. LumaTape
uses the same window selection at sign-in as when you start it yourself.

If you disable LumaTape in Task Manager's Startup apps, it stays disabled until you
explicitly enable startup again. Updates preserve the setting; uninstalling
LumaTape removes its startup entry.

## Image settings

### Processing

In-game mode processes the frames the game presents. Window capture
counters don't measure the game's frame rate.

Windows capture tries the GPU first. If the driver cannot share textures
between Direct3D and OpenGL through `WGL_NV_DX_interop2`, LumaTape tries
CPU transfer. Other capture errors leave the transfer method unchanged.
To lock the transfer method, select **Window capture · GPU** or
**Window capture · CPU**.

Both transfer methods target the refresh rate of the display showing
the game. For example, a 144 Hz display sets a target of 144 FPS.
The game, Windows capture and processing time determine how many new frames
reach the screen. LumaTape does not generate intermediate frames.

With window capture, "Game → Frame rate" shows how many fresh captures reached the
screen per second. Under "Performance", choose a processing mode and compare
"New frames" with "Total presented". The latter includes repeats. When you
return from the game, check the time and processing mode of the last reading.
With at least four intervals between new frames, you can also see the longest
gap and the 95th percentile (p95) for that reading.

On ultrawide displays the size of the game window can make a noticeable
difference. A smaller window means less data to transfer.

### Screen shape

Under **Game → Screen shape**, choose Flat, Rounded CRT or Curved CRT.
Rounded CRT adds a subtle glass reflection and darkens the edges.
Curved CRT also bends the picture. The shorter side of the picture
determines the corner radius. Turning off the effect removes the frame
and curvature.

**In-game** mode supports all three shapes with automatic window selection.
A cursor drawn by the game curves with the picture. The Windows pointer stays
in place and may miss buttons. If that happens, try Rounded CRT and Original
framing.

With **Windows capture**, selecting Curved CRT pins the current window.
Choose Flat or Rounded CRT before switching back to Active window. To keep
Curved CRT when switching from In-game to Windows capture, select a specific
window first.

### Image distortion

Keyboard and mouse input work with either setting. To adjust cropping,
stretching or aspect ratio manually, or to use a custom `warp` shader,
expand **Screen → Scaling and aspect ratio** and select **Allow arbitrary
distortion**. Check that clicks still line up with buttons in the game.

Only Windows capture can draw the system cursor at its projected position
on the curved screen. Windows coordinates, button events, the wheel, Raw Input
and mouse capture remain unchanged. A custom `warp` disables projection.
A shader author's `preserve` declaration alone does not guarantee alignment.

If part of the window extends beyond the displays, the curved effect with cursor
projection pauses: the normal Windows cursor cannot reach the offscreen part.
Move the window fully on screen to resume the effect without turning it on again.

### Scaling and older games' aspect ratios

Fit entire image keeps the whole frame visible. Fill and crop trims the
edges to fill the window. Stretch resizes the image to match the window.
For most games, keep the original aspect ratio. "Legacy game aspect ratio" (DAR) corrects image proportions,
for example a 320×200 frame intended for a 4:3 display with non-square pixels.
It does not resize the window or change how the game renders. It cannot make any
game render in 4:3: applying it to a correct 16:9 image squeezes the image, turning
circles into ovals. 1280×1024 is 5:4, not 4:3. Fitting 16:9 inside a 4:3 area still
displays a 16:9 image.

### 4:3 format

Select **Performance → In-game**, then open **Screen → In-game framing**.
The module reshapes the final image, including the game's interface. Window
size, Windows resolution and the game's field of view stay the same.

| Option | What you'll see on a wide display |
|---|---|
| Original | The aspect ratio set by the game. |
| Fit 4:3 | The entire picture with black bars on either side. |
| Crop 4:3 | A picture that fills the display. The top and bottom are cut off, including any interface elements there. |

Both 4:3 options enable arbitrary distortion in one step. Expand **Scaling
and aspect ratio** for more control. If circles look like ovals, switch back
to **Original**. This can happen when a game already renders correctly in
widescreen.

**Window size.** To resize the game window, choose Windows capture,
pin the window and click **Make 4:3** on the Game tab or **Make window 4:3** on the Screen tab.
LumaTape resizes the client area once to fit the display, allowing for borders,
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

The toggle shortcut works in Active window mode too. If you pinned a window,
the shortcut still targets it after Alt+Tab. If that window has closed,
restore any window or display changes made by LumaTape, then use the shortcut
in another window to turn on the effect.

Emergency off also disables automatic window selection on subsequent launches.
To restore it, select **Active window** on the Game tab.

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
`%LOCALAPPDATA%\LumaTape\Shaders`. With Windows capture or Lightweight,
intensity 0 in JSON bypasses the filter and shape while retaining independent 4:3.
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

**HDR support in Windows capture is experimental.** You can leave Windows HDR on.
LumaTape detects the display mode from the game window. Automatic color management
can stay on in SDR. Moving between SDR and HDR displays briefly hides the effect
until a new frame arrives. LumaTape leaves Windows display color settings intact.
For the first test, keep the entire window on one display. If the driver cannot
share HDR textures with OpenGL, try **Window capture · CPU**. It retains HDR at
a higher transfer cost. Command-line PNG snapshots require SDR.

Windows Graphics Capture (WGC) does not support exclusive
fullscreen or whole-monitor capture.
Compatibility with every game, anti-cheat system or DRM-protected window
is not guaranteed. Windows may display a capture-indicator border.
During movement, resizing or focus loss, the effect may temporarily hide and
reveal the original. WGC may stop sending frames for a static image: an already
validated frame can be reused only after source, device and geometry checks.
When motion resumes in CPU mode, the previous image can remain visible for
up to 100 ms while the new frame transfers.
After a capture failure, presentation resumes only after a series of fresh
frames. If the failure quickly recurs, the effect stays paused; turn it off and
on to retry. This does not establish a fix on any particular physical GPU;
that runtime check is still needed.

Windows capture projects the system cursor only for built-in geometry. XOR-inverting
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
build 19041. The commands below use `0.3.7` as an example version. Substitute the
version from `desktop/package.json`, `Cargo.toml` and `tauri.conf.json`;
it must match across all three files.

```powershell
.\scripts\build-desktop.ps1 -Version 0.3.7
```

To build the ReShade add-on and include it in the ZIP, see "Build from source"
in `native/addon/README.en.md`.

The script builds the native DLLs, Go engine/testcard/watchdog, resources and
Tauri host, then creates a clean ZIP, SHA256, metadata and licenses. React/Vite
is not built. Signed NSIS packages are built separately using the
[update instructions](UPDATES.en.md).

Cross-building on macOS/Linux needs the `x86_64-pc-windows-msvc` target,
`cargo-xwin`, LLVM and an explicitly prepared native CMake install directory:

```sh
scripts/build-desktop.sh /absolute/native-install 0.3.7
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
For Windows capture checks, use the [protocol](WINDOWS_VALIDATION.en.md) and the bundled test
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
