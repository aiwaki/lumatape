//go:build windows

package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"time"

	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

// Check the live native state independently of the IPC response. The normal
// placement matters even when the visible window was maximized at entry.
type fixtureFrame struct {
	Outer, Client        geometry.Rect
	Normal               win32.Rect
	Show, Style, ExStyle uint32
}

func readFixtureFrame(hwnd uintptr) (fixtureFrame, error) {
	state, err := win32.SaveWindowState(hwnd)
	if err != nil {
		return fixtureFrame{}, err
	}
	client, err := win32.ClientBounds(hwnd)
	if err != nil {
		return fixtureFrame{}, err
	}
	// Visible testcard styles always include WS_VISIBLE.
	style, _, err := user32.NewProc("GetWindowLongPtrW").Call(hwnd, ^uintptr(15)) // GWL_STYLE
	if style == 0 {
		return fixtureFrame{}, fmt.Errorf("read fixture style: %w", err)
	}
	ex, _, _ := user32.NewProc("GetWindowLongPtrW").Call(hwnd, ^uintptr(19)) // GWL_EXSTYLE
	return fixtureFrame{state.Bounds, client, state.Placement.Normal, state.Placement.ShowCommand, uint32(style), uint32(ex)}, nil
}

func runBorderlessCase(p *peer, target source, hwnd uintptr, initial snapshot, executable, dir string, startupTimeout time.Duration) (result error) {
	verify := func() error { return verifyCaptureFixture(target, hwnd, executable) }
	if err := verify(); err != nil {
		return err
	}
	monitors, err := win32.Monitors()
	if err != nil {
		return err
	}
	var screen geometry.Rect
	for _, m := range monitors {
		if m.Handle == win32.MonitorFromWindow(hwnd) {
			screen = m.Bounds
		}
	}
	if err := screen.Validate(); err != nil {
		return err
	}
	const frameMask = 0x00cf0000 // WS_OVERLAPPEDWINDOW
	const popup = 0x80000000     // WS_POPUP
	const edges = 0x00020301     // WS_EX_STATICEDGE, CLIENTEDGE, WINDOWEDGE, DLGMODALFRAME
	normal, err := readFixtureFrame(hwnd)
	if err != nil {
		return err
	}
	if normal.Show != 1 || normal.Style&frameMask != frameMask {
		return fmt.Errorf("expected a normal framed testcard, got %+v", normal)
	}

	evidence := map[string]any{"original": normal, "monitor": screen}
	journal := filepath.Join(dir, "local-app-data", "LumaTape", "window-recovery.json")
	current := initial
	apply := func(cfg map[string]any) map[string]any {
		return map[string]any{"config": cfg, "source": target, "expected_config": current.Config, "expected_emergency_sequence": current.EmergencySequence}
	}
	// Only the explicitly selected, live source may change. A fullscreen
	// request must never rewrite the saved configuration or enable a filter.
	request := func(kind string, payload map[string]any, fullscreen bool) error {
		if err := verify(); err != nil {
			return err
		}
		r, err := p.request(kind, payload)
		if err != nil {
			return err
		}
		next, err := decodeSnapshot(r.Result)
		if err != nil {
			return err
		}
		if next.Source == nil || next.Source.ID != target.ID || next.Runtime.FullscreenOwned != fullscreen ||
			next.Runtime.FullscreenActive != fullscreen || next.Runtime.FormatRequested || next.Runtime.RecoveryPending {
			return fmt.Errorf("%s unexpected source or window state: owned=%v active=%v format=%v recovery=%v", kind, next.Runtime.FullscreenOwned, next.Runtime.FullscreenActive, next.Runtime.FormatRequested, next.Runtime.RecoveryPending)
		}
		if cfg, ok := payload["config"].(map[string]any); ok && !equalConfig(cfg, next.Config) {
			return errors.New("window request changed unrelated preferences")
		}
		if (kind == "disable" || kind == "emergency") && (next.Runtime.Enabled || next.Runtime.SurfaceVisible || next.Runtime.EffectActive) {
			return fmt.Errorf("%s left the effect on", kind)
		}
		current = next
		return nil
	}
	checkFrame := func(name string, want fixtureFrame) error {
		if err := verify(); err != nil {
			return err
		}
		actual, err := readFixtureFrame(hwnd)
		if err != nil {
			return err
		}
		if actual != want {
			return fmt.Errorf("%s: got %+v, want %+v", name, actual, want)
		}
		evidence[name] = actual
		return nil
	}
	reject := func(name string, payload map[string]any, code string) error {
		if err := verify(); err != nil {
			return err
		}
		before, err := readFixtureFrame(hwnd)
		if err != nil {
			return err
		}
		rejected, err := p.requestRaw("apply", payload)
		if err != nil {
			return err
		}
		var failure backendFailure
		if rejected.OK || json.Unmarshal(rejected.Error, &failure) != nil || failure.Code != code {
			return fmt.Errorf("%s: expected rejection, got ok=%v error=%s", name, rejected.OK, rejected.Error)
		}
		after, err := captureSnapshot(p)
		if err != nil {
			return err
		}
		if after.Source == nil || after.Source.ID != target.ID || !equalConfig(current.Config, after.Config) ||
			current.EmergencySequence != after.EmergencySequence || after.Runtime.RecoveryPending ||
			current.Runtime.FullscreenOwned != after.Runtime.FullscreenOwned || current.Runtime.FullscreenActive != after.Runtime.FullscreenActive {
			return fmt.Errorf("%s: rejected command changed settings, ownership or selected source", name)
		}
		if err := checkFrame(name, before); err != nil {
			return err
		}
		evidence[name+"_code"] = failure.Code
		return nil
	}
	enter := func(name string) error {
		payload := apply(current.Config)
		payload["fullscreen_window"] = true
		if err := request("apply", payload, true); err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
		actual, err := readFixtureFrame(hwnd)
		if err != nil {
			return err
		}
		if actual.Outer != screen || actual.Client != screen || actual.Style&(popup|frameMask) != popup || actual.ExStyle&edges != 0 || !win32.Visible(hwnd) {
			return fmt.Errorf("%s: expected a borderless window covering %+v, got %+v", name, screen, actual)
		}
		evidence[name] = actual
		return nil
	}
	// Set the normal target first. No capture is required for the window-only operation.
	cfg := cloneMap(initial.Config)
	cfg["enabled"], cfg["mode"] = false, "overlay"
	cfg["target"] = map[string]any{"kind": "window", "window_title": target.Title, "monitor": 0}
	cfg["aspect"].(map[string]any)["enabled"] = false
	if err := request("apply", apply(cfg), false); err != nil {
		return err
	}
	missing := apply(current.Config)
	missing["fullscreen_window"] = true
	delete(missing, "source")
	if err := reject("missing_source", missing, "invalid_payload"); err != nil {
		return err
	}
	old := apply(current.Config)
	old["expected_config"], old["fullscreen_window"] = initial.Config, true
	if err := reject("stale_config", old, "stale_config"); err != nil {
		return err
	}
	mismatched := apply(current.Config)
	wrong := target
	wrong.Created += "0"
	mismatched["source"], mismatched["fullscreen_window"] = wrong, true
	if err := reject("stale_source", mismatched, "source_unavailable"); err != nil {
		return err
	}
	if err := enter("enter"); err != nil {
		return err
	}
	first, err := os.ReadFile(journal)
	if err != nil {
		return err
	}
	if err := enter("repeat"); err != nil {
		return err
	}
	if evidence["enter"] != evidence["repeat"] {
		return errors.New("repeated fullscreen changed the window")
	}
	ratio := cloneMap(current.Config)
	aspect := ratio["aspect"].(map[string]any)
	aspect["enabled"], aspect["method"] = true, "window"
	change := apply(ratio)
	change["reapply_window_format"] = true
	if err := reject("conflicting_window_43", change, "apply_failed"); err != nil {
		return err
	}
	replayed, err := os.ReadFile(journal)
	if err != nil || string(first) != string(replayed) {
		return errors.Join(errors.New("repeated or rejected request replaced the restoration record"), err)
	}
	undo := func() error {
		payload := apply(current.Config)
		payload["fullscreen_window"] = false
		return request("apply", payload, false)
	}
	if err := undo(); err != nil {
		return err
	}
	if err := checkFrame("undo", normal); err != nil {
		return err
	}

	// The engine must preserve both maximization and the normal restore point.
	if err := verify(); err != nil {
		return err
	}
	// SW_SHOWMAXIMIZED
	if err := win32.BoolCall("ShowWindowAsync", hwnd, 3); err != nil {
		return err
	}
	var maximized fixtureFrame
	until := time.Now().Add(4 * time.Second)
	for {
		maximized, err = readFixtureFrame(hwnd)
		if err != nil {
			return err
		}
		if maximized.Show == 3 && maximized.Style&0x01000000 != 0 && maximized.Outer != normal.Outer && maximized.Client != normal.Client {
			break
		}
		if time.Now().After(until) {
			return fmt.Errorf("testcard did not maximize: %+v", maximized)
		}
		time.Sleep(25 * time.Millisecond)
	}
	evidence["maximized"] = maximized
	if err := enter("from_maximized"); err != nil {
		return err
	}
	if err := request("disable", map[string]any{}, false); err != nil {
		return err
	}
	if err := checkFrame("disable_when_off", maximized); err != nil {
		return err
	}
	showNormal := func(name string) error {
		if err := verify(); err != nil {
			return err
		}
		if err := win32.BoolCall("ShowWindowAsync", hwnd, 9); err != nil { // SW_RESTORE
			return err
		}
		until := time.Now().Add(4 * time.Second)
		for {
			err := checkFrame(name, normal)
			if err == nil || time.Now().After(until) {
				return err
			}
			time.Sleep(25 * time.Millisecond)
		}
	}
	if err := showNormal("normal_after_maximized"); err != nil {
		return err
	}

	// Undo must not reopen an app the user minimized. Test the saved placement
	// while iconic, then inspect the real client and outer bounds on restore.
	if err := enter("before_minimize"); err != nil {
		return err
	}
	if err := verify(); err != nil {
		return err
	}
	if err := win32.BoolCall("ShowWindowAsync", hwnd, 6); err != nil { // SW_MINIMIZE
		return err
	}
	if err := waitMinimized(hwnd, true); err != nil {
		return err
	}
	if err := undo(); err != nil {
		return fmt.Errorf("undo while minimized: %w", err)
	}
	iconic, err := readFixtureFrame(hwnd)
	if err != nil {
		return err
	}
	const minimize = 0x20000000 // WS_MINIMIZE
	if !win32.Minimized(hwnd) || iconic.Show != 2 || iconic.Normal != normal.Normal ||
		iconic.Style != normal.Style|minimize || iconic.ExStyle != normal.ExStyle {
		return fmt.Errorf("undo lost minimized state or original frame: %+v", iconic)
	}
	evidence["undo_minimized"] = iconic
	if err := showNormal("normal_after_minimized"); err != nil {
		return err
	}

	// The iconic rect is a Windows sentinel, not a player moving the window.
	// Keep both the live undo and restart checks on the same initial conditions.
	minimize43 := func(name string) (fixtureFrame, error) {
		if err := verify(); err != nil {
			return fixtureFrame{}, err
		}
		apply43 := apply(ratio)
		apply43["reapply_window_format"] = true
		reply, err := p.request("apply", apply43)
		if err != nil {
			return fixtureFrame{}, err
		}
		current, err = decodeSnapshot(reply.Result)
		if err != nil || current.Source == nil || current.Source.ID != target.ID || !current.Runtime.FormatRequested ||
			current.Runtime.FullscreenOwned || current.Runtime.RecoveryPending || current.Runtime.Enabled {
			return fixtureFrame{}, fmt.Errorf("applying window 4:3: %v", err)
		}
		sized, err := readFixtureFrame(hwnd)
		if err != nil || sized.Normal == normal.Normal || sized.Client.W*3 != sized.Client.H*4 {
			return fixtureFrame{}, fmt.Errorf("window 4:3 did not change client: %+v %v", sized, err)
		}
		evidence[name] = sized
		if err := verify(); err != nil {
			return fixtureFrame{}, err
		}
		if err := win32.BoolCall("ShowWindowAsync", hwnd, 6); err != nil {
			return fixtureFrame{}, err
		}
		if err := waitMinimized(hwnd, true); err != nil {
			return fixtureFrame{}, err
		}
		return sized, nil
	}
	checkMinimized43 := func(name string, want win32.Rect) error {
		if err := verify(); err != nil {
			return err
		}
		iconic, err := readFixtureFrame(hwnd)
		if err != nil || !win32.Minimized(hwnd) || iconic.Show != 2 || iconic.Normal != want ||
			iconic.Style != normal.Style|minimize || iconic.ExStyle != normal.ExStyle {
			return fmt.Errorf("%s lost minimized state, frame or placement: got %+v want=%+v err=%v", name, iconic, want, err)
		}
		evidence[name] = iconic
		return nil
	}
	if _, err := minimize43("window_43"); err != nil {
		return err
	}
	if err := request("restore", map[string]any{}, false); err != nil {
		return fmt.Errorf("restore 4:3 while minimized: %w", err)
	}
	if err := checkMinimized43("undo_43_minimized", normal.Normal); err != nil {
		return err
	}
	if err := showNormal("normal_after_43_minimized"); err != nil {
		return err
	}

	// Simulate an independent move and resize. Only the frame is still ours.
	if err := enter("before_external_resize"); err != nil {
		return err
	}
	moved := normal.Outer
	moved.X, moved.Y = moved.X+32, moved.Y+24
	moved.W, moved.H = moved.W-64, moved.H-48
	if err := verify(); err != nil {
		return err
	}
	if err := win32.Position(hwnd, moved); err != nil {
		return err
	}
	resized, err := readFixtureFrame(hwnd)
	if err != nil {
		return err
	}
	live, err := captureSnapshot(p)
	if err != nil {
		return err
	}
	if resized.Outer != moved || resized.Client != moved || !live.Runtime.FullscreenOwned || live.Runtime.FullscreenActive {
		return fmt.Errorf("external resize: %+v owned=%v active=%v", resized, live.Runtime.FullscreenOwned, live.Runtime.FullscreenActive)
	}
	evidence["external_resize"] = resized
	if err := undo(); err != nil {
		return fmt.Errorf("undo after external resize: %w", err)
	}
	framed, err := readFixtureFrame(hwnd)
	if err != nil {
		return err
	}
	if framed.Outer != moved || framed.Client == moved || framed.Style != normal.Style ||
		framed.ExStyle != normal.ExStyle || framed.Show != normal.Show {
		return fmt.Errorf("undo should restore the frame but preserve %+v, got %+v", moved, framed)
	}
	evidence["undo_external_resize"] = framed
	if err := verify(); err != nil {
		return err
	}
	if err := win32.Position(hwnd, normal.Outer); err != nil {
		return err
	}
	if err := checkFrame("normal_after_external_resize", normal); err != nil {
		return err
	}

	// Repeat with a real capture in flight and verify the actual overlay.
	cfg = cloneMap(current.Config)
	cfg["enabled"], cfg["mode"] = true, "full"
	cfg["capture"] = captureChoice("auto")
	if err := request("apply", apply(cfg), false); err != nil {
		return err
	}
	active := func(s snapshot) bool {
		return s.Runtime.EffectActive && s.Runtime.SurfaceVisible && s.Runtime.Phase == "active"
	}
	if _, err := awaitCaptureState(p, active); err != nil {
		return err
	}
	if err := enter("with_effect"); err != nil {
		return err
	}
	live, err = awaitCaptureState(p, active)
	if err != nil {
		return err
	}
	if !live.Runtime.FullscreenOwned || !live.Runtime.FullscreenActive {
		return errors.New("fullscreen dropped after capture restarted")
	}
	if err := verifyFullscreenStack(p, hwnd); err != nil {
		return err
	}
	evidence["backend"] = live.Runtime.Backend
	if err := request("disable", map[string]any{}, false); err != nil {
		return err
	}
	if err := checkFrame("disable", normal); err != nil {
		return err
	}

	if err := enter("before_emergency"); err != nil {
		return err
	}
	stale := apply(current.Config)
	stale["fullscreen_window"] = true
	if err := request("emergency", map[string]any{}, false); err != nil {
		return err
	}
	if err := checkFrame("emergency", normal); err != nil {
		return err
	}
	if err := reject("stale_emergency", stale, "stale_emergency_sequence"); err != nil {
		return err
	}

	// Simulate a crash using only our own control child. Keep the fixture alive
	// and launch a fresh engine with the same private profile and journal.
	if err := enter("before_crash"); err != nil {
		return err
	}
	// The caller closes the initial child. Keep ownership of every replacement,
	// including one that fails to become ready after an interrupted operation.
	var replacements []*peer
	defer func() {
		for _, replacement := range replacements {
			result = errors.Join(result, replacement.close())
		}
	}()
	restart := func(subdir string, version int, checkOrphan func() error) error {
		restartDir := filepath.Join(dir, subdir)
		if err := os.MkdirAll(restartDir, 0700); err != nil {
			return err
		}
		if err := verify(); err != nil {
			return err
		}
		nonce, err := interruptFixtureEngine(p, target, hwnd, journal, version)
		if err != nil {
			return err
		}
		if err := checkOrphan(); err != nil {
			return err
		}
		if !win32.HasRecoveryMarker(hwnd, nonce) {
			return errors.New("fixture marker disappeared before restart")
		}
		restarted, err := startPeer(p.cmd.Path, filepath.Join(dir, "config.json"), restartDir, filepath.Join(dir, "local-app-data"), startupTimeout)
		if err != nil {
			return err
		}
		replacements = append(replacements, restarted)
		p = restarted // All test closures must now talk to the new engine.
		if err := p.ready(); err != nil {
			return err
		}
		if _, err := os.Stat(journal); !errors.Is(err, os.ErrNotExist) || win32.HasRecoveryMarker(hwnd, nonce) {
			return errors.Join(errors.New("window record or marker remains after restart"), err)
		}
		current, err = captureSnapshot(p)
		if err != nil {
			return err
		}
		if current.Runtime.Enabled || current.Runtime.FullscreenActive || current.Runtime.FullscreenOwned ||
			current.Runtime.FormatRequested || current.Runtime.RecoveryPending {
			return errors.New("restart left a pending recovery or enabled a window change")
		}
		return nil
	}
	if err := restart("restart", 2, func() error {
		return checkFrame("orphaned", evidence["before_crash"].(fixtureFrame))
	}); err != nil {
		return err
	}
	if err := checkFrame("after_restart", normal); err != nil {
		return err
	}
	if err := request("apply", apply(current.Config), false); err != nil {
		return fmt.Errorf("reselect fixture after recovery: %w", err)
	}

	sized, err := minimize43("window_43_before_crash")
	if err != nil {
		return err
	}
	if err := checkMinimized43("before_crash_43_minimized", sized.Normal); err != nil {
		return err
	}
	if err := restart("restart-43-minimized", 3, func() error {
		return checkMinimized43("orphaned_43_minimized", sized.Normal)
	}); err != nil {
		return fmt.Errorf("restart after 4:3 while minimized: %w", err)
	}
	if err := checkMinimized43("after_restart_43_minimized", normal.Normal); err != nil {
		return err
	}
	if err := showNormal("normal_after_restart_43_minimized"); err != nil {
		return err
	}
	if err := request("apply", apply(current.Config), false); err != nil {
		return fmt.Errorf("reselect fixture after 4:3 recovery: %w", err)
	}
	if err := enter("before_quit"); err != nil {
		return err
	}
	if err := verify(); err != nil {
		return err
	}
	quit, err := p.request("quit", map[string]any{})
	if err != nil {
		return err
	}
	var shutdown struct {
		Clean bool `json:"clean_shutdown"`
	}
	if err := json.Unmarshal(quit.Result, &shutdown); err != nil || !shutdown.Clean {
		return errors.Join(errors.New("engine did not acknowledge clean shutdown"), err)
	}
	if err := p.waitExit(20 * time.Second); err != nil {
		return err
	}
	if err := checkFrame("quit", normal); err != nil {
		return err
	}
	if _, err := os.Stat(journal); !errors.Is(err, os.ErrNotExist) {
		return errors.Join(errors.New("window recovery record remains after quit"), err)
	}
	if err := verify(); err != nil {
		return err
	}
	if err := win32.BoolCall("PostMessageW", hwnd, 0x0010, 0, 0); err != nil {
		return err
	}
	return saveCapabilityEvidence(dir, "borderless", evidence)
}

// Verify both ends of the journal and the live image before simulating a crash.
// Kill uses the original exec.Cmd process handle, never a PID looked up by name.
func interruptFixtureEngine(p *peer, target source, hwnd uintptr, journal string, expectedVersion int) (uint64, error) {
	raw, err := os.ReadFile(journal)
	if err != nil {
		return 0, err
	}
	var token struct {
		Version       int
		Applied       bool
		Window, Nonce uint64
		Owner, Target struct {
			PID     uint32
			Created uint64
		}
	}
	if err := json.Unmarshal(raw, &token); err != nil {
		return 0, err
	}
	child := p.cmd.Process
	if p.finished || child == nil || child.Pid <= 0 || child.Pid == os.Getpid() || uint32(child.Pid) == target.PID ||
		(expectedVersion != 2 && expectedVersion != 3) || token.Version != expectedVersion || !token.Applied || token.Owner.PID != uint32(child.Pid) ||
		token.Target.PID != target.PID || strconv.FormatUint(token.Target.Created, 10) != target.Created ||
		token.Window != uint64(hwnd) || !win32.HasRecoveryMarker(hwnd, token.Nonce) {
		return 0, errors.New("refusing interruption: journal does not belong to this engine and fixture")
	}
	created, alive, err := win32.ProcessIdentity(token.Owner.PID)
	if err != nil || !alive || created != token.Owner.Created {
		return 0, errors.Join(errors.New("refusing interruption: engine creation identity changed"), err)
	}
	if err := verifyProcessImage(token.Owner.PID, p.cmd.Path); err != nil {
		return 0, fmt.Errorf("refusing interruption: %w", err)
	}
	if err := child.Kill(); err != nil {
		return 0, err
	}
	err = p.waitExit(20 * time.Second)
	var exit *exec.ExitError
	if !p.finished || p.protocolFailure != nil || !errors.As(err, &exit) {
		return 0, errors.Join(errors.New("test engine did not report the expected forced exit"), err)
	}
	return token.Nonce, nil
}
