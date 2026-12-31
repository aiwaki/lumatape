# Windows IPC lifecycle smoke

[Русский](README.md) · English

This developer tool checks the Go engine. Run it in an interactive Windows desktop,
with a separately started test card and no other LumaTape engine. The engine
executable must have its normal GLFW/capture DLLs beside it. The lifecycle/EOF
cases do not automate input. No case changes the system display mode or modifies
the main user profile.

On first launch, LumaTape waits for an in-game module without capturing windows.
WGC tests opt in with `capture.allow_window_capture=true` and choose a transfer
method (`auto`, `gpu` or `compatibility`). The `capabilities` and `shaders` cases
set this in a private profile to probe the driver before the first request.
Other cases grant permission in the `apply` request. The `auto` setting only
selects the transfer method.

Use a new `--output` folder for each run or omit it. The child engine keeps
its logs, recovery data and shaders under `<output>\local-app-data`.

## Startup and diagnostics

```powershell
.\windows-control-smoke.exe --engine C:\LumaTape\engine\lumatape-engine.exe --target-pid 1234 --case lifecycle --output C:\LumaTape\ipc-lifecycle
.\windows-control-smoke.exe --engine C:\LumaTape\engine\lumatape-engine.exe --target-pid 1234 --case eof --output C:\LumaTape\ipc-eof
.\windows-control-smoke.exe --engine C:\LumaTape\engine\lumatape-engine.exe --target-pid 1234 --case input --input-helper C:\LumaTape\lumatape-source-input.exe --target-exe C:\LumaTape\engine\lumatape-testcard.exe --output C:\LumaTape\ipc-input
```

Use the actual test card PID. If that process has multiple eligible windows,
also pass `--target-title "LumaTape test card"`, using its exact current title
for the scene's language. Omit
`--expect-gpu-unavailable` on a GPU where the native interop path may work; this
flag explicitly requires GPU rejection and is intended for the Parallels fixture.
Without `--output`, artifacts go to a new private temporary directory.
Process creation has a separate 15-second deadline (`--startup-timeout 1s..60s`).
JSONL `process_start_begin`, `process_started` or `process_start_timeout` identify
whether failure preceded protocol readiness. On startup timeout only parent pipe
ends close: a late engine receives EOF, and the helper never calls process Kill.
`process-start-timeout-stacks.txt` captures the helper's Go goroutines to locate
the blocked startup call. A DPI setup refusal fails before geometry testing;
the helper never treats an unverified DPI context as physical-pixel evidence.

If startup fails again, first preserve its JSONL, stack dump, stderr and protocol
log. `process_start_begin` without `process_started` points to process creation;
`process_started` without `ready` points to engine initialization/protocol.
Record the exact engine/helper SHA-256 and, while the owned processes still live,
their PID, parent PID, session, executable path, command line, CPU and thread wait
states. Compare a direct launch of the same engine from the same directory only
after the prior helper has exited and its child cleanup is known. Do not change
the GPU backend or assume an ARM/driver failure from missing `ready` alone.

## Lifecycle and EOF

The first two `lifecycle` requests ask for CPU capture and a 4:3 resize.
One omits `allow_window_capture`, the other sets it to `false`. Both must fail
without changing the source, configuration or window geometry. The third request
explicitly grants capture permission.

The lifecycle case checks correlated protocol replies, exact live source
identity, explicit Full CPU plus rounded screen and actual 4:3 client resize,
configuration preservation after rejected GPU/reload requests, real renderer
PNG previews before/after, exact original outer rectangle after emergency, and
cleanup acknowledgement followed by exit code 0. The EOF case closes host stdin
after applying the window change and requires exit code 0 plus exact restoration.
It never force-kills the engine on timeout.

Artifacts include a private `config.json`, engine diagnostic log/stderr, compact
protocol log, and preview PNGs. The output JSONL records assertions, not evidence
of live foreground rendering: the helper deliberately does not focus the target.
Full capture visibility, mouse alignment, native GPU support, and physical display
mode restoration require their separate Windows tests. These cases temporarily
resize the chosen test card and restores it through the engine's cleanup path.

## Capture rate and idle source

`capture-health.ps1` starts its own testcard with `--capture-smoke`, then runs
`--case capture-health` against that exact PID, executable and creation time.
Use absolute paths for `-Engine`, `-Testcard`, `-Helper` and a new
`-OutputDirectory`. Run it from the interactive Windows session with no other
LumaTape process. DLLs belong beside the engine. It uses a private profile.

Full CPU (`-Transfer compatibility`) is the default. Use `-Transfer gpu` to test
GPU capture. The check fails if GPU capture is unavailable. To compare pacing,
repeat the GPU run with `-GpuPacing timer` and a new output directory. Keep the
same window dimensions and monitor.

For a 30-second CPU check, run `Compare-CPU.exe` from the test archive.
Both checks use the same helper binary. Its filename or the `--compare-cpu`
or `--compare-gpu` flag selects the mode. Use the engine and test card from
the same build.

For a three-run comparison, quit LumaTape from the tray and run `Compare-GPU.exe`
from the separate test archive. To build it yourself, run
`go build -trimpath -o Compare-GPU.exe ./scripts/windows-control-smoke`
in the repository root on Windows and put the EXE beside the portable build’s
`engine` directory. Leave the test card in the foreground. The first
run keeps the Windows capture interval, the second requests 1 ms and the third
tests timer pacing separately. The program prints the location of the local
`comparison.json` report. Share only this file. Raw logs can contain paths and
window titles.

To test the fullscreen command, quit LumaTape from the tray and run
`.\Compare-GPU.exe --compare-borderless`. The helper starts its own test card
in a regular window. It checks frame styles, screen coverage, repeated requests
and restoration from normal, maximized and minimized states. If the game moves
and resizes its window, undo should restore only the frame. A conflicting
4:3 request, a missing source and stale settings must leave the window unchanged.

The helper then uses Full with automatic transfer to verify overlay placement
and checks restoration on disable, emergency stop and exit. To test crash
recovery, it forcibly stops and restarts only its own test engine with a
private profile.

The helper also applies windowed 4:3 and minimizes the card. It checks both
explicit undo and recovery after restarting the engine. In each case the card
must stay minimized and return to its original size and position when restored.
The test expects version 3 recovery records for 4:3 and version 2 for borderless
fullscreen. Leave the card in front. The helper saves the results in
`borderless.json`.

To test switching back to a borderless fullscreen window, quit LumaTape from
the tray and run one of these commands. The first tests Full with GPU transfer
and the second uses CPU transfer.

```powershell
.\Compare-GPU.exe --compare-fullscreen
.\Compare-GPU.exe --compare-fullscreen-cpu
```

Each command runs once. The helper sets its own test card to stay on top,
minimizes it, checks that it remains in the source list and turns the effect on.
The overlay must stay hidden while the card is minimized. The helper restores
the card and checks that it has focus and that the overlay sits above it with
matching size and position. This check does not cover exclusive fullscreen.

All comparison modes request 240 test card draws per second. For the same workload in
PowerShell add `-SourceFPS 240`. The script uses the regular timer by default.
If the source runs slower than the display, this test cannot establish the
maximum capture rate.

`Paints` counts test card draws per second. `Fresh` counts new captured frames shown
per second. `Presented` includes repeats. `WgcUs` is the minimum update interval read
back from Windows in microseconds. A value of −1 means unavailable and −2 means
the request failed. Identical readbacks cannot establish an interval effect.
Evaluate motion on a physical display.

```powershell
$paths = @{
  Engine = 'C:\LumaTape\engine\lumatape-engine.exe'
  Testcard = 'C:\LumaTape\engine\lumatape-testcard.exe'
  Helper = 'C:\LumaTape\windows-control-smoke.exe'
}
.\capture-health.ps1 @paths -Transfer gpu -OutputDirectory C:\LumaTape\gpu-default
.\capture-health.ps1 @paths -Transfer gpu -GpuPacing timer -OutputDirectory C:\LumaTape\gpu-timer
```

The case measures 15 seconds of animation, six seconds with the source timer
stopped, then six seconds of motion after the timer restarts. It checks filter
off/on and source closure, uses a flat screen, preserves window geometry and
saves no PNGs.

`engine-smoke/capture-health-summary.json` reports testcard paints per second,
presentation FPS and newly presented capture frames per second. It also reports
the median of the short-window mean times for frame acquisition, texture release
and buffer swap. Only measurement windows entirely within each phase count
toward that phase's medians. With at least four complete gaps between fresh
presentations in a two-second window, the summary also reports the median of
window p95 values and the longest gap. Individual readings, focus and visibility are in
`capture-health-samples.jsonl`.

The helper checks the active backend and pacing. It rejects older engines
that report a fixed CPU frame rate limit. Low rates
alone do not fail the run. Windows timer requests cannot guarantee a redraw
rate. The testcard counter measures successful GDI draws, including repaints
requested by Windows.

Some Windows versions keep sending identical WGC frames for a static window.
`idle_reuse_exercised=false` means that run did not prove the idle reuse branch;
it is not a failure by itself. The measurements qualify only this testcard and
backend, not physical GPU performance or every screen refresh. The helper never
injects held input or closes a window whose fixture identity changed.

## Input and hotkeys

The `input` case invokes the separately built
`scripts/windows-ui-smoke/cmd/source-input` helper; the main module has no makc
dependency. Both helper and testcard paths must be absolute. That helper validates
the exact live PID/executable and `LumaTape.Native.TestCard` window class, checks
foreground ownership before SendInput, and releases its keys/buttons on failure.

With a fresh profile, the helper focuses the test card for 700 ms and checks
that In-game stays in `waiting-source` without a selected window, capture backend
or visible effect. It saves the result in `first-run-direct.json`. The helper
then pins that exact card, disables foreground following and explicitly enables
Windows capture with automatic GPU or CPU transfer. It sends no keys before
the first VHS Tape frame and checks that the toggle counter stays unchanged.
It then sends `Ctrl+Shift+9` three times (off, on, off), waiting 650 ms after each off to
catch unintended automatic reactivation. The four snapshots are
`automatic-snapshot.json`, `first-off-snapshot.json`, `first-on-snapshot.json`
and `second-off-snapshot.json`. The card stays pinned for the geometry checks.

The case then selects Full CPU, rounded screen, mouse-exact input, window 4:3 and
`Ctrl+Shift+9` / `Ctrl+Shift+0` in its private profile. It explicitly focuses the
owned testcard, waits for actual `full-compatibility` presentation, checks one real
click count increment, then checks exact hotkey receipt deltas and filter state
after off/on. Turning the filter off hides the surface, releases capture and
sets the state to `disabled`. The window keeps its 4:3 size. Turning the effect
back on must restore `active`, intensity 1 and rounded corners. Both commands
preserve the client and outer bounds and all preferences except `enabled`.
A real emergency combo must advance its receipt and emergency
sequence, disable both filter and format, clear recovery, and restore the exact
original outer rectangle. A stale apply must remain rejected; quit must acknowledge
cleanup and exit 0. Step reports and authoritative snapshots are saved beside the
JSONL log. Missing focus, duplicate/missing receipts or an inactive Full backend
fail the case. An input helper timeout is reported without force-killing it while
deferred key release may still be necessary. This proves Windows SendInput delivery
on that desktop, not physical Mac keyboard/Parallels key translation.

Child processes must use `CREATE_NO_WINDOW` without Go's
`SysProcAttr.HideWindow`. `HideWindow` adds `STARTF_USESHOWWINDOW/SW_HIDE`, which
overrides the child's first `ShowWindow` call. For source-input, that call targets
the testcard: launching with this flag makes its HWND foreground but invisible,
leaving the engine paused with no Full frames. Do not use that flag to
suppress consoles; the separate creation flag already does that. The source
visibility/backend assertion remains required.

## Shaders

The `shaders` case uses the real renderer and examples in LumaTape format:

```powershell
.\windows-control-smoke.exe --engine C:\LumaTape\engine\lumatape-engine.exe --target-pid 1234 --case shaders --expect-gpu-unavailable --shader-file C:\LumaTape\examples\shaders\amber-crt.lumatape.glsl --secondary-shader-file C:\LumaTape\examples\shaders\cold-bleed.lumatape.glsl --output C:\LumaTape\shader-smoke
```

This case requires the Parallels test environment with no interop support. It
keeps `capture.transfer=auto` in the saved config and requires a successful CPU
Open, exact shader defaults and actual window 4:3. Import runs real GLSL compile;
a parser-valid body with an undefined function must return `shader_compile_failed`
without writing an asset or changing config, source geometry or the owned live
program ID. Duplicate import must retain one immutable ID; library/source roundtrip
must match. Decoded PNG pixels must show exact 0% bypass, a visible 100% difference
and opaque alpha. Previewing Cold Bleed must leave the live Amber program/config
unchanged. Out-of-range parameters and a warp shader under mouse-exact input must
be rejected atomically. Emergency restores the exact original rectangle, rejects
a stale Apply, and Quit requires cleanup acknowledgement followed by exit 0.

The source files are read from the two explicit absolute paths. The case does
not focus or inject input unless both `--input-helper` and `--target-exe` are
provided; those flags add only a validated foreground request for the owned
testcard and an actual Full-active assertion. The PNGs remain synthetic renderer
previews, not captured game screenshots. `shader-summary.json` distinguishes
that optional foreground evidence; final STOP/Quit assertions are in JSONL.

## Built-in presets

The `presets` case checks all five effects on a physical PC or in Parallels
without changing the window size or display mode. On Parallels without GPU
interop, add `--expect-gpu-unavailable` to require CPU fallback.

```powershell
.\windows-control-smoke.exe --engine C:\LumaTape\engine\lumatape-engine.exe --target-pid 1234 --case presets --input-helper C:\LumaTape\lumatape-source-input.exe --target-exe C:\LumaTape\engine\lumatape-testcard.exe --output C:\LumaTape\presets-smoke
```

The input helper brings only the specified test card to the foreground
after verifying its PID and executable. Each preset uses Windows capture with
automatic transfer, intensity 1, flat shape and no format change. The test
requires `active`, a visible surface, unchanged geometry and the same confirmed
backend (`full-gpu` or `full-compatibility`) for every preset.

The `actual_backend` field in `presets-summary.json` records the transfer method.
The helper checks that all six `*-synthetic-preview.png` images have distinct
decoded pixels. **These are synthetic renderer previews of the original and the
five effects. They do not capture gameplay.** The report is written only after
restoration, rejection of a stale request and a clean engine exit with code 0.

## Build

Run from the repository root:

```sh
export GOOS=windows GOARCH=amd64 CGO_ENABLED=0
go build -trimpath -o artifacts/polish-validation/windows-control-smoke.exe ./scripts/windows-control-smoke
go -C scripts/windows-ui-smoke build -trimpath -o ../../artifacts/polish-validation/lumatape-source-input.exe ./cmd/source-input
```
