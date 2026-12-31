package app

import (
	"bytes"
	"encoding/json"
	"math"
	"testing"
	"time"
)

func recordRateFrames(m *FrameMetrics, start time.Time, frames, fps, freshEvery int, capture bool) time.Time {
	var now time.Time
	for n := 0; n < frames; n++ {
		now = start.Add(time.Duration(n) * time.Second / time.Duration(fps))
		m.Observe(now, FrameMetricSample{Presented: n > 0, CaptureAvailable: capture, CaptureFresh: freshEvery > 0 && n%freshEvery == 0})
	}
	return now
}

func requireFPS(t *testing.T, actual *float64, want float64) {
	t.Helper()
	if actual == nil || math.Abs(*actual-want) > 1e-6 {
		t.Fatalf("FPS = %v, want %v", actual, want)
	}
}

func TestFrameRatesDistinguishRepeatedTexturesFromFreshFrames(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	now := recordRateFrames(m, start, 91, 30, 3, true)
	s := m.FrameRates(now, true)
	if s.State != "current" || s.SampleSeconds != 2 || s.ObservedAt == nil || !s.ObservedAt.Equal(now) {
		t.Fatalf("measurement window: %+v", s)
	}
	requireFPS(t, s.PresentFPS, 30)
	requireFPS(t, s.FreshFrameFPS, 10)
	if s.LastFreshFrameAt == nil || !s.LastFreshFrameAt.Equal(now) {
		t.Fatalf("fresh observation time missing: %+v", s)
	}
	if m.Snapshot().Frames != 0 {
		t.Fatal("short FPS window bypassed the percentile collector's warmup")
	}
}

func TestFrameRatesUnavailableWarmupAndStale(t *testing.T) {
	start := time.Unix(1000, 0)
	var absent *FrameMetrics
	if got := absent.FrameRates(start, true); got.State != "unavailable" || got.PresentFPS != nil || got.FreshFrameFPS != nil || got.ObservedAt != nil {
		t.Fatalf("absent collector reported a measurement: %+v", got)
	}
	m := NewFrameMetrics(start)
	if m.FrameRates(start, true).State != "unavailable" {
		t.Fatal("empty collector should be unavailable")
	}
	now := recordRateFrames(m, start, 16, 30, 1, true)
	if got := m.FrameRates(now, true); got.State != "warming-up" || got.PresentFPS != nil || got.FreshFrameFPS != nil {
		t.Fatalf("short interval reported an FPS estimate: %+v", got)
	}
	now = recordRateFrames(m, start.Add(time.Second), 61, 30, 1, true)
	for _, tc := range []struct {
		name       string
		now        time.Time
		presenting bool
	}{
		{"hidden", now, false},
		{"expired", now.Add(frameRateStaleAfter), true},
		{"backward-clock", now.Add(-time.Millisecond), true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			got := m.FrameRates(tc.now, tc.presenting)
			if got.State != "stale" || got.PresentFPS != nil || got.FreshFrameFPS != nil || got.ObservedAt == nil || !got.ObservedAt.Equal(now) {
				t.Fatalf("stale observation presented as live FPS: %+v", got)
			}
		})
	}
}

func TestFrameRatesLightweightAndNoFreshFramesAreDifferent(t *testing.T) {
	start := time.Unix(1000, 0)
	for _, capture := range []bool{false, true} {
		m := NewFrameMetrics(start)
		now := recordRateFrames(m, start, 61, 30, 0, capture)
		s := m.FrameRates(now, true)
		requireFPS(t, s.PresentFPS, 30)
		if capture {
			requireFPS(t, s.FreshFrameFPS, 0)
		} else if s.FreshFrameFPS != nil {
			t.Fatal("Lightweight has no captured-frame measurement")
		}
		if s.LastFreshFrameAt != nil {
			t.Fatal("a fresh image was invented")
		}
	}
}

func TestFrameRatesPauseAndBackendChangeStartNewWindow(t *testing.T) {
	start := time.Unix(1000, 0)
	for _, tc := range []struct {
		name   string
		sample FrameMetricSample
		delay  time.Duration
	}{
		{"pause", FrameMetricSample{Presented: false, CaptureAvailable: true}, time.Millisecond},
		{"backend", FrameMetricSample{Presented: true, CaptureAvailable: false}, time.Millisecond},
		{"stalled", FrameMetricSample{Presented: true, CaptureAvailable: true}, frameRateStaleAfter},
	} {
		t.Run(tc.name, func(t *testing.T) {
			m := NewFrameMetrics(start)
			now := recordRateFrames(m, start, 61, 30, 1, true).Add(tc.delay)
			m.Observe(now, tc.sample)
			got := m.FrameRates(now, true)
			if got.State != "warming-up" || got.PresentFPS != nil || got.FreshFrameFPS != nil || got.LastFreshFrameAt != nil {
				t.Fatalf("old rates survived a measurement boundary: %+v", got)
			}
		})
	}
}

func TestFrameRatesCountsOnlyRecentWindowAndRetainsBoundedHistory(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	now := recordRateFrames(m, start, FrameMetricCapacity+1000, 1000, 5, true)
	if m.rates.count != FrameMetricCapacity {
		t.Fatal("measurement storage exceeded its bound")
	}
	s := m.FrameRates(now, true)
	requireFPS(t, s.PresentFPS, 1000)
	requireFPS(t, s.FreshFrameFPS, 200)
	// A half-second without presentation is included in the denominator,
	// rather than silently continuing to show the prior rate unchanged.
	delayed := m.FrameRates(now.Add(500*time.Millisecond), true)
	if delayed.State != "current" || delayed.PresentFPS == nil || *delayed.PresentFPS >= *s.PresentFPS {
		t.Fatalf("unobserved time was excluded from throughput: %+v", delayed)
	}
}

func TestFrameRatesEmptyJSONUsesNullRates(t *testing.T) {
	var m *FrameMetrics
	data, err := json.Marshal(m.FrameRates(time.Now(), false))
	if err != nil {
		t.Fatal(err)
	}
	want := `{"wgc_interval_us":0,"refresh_hz":0,"state":"unavailable","present_fps":null,"fresh_frame_fps":null,"sample_seconds":0,"observed_at":null,"last_fresh_frame_at":null}`
	if string(data) != want {
		t.Fatalf("unavailable FPS JSON = %s", data)
	}
}

func TestFrameRatesMeasuredContextAndStagesSurvivePause(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	gpu := frameRateContext(true, false, false, 144)
	for i := 0; i <= 6; i++ {
		// At 3s the interval starts at 1s, so only samples 3..6 count.
		sample := FrameMetricSample{
			FrameRateContext: gpu, CaptureAvailable: true, CaptureFresh: i%2 == 0, Presented: i > 0,
			AcquireMS: float64(i), ReleaseMS: 0, SwapMS: float64(i * 2),
		}
		if i == 3 {
			sample.SwapMS = math.NaN()
		}
		m.Observe(start.Add(time.Duration(i)*500*time.Millisecond), sample)
	}
	now := start.Add(3 * time.Second)
	live := m.FrameRates(now, true)
	requireFPS(t, live.PresentFPS, 2)
	requireFPS(t, live.FreshFrameFPS, 1)
	if live.FrameRateContext != gpu || live.AcquireMS == nil || *live.AcquireMS != 4.5 ||
		live.ReleaseMS == nil || *live.ReleaseMS != 0 || live.SwapMS == nil || *live.SwapMS != 10 {
		t.Fatalf("stage means did not follow the FPS window: %+v", live)
	}
	paused := m.FrameRates(now.Add(time.Minute), false)
	if paused.AcquireMS != nil || paused.ReleaseMS != nil || paused.SwapMS != nil || paused.LastSample == nil {
		t.Fatalf("paused timings published as current or lost: %+v", paused)
	}
	if paused.LastSample.AcquireMS == nil {
		t.Fatal("missing historical acquire time")
	}
	*paused.LastSample.AcquireMS = 99
	resume := now.Add(2 * time.Minute)
	m.Observe(resume, FrameMetricSample{FrameRateContext: gpu, CaptureAvailable: true})
	warming := m.FrameRates(resume, true)
	if warming.State != "warming-up" || warming.LastSample == nil {
		t.Fatalf("resume lost the qualified sample: %+v", warming)
	}
	// Verify both exported JSON shapes, including absence of a GPU FPS cap.
	for _, sample := range []any{live, warming.LastSample} {
		data, err := json.Marshal(sample)
		if err != nil {
			t.Fatal(err)
		}
		var fields map[string]any
		if err := json.Unmarshal(data, &fields); err != nil {
			t.Fatal(err)
		}
		if fields["backend"] != "full-gpu" || fields["refresh_hz"] != 144.0 || fields["pacing"] != "vsync" ||
			fields["cpu_cap_fps"] != nil || fields["acquire_ms"] != 4.5 || fields["release_ms"] != 0.0 || fields["swap_ms"] != 10.0 {
			t.Fatalf("incorrect measured context or stage times: %s", data)
		}
	}
}

func TestFrameRatesAutomaticModeChangesResetBothWindows(t *testing.T) {
	start := time.Unix(1000, 0)
	gpu := frameRateContext(true, false, true, 144)
	cpu := frameRateContext(true, true, true, 144)
	if cpu.Backend != "full-compatibility" || cpu.RefreshHz != 144 || cpu.Pacing != "timer" {
		t.Fatalf("incorrect CPU context: %+v", cpu)
	}
	data, err := json.Marshal(cpu)
	if err != nil || bytes.Contains(data, []byte("cpu_cap_fps")) {
		t.Fatalf("unexpected CPU cap or invalid context: %s (%v)", data, err)
	}
	for _, next := range []FrameRateContext{
		cpu, frameRateContext(true, false, false, 144), frameRateContext(true, false, true, 60),
	} {
		m := NewFrameMetrics(start)
		now := start.Add(FrameMetricWarmup)
		for i := 0; i <= 60; i++ {
			now = now.Add(time.Second/60 + 1)
			m.Observe(now, FrameMetricSample{
				FrameRateContext: gpu, CaptureAvailable: true, Presented: true, CaptureFresh: true, SwapMS: 77,
			})
		}
		if m.Snapshot().Frames == 0 || m.FrameRates(now, false).LastSample == nil {
			t.Fatal("GPU run did not qualify")
		}
		now = now.Add(time.Millisecond)
		sample := FrameMetricSample{FrameRateContext: next, CaptureAvailable: true, Presented: true, SwapMS: 2}
		m.Observe(now, sample)
		if s := m.FrameRates(now, true); s.State != "warming-up" || s.LastSample != nil || s.FrameRateContext != next {
			t.Fatalf("mixed short windows: %+v", s)
		}
		m.Observe(now.Add(FrameMetricWarmup-time.Nanosecond), sample)
		if s := m.Snapshot(); s.Frames != 0 || s.FrameRateContext != next {
			t.Fatalf("mixed percentile windows: %+v", s)
		}
		m.Observe(now.Add(FrameMetricWarmup), sample)
		if s := m.Snapshot(); s.Frames != 1 || s.Swap.Count != 1 || *s.Swap.Max != 2 {
			t.Fatalf("warmup did not restart on mode change: %+v", s)
		}
	}
}

func TestFrameRatesLightweightOmitsCaptureTimes(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	ctx := frameRateContext(false, true, true, 0)
	now := start.Add(FrameMetricWarmup)
	for i := 0; i <= 4; i++ {
		now = now.Add(500 * time.Millisecond)
		m.Observe(now, FrameMetricSample{
			FrameRateContext: ctx, Presented: true, AcquireMS: 3, ReleaseMS: 4, SwapMS: 0,
		})
	}
	s := m.FrameRates(now, true)
	if s.Backend != "lightweight" || s.RefreshHz != 0 || s.Pacing != "timer" ||
		s.AcquireMS != nil || s.ReleaseMS != nil || s.SwapMS == nil || *s.SwapMS != 0 {
		t.Fatalf("unexpected Lightweight measurement: %+v", s)
	}
	if summary := m.Snapshot(); summary.Acquire.Count != 0 || summary.Release.Count != 0 || summary.Swap.Count != 5 {
		t.Fatalf("Lightweight included unavailable capture stages: %+v", summary)
	}
}

func TestFrameRatesQualifiedPauseObserveAllocations(t *testing.T) {
	now := time.Unix(1000, 0)
	m := NewFrameMetrics(now)
	sample := FrameMetricSample{FrameRateContext: frameRateContext(true, false, false, 60), CaptureAvailable: true, CaptureFresh: true, SwapMS: 1}
	if n := testing.AllocsPerRun(20, func() {
		for i := 0; i <= 4; i++ {
			now = now.Add(500 * time.Millisecond)
			sample.Presented = i > 0
			m.Observe(now, sample)
		}
	}); n != 0 {
		t.Fatalf("retaining stage means allocated %v objects", n)
	}
	if !m.rates.lastSample.qualified || m.rates.lastSample.freshP95 != 500*time.Millisecond {
		t.Fatal("test never retained a qualified interval")
	}
}

func TestFrameRatesFreshIntervalsIgnoreRepeatsAndPreservePause(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	sample := FrameMetricSample{FrameRateContext: frameRateContext(true, false, false, 60), CaptureAvailable: true}
	// Nineteen 50ms gaps and one 250ms gap. The overlay still swaps every
	// 10ms throughout that stall, which a present-only metric would hide.
	now := start
	for i := 0; i <= 120; i++ {
		now = start.Add(time.Duration(i) * 10 * time.Millisecond)
		sample.Presented = i > 0
		sample.CaptureFresh = i%5 == 0 && (i <= 95 || i == 120)
		m.Observe(now, sample)
	}
	live := m.FrameRates(now, true)
	requireFPS(t, live.PresentFPS, 100)
	check := func(gaps FreshIntervals) {
		t.Helper()
		if gaps.FreshIntervalP95MS == nil || *gaps.FreshIntervalP95MS != 50 ||
			gaps.FreshIntervalMaxMS == nil || *gaps.FreshIntervalMaxMS != 250 {
			t.Fatalf("fresh gaps do not match presentation times: %+v", gaps)
		}
	}
	check(live.FreshIntervals)
	*live.FreshIntervalMaxMS = 0
	check(live.LastSample.FreshIntervals)
	paused := m.FrameRates(now.Add(time.Minute), false)
	if paused.FreshIntervals != (FreshIntervals{}) || paused.LastSample == nil {
		t.Fatal("stale gap estimate presented as live or lost from history")
	}
	check(paused.LastSample.FreshIntervals)
	now = now.Add(time.Minute)
	sample.Presented = false
	for i := 0; i <= 4; i++ {
		m.Observe(now, sample)
		s := m.FrameRates(now, true)
		if i < 4 {
			if s.FreshIntervals != (FreshIntervals{}) {
				t.Fatal("pause or preceding gaps leaked into the next window")
			}
			if i == 0 {
				check(s.LastSample.FreshIntervals)
			}
		} else if s.FreshIntervalMaxMS == nil || *s.FreshIntervalMaxMS != 250 {
			t.Fatal("four new complete gaps did not qualify")
		}
		now = now.Add(250 * time.Millisecond)
		sample.Presented = true
	}
	sample.FrameRateContext = frameRateContext(true, true, true, 60)
	m.Observe(now, sample)
	if s := m.FrameRates(now, true); s.LastSample != nil || s.FreshIntervals != (FreshIntervals{}) {
		t.Fatal("GPU intervals leaked into CPU mode")
	}
}

func TestFrameRatesFreshIntervalsNeedBothEndpointsInWindow(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	now := recordRateFrames(m, start, 21, 10, 5, true)
	s := m.FrameRates(now, true)
	if s.FreshIntervalP95MS == nil || *s.FreshIntervalP95MS != 500 {
		t.Fatal("interval starting exactly at the two-second cutoff was excluded")
	}
	s = m.FrameRates(now.Add(time.Millisecond), true)
	if s.State != "current" || s.FreshIntervals != (FreshIntervals{}) || s.LastSample.FreshIntervalMaxMS == nil {
		t.Fatal("interval crossing the cutoff should only remain in the historical sample")
	}
}

func TestFrameRatesRetainsLastQualifiedSampleWhileSettingsPause(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	now := recordRateFrames(m, start, 61, 30, 3, true)
	// No live snapshot was requested. Opening settings must still preserve the
	// completed measurement instead of requiring a lucky poll before focus loss.
	paused := m.FrameRates(now.Add(10*time.Second), false)
	if paused.State != "stale" || paused.PresentFPS != nil || paused.FreshFrameFPS != nil || paused.LastSample == nil {
		t.Fatalf("pause lost historical measurement or invented a current rate: %+v", paused)
	}
	last := paused.LastSample
	if last.PresentFPS != 30 || last.SampleSeconds != 2 || !last.ObservedAt.Equal(now) {
		t.Fatalf("historical measurement changed during pause: %+v", last)
	}
	requireFPS(t, last.FreshFrameFPS, 10)
	// An isolated first frame after reopening capture starts a new current
	// window, retaining the old one with its original time until it qualifies.
	resume := now.Add(11 * time.Second)
	m.Observe(resume, FrameMetricSample{Presented: false, CaptureAvailable: true, CaptureFresh: true})
	warming := m.FrameRates(resume, true)
	if warming.State != "warming-up" || warming.PresentFPS != nil || warming.LastSample == nil || !warming.LastSample.ObservedAt.Equal(now) {
		t.Fatalf("resume lost historical sample or presented it as current: %+v", warming)
	}
	now = recordRateFrames(m, resume.Add(time.Second/20), 41, 20, 1, true)
	qualified := m.FrameRates(now, true)
	if qualified.LastSample == nil || !qualified.LastSample.ObservedAt.Equal(now) || qualified.LastSample.PresentFPS != 20 {
		t.Fatalf("new qualified interval did not replace the historical one: %+v", qualified)
	}
}

func TestFrameRatesHistoricalSampleRespectsMeasurementBoundaries(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	now := recordRateFrames(m, start, 61, 30, 1, true)
	m.Observe(now.Add(time.Second), FrameMetricSample{CaptureAvailable: true})
	if m.FrameRates(now.Add(time.Second), false).LastSample == nil {
		t.Fatal("pause failed to preserve measurement")
	}
	m.Observe(now.Add(2*time.Second), FrameMetricSample{CaptureAvailable: false})
	if got := m.FrameRates(now.Add(2*time.Second), true); got.LastSample != nil {
		t.Fatalf("Full rates leaked into a Lightweight measurement: %+v", got)
	}
	// The application recreates this collector on source/config/size changes.
	m = NewFrameMetrics(now)
	if m.FrameRates(now, false).LastSample != nil {
		t.Fatal("fresh collector retained another source's rates")
	}
}

func TestFrameRatesHistoricalSampleIsQualifiedAndDetached(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	now := recordRateFrames(m, start, 16, 30, 1, true)
	if got := m.FrameRates(now, false); got.LastSample != nil {
		t.Fatal("half-second warmup stored a historical rate")
	}
	now = recordRateFrames(m, start.Add(time.Second), 61, 30, 1, false)
	got := m.FrameRates(now, false)
	if got.LastSample == nil || got.LastSample.FreshFrameFPS != nil {
		t.Fatalf("Lightweight history must have no capture rate: %+v", got)
	}
	got.LastSample.PresentFPS = 999
	if next := m.FrameRates(now, false); next.LastSample.PresentFPS != 30 {
		t.Fatal("caller mutated measurement storage")
	}
	// The observation path retains a qualified rate at a boundary without
	// allocating; this matters when focus alternates frequently.
	if allocations := testing.AllocsPerRun(20, func() {
		m.rates.observe(now.Add(time.Second), FrameMetricSample{CaptureAvailable: false})
	}); allocations != 0 {
		t.Fatalf("observe allocated %v objects", allocations)
	}
}

func TestCPUReadbackCountsDrainWhileCopyPending(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	c := frameRateContext(true, true, true, 144)
	c.HDRWhite = 2.5
	c.WGCIntervalUS = 1000
	for i := 0; i <= 60; i++ {
		m.Observe(start.Add(time.Duration(i)*time.Second/60), FrameMetricSample{
			FrameRateContext: c, CaptureAvailable: true, CaptureFresh: i%2 == 0,
			Presented: i > 0, DrainDrops: uint32(i % 2),
		})
	}
	now := start.Add(time.Second)
	got := m.FrameRates(now, true)
	requireFPS(t, got.PresentFPS, 60)
	requireFPS(t, got.FreshFrameFPS, 30)
	last := m.FrameRates(now, false).LastSample
	if got.DrainDrops != 30 || got.RefreshHz != 144 || last == nil ||
		last.DrainDrops != 30 || last.RefreshHz != 144 || last.WGCIntervalUS != 1000 ||
		got.HDRWhite != 2.5 || last.HDRWhite != 2.5 {
		t.Fatalf("CPU pending readback: %+v, last=%+v", got, last)
	}
}

func TestWGCReadbackAndDrainCountsFollowShownFrames(t *testing.T) {
	start := time.Unix(1000, 0)
	m := NewFrameMetrics(start)
	c := frameRateContext(true, false, false, 120)
	c.WGCIntervalUS = 1000
	for i := 0; i <= 120; i++ {
		var dropped uint32
		if i%4 == 0 {
			dropped = 1
		}
		m.Observe(start.Add(time.Duration(i)*time.Second/120), FrameMetricSample{
			FrameRateContext: c, CaptureAvailable: true, CaptureFresh: i%4 == 0, Presented: i > 0, DrainDrops: dropped,
		})
	}
	now := start.Add(time.Second)
	got := m.FrameRates(now, true)
	requireFPS(t, got.PresentFPS, 120)
	requireFPS(t, got.FreshFrameFPS, 30)
	if got.DrainDrops != 30 || got.WGCIntervalUS != 1000 {
		t.Fatal(got)
	}
	last := m.FrameRates(now, false).LastSample
	if last == nil || last.DrainDrops != 30 || last.WGCIntervalUS != 1000 {
		t.Fatal(last)
	}
	c.WGCIntervalUS = 0
	c.WGCSystemDefault = true
	m.Observe(now.Add(time.Millisecond*10), FrameMetricSample{FrameRateContext: c, CaptureAvailable: true, CaptureFresh: true, Presented: true})
	after := m.FrameRates(now.Add(time.Millisecond*10), true)
	if after.LastSample != nil || after.DrainDrops != 0 || !after.WGCSystemDefault {
		t.Fatal(after)
	}
}
