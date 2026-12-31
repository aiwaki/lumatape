//go:build windows

package app

import (
	"errors"
	"time"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func (a *application) surfaceVisible() bool {
	if !a.visible || a.window == nil || !win32.Visible(a.window.HWND) {
		return false
	}
	if a.cfg.Target.Kind != "window" {
		return true
	}
	if !win32.SameProcess(a.target.Handle, a.target.PID) || !win32.Visible(a.target.Handle) {
		return false
	}
	above, known := win32.OverlayOrder(a.window.HWND, a.target.Handle)
	return known && above
}

// Run on the render thread after a successful swap. Only move our own
// no-activate surface, and only if the actual foreground game covers it.
func (a *application) ensureOverlayOrder(now time.Time, shown bool) (bool, error) {
	if a.cfg.Target.Kind != "window" || !a.order.check(now, shown) {
		return true, nil
	}
	source := a.target.Handle
	current := func() bool {
		return source == win32.Foreground() && win32.SameProcess(source, a.target.PID) &&
			win32.Visible(source) && !a.quit && a.pointerFailure == nil &&
			(a.control == nil || !a.control.PendingStop()) && !a.tray.PendingAction()
	}
	if !current() {
		return false, nil
	}
	above, known := win32.OverlayOrder(a.window.HWND, source)
	if !known || above {
		return known && above, nil
	}
	if !current() {
		return false, nil
	}
	if !a.order.allowRepair(now) {
		return false, errors.New(locale.Text("Игра постоянно перекрывает эффект. Попробуйте режим без рамки.", "The game keeps covering the effect. Try borderless mode."))
	}
	if err := win32.RaiseOverlay(a.window.HWND); err != nil {
		return false, err
	}
	if !current() || !a.surfaceVisible() {
		return false, nil
	}
	a.record("overlay_order_restored", map[string]any{"attempt": a.order.repairs})
	return true, nil
}
