//go:build windows

package main

import (
	"runtime"
	"syscall"
	"testing"
	"time"
	"unsafe"
)

func TestCaptureSmokePaints(t *testing.T) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	// A hidden, unframed HWND exercises the real GDI and property calls
	// without requiring focus, a capture session or a running game.
	class, _ := syscall.UTF16PtrFromString("STATIC")
	hwnd, _, err := createWindow.Call(0, uintptr(unsafe.Pointer(class)), 0, 0x80000000,
		0, 0, 320, 240, 0, 0, 0, 0)
	if hwnd == 0 {
		t.Fatal(err)
	}
	defer destroyWindow.Call(hwnd)
	defer killTimer.Call(hwnd, 1)
	defer user32.NewProc("RemovePropW").Call(hwnd, uintptr(unsafe.Pointer(captureSmokeProperty)))
	defer user32.NewProc("RemovePropW").Call(hwnd, uintptr(unsafe.Pointer(capturePaintsProperty)))
	c := cardState{start: time.Now()}
	defer c.close()
	if err := c.createFonts(); err != nil {
		t.Fatal(err)
	}
	key, _ := syscall.UTF16PtrFromString("LumaTape.TestCard.Paints.v1")
	checkCount := func(want uintptr) {
		t.Helper()
		got, _, _ := user32.NewProc("GetPropW").Call(hwnd, uintptr(unsafe.Pointer(key)))
		if got != want {
			t.Fatalf("paint property = %d, want %d", got, want)
		}
	}
	// A hidden HWND can have an empty paint region or no usable display
	// surface (notably in session 0). Blit into a real offscreen bitmap.
	mem, _, err := createDC.Call(0)
	if mem == 0 {
		t.Fatal(err)
	}
	defer deleteDC.Call(mem)
	var target cardState
	if err := target.ensureBuffer(mem, 320, 240); err != nil {
		t.Fatal(err)
	}
	defer target.close()
	paint := func() {
		t.Helper()
		if err := c.paintClient(hwnd, target.dc); err != nil {
			t.Fatal(err)
		}
	}
	paint()
	checkCount(0) // Ordinary testcard has no paint counter.
	c.captureSmoke = true
	if err := c.paintClient(hwnd, 0); err == nil {
		t.Fatal("invalid destination accepted")
	}
	checkCount(0)
	paint()
	checkCount(1)
	if c.setCaptureAnimation(hwnd, 0) != 1 || c.setCaptureAnimation(hwnd, 1) != 2 {
		t.Fatal("pause or resume failed")
	}
	checkCount(1) // Timer commands alone do not count as paints.
	paint()
	checkCount(2)
	if ok, _, err := setWindowPos.Call(hwnd, 0, 0, 0, 0, 0, 0x2|0x4|0x10); ok == 0 {
		t.Fatal(err)
	}
	paint()
	checkCount(2) // Empty clients issue no BitBlt.
}

// Exercise the real sent-message path, including resume while the waitable
// timer is idle and shutdown from a paused state. No visible window or focus.
func TestFastCaptureSmokeControl(t *testing.T) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	oldCard, oldMessage := card, captureSmokeMessage
	defer func() { card, captureSmokeMessage = oldCard, oldMessage }()
	if err := registerCaptureSmoke(); err != nil {
		t.Fatal(err)
	}
	card = cardState{start: time.Now(), captureSmoke: true, smokeInterval: time.Second / 240}
	defer card.close()
	if err := card.createFonts(); err != nil {
		t.Fatal(err)
	}
	instance, _, _ := getModule.Call(0)
	name, _ := syscall.UTF16PtrFromString("LumaTape.TestCard.PacingTest")
	cls := windowClass{Size: uint32(unsafe.Sizeof(windowClass{})),
		Proc: syscall.NewCallback(windowProc), Instance: instance, ClassName: name}
	if atom, _, err := registerClass.Call(uintptr(unsafe.Pointer(&cls))); atom == 0 {
		t.Fatal(err)
	}
	defer unregisterClass.Call(uintptr(unsafe.Pointer(name)), instance)
	hwnd, _, err := createWindow.Call(0, uintptr(unsafe.Pointer(name)), 0, 0x80000000,
		0, 0, 320, 240, 0, 0, instance, 0)
	if hwnd == 0 {
		t.Fatal(err)
	}
	defer destroyWindow.Call(hwnd)
	if err := card.startAnimation(hwnd); err != nil {
		t.Fatal(err)
	}
	done := make(chan bool, 1)
	go func() {
		send := user32.NewProc("SendMessageTimeoutW")
		post := user32.NewProc("PostMessageW")
		defer post.Call(hwnd, 0x0010, 0, 0) // WM_CLOSE
		for _, action := range []uintptr{0, 1, 0} {
			time.Sleep(35 * time.Millisecond)
			var result uintptr
			ok, _, _ := send.Call(hwnd, uintptr(captureSmokeMessage), action, 0, 2, 2000, uintptr(unsafe.Pointer(&result)))
			if ok == 0 || result != action+1 {
				done <- false
				return
			}
		}
		done <- true
	}()
	if err := card.runSmokeLoop(hwnd); err != nil {
		t.Fatal(err)
	}
	if !<-done || !card.animationPaused {
		t.Fatal("pause/resume/pause did not complete before shutdown")
	}
}
