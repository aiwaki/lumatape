package app

import (
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/pacing"
)

func TestGPUDiagnosticTimerKeepsDisplayBudget(t *testing.T) {
	c := config.Default()
	c.Mode, c.Capture.Transfer = "full", config.TransferGPU
	for _, hz := range []uint32{0, 30, 60, 75, 120, 144, 165, 240} {
		actual := hz
		if actual == 0 {
			actual = 60
		}
		interval := presentationInterval(hz)
		if interval != time.Second/time.Duration(actual) || !forceGPUTimer(c, "timer") || forceGPUTimer(c, "auto") {
			t.Fatalf("GPU pacing at %d Hz", hz)
		}
		clock := pacing.New(interval, false)
		start := time.Unix(100, 0)
		clock.Delay(start)
		clock.Presented(start.Add(time.Millisecond))
		if got := clock.Delay(start.Add(time.Millisecond)); got != interval-time.Millisecond {
			t.Fatalf("double wait: %v at %d Hz", got, hz)
		}
	}
	c.Mode = "overlay"
	if forceGPUTimer(c, "timer") {
		t.Fatal("overrode Lightweight")
	}
	c.Mode, c.Capture.Transfer = "full", config.TransferCompatibility
	if forceGPUTimer(c, "timer") {
		t.Fatal("changed compatibility pacing")
	}
}

// Model a change in the mode reported by Windows. This checks only the
// application's scheduling decisions, independent of WGC and the compositor.
func TestRefreshChangeDropsPreviousDisplayDeadline(t *testing.T) {
	for _, vsync := range []bool{false, true} {
		now := time.Unix(100, 0)
		p := pacing.New(presentationInterval(32), vsync)
		p.Delay(now)
		p.Presented(now.Add(time.Millisecond))
		now = now.Add(2 * time.Millisecond)
		for _, hz := range []uint32{144, 32, 144, 60, 240, 75} {
			p.SetInterval(presentationInterval(hz))
			period := time.Second / time.Duration(hz)
			for i := uint32(0); i < hz; i++ {
				if wait := p.Delay(now); wait != 0 {
					t.Fatalf("%d Hz, vsync=%v: stale wait %v on frame %d", hz, vsync, wait, i)
				}
				done := now.Add(time.Millisecond)
				if p.Presented(done) || p.UsingTimer() == vsync {
					t.Fatalf("%d Hz: unexpected pacing change on frame %d", hz, i)
				}
				want := period - time.Millisecond
				if vsync {
					want = 0
				}
				if wait := p.Delay(done); wait != want {
					t.Fatalf("%d Hz, vsync=%v: wait %v, want %v", hz, vsync, wait, want)
				}
				now = now.Add(period)
			}
		}
	}
}
