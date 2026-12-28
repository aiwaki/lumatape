//go:build windows

package main

import (
	"fmt"
	"syscall"
	"time"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/platform/win32"
)

// Explicit developer-only control. It does not intercept input, hide a window,
// or suspend its UI thread. The normal testcard does not accept this message.
var captureSmokeProperty, _ = syscall.UTF16PtrFromString("LumaTape.TestCard.Animation.v1")
var capturePaintsProperty, _ = syscall.UTF16PtrFromString("LumaTape.TestCard.Paints.v1")
var setSmokeProperty = user32.NewProc("SetPropW")
var captureSmokeMessage uint32

func (s *cardState) startAnimation(hwnd uintptr) error {
	if s.smokeInterval > 0 {
		return nil // runSmokeLoop owns animation, including resume.
	}
	// Default cadence for the user-facing and measured test scenes.
	// A 16 ms request can miss a ~15.6 ms timer tick. Count actual paints
	// independently of the requested period in capture-smoke mode.
	const intervalMS = 14
	timer, _, err := setTimer.Call(hwnd, 1, intervalMS, 0)
	if timer == 0 {
		return fmt.Errorf("create animation timer: %w", err)
	}
	return nil
}

func registerCaptureSmoke() error {
	message, _, err := user32.NewProc("RegisterWindowMessageW").Call(uintptr(unsafe.Pointer(captureSmokeProperty)))
	if message == 0 {
		return fmt.Errorf("register capture smoke control: %w", err)
	}
	captureSmokeMessage = uint32(message)
	return nil
}

func (s *cardState) setCaptureAnimation(hwnd, animate uintptr) uintptr {
	if animate > 1 {
		return 0
	}
	if animate == 0 {
		if s.smokeInterval == 0 {
			killTimer.Call(hwnd, 1)
		}
		s.animationPaused = true
	} else {
		if err := s.startAnimation(hwnd); err != nil {
			return 0
		}
		s.animationPaused = false
	}
	value := animate + 1 // 1=static, 2=animated; absent means not opted in.
	stored, _, _ := setSmokeProperty.Call(hwnd, uintptr(unsafe.Pointer(captureSmokeProperty)), value)
	if stored == 0 {
		return 0
	}
	return value
}

// Synchronous pause/resume messages can run inside PeekMessage without a
// queued message being returned. Always recheck state after pumping, even
// while paused. Keep painting and input dispatch on the window's OS thread.
func (s *cardState) runSmokeLoop(hwnd uintptr) error {
	peek := user32.NewProc("PeekMessageW")
	update := user32.NewProc("UpdateWindow")
	var wait win32.FrameWait
	defer wait.Close()
	var msg message
	var due time.Time
	for {
		// Bound dispatch work even under a continuous stream of input.
		for i := 0; i < 64; i++ {
			got, _, _ := peek.Call(uintptr(unsafe.Pointer(&msg)), 0, 0, 0, 1) // PM_REMOVE
			if got == 0 {
				break
			}
			if msg.Message == 0x0012 { // WM_QUIT
				return s.err
			}
			s.dispatch(hwnd, &msg)
		}
		if s.err != nil {
			return s.err
		}
		if s.animationPaused {
			due = time.Time{}
			win32.WaitMessages(1000)
			continue
		}
		if due.IsZero() {
			due = time.Now().Add(s.smokeInterval)
		}
		if delay := time.Until(due); delay > 0 {
			wait.Wait(delay)
			continue
		}
		if ok, _, err := invalidateRect.Call(hwnd, 0, 0); ok == 0 {
			return fmt.Errorf("invalidate test card: %w", err)
		}
		// Use the ordinary WM_PAINT path and count only successful BitBlt calls.
		ok, _, err := update.Call(hwnd)
		if s.err != nil {
			return s.err
		}
		if ok == 0 {
			return fmt.Errorf("update test card: %w", err)
		}
		due = nextSmokePaint(due, time.Now(), s.smokeInterval)
	}
}
