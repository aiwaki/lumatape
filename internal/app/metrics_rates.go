package app

import (
	"slices"
	"time"
)

const (
	frameRateWindow     = 2 * time.Second
	frameRateMinimum    = time.Second
	frameRateStaleAfter = time.Second
	minFreshIntervals   = 4
)

// FrameRateContext describes the path that presented the measured frames.
// The requested backend may be automatic, or capture may already be closed.
type FrameRateContext struct {
	HDRWhite         float32 `json:"hdr_scrgb_white,omitempty"`
	WGCIntervalUS    int32   `json:"wgc_interval_us"` // read from the active Full capture
	WGCSystemDefault bool    `json:"wgc_system_default,omitempty"`
	Backend          string  `json:"backend,omitempty"`
	RefreshHz        uint32  `json:"refresh_hz"` // zero when the display mode was unavailable
	Pacing           string  `json:"pacing,omitempty"`
}

func frameRateContext(full, compatibility, timer bool, refreshHz uint32) FrameRateContext {
	c := FrameRateContext{Backend: "lightweight", Pacing: "vsync", RefreshHz: refreshHz}
	if timer {
		c.Pacing = "timer"
	}
	if full && compatibility {
		c.Backend = "full-compatibility"
	} else if full {
		c.Backend = "full-gpu"
	}
	return c
}

// FrameStageMeans are mean wall times for the measured calls over the same
// presentations as FPS. They can include driver waits and must not be added
// to GPU shader time or interpreted as end-to-end latency.
type FrameStageMeans struct {
	AcquireMS *float64 `json:"acquire_ms,omitempty"`
	ReleaseMS *float64 `json:"release_ms,omitempty"`
	SwapMS    *float64 `json:"swap_ms,omitempty"`
}

// FreshIntervals describes gaps between presentations of newly captured
// frames. Both endpoints must be inside the window. Repeats extend the gap.
type FreshIntervals struct {
	// Older WGC frames discarded while draining for the newest one.
	// Other losses before dequeue are unknown.
	DrainDrops         uint64   `json:"drain_drops,omitempty"`
	FreshIntervalP95MS *float64 `json:"fresh_interval_p95_ms,omitempty"`
	FreshIntervalMaxMS *float64 `json:"fresh_interval_max_ms,omitempty"`
}

// FrameRateSummary measures completed presentations and newly captured images
// that were actually presented. Neither rate is the game's internal FPS or the
// monitor's refresh rate. A paused/expired measurement has null rates.
type FrameRateSummary struct {
	FrameRateContext
	FrameStageMeans
	FreshIntervals
	State            string                `json:"state"` // unavailable, warming-up, current, stale
	PresentFPS       *float64              `json:"present_fps"`
	FreshFrameFPS    *float64              `json:"fresh_frame_fps"`
	SampleSeconds    float64               `json:"sample_seconds"`
	ObservedAt       *time.Time            `json:"observed_at"`
	LastFreshFrameAt *time.Time            `json:"last_fresh_frame_at"`
	LastSample       *FrameRateMeasurement `json:"last_sample,omitempty"`
}

// FrameRateMeasurement is explicitly historical. Opening settings pauses the
// overlay, but the last complete measurement can still help diagnose its speed.
// It must not be displayed as the current rate or mixed across config resets.
type FrameRateMeasurement struct {
	FrameRateContext
	FrameStageMeans
	FreshIntervals
	PresentFPS    float64   `json:"present_fps"`
	FreshFrameFPS *float64  `json:"fresh_frame_fps"`
	SampleSeconds float64   `json:"sample_seconds"`
	ObservedAt    time.Time `json:"observed_at"`
}

type stageMean struct {
	sum   float64
	count int
}

func (s *stageMean) add(ms float64) {
	if validMetric(ms) {
		s.sum += ms
		s.count++
	}
}

func (s stageMean) value() *float64 {
	if s.count == 0 {
		return nil
	}
	mean := s.sum / float64(s.count)
	return &mean
}

type frameRateMeasurement struct {
	drainDrops                          uint64
	context                             FrameRateContext
	acquire, release, swap              stageMean
	freshP95, freshMax                  time.Duration
	presentFPS, freshFPS, sampleSeconds float64
	observedAt                          time.Time
	capture, qualified                  bool
}

func (m frameRateMeasurement) intervals() FreshIntervals {
	if m.freshMax == 0 {
		return FreshIntervals{DrainDrops: m.drainDrops}
	}
	p95, largest := float64(m.freshP95)/float64(time.Millisecond), float64(m.freshMax)/float64(time.Millisecond)
	return FreshIntervals{DrainDrops: m.drainDrops, FreshIntervalP95MS: &p95, FreshIntervalMaxMS: &largest}
}

func (m frameRateMeasurement) means() FrameStageMeans {
	return FrameStageMeans{AcquireMS: m.acquire.value(), ReleaseMS: m.release.value(), SwapMS: m.swap.value()}
}

func (m frameRateMeasurement) snapshot() *FrameRateMeasurement {
	if !m.qualified {
		return nil
	}
	s := &FrameRateMeasurement{
		FrameRateContext: m.context, FrameStageMeans: m.means(), FreshIntervals: m.intervals(),
		PresentFPS: m.presentFPS, SampleSeconds: m.sampleSeconds, ObservedAt: m.observedAt,
	}
	if m.capture {
		fresh := m.freshFPS
		s.FreshFrameFPS = &fresh
	}
	return s
}

type frameRateSample struct {
	drainDrops                   uint32
	at                           time.Time
	acquireMS, releaseMS, swapMS float64
	fresh                        bool
}

type frameRates struct {
	context        FrameRateContext
	samples        [FrameMetricCapacity]frameRateSample
	next, count    int
	capture        bool
	lastFreshFrame time.Time
	lastSample     frameRateMeasurement
}

// observe is called only after a successful Swap, excluding explicit PNG
// snapshots. It allocates nothing and signals a mode change to the long window.
func (r *frameRates) observe(now time.Time, sample FrameMetricSample) (changed bool) {
	if r.count > 0 {
		last := r.samples[(r.next+FrameMetricCapacity-1)%FrameMetricCapacity].at
		changed = sample.CaptureAvailable != r.capture || sample.FrameRateContext != r.context
		if !sample.Presented || changed || !now.After(last) || now.Sub(last) >= frameRateStaleAfter {
			if changed {
				r.lastSample = frameRateMeasurement{}
			} else if measurement := r.measure(last); measurement.qualified {
				r.lastSample = measurement
			}
			r.next, r.count, r.lastFreshFrame = 0, 0, time.Time{}
		}
	}
	r.context = sample.FrameRateContext
	r.capture = sample.CaptureAvailable
	fresh := r.capture && sample.CaptureFresh
	r.samples[r.next] = frameRateSample{
		at: now, fresh: fresh, drainDrops: sample.DrainDrops,
		acquireMS: sample.AcquireMS, releaseMS: sample.ReleaseMS, swapMS: sample.SwapMS,
	}
	r.next = (r.next + 1) % FrameMetricCapacity
	r.count = min(r.count+1, FrameMetricCapacity)
	if fresh {
		r.lastFreshFrame = now
	}
	return changed
}

// FrameRates summarizes the short recent window on request. During a pause
// only the separate timestamped LastSample contains a qualified measurement.
func (m *FrameMetrics) FrameRates(now time.Time, presenting bool) FrameRateSummary {
	result := FrameRateSummary{State: "unavailable"}
	if m == nil || m.rates.count == 0 {
		return result
	}
	r := &m.rates
	last := r.samples[(r.next+FrameMetricCapacity-1)%FrameMetricCapacity].at
	previous := r.lastSample
	latest := r.measure(last)
	if latest.qualified {
		previous = latest
	}
	result.LastSample = previous.snapshot()
	result.ObservedAt = &last
	if !r.lastFreshFrame.IsZero() {
		fresh := r.lastFreshFrame
		result.LastFreshFrameAt = &fresh
	}
	if !presenting || now.Before(last) || now.Sub(last) >= frameRateStaleAfter {
		result.State = "stale"
		return result
	}
	measurement := latest
	if !now.Equal(last) {
		measurement = r.measure(now)
	}
	result.FrameRateContext = r.context
	result.State = "warming-up"
	result.SampleSeconds = measurement.sampleSeconds
	if !measurement.qualified {
		return result
	}
	result.State = "current"
	result.FrameStageMeans = measurement.means()
	result.FreshIntervals = measurement.intervals()
	result.PresentFPS = &measurement.presentFPS
	if r.capture {
		result.FreshFrameFPS = &measurement.freshFPS
	}
	return result
}

// measure uses value storage so an observation-boundary reset can retain the
// previous qualified interval without allocating on the rendering thread.
func (r *frameRates) measure(now time.Time) frameRateMeasurement {
	result := frameRateMeasurement{observedAt: now, capture: r.capture, context: r.context}
	first := (r.next - r.count + FrameMetricCapacity) % FrameMetricCapacity
	cutoff := now.Add(-frameRateWindow)
	var start, lastFresh time.Time
	var gaps [FrameMetricCapacity]time.Duration
	gapCount := 0
	presented, fresh := 0, 0
	for n := 0; n < r.count; n++ {
		sample := r.samples[(first+n)%FrameMetricCapacity]
		if sample.at.Before(cutoff) {
			continue
		}
		if sample.fresh {
			if !lastFresh.IsZero() {
				gaps[gapCount] = sample.at.Sub(lastFresh)
				gapCount++
			}
			lastFresh = sample.at
		}
		if start.IsZero() {
			// The first sample starts the observation interval. Counting its
			// presentation would inflate FPS by one frame per sample window.
			start = sample.at
			continue
		}
		presented++
		if r.capture {
			result.acquire.add(sample.acquireMS)
			result.release.add(sample.releaseMS)
			// A CPU readback can start after draining older frames and still
			// present a repeat while the latest copy is in flight.
			result.drainDrops += uint64(sample.drainDrops)
		}
		result.swap.add(sample.swapMS)
		if sample.fresh {
			fresh++
		}
	}
	if start.IsZero() {
		return result
	}
	elapsed := now.Sub(start)
	result.sampleSeconds = elapsed.Seconds()
	if elapsed < frameRateMinimum || presented == 0 {
		return result
	}
	result.qualified = true
	if gapCount >= minFreshIntervals {
		// Nearest rank over complete gaps only, at readout or pause boundary.
		slices.Sort(gaps[:gapCount])
		result.freshP95 = gaps[(gapCount*95+99)/100-1]
		result.freshMax = gaps[gapCount-1]
	}
	result.presentFPS = float64(presented) / elapsed.Seconds()
	result.freshFPS = float64(fresh) / elapsed.Seconds()
	return result
}
