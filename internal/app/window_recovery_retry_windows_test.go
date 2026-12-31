//go:build windows

package app

import (
	"errors"
	"os"
	"path/filepath"
	"runtime"
	"syscall"
	"testing"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func TestWindow43MoveDuringJournalWriteCancelsResizeAndRollback(t *testing.T) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	user := syscall.NewLazyDLL("user32.dll")
	// Our hidden popup never takes focus. Move it after the durable write
	// and before the first attempted mutation.
	hwnd, _, e := user.NewProc("CreateWindowExW").Call(0, uintptr(unsafe.Pointer(win32.U16("STATIC"))), 0, 0x80000000, 50, 50, 200, 125, 0, 0, 0, 0)
	if hwnd == 0 {
		t.Fatal(e)
	}
	defer user.NewProc("DestroyWindow").Call(hwnd)
	w := &nativeWindowMutation{
		target:       win32.Window{Handle: hwnd, PID: uint32(os.Getpid())},
		recoveryPath: filepath.Join(t.TempDir(), "window.json"),
	}
	_, rollback, err := w.Snapshot()
	if err != nil {
		t.Fatal(err)
	}
	desired := geometry.Rect{X: 50, Y: 50, W: 320, H: 240}
	if err := w.Prepare(desired); err != nil {
		t.Fatal(err)
	}
	external := geometry.Rect{X: 80, Y: 80, W: 200, H: 125}
	if err := win32.Position(hwnd, external); err != nil {
		t.Fatal(err)
	}
	if err := w.ResizeClient(desired); err == nil || w.started {
		t.Fatal("resize ran despite a later move")
	}
	if err := rollback(); err != nil {
		t.Fatal(err)
	}
	if got, err := w.Bounds(); err != nil || got != external {
		t.Fatalf("external placement overwritten: %+v %v", got, err)
	}
	if err := w.Clear(); err != nil {
		t.Fatal(err)
	}
}

func TestRestoreWindowRetriesStartupRecoveryWithoutLiveTransaction(t *testing.T) {
	path := filepath.Join(t.TempDir(), "window-recovery.json")
	a := &application{windowRecoveryPath: path, windowRecoveryError: errors.New("startup recovery failed")}
	// A missing journal is already recovered; retry must clear the stale error
	// that otherwise keeps the tray in recovery_pending indefinitely.
	if err := a.restoreWindow(); err != nil || a.windowRecoveryError != nil {
		t.Fatalf("completed recovery stayed pending: returned=%v pending=%v", err, a.windowRecoveryError)
	}
	if err := a.restoreWindow(); err != nil {
		t.Fatalf("repeated restore must be harmless: %v", err)
	}
}

func TestRestoreWindowRetainsFailedStartupRecoveryJournal(t *testing.T) {
	path := filepath.Join(t.TempDir(), "window-recovery.json")
	data := []byte("unfinished recovery journal")
	if err := os.WriteFile(path, data, 0600); err != nil {
		t.Fatal(err)
	}
	a := &application{windowRecoveryPath: path, windowRecoveryError: errors.New("startup recovery failed")}
	for range 2 {
		if err := a.restoreWindow(); err == nil || a.windowRecoveryError == nil {
			t.Fatal("failed recovery lost its retryable error")
		}
		got, err := os.ReadFile(path)
		if err != nil || string(got) != string(data) {
			t.Fatalf("failed retry changed recovery journal: %q, %v", got, err)
		}
	}
	// Simulate the recovery being completed externally, then retry the same
	// instance. No native window mutation is needed for these journal outcomes.
	if err := os.Remove(path); err != nil {
		t.Fatal(err)
	}
	if err := a.restoreWindow(); err != nil || a.windowRecoveryError != nil {
		t.Fatalf("successful retry did not clear recovery: returned=%v pending=%v", err, a.windowRecoveryError)
	}
}
