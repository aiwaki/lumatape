//go:build windows

package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"syscall"
	"time"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/platform/win32"
)

// Only the helper's opt-in testcard may be minimized, restored or raised.
// No desktop keystrokes, simulated clicks or changes to the display mode.
func prepareFullscreen(p *peer, target source, hwnd uintptr, executable string) error {
	if err := verifyCaptureFixture(target, hwnd, executable); err != nil {
		return err
	}
	bounds, err := win32.ClientBounds(hwnd)
	if err != nil {
		return err
	}
	monitors, err := win32.Monitors()
	if err != nil {
		return err
	}
	matched := false
	for _, m := range monitors {
		if m.Handle == win32.MonitorFromWindow(hwnd) && m.Bounds == bounds {
			matched = true
		}
	}
	if !matched || win32.Foreground() != hwnd {
		return errors.New("expected foreground borderless testcard covering the monitor")
	}
	if err := win32.BoolCall("SetWindowPos", hwnd, ^uintptr(0), 0, 0, 0, 0, 0x13); err != nil {
		return err
	}
	if err := verifyCaptureFixture(target, hwnd, executable); err != nil {
		return err
	}
	user32.NewProc("ShowWindowAsync").Call(hwnd, 6) // SW_MINIMIZE
	if err := waitMinimized(hwnd, true); err != nil {
		return err
	}
	response, err := p.request("sources", map[string]any{})
	if err != nil {
		return err
	}
	var list struct {
		Windows []source `json:"windows"`
	}
	if err = json.Unmarshal(response.Result, &list); err != nil {
		return err
	}
	for _, s := range list.Windows {
		if s.ID == target.ID && s.PID == target.PID && s.Created == target.Created {
			return nil
		}
	}
	return errors.New("minimized testcard disappeared from actual source catalogue")
}

func waitMinimized(hwnd uintptr, want bool) error {
	until := time.Now().Add(4 * time.Second)
	for time.Now().Before(until) {
		if win32.Minimized(hwnd) == want {
			return nil
		}
		time.Sleep(25 * time.Millisecond)
	}
	return fmt.Errorf("testcard minimized=%v deadline", want)
}

func restoreFullscreen(p *peer, target source, hwnd uintptr, executable string) error {
	_, err := awaitCaptureState(p, func(s snapshot) bool {
		return s.Runtime.Enabled && !s.Runtime.EffectActive && !s.Runtime.SurfaceVisible && s.Runtime.Backend == "" &&
			(s.Runtime.Phase == "paused-focus" || s.Runtime.Phase == "paused-settings")
	})
	if err != nil {
		return err
	}
	if err = verifyCaptureFixture(target, hwnd, executable); err != nil {
		return err
	}
	user32.NewProc("ShowWindowAsync").Call(hwnd, 9) // SW_RESTORE
	return waitMinimized(hwnd, false)
}

func verifyFullscreenStack(p *peer, hwnd uintptr) error {
	// Walk only above the source. Check the actual overlay, its process and
	// physical bounds, rather than relying solely on the engine's active flag.
	res, err := win32.ClientBounds(hwnd)
	if err != nil {
		return err
	}
	other := hwnd
	for i := 0; i < 512; i++ {
		other, _, _ = user32.NewProc("GetWindow").Call(other, 3) // GW_HWNDPREV
		if other == 0 {
			break
		}
		if !win32.SameProcess(other, uint32(p.cmd.Process.Pid)) || !win32.Visible(other) {
			continue
		}
		var title [64]uint16
		user32.NewProc("GetWindowTextW").Call(other, uintptr(unsafe.Pointer(&title[0])), uintptr(len(title)))
		if syscall.UTF16ToString(title[:]) != "LumaTape overlay" {
			continue
		}
		overlay, err := win32.ClientBounds(other)
		if err != nil {
			return err
		}
		if res != overlay || win32.Foreground() != hwnd {
			return errors.New("fullscreen geometry or input focus changed")
		}
		emit("fullscreen_overlay", map[string]any{"width": res.W, "height": res.H, "above_source": true, "foreground": true})
		return nil
	}
	return errors.New("overlay not above the topmost fullscreen testcard")
}
