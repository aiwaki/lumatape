//go:build windows

package app

import (
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"os"

	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

type nativeWindowMutation struct {
	fullscreen   bool
	started      bool
	target       win32.Window
	recoveryPath string
	token        windowRecoveryToken
}

func (w *nativeWindowMutation) Snapshot() (geometry.Rect, func() error, error) {
	if !win32.SameProcess(w.target.Handle, w.target.PID) {
		return geometry.Rect{}, nil, fmt.Errorf(locale.Text("окно источника закрыто", "source window closed"))
	}
	if _, err := os.Stat(w.recoveryPath); err == nil {
		return geometry.Rect{}, nil, errors.New(locale.Text("предыдущее восстановление окна ещё не завершено", "an unresolved window recovery token already exists"))
	} else if !errors.Is(err, os.ErrNotExist) {
		return geometry.Rect{}, nil, err
	}
	owner, alive, err := win32.ProcessIdentity(uint32(os.Getpid()))
	if err != nil || !alive {
		return geometry.Rect{}, nil, errors.Join(errors.New(locale.Text("не удалось определить владельца восстановления", "cannot identify recovery owner")), err)
	}
	target, alive, err := win32.ProcessIdentity(w.target.PID)
	if err != nil || !alive {
		return geometry.Rect{}, nil, errors.Join(errors.New(locale.Text("не удалось определить процесс источника", "cannot identify source process")), err)
	}
	var nonce [8]byte
	if _, err = rand.Read(nonce[:]); err != nil {
		return geometry.Rect{}, nil, err
	}
	w.token = windowRecoveryToken{Version: window43Record, Owner: recoveryProcess{uint32(os.Getpid()), owner}, Target: recoveryProcess{w.target.PID, target}, Window: uint64(w.target.Handle), Nonce: binary.LittleEndian.Uint64(nonce[:]) | 1}
	if err := win32.SetRecoveryMarker(w.target.Handle, w.token.Nonce); err != nil {
		return geometry.Rect{}, nil, err
	}
	saved, err := win32.SaveWindowState(w.target.Handle)
	if err != nil || !win32.SameProcess(w.target.Handle, w.target.PID) || !win32.HasRecoveryMarker(w.target.Handle, w.token.Nonce) {
		win32.RemoveRecoveryMarker(w.target.Handle, w.token.Nonce)
		return geometry.Rect{}, nil, errors.Join(errors.New(locale.Text("источник изменился при сохранении положения окна", "source changed while saving window placement")), err)
	}
	w.token.Original, w.token.Placement = saved.Bounds, encodeRecoveryPlacement(saved)
	if saved.Placement.ShowCommand == 2 {
		win32.RemoveRecoveryMarker(w.target.Handle, w.token.Nonce)
		return geometry.Rect{}, nil, errors.New(locale.Text("Сначала разверните свёрнутое окно игры.", "Restore the minimized game window first."))
	}
	if w.fullscreen {
		frame, err := win32.ReadFrame(w.target.Handle)
		if err != nil {
			win32.RemoveRecoveryMarker(w.target.Handle, w.token.Nonce)
			return geometry.Rect{}, nil, err
		}
		w.token.Version, w.token.FrameStyle, w.token.FrameExtended = fullscreenRecord, frame.Style, frame.Extended
		rollback := true
		return saved.Bounds, func() error {
			if !w.started {
				return nil
			}
			// Only the first rollback is part of the original operation.
			// A later retry must check for external placement changes.
			immediate := rollback && !w.token.Applied
			rollback = false
			return restoreFullscreenToken(w.token, immediate)
		}, nil
	}
	return saved.Bounds, func() error {
		if !w.started || !w.owns() {
			return nil // a closed source no longer has window state to restore
		}
		if w.token.Applied {
			return w.RestoreCommittedPlacement()
		}
		return win32.RestoreWindowState(w.target.Handle, saved)
	}, nil
}
func (w *nativeWindowMutation) Prepare(r geometry.Rect) error {
	if _, err := os.Stat(w.recoveryPath); err == nil {
		return errors.New(locale.Text("предыдущее восстановление окна ещё не завершено", "an unresolved window recovery token already exists"))
	} else if !errors.Is(err, os.ErrNotExist) {
		return err
	}
	w.token.Client = r
	if err := writeWindowRecovery(w.recoveryPath, w.token); err != nil {
		return err
	}
	if !win32.SameProcess(w.target.Handle, w.target.PID) || !win32.HasRecoveryMarker(w.target.Handle, w.token.Nonce) {
		return errors.New(locale.Text("источник изменился до изменения окна", "source changed before window mutation"))
	}
	return nil
}
func (w *nativeWindowMutation) Commit() error {
	next := w.token
	saved, err := win32.SaveWindowState(w.target.Handle)
	if err != nil {
		return err
	}
	client, err := w.ClientBounds()
	if err != nil {
		return err
	}
	if saved.Placement.ShowCommand != 1 || client != next.Client || !w.owns() {
		if !w.fullscreen {
			// Generic verification already observed the expected client.
			// A later change belongs to the player or game.
			w.started = false
		}
		return errors.New(locale.Text("Окно изменилось. Повторите, когда оно перестанет двигаться.", "The window changed. Try again when it stops moving."))
	}
	if w.fullscreen {
		frame, err := win32.ReadFrame(w.target.Handle)
		if err != nil {
			return err
		}
		if saved.Bounds != next.Client || !frame.Applied() || !w.owns() {
			return errors.New(locale.Text("Игра изменила окно. Выберите режим без рамки в игре.", "The game changed its window. Choose borderless mode in the game."))
		}
	}
	normal := encodeRecoveryPlacement(saved).Normal
	next.AppliedNormal = &normal
	next.Applied = true
	// Keep the verified placement for rollback even if the second write
	// fails after the user has minimized or moved the window.
	w.token = next
	return writeWindowRecovery(w.recoveryPath, next)
}
func (w *nativeWindowMutation) RestoreCommittedPlacement() error {
	if w.fullscreen {
		return restoreFullscreenToken(w.token, false)
	}
	return restoreWindow43Token(w.token)
}

func (w *nativeWindowMutation) Clear() error {
	t, err := readWindowRecovery(w.recoveryPath)
	if errors.Is(err, os.ErrNotExist) {
		win32.RemoveRecoveryMarker(w.target.Handle, w.token.Nonce)
		return nil
	}
	if err != nil {
		return err
	}
	if t.Nonce != w.token.Nonce {
		return errors.New(locale.Text("нельзя удалить запись восстановления другого окна", "refusing to remove another window recovery token"))
	}
	if err = os.Remove(w.recoveryPath); err != nil {
		return err
	}
	win32.RemoveRecoveryMarker(w.target.Handle, w.token.Nonce)
	return nil
}
func (w *nativeWindowMutation) owns() bool {
	return win32.SameProcess(w.target.Handle, w.target.PID) && win32.HasRecoveryMarker(w.target.Handle, w.token.Nonce)
}
func (w *nativeWindowMutation) ResizeClient(r geometry.Rect) error {
	if !win32.SameProcess(w.target.Handle, w.target.PID) || !win32.HasRecoveryMarker(w.target.Handle, w.token.Nonce) {
		return fmt.Errorf(locale.Text("окно источника закрыто", "source window closed"))
	}
	if w.fullscreen {
		var err error
		w.started, err = win32.FitBorderless(w.target.Handle, r, decodeRecoveryState(w.token), w.token.originalFrame(), w.owns)
		return err
	}
	var err error
	w.started, err = win32.ResizeNormalClient(w.target.Handle, r, decodeRecoveryState(w.token), w.owns)
	return err
}
func (w *nativeWindowMutation) Bounds() (geometry.Rect, error) {
	return win32.WindowBounds(w.target.Handle)
}
func (w *nativeWindowMutation) ClientBounds() (geometry.Rect, error) {
	return win32.ClientBounds(w.target.Handle)
}
