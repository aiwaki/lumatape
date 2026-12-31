//go:build windows

package capture

import (
	"syscall"
	"testing"
)

func TestClosedLibraryNeverCallsSavedProcAddresses(t *testing.T) {
	// Stale function descriptors can still be present after Close. No DLL
	// needs to be loaded and no Win32 or driver call should be made here.
	for _, l := range []*Library{nil, {openEx: &syscall.Proc{}, stats: &syscall.Proc{}}} {
		l.Close()
		if l.SupportsCompatibility() {
			t.Fatal("closed library advertised CPU support")
		}
		for _, mode := range []Transfer{TransferGPU, TransferCompatibility} {
			// Test the library guard after the source policy accepts the HWND.
			c, err := l.openAllowed(0, mode)
			if c != nil || err == nil || err.Error() != "capture library is closed" {
				t.Fatal("expected a closed library error before checking the driver", c, err)
			}
		}
	}
}
