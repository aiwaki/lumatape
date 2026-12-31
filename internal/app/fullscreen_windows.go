//go:build windows

package app

import (
	"errors"
	"fmt"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func (a *application) ownsFullscreen() bool {
	return a.windowRestore != nil && a.windowRestore.transaction.fullscreen
}

// A one-shot action on the verified selection. It never writes a preference,
// selects a game by caption, turns on the filter or changes the video mode.
func (a *application) setFullscreenWindow(enable bool) (err error) {
	defer func() {
		if err != nil {
			a.record("window_fullscreen_failed", map[string]any{"enable": enable, "error": err.Error()})
		}
	}()
	if !enable {
		if !a.ownsFullscreen() {
			return nil
		}
		a.hide()
		err = errors.Join(a.closeCapture(), a.restoreWindow())
		a.sourceMotion.Reset()
		a.resetFrameMetrics()
		if err == nil {
			a.record("window_fullscreen_restored", nil)
		}
		return err
	}
	hwnd := a.target.Handle
	if a.cfg.Target.Kind != "window" || !win32.SameProcess(hwnd, a.target.PID) || a.target.PID == a.controllerPID {
		return errors.New(locale.Text("Выберите окно игры ещё раз.", "Reselect the game window."))
	}
	if a.cfg.Aspect.Enabled || a.displaySession != nil || (a.windowRestore != nil && !a.ownsFullscreen()) {
		return errors.New(locale.Text("Сначала восстановите исходный формат окна или экрана.", "Restore the original window or display format first."))
	}
	if a.ownsFullscreen() {
		if a.RuntimeStatus().FullscreenActive && !a.windowRestore.transaction.recoveryOnly {
			return nil
		}
		return errors.New(locale.Text("Окно изменилось. Нажмите «Вернуть окно» и повторите.", "The window changed. Restore it and try again."))
	}
	if err = win32.CheckBorderless(hwnd); err != nil {
		return err
	}
	if a.windowRecoveryError != nil {
		if err = a.restoreWindow(); err != nil {
			return err
		}
	}
	if !a.tray.HotkeysRegistered() {
		return errors.New(locale.Text("Сначала назначьте свободные горячие клавиши для отключения.", "Set available hotkeys for turning off the effect first."))
	}
	m, err := a.selectedMonitor()
	if err != nil {
		return err
	}
	if m.Handle != win32.MonitorFromWindow(hwnd) {
		return errors.New(locale.Text("Экран изменился. Повторите.", "The display changed. Try again."))
	}
	if a.RuntimeStatus().FullscreenActive {
		return nil
	} // already managed by the game
	a.hide()
	if err = a.closeCapture(); err != nil {
		return err
	}
	a.resetFrameMetrics()
	a.sourceMotion.Reset()
	tx, err := beginGeometryTransaction(&nativeWindowMutation{target: a.target, recoveryPath: a.windowRecoveryPath, fullscreen: true}, m.Bounds, true)
	if tx != nil {
		a.windowRestore = &windowChange{target: a.target, transaction: tx}
	}
	if err != nil {
		return fmt.Errorf(locale.Text("Не удалось развернуть игру: %w", "Could not expand the game: %w"), err)
	}
	a.record("window_fullscreen_applied", map[string]any{"width": m.Bounds.W, "height": m.Bounds.H})
	return nil
}

// Live undo and restart recovery use the same frame and placement ownership.
func restoreFullscreenToken(t windowRecoveryToken, rollback bool) error {
	h := uintptr(t.Window)
	owned := func() bool { return win32.SameProcess(h, t.Target.PID) && win32.HasRecoveryMarker(h, t.Nonce) }
	if !owned() {
		return nil
	}
	now, err := win32.SaveWindowState(h)
	if err != nil {
		return err
	}
	frame, err := win32.ReadFrame(h)
	if err != nil {
		return err
	}
	if !owned() {
		return nil
	}
	restore := t.restoreFullscreenPlacement(now.Bounds, encodeRecoveryPlacement(now), frame, rollback)
	if !restore && frame.Restoring(t.originalFrame()) == frame {
		return nil
	}
	return win32.RestoreBorderless(h, decodeRecoveryState(t), t.originalFrame(), restore, owned)
}
