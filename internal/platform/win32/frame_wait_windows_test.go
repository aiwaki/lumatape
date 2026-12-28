//go:build windows

package win32

import (
	"runtime"
	"testing"
	"time"
	"unsafe"
)

func TestFrameWaitDeadlineInputAndCleanup(t *testing.T) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	var w FrameWait
	defer w.Close()
	w.Wait(0)
	if w.attempted {
		t.Fatal("allocated a timer without a positive delay")
	}
	tray, err := NewTray(false)
	if err != nil {
		t.Fatal(err)
	}
	defer tray.Close()
	// No keyboard input. Post to our own hidden controller and verify that
	// the timer wait wakes without consuming the controller message.
	const message = 0x8002
	if err := BoolCall("PostMessageW", tray.HWND, message, 0, 0); err != nil {
		t.Fatal(err)
	}
	start := time.Now()
	w.Wait(2 * time.Second)
	if time.Since(start) >= time.Second || w.handle == 0 {
		t.Fatal("pending message did not interrupt a high-resolution wait")
	}
	var msg [8]uintptr
	if call("PeekMessageW", uintptr(unsafe.Pointer(&msg[0])), tray.HWND, message, message, 1) == 0 {
		t.Fatal("lost the pending message")
	}
	// Re-arm the same handle. An early message wake must not be interpreted
	// as timer expiry. Pump any other test-thread messages between waits.
	h := w.handle
	start = time.Now()
	for until := start.Add(8 * time.Millisecond); time.Now().Before(until); {
		for call("PeekMessageW", uintptr(unsafe.Pointer(&msg[0])), 0, 0, 0, 1) != 0 {
		}
		w.Wait(time.Until(until))
	}
	if w.handle != h || time.Since(start) >= time.Second {
		t.Fatal("rearm failed or waited for the old deadline")
	}
	w.Close()
	w.Close()
	w.Wait(time.Millisecond)
	if w.handle != 0 {
		t.Fatal("fallback allocated a new timer")
	}
}
