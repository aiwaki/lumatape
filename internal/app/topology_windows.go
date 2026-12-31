//go:build windows

package app

import (
	"errors"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func sourceMonitor(monitors []win32.Monitor, handle uintptr) (win32.Monitor, error) {
	for _, m := range monitors {
		if handle != 0 && m.Handle == handle {
			return m, nil
		}
	}
	return win32.Monitor{}, errors.New(locale.Text("Монитор игры временно недоступен.", "The game's display is temporarily unavailable."))
}

func (a *application) pauseForDisplay() error {
	a.hide()
	a.sourceMotion.Reset()
	a.automatic.reset()
	if a.cfg.Enabled && !a.suspended {
		a.setPhase("waiting-frame", locale.Text("Ждём, пока Windows переключит экран", "Waiting for Windows to finish switching displays"))
	}
	return a.closeCapture()
}

// A transient enumeration failure is distinct from user Off, error
// suspension and display recovery. Never clear those on a successful poll.
func (a *application) observeMonitors(next []win32.Monitor, err error) error {
	if err == nil && len(next) == 0 {
		err = errors.New(locale.Text("Нет активных мониторов", "No active displays"))
	}
	if err != nil {
		if !a.topologyPaused {
			a.record("display_list_unavailable", err.Error())
		}
		a.topologyPaused = true
		return errors.Join(err, a.pauseForDisplay())
	}
	previous := a.monitors
	a.monitors = next
	if a.topologyPaused {
		a.topologyPaused = false
		a.record("display_list_restored", map[string]any{"count": len(next)})
	}
	if a.pacer == nil {
		return nil
	}
	monitor, err := a.selectedMonitor()
	if err != nil {
		// frame() handles a lost monitor or a closing source independently.
		return nil
	}
	previousHz := a.refreshHz
	a.updatePacing(monitor)
	if a.capture != nil && a.cfg.AutoWindow && a.controllerPID != 0 {
		// A game may change output mode while keeping the same HWND, title
		// and client area. Do not retain an idle WGC image across that change.
		old, lookupErr := sourceMonitor(previous, monitor.Handle)
		if lookupErr != nil || old.Device != monitor.Device || old.Bounds != monitor.Bounds ||
			(previousHz != 0 && a.refreshHz != 0 && previousHz != a.refreshHz) {
			a.record("capture_display_changed", map[string]any{"refresh_hz": a.refreshHz})
			return a.pauseForDisplay()
		}
	}
	return nil
}
