//go:build windows

package app

import (
	"errors"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

// Suggestions are separate from automatic selection and never take focus.
func (a *application) observeForegroundSource() {
	hwnd := win32.Foreground()
	if hwnd == a.lastForeground {
		return
	}
	a.lastForeground = hwnd
	if hwnd == 0 || (a.controllerPID != 0 && win32.SameProcess(hwnd, a.controllerPID)) {
		return
	}
	for _, w := range a.availableWindows() {
		if w.Handle == hwnd {
			descriptor := a.sourceDescriptor(w)
			a.suggestedSource = &descriptor
			return
		}
	}
}

// Manual shortcuts retain their old one-shot selection rule even when the
// automatic follower is disabled.
func (a *application) mayPickForeground() bool {
	return canPickForeground(a.cfg, a.controllerPID != 0, win32.SameProcess(a.target.Handle, a.target.PID), a.geometryPending())
}

func (a *application) hotkeyWindow(origin win32.Window) (win32.Window, error) {
	if origin.Handle == win32.Foreground() && origin.PID != 0 && origin.PID != a.controllerPID {
		for _, w := range a.availableWindows() {
			if w.Handle == origin.Handle && w.PID == origin.PID && win32.Visible(w.Handle) && win32.SameProcess(w.Handle, w.PID) && w.Handle == win32.Foreground() {
				return w, nil
			}
		}
	}
	return win32.Window{}, errors.New(locale.Text("Перейдите в окно игры и снова нажмите сочетание.", "Switch to the game and press the shortcut again."))
}
