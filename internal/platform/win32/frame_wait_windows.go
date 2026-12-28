//go:build windows

package win32

import (
	"time"
	"unsafe"
)

var (
	createFrameTimer = kernel32.NewProc("CreateWaitableTimerExW")
	armFrameTimer    = kernel32.NewProc("SetWaitableTimer")
	waitFrameOrInput = user32.NewProc("MsgWaitForMultipleObjectsEx")
)

// FrameWait belongs to the event loop. Only the timer-paced path needs it.
// The ordinary message timeout can round a 32 ms wait up to three system
// ticks (~47 ms). A private one-shot timer avoids changing system resolution.
type FrameWait struct {
	handle    uintptr
	attempted bool
}

func (w *FrameWait) Close() {
	if w.handle != 0 {
		kernel32.NewProc("CloseHandle").Call(w.handle)
		w.handle = 0
	}
}

// Wait returns for either the deadline or pending input, including a hotkey.
// The caller pumps messages and recomputes the remaining time on every wake.
func (w *FrameWait) Wait(delay time.Duration) {
	if delay <= 0 {
		return
	}
	if !w.attempted {
		w.attempted = true
		const highResolution = 0x2 // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
		const access = 0x100002    // SYNCHRONIZE | TIMER_MODIFY_STATE
		w.handle, _, _ = createFrameTimer.Call(0, 0, highResolution, access)
	}
	ms := uint32((delay-1)/time.Millisecond + 1)
	if w.handle != 0 {
		// Relative deadlines are negative and measured in 100 ns units.
		due := -int64((delay-1)/(100*time.Nanosecond) + 1)
		ok, _, _ := armFrameTimer.Call(w.handle, uintptr(unsafe.Pointer(&due)), 0, 0, 0, 0)
		if ok != 0 {
			// A finite timeout also bounds a failed or delayed timer signal.
			const allInput, inputAvailable = 0x04ff, 4
			result, _, _ := waitFrameOrInput.Call(1, uintptr(unsafe.Pointer(&w.handle)), uintptr(ms), allInput, inputAvailable)
			if uint32(result) != 0xffffffff { // WAIT_FAILED
				return
			}
		}
		w.Close()
	}
	WaitMessages(ms)
}
