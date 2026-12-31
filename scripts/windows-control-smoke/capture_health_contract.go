package main

import (
	"errors"
	"fmt"
	"math"
	"sort"
	"time"
)

type captureOptions struct {
	FullscreenResume bool   `json:"fullscreen_resume,omitempty"`
	Transfer         string `json:"transfer"`
	GPUPacing        string `json:"gpu_pacing,omitempty"`
}

func captureHealthOptions(testCase, transfer, pacing string) (captureOptions, error) {
	if testCase != "capture-health" {
		if transfer != "" || pacing != "" {
			return captureOptions{}, errors.New("--transfer and --gpu-pacing require --case capture-health")
		}
		return captureOptions{}, nil
	}
	if transfer == "" {
		transfer = "compatibility"
	}
	if transfer != "gpu" && transfer != "compatibility" {
		return captureOptions{}, errors.New("--transfer must be gpu or compatibility")
	}
	if pacing != "" && (pacing != "timer" || transfer != "gpu") {
		return captureOptions{}, errors.New("--gpu-pacing timer requires --transfer gpu")
	}
	return captureOptions{Transfer: transfer, GPUPacing: pacing}, nil
}

func (o captureOptions) engineArgs() []string {
	if o.GPUPacing == "" {
		return nil
	}
	return []string{"--gpu-pacing", o.GPUPacing}
}

type captureContext struct {
	HDRWhite         float32 `json:"hdr_scrgb_white,omitempty"`
	WGCIntervalUS    int32   `json:"wgc_interval_us"`
	WGCSystemDefault bool    `json:"wgc_system_default,omitempty"`
	Backend          string  `json:"backend"`
	Pacing           string  `json:"pacing"`
	RefreshHz        uint32  `json:"refresh_hz"`
	CPUCapFPS        uint32  `json:"cpu_cap_fps,omitempty"` // Reject older engines with a fixed CPU cap.
}

type captureRates struct {
	DrainDrops uint64 `json:"drain_drops,omitempty"`
	captureContext
	State              string     `json:"state"`
	PresentFPS         *float64   `json:"present_fps"`
	FreshFrameFPS      *float64   `json:"fresh_frame_fps"`
	AcquireMS          *float64   `json:"acquire_ms,omitempty"`
	ReleaseMS          *float64   `json:"release_ms,omitempty"`
	SwapMS             *float64   `json:"swap_ms,omitempty"`
	FreshIntervalP95MS *float64   `json:"fresh_interval_p95_ms,omitempty"`
	FreshIntervalMaxMS *float64   `json:"fresh_interval_max_ms,omitempty"`
	SampleSeconds      float64    `json:"sample_seconds"`
	ObservedAt         *time.Time `json:"observed_at"`
	LastFreshFrameAt   *time.Time `json:"last_fresh_frame_at"`
}

func (o captureOptions) verifyMeasurement(backend string, metrics captureContext, rates captureRates, now time.Time) error {
	if err := verifyCaptureRates(rates, now); err != nil {
		return err
	}
	if o.Transfer == "compatibility" && rates.Pacing != "timer" {
		return fmt.Errorf("CPU transfer requires timer pacing, got %q", rates.Pacing)
	}
	if backend != "full-"+o.Transfer || rates.Backend != backend || rates.CPUCapFPS != 0 || metrics != rates.captureContext {
		return fmt.Errorf("requested %s, runtime=%q, metrics=%+v, measured=%+v", o.Transfer, backend, metrics, rates.captureContext)
	}
	if rates.Pacing != "timer" && rates.Pacing != "vsync" || o.GPUPacing != "" && rates.Pacing != o.GPUPacing {
		return fmt.Errorf("unexpected pacing %q for %+v", rates.Pacing, o)
	}
	for name, value := range map[string]*float64{"acquire_ms": rates.AcquireMS, "release_ms": rates.ReleaseMS, "swap_ms": rates.SwapMS} {
		if value == nil || *value < 0 || math.IsNaN(*value) || math.IsInf(*value, 0) {
			return fmt.Errorf("missing or invalid %s", name)
		}
	}
	return nil
}

type captureInterval struct {
	name     string
	animate  bool
	duration time.Duration
}

var captureIntervals = []captureInterval{
	{"animated", true, 15 * time.Second},
	{"static", false, 6 * time.Second},
	{"resumed", true, 6 * time.Second},
}

// Exclude a trailing FPS window that still includes the preceding phase.
// This also prevents a positive pre-pause rate from qualifying the resume.
func withinCaptureInterval(r captureRates, start time.Time) bool {
	return r.ObservedAt != nil && r.ObservedAt.Sub(start).Seconds() >= r.SampleSeconds
}

func summarizeCapture(interval captureInterval, start, end time.Time, paintsBefore, paintsAfter uint64, samples []captureRates) (map[string]any, error) {
	if len(samples) == 0 || !end.After(start) || paintsBefore == 0 || paintsAfter < paintsBefore {
		return nil, fmt.Errorf("%s: incomplete timing or testcard paint counter", interval.name)
	}
	var presentations, fresh, acquire, release, swap []float64
	var freshP95 []float64
	var freshMax float64
	idleSeen, positiveFresh := false, false
	for _, sample := range samples {
		if sample.captureContext != samples[0].captureContext {
			return nil, fmt.Errorf("%s: capture backend or pacing changed during measurement", interval.name)
		}
		if !withinCaptureInterval(sample, start) {
			continue
		}
		if sample.PresentFPS == nil || sample.FreshFrameFPS == nil || sample.AcquireMS == nil || sample.ReleaseMS == nil || sample.SwapMS == nil {
			return nil, fmt.Errorf("%s: incomplete timing sample", interval.name)
		}
		presentations = append(presentations, *sample.PresentFPS)
		fresh = append(fresh, *sample.FreshFrameFPS)
		acquire = append(acquire, *sample.AcquireMS)
		release = append(release, *sample.ReleaseMS)
		swap = append(swap, *sample.SwapMS)
		if sample.FreshIntervalP95MS != nil || sample.FreshIntervalMaxMS != nil {
			if sample.FreshIntervalP95MS == nil || sample.FreshIntervalMaxMS == nil ||
				!(*sample.FreshIntervalP95MS > 0 && *sample.FreshIntervalP95MS <= *sample.FreshIntervalMaxMS && *sample.FreshIntervalMaxMS <= 2000) {
				return nil, fmt.Errorf("%s: invalid fresh-frame intervals", interval.name)
			}
			freshP95 = append(freshP95, *sample.FreshIntervalP95MS)
			freshMax = max(freshMax, *sample.FreshIntervalMaxMS)
		}
		if sample.LastFreshFrameAt != nil && sample.LastFreshFrameAt.After(start) && *sample.FreshFrameFPS > 0 {
			positiveFresh = true
		}
		idleSeen = idleSeen || captureIdleReuseObserved(sample, *sample.ObservedAt)
	}
	if len(presentations) == 0 {
		return nil, fmt.Errorf("%s: no complete measurement window", interval.name)
	}
	if interval.animate && (paintsAfter == paintsBefore || !positiveFresh) {
		return nil, fmt.Errorf("%s: no new testcard paints or fresh captures", interval.name)
	}
	median := func(values []float64) float64 {
		sort.Float64s(values)
		return (values[(len(values)-1)/2] + values[len(values)/2]) / 2
	}
	seconds := end.Sub(start).Seconds()
	result := map[string]any{
		"seconds": seconds, "samples": len(samples), "complete_windows": len(presentations),
		"testcard_paints_per_second": float64(paintsAfter-paintsBefore) / seconds,
		"median_present_fps":         median(presentations), "median_fresh_frame_fps": median(fresh),
		"median_acquire_ms": median(acquire), "median_release_ms": median(release), "median_swap_ms": median(swap),
		"idle_reuse_exercised": idleSeen, "nonactive_transitions": 0,
		"context": samples[len(samples)-1].captureContext,
	}
	if len(freshP95) > 0 {
		result["median_fresh_interval_p95_ms"] = median(freshP95)
		result["fresh_interval_max_ms"] = freshMax
	}
	return result, nil
}

// A static source may still produce identical WGC frames on some Windows
// versions. Zero fresh FPS is evidence, never a cross-version prerequisite.
func verifyCaptureRates(r captureRates, now time.Time) error {
	if r.State != "current" || r.PresentFPS == nil || r.FreshFrameFPS == nil || r.ObservedAt == nil {
		return errors.New("no current, independently measured presentation and fresh-frame rates")
	}
	present, fresh := *r.PresentFPS, *r.FreshFrameFPS
	if math.IsNaN(present) || math.IsNaN(fresh) || math.IsInf(present, 0) || math.IsInf(fresh, 0) || present <= 0 || fresh < 0 || fresh > present+0.001 || !(r.SampleSeconds >= 1 && r.SampleSeconds <= 2) {
		return fmt.Errorf("invalid measured rates: %+v", r)
	}
	if age := now.Sub(*r.ObservedAt); age < 0 || age >= time.Second {
		return fmt.Errorf("rate sample is not current: age=%s", age)
	}
	return nil
}

func captureIdleReuseObserved(r captureRates, now time.Time) bool {
	return verifyCaptureRates(r, now) == nil && r.LastFreshFrameAt != nil && now.Sub(*r.LastFreshFrameAt) > 500*time.Millisecond
}
