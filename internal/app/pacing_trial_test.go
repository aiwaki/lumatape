package app

import (
	"testing"
	"time"
)

// Exercise the actual time-window collector, including its context resets.
func cadenceWindow(p *pacingTrial, m *FrameMetrics, start time.Time, c FrameRateContext, fps, freshEvery int, acquire, release, swap float64) pacingAction {
	end := start.Add(frameRateWindow)
	for n := 0; n <= 2*fps; n++ {
		now := start.Add(time.Duration(n) * time.Second / time.Duration(fps))
		m.Observe(now, FrameMetricSample{FrameRateContext: c, Presented: true, CaptureAvailable: true,
			CaptureFresh: freshEvery > 0 && n%freshEvery == 0, AcquireMS: acquire, ReleaseMS: release, SwapMS: swap})
	}
	return p.observe(end, m)
}

func TestCadenceTrialNeedsTwoDriverBoundWindows(t *testing.T) {
	gpu := frameRateContext(true, false, false, 144)
	hdr := gpu
	hdr.HDRWhite = 2.5
	system := gpu
	system.WGCSystemDefault = true
	for _, tc := range []struct {
		name                   string
		c                      FrameRateContext
		fps, every             int
		acquire, release, swap float64
		want                   pacingAction
	}{
		{"slow-release", gpu, 45, 1, 1, 16, 0, testTimer},
		{"slow-swap", gpu, 60, 1, 0, 1, 12, testTimer},
		{"hdr-backpressure", hdr, 60, 1, 12, 1, 0, testTimer},
		{"WGC-limited", gpu, 45, 1, 18, 1, 0, noChange},
		{"normal", gpu, 144, 1, 0, 5, 0, noChange},
		{"normal-rdp", frameRateContext(true, false, false, 32), 32, 1, 1, 30, 0, noChange},
		{"game-limited", gpu, 60, 2, 0, 12, 1, noChange},
		{"static", gpu, 45, 0, 0, 19, 1, noChange},
		{"no-refresh", frameRateContext(true, false, false, 0), 45, 1, 0, 19, 1, noChange},
		{"timer", frameRateContext(true, false, true, 144), 45, 1, 0, 19, 1, noChange},
		{"system", system, 45, 1, 0, 19, 1, noChange},
		{"CPU", frameRateContext(true, true, true, 144), 45, 1, 0, 19, 1, noChange},
		{"light", frameRateContext(false, false, false, 144), 45, 1, 0, 19, 1, noChange},
	} {
		t.Run(tc.name, func(t *testing.T) {
			var p pacingTrial
			now := time.Unix(1000, 0)
			m := NewFrameMetrics(now)
			p.observe(now, m)
			for i, want := range []pacingAction{noChange, tc.want} {
				if got := cadenceWindow(&p, m, p.next.Add(-frameRateWindow), tc.c, tc.fps, tc.every, tc.acquire, tc.release, tc.swap); got != want {
					t.Fatalf("window %d got %d want %d", i, got, want)
				}
			}
			if p.reset() != (tc.want == testTimer) || p != (pacingTrial{}) {
				t.Fatal("trial survived hide")
			}
		})
	}
}

func TestCadenceTrialKeepsOnlyFasterSmoothFrames(t *testing.T) {
	for _, tc := range []struct {
		name       string
		fps, every int
		want       pacingAction
	}{
		{"faster", 120, 1, keepTimer},
		{"more-repeats", 120, 2, restoreSync},
		{"slower", 45, 1, restoreSync},
		{"too-little", 64, 1, restoreSync},
		{"static", 144, 0, restoreSync},
		{"worse-tail", 100, 1, restoreSync},
		{"monitor-change", 144, 1, restoreSync},
	} {
		t.Run(tc.name, func(t *testing.T) {
			now := time.Unix(1000, 0)
			var p pacingTrial
			m := NewFrameMetrics(now)
			c := frameRateContext(true, false, false, 144)
			p.observe(now, m)
			for _, fps := range []int{60, 45} {
				cadenceWindow(&p, m, p.next.Add(-frameRateWindow), c, fps, 1, 0, 15, 0)
			}
			if !p.testing {
				t.Fatal("expected trial")
			}
			c.Pacing = "timer"
			if tc.name == "monitor-change" {
				c.RefreshHz = 165
			}
			var got pacingAction
			if tc.name == "worse-tail" {
				// 80 fresh FPS but one 30ms interval in every eight.
				start := p.next.Add(-frameRateWindow)
				for n := 0; n <= 200; n++ {
					m.Observe(start.Add(time.Duration(n)*10*time.Millisecond), FrameMetricSample{
						FrameRateContext: c, Presented: true, CaptureAvailable: true, CaptureFresh: n%10 >= 2})
				}
				got = p.observe(p.next, m)
			} else {
				got = cadenceWindow(&p, m, p.next.Add(-frameRateWindow), c, tc.fps, tc.every, 1, 1, 0)
			}
			if got != tc.want {
				t.Fatalf("got %d want %d", got, tc.want)
			}
			if !p.done || p.observe(p.next, m) != noChange {
				t.Fatal("started a second trial")
			}
			if p.reset() != (tc.want == keepTimer) {
				t.Fatal("wrong reset decision")
			}
		})
	}
}

func TestCadenceTrialDiscardsInterruptedEvidence(t *testing.T) {
	c := frameRateContext(true, false, false, 144)
	now := time.Unix(1000, 0)
	var p pacingTrial
	m := NewFrameMetrics(now)
	p.observe(now, m)
	for _, fps := range []int{45, 144, 45} {
		if cadenceWindow(&p, m, p.next.Add(-frameRateWindow), c, fps, 1, 0, 14, 0) != noChange {
			t.Fatal("nonconsecutive evidence")
		}
	}
	if p.reset() {
		t.Fatal("restored a timer before it was enabled")
	}
}
