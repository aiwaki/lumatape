//go:build windows

package win32

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestCurrentProcessIdentityIsStableAndLive(t *testing.T) {
	first, alive, err := ProcessIdentity(uint32(os.Getpid()))
	if err != nil || !alive || first == 0 {
		t.Fatalf("current process: %d %v %v", first, alive, err)
	}
	second, alive, err := ProcessIdentity(uint32(os.Getpid()))
	if err != nil || !alive || second != first {
		t.Fatalf("unstable creation identity: %d %v %v", second, alive, err)
	}
}

func TestAutomaticSourceImageUsesFileNameOnly(t *testing.T) {
	path, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	if got := processImageName(uint32(os.Getpid())); !strings.EqualFold(got, filepath.Base(path)) {
		t.Fatalf("returned empty or non-basename image: %q", got)
	}
	if got := processImageName(0); got != "" {
		t.Fatal("invalid PID had an image")
	}
}
