//go:build windows

package win32

import (
	"errors"

	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/locale"
)

const (
	windowStyle   = ^uintptr(15)
	extendedStyle = ^uintptr(19)
	frameChanged  = 0x4 | 0x10 | 0x20 | 0x200 // NOZORDER, NOACTIVATE, FRAMECHANGED, NOOWNERZORDER
)

func ReadFrame(hwnd uintptr) (WindowFrame, error) {
	style := uint32(call("GetWindowLongPtrW", hwnd, windowStyle))
	ex := uint32(call("GetWindowLongPtrW", hwnd, extendedStyle))
	if style == 0 || !IsWindow(hwnd) {
		return WindowFrame{}, errors.New(locale.Text("Не удалось прочитать стиль окна.", "Could not read the window style."))
	}
	return frameBits(style, ex), nil
}

func CheckWindowReady(hwnd uintptr) error {
	if call("IsHungAppWindow", hwnd) != 0 {
		return errors.New(locale.Text("Игра не отвечает. Повторите, когда она продолжит работу.", "The game is not responding. Try again when it resumes."))
	}
	moving, err := InMoveSize(hwnd)
	if err != nil {
		return err
	}
	if moving {
		return errors.New(locale.Text("Завершите перемещение окна и повторите.", "Finish moving the window and try again."))
	}
	return nil
}

func CheckBorderless(hwnd uintptr) error {
	if !Visible(hwnd) || !CaptureSourceAllowed(hwnd) || call("GetWindow", hwnd, 4) != 0 {
		return errors.New(locale.Text("Откройте главное окно игры в оконном режиме и повторите.", "Restore the main game window in windowed mode and try again."))
	}
	// A real HMENU belongs to the game. Do not remove or reparent it.
	if call("GetMenu", hwnd) != 0 {
		return errors.New(locale.Text("У окна есть строка меню. Выберите режим без рамки в самой игре.", "This window has a menu bar. Choose borderless mode in the game."))
	}
	return CheckWindowReady(hwnd)
}

func setFrame(hwnd uintptr, frame WindowFrame, owned func() bool) error {
	if !frame.Valid() {
		return errors.New("invalid frame flags")
	}
	for _, index := range []uintptr{windowStyle, extendedStyle} {
		if !owned() {
			return errors.New("window identity changed")
		}
		// Read back after each call: zero can indicate success or failure.
		// Re-read unrelated flags after the game's style handler.
		style := uint32(call("GetWindowLongPtrW", hwnd, windowStyle))
		ex := uint32(call("GetWindowLongPtrW", hwnd, extendedStyle))
		st, ext := frame.merge(style, ex)
		before, after := style, st
		if index == extendedStyle {
			before, after = ex, ext
		}
		if before == after {
			continue
		}
		call("SetWindowLongPtrW", hwnd, index, uintptr(after))
		got, err := ReadFrame(hwnd)
		if err != nil {
			return err
		}
		if (index == windowStyle && got.Style != frame.Style) || (index == extendedStyle && got.Extended != frame.Extended) {
			return errors.New(locale.Text("Игра не разрешила изменить рамку окна. Выберите режим без рамки в игре.", "The game rejected the window style. Choose borderless mode in the game."))
		}
	}
	return nil
}

func checkUnchangedWindow(hwnd uintptr, before WindowState, frame WindowFrame, owned func() bool) error {
	if err := CheckBorderless(hwnd); err != nil {
		return err
	}
	current, err := SaveWindowState(hwnd)
	if err != nil {
		return err
	}
	actual, err := ReadFrame(hwnd)
	if err != nil {
		return err
	}
	if before != current || actual != frame || !owned() {
		return errors.New(locale.Text("Окно изменилось. Повторите, когда оно перестанет двигаться.", "The window changed. Try again when it stops moving."))
	}
	return nil
}

// The caller must roll back only if a mutation could have started. In
// particular, the player may move the window while the journal is flushed.
func FitBorderless(hwnd uintptr, monitor geometry.Rect, before WindowState, frame WindowFrame, owned func() bool) (started bool, err error) {
	if err := checkUnchangedWindow(hwnd, before, frame, owned); err != nil {
		return false, err
	}
	return true, applyBorderless(hwnd, monitor, before, owned)
}

func applyBorderless(hwnd uintptr, monitor geometry.Rect, before WindowState, owned func() bool) error {
	if before.Placement.ShowCommand == 3 {
		// Clear maximize without requesting foreground activation.
		call("ShowWindow", hwnd, 4)
		if call("IsZoomed", hwnd) != 0 {
			return errors.New(locale.Text("Игра осталась развёрнутой. Сначала верните обычный размер окна.", "Restore the maximized window first."))
		}
	}
	if err := setFrame(hwnd, WindowFrame{Style: popup}, owned); err != nil {
		return err
	}
	if !owned() {
		return errors.New("window identity changed")
	}
	if err := BoolCall("SetWindowPos", hwnd, 0, uintptr(monitor.X), uintptr(monitor.Y), uintptr(monitor.W), uintptr(monitor.H), frameChanged); err != nil {
		return err
	}
	actual, err := ReadFrame(hwnd)
	if err != nil {
		return err
	}
	if !actual.Applied() || !Visible(hwnd) {
		return errors.New(locale.Text("Игра вернула свою рамку. Выберите режим без рамки в игре.", "The game restored its frame. Select borderless mode in the game."))
	}
	return nil
}

// Placement.Normal uses workspace coordinates. Never feed these values to
// SetWindowPos. Keep the game minimized if the player minimized it.
func RestoreBorderless(hwnd uintptr, original WindowState, frame WindowFrame, restorePlacement bool, owned func() bool) error {
	if err := CheckWindowReady(hwnd); err != nil {
		return err
	}
	now, err := ReadFrame(hwnd)
	if err != nil {
		return err
	}
	want := now.Restoring(frame)
	if now != want {
		if err := setFrame(hwnd, want, owned); err != nil {
			return err
		}
	}
	if !owned() {
		return errors.New("window identity changed")
	}
	minimized := Minimized(hwnd)
	var placementErr error
	if restorePlacement {
		state := original.Placement
		if minimized {
			state.ShowCommand = 2
			if original.Placement.ShowCommand == 3 {
				state.Flags |= 2
			}
		} else if state.ShowCommand == 1 {
			state.ShowCommand = 4
		}
		placementErr = setPlacement(hwnd, state)
	}
	if !owned() {
		return errors.New("window identity changed")
	}
	if err := BoolCall("SetWindowPos", hwnd, 0, 0, 0, 0, 0, frameChanged|0x1|0x2); err != nil {
		return errors.Join(err, placementErr)
	}
	if placementErr != nil {
		return placementErr
	}
	actual, err := ReadFrame(hwnd)
	if err != nil {
		return err
	}
	if actual != want {
		return errors.New(locale.Text("Не удалось вернуть рамку. Повторите восстановление.", "Could not restore the window frame. Retry restoration."))
	}
	if !restorePlacement {
		return nil
	}
	observed, err := SaveWindowState(hwnd)
	if err != nil {
		return err
	}
	if observed.Placement.Normal != original.Placement.Normal || (!minimized && observed.Placement.ShowCommand != original.Placement.ShowCommand) {
		return errors.New(locale.Text("Не удалось подтвердить восстановление окна. Повторите восстановление.", "Could not verify window placement. Retry restoration."))
	}
	return nil
}
