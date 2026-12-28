package pacing

import (
	"testing"
	"time"
)

var epoch = time.Unix(1_000, 0)

func TestWorkingVSyncNeverAddsTimer(t *testing.T) {
	interval := 16 * time.Millisecond
	p := New(interval, true)
	for i := 0; i < 100; i++ {
		now := epoch.Add(time.Duration(i) * interval)
		if p.Delay(now) != 0 || p.Presented(now) || p.UsingTimer() {
			t.Fatal("working VSync was slowed by the fallback")
		}
	}
}

func TestConsistentFastFramesSwitchOnce(t *testing.T) {
	p := New(16*time.Millisecond, true)
	for i := 0; i <= fastLimit; i++ {
		now := epoch.Add(time.Duration(i) * time.Millisecond)
		if switched := p.Presented(now); switched != (i == fastLimit) {
			t.Fatalf("presentation %d: switched=%v", i, switched)
		}
	}
	if !p.UsingTimer() {
		t.Fatal("fallback was not retained")
	}
	now := epoch.Add(fastLimit * time.Millisecond)
	if d := p.Delay(now); d != 16*time.Millisecond {
		t.Fatalf("first fallback deadline = %v", d)
	}
	if p.Presented(now.Add(16 * time.Millisecond)) {
		t.Fatal("transition was signalled again")
	}
}

func TestFastEvidenceMustBeConsecutiveAndPositive(t *testing.T) {
	for _, delta := range []time.Duration{0, -time.Millisecond, 8 * time.Millisecond, 16 * time.Millisecond, time.Second} {
		t.Run(delta.String(), func(t *testing.T) {
			p := New(16*time.Millisecond, true)
			now := epoch
			p.Presented(now)
			for i := 0; i < fastLimit-1; i++ {
				now = now.Add(time.Millisecond)
				if p.Presented(now) {
					t.Fatal("switched before threshold")
				}
			}
			now = now.Add(delta)
			if p.Presented(now) {
				t.Fatal("non-fast interval should discard earlier evidence")
			}
			for i := 1; i <= fastLimit; i++ {
				now = now.Add(time.Millisecond)
				if switched := p.Presented(now); switched != (i == fastLimit) {
					t.Fatalf("after reset, fast interval %d switched=%v", i, switched)
				}
			}
		})
	}
}

func TestFallbackDeadlinesIncludeRenderTime(t *testing.T) {
	p := New(16*time.Millisecond, false)
	if !p.UsingTimer() || p.Delay(epoch) != 0 {
		t.Fatal("first fallback frame must be immediately eligible")
	}
	p.Presented(epoch.Add(2 * time.Millisecond))
	if d := p.Delay(epoch.Add(2 * time.Millisecond)); d != 14*time.Millisecond {
		t.Fatalf("render cost was added to the frame period: %v", d)
	}
	if d := p.Delay(epoch.Add(7 * time.Millisecond)); d != 9*time.Millisecond {
		t.Fatalf("an early event moved the deadline: %v", d)
	}
	if d := p.Delay(epoch.Add(16 * time.Millisecond)); d != 0 {
		t.Fatalf("deadline is not due: %v", d)
	}
	p.Presented(epoch.Add(18 * time.Millisecond))
	if d := p.Delay(epoch.Add(18 * time.Millisecond)); d != 14*time.Millisecond {
		t.Fatalf("deadline cadence drifted: %v", d)
	}
}

func TestLateFrameDoesNotCatchUp(t *testing.T) {
	p := New(10*time.Millisecond, false)
	p.Delay(epoch)
	p.Presented(epoch.Add(43 * time.Millisecond))
	if d := p.Delay(epoch.Add(43 * time.Millisecond)); d != 0 {
		t.Fatalf("over-budget work received an extra interval of sleep: %v", d)
	}
	p.Presented(epoch.Add(44 * time.Millisecond))
	if d := p.Delay(epoch.Add(44 * time.Millisecond)); d != 9*time.Millisecond {
		t.Fatalf("missed deadlines caused a catch-up burst: %v", d)
	}
	// A stall beyond the jitter allowance starts a fresh budget.
	if d := p.Delay(epoch.Add(58 * time.Millisecond)); d != 0 {
		t.Fatalf("overdue frame returned negative/nonzero delay: %v", d)
	}
	p.Presented(epoch.Add(59 * time.Millisecond))
	if d := p.Delay(epoch.Add(59 * time.Millisecond)); d != 9*time.Millisecond {
		t.Fatalf("late wake-up retained the old cadence: %v", d)
	}
}

func TestTimerWakeJitterDoesNotAccumulate(t *testing.T) {
	for _, hz := range []int{32, 60, 120, 144, 240} {
		period := time.Second / time.Duration(hz)
		p := New(period, false)
		now := epoch
		for i := 0; i < hz*10; i++ {
			// A small systematic oversleep (around 0.7 ms at 60 Hz) must
			// not move the display phase by several frames every second.
			late := time.Duration(i%3+1) * min(period/32, 500*time.Microsecond)
			if i != 0 {
				now = now.Add(p.Delay(now) + late)
			}
			if p.Delay(now) != 0 {
				t.Fatal("late tick did not start")
			}
			if drift := now.Sub(epoch) - time.Duration(i)*period; drift < 0 || drift > late {
				t.Fatalf("%d Hz frame %d: drift %v, jitter %v", hz, i, drift, late)
			}
			now = now.Add(period / 4)
			p.Presented(now)
		}
	}
}

// A 1 ms late wake exceeds one eighth of a frame at 144 and 240 Hz.
// Losing the original deadline on each such wake costs up to 46 FPS.
func TestHighRefreshWaitCompensatesOneMillisecond(t *testing.T) {
	for _, hz := range []int{144, 165, 240} {
		period := time.Second / time.Duration(hz)
		p := New(period, false)
		now := epoch
		for i := 0; i < hz*10; i++ {
			late := time.Millisecond
			if i%4 == 0 {
				late = 0
			}
			now = now.Add(p.Delay(now) + late)
			if p.Delay(now) != 0 || now.Sub(epoch) != time.Duration(i)*period+late {
				t.Fatalf("%d Hz: frame %d started at %v", hz, i, now.Sub(epoch))
			}
			now = now.Add(period / 3)
			p.Presented(now)
		}
	}
}

func TestCorrectionStopsAfterQuarterPeriodOrTwoMilliseconds(t *testing.T) {
	for _, hz := range []int{32, 60, 75, 120, 144, 240, 360} {
		period := time.Second / time.Duration(hz)
		bound := min(period/4, 2*time.Millisecond)
		for _, late := range []time.Duration{bound, bound + 1, 150 * time.Millisecond} {
			p := New(period, false)
			p.Delay(epoch)
			p.Presented(epoch.Add(period / 3))
			start := epoch.Add(period + late)
			if p.Delay(start) != 0 {
				t.Fatal("late frame delayed again")
			}
			work := period / 3
			p.Presented(start.Add(work))
			next := work + p.Delay(start.Add(work))
			want := period
			if late <= bound {
				want -= late
			}
			if next != want || next < period*3/4 {
				t.Fatalf("%d Hz: late %v, next frame in %v, want %v", hz, late, next, want)
			}
		}
	}
}

func TestDisplayBudgetIncludesSlowTransferWork(t *testing.T) {
	for _, fps := range []int{30, 32, 60, 75, 120, 144, 165, 240, 360} {
		t.Run((time.Second / time.Duration(fps)).String(), func(t *testing.T) {
			checkTransferBudget(t, time.Second/time.Duration(fps))
		})
	}
}

func checkTransferBudget(t *testing.T, interval time.Duration) {
	t.Helper()
	for _, work := range []time.Duration{
		time.Millisecond, 20 * time.Millisecond, interval - time.Nanosecond,
		interval, interval + time.Nanosecond, 34 * time.Millisecond,
		60 * time.Millisecond, 67 * time.Millisecond, 100 * time.Millisecond,
	} {
		t.Run(work.String(), func(t *testing.T) {
			p := New(interval, false)
			now := epoch
			var lastStart time.Time
			for frame := 0; frame < 300; frame++ {
				now = now.Add(p.Delay(now))
				if delay := p.Delay(now); delay != 0 {
					t.Fatalf("deadline still not ready: %v", delay)
				}
				if frame > 0 && now.Sub(lastStart) != max(interval, work) {
					t.Fatalf("frame %d: start interval %v, want %v", frame, now.Sub(lastStart), max(interval, work))
				}
				lastStart = now
				now = now.Add(work)
				p.Presented(now)
			}
		})
	}
}

func TestIrregularWorkAndWakeupsKeepCapWithoutExtraSleep(t *testing.T) {
	interval := time.Second / 60
	p := New(interval, false)
	now := epoch
	// Deterministic transfer spikes, brief frames and late message-loop wakes.
	workloads := []time.Duration{time.Millisecond, 67 * time.Millisecond, 2 * time.Millisecond, 600 * time.Millisecond, 3 * time.Millisecond}
	wakeups := []time.Duration{0, 0, 17 * time.Millisecond, 0, 50 * time.Millisecond}
	var lastStart time.Time
	for frame := 0; frame < 1000; frame++ {
		now = now.Add(p.Delay(now)).Add(wakeups[frame%len(wakeups)])
		if delay := p.Delay(now); delay != 0 {
			t.Fatalf("frame %d: late wake is not eligible: %v", frame, delay)
		}
		if frame > 0 && now.Sub(lastStart) < interval {
			t.Fatalf("frame %d: catch-up burst exceeded cap: %v", frame, now.Sub(lastStart))
		}
		lastStart = now
		work := workloads[frame%len(workloads)]
		now = now.Add(work)
		p.Presented(now)
		if delay := p.Delay(now); delay != max(time.Duration(0), interval-work) {
			t.Fatalf("frame %d: work %v followed by delay %v", frame, work, delay)
		}
	}
}

func TestResetDropsDeadlineAndVSyncEvidence(t *testing.T) {
	p := New(16*time.Millisecond, false)
	p.Presented(epoch)
	p.Reset(epoch.Add(time.Millisecond))
	if !p.UsingTimer() || p.Delay(epoch.Add(time.Millisecond)) != 0 {
		t.Fatal("reset retained a stale deadline or re-enabled VSync")
	}
	v := New(16*time.Millisecond, true)
	for i := 0; i < fastLimit; i++ {
		v.Presented(epoch.Add(time.Duration(i) * time.Millisecond))
	}
	v.Reset(epoch.Add(time.Second))
	for i := 0; i < fastLimit; i++ {
		if v.Presented(epoch.Add(time.Second + time.Duration(i)*time.Millisecond)) {
			t.Fatal("hidden interval retained prior fast evidence")
		}
	}
}

func TestSetIntervalDropsOldSchedule(t *testing.T) {
	p := New(16*time.Millisecond, false)
	p.Presented(epoch)
	p.SetInterval(8 * time.Millisecond)
	now := epoch.Add(time.Millisecond)
	if !p.UsingTimer() || p.Delay(now) != 0 {
		t.Fatal("monitor change retained old deadline or re-enabled VSync")
	}
	p.Presented(now.Add(time.Millisecond))
	if d := p.Delay(now.Add(time.Millisecond)); d != 7*time.Millisecond {
		t.Fatalf("new refresh interval not applied: %v", d)
	}
}

func TestMissingDelayAndBackwardTimeAreSafe(t *testing.T) {
	p := New(10*time.Millisecond, false)
	p.Presented(epoch)
	if d := p.Delay(epoch); d != 10*time.Millisecond {
		t.Fatalf("Presented without initial Delay: %v", d)
	}
	backward := epoch.Add(-time.Second)
	p.Presented(backward)
	if d := p.Delay(backward); d != 10*time.Millisecond {
		t.Fatalf("backward timestamp kept a stale future deadline: %v", d)
	}
}

func TestInvalidIntervalUsesDefault(t *testing.T) {
	for _, interval := range []time.Duration{0, -time.Second} {
		p := New(interval, false)
		p.Presented(epoch)
		if d := p.Delay(epoch); d != defaultInterval {
			t.Fatalf("interval %v produced %v", interval, d)
		}
	}
}

// These benchmarks advance a virtual clock: simulated-fps describes scheduling
// policy under a fixed frame cost, not measured WGC/driver/game throughput.
func BenchmarkCompatibilityTimer(b *testing.B) {
	for _, work := range []time.Duration{5 * time.Millisecond, 16 * time.Millisecond, 20 * time.Millisecond, 34 * time.Millisecond, 67 * time.Millisecond} {
		b.Run(work.String(), func(b *testing.B) {
			var elapsed time.Duration
			for n := 0; n < b.N; n++ {
				p := New(time.Second/60, false)
				now := epoch
				for frame := 0; frame < 301; frame++ {
					now = now.Add(p.Delay(now))
					p.Delay(now)
					if frame == 300 {
						elapsed = now.Sub(epoch)
					}
					now = now.Add(work)
					p.Presented(now)
				}
			}
			b.ReportMetric(300/elapsed.Seconds(), "simulated-fps")
		})
	}
}
