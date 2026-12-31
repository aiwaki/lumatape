//go:build windows

package win32

import (
	"errors"
	"fmt"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/locale"
)

type WindowPlacement struct {
	Length, Flags, ShowCommand uint32
	Minimum, Maximum           Point
	Normal                     Rect
}

type WindowState struct {
	Bounds    geometry.Rect
	Placement WindowPlacement
}

func SaveWindowState(hwnd uintptr) (WindowState, error) {
	s := WindowState{Placement: WindowPlacement{Length: uint32(unsafe.Sizeof(WindowPlacement{}))}}
	if err := BoolCall("GetWindowPlacement", hwnd, uintptr(unsafe.Pointer(&s.Placement))); err != nil {
		return WindowState{}, err
	}
	var err error
	s.Bounds, err = WindowBounds(hwnd)
	return s, err
}

func setPlacement(hwnd uintptr, p WindowPlacement) error {
	return BoolCall("SetWindowPlacement", hwnd, uintptr(unsafe.Pointer(&p)))
}

func RestoreWindowState(hwnd uintptr, s WindowState) error {
	if err := setPlacement(hwnd, s.Placement); err != nil {
		return err
	}
	actual, err := WindowBounds(hwnd)
	if err != nil {
		return err
	}
	if actual != s.Bounds {
		return fmt.Errorf("the window did not restore its original placement")
	}
	return nil
}

func ClientInsets(hwnd uintptr) (left, top, right, bottom int, err error) {
	style := call("GetWindowLongPtrW", hwnd, ^uintptr(15)) &^ (0x01000000 | 0x20000000) // normal, not maximized/minimized
	ex := call("GetWindowLongPtrW", hwnd, ^uintptr(19))
	dpi := call("GetDpiForWindow", hwnd)
	if dpi == 0 {
		return 0, 0, 0, 0, fmt.Errorf("cannot query source DPI")
	}
	menu := uintptr(0)
	if call("GetMenu", hwnd) != 0 {
		menu = 1
	}
	var r Rect
	if err = BoolCall("AdjustWindowRectExForDpi", uintptr(unsafe.Pointer(&r)), style, menu, ex, dpi); err != nil {
		return
	}
	return -int(r.Left), -int(r.Top), int(r.Right), int(r.Bottom), nil
}

func checkPlacement(hwnd uintptr, expected WindowState, owned func() bool) error {
	if err := CheckWindowReady(hwnd); err != nil {
		return err
	}
	now, err := SaveWindowState(hwnd)
	if err != nil {
		return err
	}
	if now != expected || !owned() {
		return errors.New(locale.Text("Окно изменилось. Повторите, когда оно перестанет двигаться.", "The window changed. Try again when it stops moving."))
	}
	return nil
}

func ResizeNormalClient(hwnd uintptr, client geometry.Rect, before WindowState, owned func() bool) (started bool, err error) {
	// A move or minimize during the durable journal write must not trigger
	// either a resize or the compensating rollback.
	if err := checkPlacement(hwnd, before, owned); err != nil {
		return false, err
	}
	if before.Placement.ShowCommand == 3 {
		call("ShowWindow", hwnd, 4) // SW_SHOWNOACTIVATE
		if !owned() || call("IsZoomed", hwnd) != 0 || Minimized(hwnd) {
			return true, errors.New(locale.Text("Сначала верните обычный размер окна.", "Restore the maximized window first."))
		}
	}
	return true, ResizeClient(hwnd, client)
}

func RestoreOwnedWindowState(hwnd uintptr, expected WindowState, client geometry.Rect, original WindowState, owned func() bool) error {
	minimized := expected.Placement.ShowCommand == 2
	if !minimized {
		current, err := ClientBounds(hwnd)
		if err != nil {
			return err
		}
		if current != client {
			return errors.New(locale.Text("Окно изменилось. Повторите восстановление.", "The window changed. Retry restoration."))
		}
	}
	if err := checkPlacement(hwnd, expected, owned); err != nil {
		return err
	}
	p := original.Placement
	if p.ShowCommand == 1 {
		p.ShowCommand = 4 // SW_SHOWNOACTIVATE
	}
	if err := setPlacement(hwnd, p); err != nil {
		return err
	}
	after, err := SaveWindowState(hwnd)
	if err != nil {
		return err
	}
	if !owned() || after.Placement.Normal != original.Placement.Normal || after.Placement.ShowCommand != original.Placement.ShowCommand || (!minimized && after.Bounds != original.Bounds) {
		return errors.New(locale.Text("Не удалось подтвердить восстановление окна. Повторите восстановление.", "Could not verify window placement. Retry restoration."))
	}
	return nil
}
