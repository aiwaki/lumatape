//go:build windows

package app

import (
	"errors"
	"testing"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func TestTopologyTemporaryFailureDoesNotChangeIntent(t *testing.T) {
	first := win32.Monitor{Device: "test-a", Handle: 1, Bounds: geometry.Rect{W: 1920, H: 1080}}
	second := win32.Monitor{Device: "test-b", Handle: 2, Bounds: geometry.Rect{X: -3440, W: 3440, H: 1440}}
	for _, initial := range []string{"active", "disabled", "error", "recovery-error"} {
		c := config.Default()
		c.AutoWindow, c.Enabled = true, initial != "disabled"
		a := &application{cfg: c, monitors: []win32.Monitor{first}, phase: initial, suspended: initial != "active"}
		a.automatic.paused = initial == "disabled"
		a.sourceMotion.observed = true
		a.captureRecovery.acceptedSerial = 43
		a.captureRecovery.blocked = initial == "error"
		if a.observeMonitors(nil, errors.New("transient error")) == nil || !a.topologyPaused || a.sourceMotion.observed || a.captureRecovery.acceptedSerial != 0 {
			t.Fatal("old geometry or stale WGC frame survived display loss")
		}
		if err := a.observeMonitors(nil, nil); err == nil || !a.topologyPaused || len(a.monitors) == 0 {
			t.Fatal("empty list accepted")
		}
		if err := a.observeMonitors([]win32.Monitor{second}, nil); err != nil || a.topologyPaused {
			t.Fatal("monitor list did not recover")
		}
		if _, err := sourceMonitor(a.monitors, first.Handle); err == nil {
			t.Fatal("unrelated monitor accepted")
		}
		if got, err := sourceMonitor(a.monitors, second.Handle); err != nil || got != second {
			t.Fatal("new display not recognized")
		}
		if a.cfg != c || a.suspended != (initial != "active") || a.automatic.paused != (initial == "disabled") || a.captureRecovery.blocked != (initial == "error") {
			t.Fatalf("mode switch changed intent or failure barrier %s", initial)
		}
		if (initial == "active" && a.phase != "waiting-frame") || (initial != "active" && a.phase != initial) {
			t.Fatalf("incorrect phase %s -> %s", initial, a.phase)
		}
	}
}
