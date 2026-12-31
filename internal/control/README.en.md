# Local renderer control, protocol v1

[Русский](README.md) · English

The Tauri host starts the exact bundled engine with `--control-stdio
--headless-settings --controller-pid <host PID>` and inherited stdin/stdout
pipes. No network listener, shared endpoint or shell execution command exists.
Without these flags the native settings/tray fallback remains.

The JSON protocol between Tauri and the engine stays at version 1. Window
properties ending in `.v2` belong to a separate protocol between the engine
and the game module.

## Messages and commands

Each UTF-8 line is one JSON object. Request:
`{"v":1,"id":"unique string","type":"snapshot","payload":{}}`.
Response: `{"v":1,"id":"...","ok":true,"result":...}` or
`{"v":1,"id":"...","ok":false,"error":{"code":"...","message":"...","applied":false,"unsaved":false},"result":...}`.
Preserve the whole error envelope. A failed save can have `applied:true`, and
result remains the authoritative post-operation snapshot. Never automatically
retry a mutable request after an uncertain result.

Events use `{"v":1,"event":"ready|state_changed|show_settings|fatal|stopped","data":...}`.
`ready.data` is a snapshot. `state_changed` asks the host to refresh state and
can be dropped under pressure. If a reply or terminal event cannot be delivered,
the engine stops and requests cleanup.

| Command | Payload | Result |
| --- | --- | --- |
| `snapshot` | `{}` | config, snake_case runtime, five built-in presets plus `Custom` with the current effects, each as `{name,effects}`, screen_shapes, hotkeys, exact source or null, confirmation_deadline RFC3339 or null |
| `sources` | `{}` | windows `{id,hwnd,pid,process_created,title}` and monitors `{id,index,device,bounds,work_area,primary}`, `suggested` (suggested window or null) |
| `apply` | `{config,source?,expected_emergency_sequence,expected_config?,reapply_window_format?,fullscreen_window?}` | Authoritative snapshot, also on failure |
| `toggle`, `disable`, `restore`, `reload` | `{}` | Authoritative snapshot |
| `emergency` | `{}` or `{"session_only":true}` | Snapshot after stopping and attempting restoration |
| `resume_auto` | `{"expected_emergency_sequence":0}` using the sequence from the snapshot | Snapshot in `waiting-source` or an error with current state |
| `confirm` | `{"confirmation_deadline":"…"}` | Echo the deadline from the displayed snapshot, preserving fractional seconds. The engine rejects duplicate and stale confirmations. |
| `preview` | `{config,width,height,time,before}` | `{mime:"image/png",width,height,png_base64}` |
| `ui_state` | `{hwnd,visible}` | `{accepted:true}` after verifying host PID |
| `diagnostics` | `{}` | Sanitized diagnostic object |
| `quit` | `{}` | `{clean_shutdown:true}` only after cleanup |

## Sources and preview

HWND/process creation time are strings, never JavaScript numbers. Treat source
IDs as opaque and return the complete selected window object with config. The
engine re-enumerates it, checks HWND/PID/creation identity, and uses its current
title. Controller windows cannot be selected. Rectangles use
`{x,y,width,height}` in physical pixels. A focused host window pauses the
overlay; the engine does not activate a game or settings window itself.

The desktop defaults to `capture.transfer: "direct"` with
`capture.allow_window_capture: false`. It waits for a compatible host when
the current game has no module or rejects a frame. Only after an explicit
capture choice should `apply` request `full` with
`capture.allow_window_capture: true` and transfer `auto`, `gpu` or
`compatibility`. Clear permission when returning to In-game mode.

To change framing in `direct` mode, send a normal `apply` with the full
config. Keep `aspect.enabled:false`. That flag controls window or display
changes and the legacy mask. The following fields control in-game framing.

| Screen → In-game framing | `aspect.source_dar` | `aspect.scale` | `input_mode` |
|---|---|---|---|
| Original | `0` | `fit` | Unchanged |
| Fit 4:3 | `1.3333333333333333` | `fit` | `keyboard-gamepad` |
| Crop 4:3 | `1.3333333333333333` | `crop` | `keyboard-gamepad` |

Manual scaling also supports `stretch`. A nonzero DAR or any scale other
than `fit` requires `keyboard-gamepad`. Direct mode accepts only the original
aspect ratio and 4:3. Set `screen.shape` to `flat`, `rounded` or `convex`.
The last two require `corner_radius:0.04` and `glass:0.15`. For `convex`,
also set `curvature:0.18`.

All three shapes support `auto_window:true`. The module uses
[protocol v2](../../docs/ARCHITECTURE.en.md#in-game-processing) to transform
the final frame. System cursor projection stays off. In-game 4:3 leaves
`runtime.format_active` false. Check framing in `config.aspect` and
the module's confirmation in `runtime.effect_active`.

With `config.auto_window:true`, the engine selects an eligible foreground
window. While waiting for stable focus, the snapshot may show `enabled:false`,
`source:null` and `runtime.phase:"waiting-source"`. To pin a window, send its
`source` object and set `auto_window:false` in the config passed to `apply`.
Once the automatic source changes, do not apply an old draft to the previous
source, even if the two windows have identical titles.

Turn off sends `emergency` with `session_only:true`. The engine cancels pending
actions, hides the effect and restores its changes. It keeps the `auto_window`
preference for the next launch. Sending `emergency` with an empty object or
using the emergency shortcut also disables `auto_window` in the saved profile.

Use `apply` to turn the effect back on for a live source. If the window is
missing or closed, `resume_auto` returns the engine to waiting for a source.
Capture starts separately. This requires `auto_window:true`, `enabled:false`,
format off, registered hotkeys and no pending changes, restoration or error.
A change in these conditions returns `stale_config`.

`runtime.source_client` contains the selected game's current client rectangle
in the same format; it is omitted when unavailable. `format_active` reports
the actual result. If the game returns to wide proportions after resizing,
it becomes false and `format_reason` explains how to retry. Window and system
methods do not add a software 4:3 mask over the changed source.

An explicit `apply` with `fullscreen_window:true` fits the selected game to its
current monitor. Use `false` to restore. Both require an unchanged config,
`expected_config`, `expected_emergency_sequence`, and the selected source with its
live process creation time. No automatic replay. Do not mix with `aspect.enabled:true` or
`reapply_window_format`. In-game framing remains available. The two runtime booleans are independent.
`fullscreen_active` means the client fills the monitor without a frame.
`fullscreen_owned` means LumaTape holds a restore record for this change.

Only an explicit Window 4:3 action sends `reapply_window_format:true`.
It requires a selected window, `aspect.enabled:true`, `aspect.method:"window"`,
and both `expected_config` and `expected_emergency_sequence` preconditions.
Selecting an already active window format does not change its geometry.
If the game changed its size, the action starts a new transaction; there is
no automatic retry. Other preference changes omit this flag.

Preview invokes the same shader renderer on the locked initial GL thread.
It enables a copy of the draft and sets only that copy's intensity to zero for
the before image. PNG compression runs on a worker. Limits: 640×480, two
requests per second, one outstanding request. Preview never changes live
preferences or captures another application.

## Queue and stale-request protection

Limits: 128 KiB input line, 2 MiB output line, 16 ordinary queued commands and
responses. Quit/emergency have dedicated priority slots. Emergency cancels
ordinary pending commands so old Apply requests cannot re-enable the effect.
Stdin EOF/stdout failure signals shutdown independently of queue capacity.
Native/render/config work runs only on the locked main thread.

Every snapshot includes `emergency_sequence` (initially 0). Every emergency
invocation increments it before cleanup, even with `session_only:true` or a failed
restore or save. Both `apply` and `resume_auto` must echo the initial snapshot's sequence.
Missing or stale values return `stale_emergency_sequence` plus current snapshot
before any mutation. On an increased sequence, discard the entire local draft;
do not rebase an old queued Apply automatically. This closes the race where a
request reaches the pipe after emergency already drained queued commands.

New clients also echo the complete `snapshot.config` as `expected_config`.
After the emergency barrier, the engine compares these decoded settings with
the current config on the locked main thread, before source resolution or any
native change/save. A mismatch returns `stale_config` and the authoritative
snapshot. Cancel the old intent and let the user make a new explicit selection;
never automatically refresh the precondition and retry. Malformed or null
`expected_config` returns `invalid_payload`. Absence remains compatible with
older clients, which retain only the emergency-sequence guard. This compares
config values, not JSON formatting, and does not replace live source identity
validation or detect a change that was subsequently reverted to equal values.

## Shutdown and recovery

The host reads stdout throughout the child process's lifetime. For quit/update, wait
for the clean quit response **and actual exit 0**; EOF alone proves neither
cleanup nor restoration. Abort update on failure. Do not use process-tree kill
or inherited kill-on-close jobs: the display watchdog must remain alive.
Host crash closes stdin and requests normal engine cleanup. Forced engine
termination still uses the documented next-launch window recovery fallback.
