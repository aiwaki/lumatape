# Windows validation

[Русский](WINDOWS_VALIDATION.md) | [English](WINDOWS_VALIDATION.en.md)

This protocol covers the current **Tauri tray and settings window**, plus the Go rendering engine.
It is a checklist, not a claim that every combination has passed. Record results
against the exact release, binary hashes and environment under test. Browser demos
and the retained React prototypes do not qualify the shipped interface.

## Candidate and environment

Use Windows 10 version 2004 (build 19041) or later, x64 binaries, SDR and an
OpenGL 3.3 driver. Start with a disposable test profile and the bundled test scene.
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
| First launch | One Tauri icon and one engine; no application panel, Go tray icon or WebView2 descendant. A fresh profile starts disabled. |
| Second launch | The second instance exits without another engine, overlay or hotkey registration. |
| Menu | Left-click opens settings. Right-click opens the native menu. Settings… in the menu returns to the same window. Version appears immediately above Quit; About LumaTape opens the project GitHub URL. |
| Language | Russian Windows UI language selects RU; other UI languages select EN. Regions/date formats do not decide the language. Restart to apply a Windows UI language change. |
| Source | Game lists actual windows and distinguishes duplicate titles. A closed source is not replaced by a different same-title process. |
| Status | With the effect off, select a source and immediately open the tray. Neither the menu nor the tooltip should briefly claim Active. Repeat after a hotkey, focus loss and source closure; an enabled preference alone does not mean a visible effect. |
| Enable | Open Tools → Test scene, select it under Game, choose an effect and enable it. Return focus yourself; require fresh captured frames and working native input. |
| Settings | Changes apply directly, checked choices match applied state, and invalid combinations explain why they are unavailable. No intensity slider or manual shader-parameter editor is expected. |
| Failure | Missing capture DLL, device/source failure or hotkey conflict leaves no opaque covering surface. An error must not claim that a previous working configuration was replaced successfully. |
| Disable/quit | Surface and projected cursor disappear; owned format changes are restored. Cleanup errors remain visible/recoverable. Restart must not silently repeat an emergency-disabled format change. |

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

## Format and recovery

Under Screen, check Make window 4:3, Restore and Windows resolution.
Apply 4:3 with the effect off. Confirm the display mode if selected.
Turn on the effect from settings, then repeat from the tray. Check that the
format stays applied. Selecting another game must not transfer the change to it.
A second Turn on command while the tray refreshes must not disable the effect.

Window formatting must save restoration state, fit the client
and frame into the monitor work area, and verify the actual client size. It adds
no mask. Test game-enforced size limits, subsequent game resizes, explicit retry
and preset changes without repeated resizing. 1280×1024 is 5:4; the game still
controls internal resolution and FOV.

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

Measure after warm-up with PNG capture disabled. Save duration, fresh-frame count,
frame age distribution, transfer/submission timings, stalls, focus interruptions
and memory growth. GPU shader time alone is not total latency. Test GPU and CPU transfer
with the same moving source at 60 and 144 Hz if both modes are available.
Move the window to another display and verify that `refresh_hz` follows it.
Compare fresh frames with total presentations including repeats. Check frame
spacing during motion and after resuming.

Use a stationary source and deterministic pointer motion, then qualify real games
in windowed/borderless mode on physical hardware. Separate portable tests, Mac
shaders, Windows CPU compatibility, hardware GPU interop and installer updates in
the report. Mark unavailable equipment and unrun cases explicitly. Exclusive
fullscreen, HDR, Full monitor capture and anti-cheat/protected-capture bypass are
outside the supported scope.

## Regressions from the October 11, 2026 report

On the new candidate, check:

- Animate the test card, hold a static image for at least 5 seconds, then resume.
  An unchanged image alone must not hide the effect. Idle reuse requires the new
  capture DLL; loading an older DLL does not qualify this feature.
- Genuinely late frames, recovery through a series of fresh frames, then another
  stall. Repeated stalls should produce an explained pause rather than continuous
  flicker. A healthy capture with no new frames cannot reliably distinguish a
  static source from a silently stalled source; record this limitation.
- Alt+Tab, opening settings, minimize/restore, source closure and off/on. Unrelated
  foreground windows must remain uncovered.
- Full GPU and CPU. Compare Game → Frame rate with `frame_rates.fresh_frame_fps`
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
