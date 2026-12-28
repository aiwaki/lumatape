package main

import (
	"encoding/json"
	"math"
	"slices"
	"testing"
	"time"
)

func TestCaptureHealthOptionsRequireExplicitGPUExperiment(t *testing.T) {
	for _, tc := range []struct {
		testCase, transfer, pacing, expected string
		args                                 []string
	}{
		{"lifecycle", "", "", "", nil},
		{"capture-health", "", "", "compatibility", nil},
		{"capture-health", "compatibility", "", "compatibility", nil},
		{"capture-health", "gpu", "", "gpu", nil},
		{"capture-health", "gpu", "timer", "gpu", []string{"--gpu-pacing", "timer"}},
	} {
		o, err := captureHealthOptions(tc.testCase, tc.transfer, tc.pacing)
		if err != nil || o.Transfer != tc.expected || !slices.Equal(o.engineArgs(), tc.args) {
			t.Fatalf("%+v => %+v %v %v", tc, o, o.engineArgs(), err)
		}
	}
	for _, args := range [][3]string{
		{"presets", "gpu", ""}, {"input", "", "timer"}, {"capture-health", "auto", ""},
		{"capture-health", "compatibility", "timer"}, {"capture-health", "", "timer"}, {"capture-health", "gpu", "unknown"},
	} {
		if _, err := captureHealthOptions(args[0], args[1], args[2]); err == nil {
			t.Fatalf("unsupported experiment accepted: %v", args)
		}
	}
}

func TestCaptureHealthVerifiesMeasuredBackendAndTiming(t *testing.T) {
	var r captureRates
	err := json.Unmarshal([]byte(`{
		"state":"current","backend":"full-gpu","refresh_hz":144,"pacing":"vsync",
		"present_fps":10,"fresh_frame_fps":8,"sample_seconds":2,
		"acquire_ms":1.5,"release_ms":0,"swap_ms":85,"observed_at":"2026-10-11T12:00:00Z"
	}`), &r)
	if err != nil || r.ObservedAt == nil || r.RefreshHz != 144 {
		t.Fatal("could not read measurement JSON", err)
	}
	now := *r.ObservedAt
	gpu := captureOptions{Transfer: "gpu"}
	context := r.captureContext
	if err := gpu.verifyMeasurement("full-gpu", context, r, now); err != nil {
		t.Fatalf("low FPS and zero release time must be reportable: %v", err)
	}
	cpu := captureOptions{Transfer: "compatibility"}
	compat := r
	compat.Backend, compat.Pacing = "full-compatibility", "timer"
	compat.WGCIntervalUS = 1000
	if err := cpu.verifyMeasurement(compat.Backend, compat.captureContext, compat, now); err != nil {
		t.Fatalf("valid compatibility capture rejected: %v", err)
	}
	if gpu.verifyMeasurement(compat.Backend, compat.captureContext, compat, now) == nil ||
		gpu.verifyMeasurement(compat.Backend, context, r, now) == nil ||
		gpu.verifyMeasurement("full-gpu", compat.captureContext, r, now) == nil {
		t.Fatal("GPU run accepted a CPU fallback or mismatched runtime")
	}
	gpu.GPUPacing = "timer"
	if gpu.verifyMeasurement("full-gpu", context, r, now) == nil {
		t.Fatal("forced timer experiment accepted vsync")
	}
	for name, change := range map[string]func(*captureRates){
		"CPU cap on GPU": func(r *captureRates) { r.CPUCapFPS = 30 },
		"empty pacing":   func(r *captureRates) { r.Pacing = "" },
		"no acquire":     func(r *captureRates) { r.AcquireMS = nil },
		"bad release":    func(r *captureRates) { v := -1.0; r.ReleaseMS = &v },
		"bad swap":       func(r *captureRates) { v := math.Inf(1); r.SwapMS = &v },
	} {
		t.Run(name, func(t *testing.T) {
			bad := r
			change(&bad)
			o := captureOptions{Transfer: "gpu"}
			if o.verifyMeasurement("full-gpu", bad.captureContext, bad, now) == nil {
				t.Fatal("invalid measurement accepted")
			}
		})
	}
	for _, cap := range []uint32{30, 60, 120} {
		compat.CPUCapFPS = cap
		if cpu.verifyMeasurement(compat.Backend, compat.captureContext, compat, now) == nil {
			t.Fatalf("accepted incorrect CPU cap %d", cap)
		}
	}
	compat.CPUCapFPS, compat.Pacing = 0, "vsync"
	if cpu.verifyMeasurement(compat.Backend, compat.captureContext, compat, now) == nil {
		t.Fatal("CPU mode accepted unexpected VSync pacing")
	}
}

func TestCaptureHealthResumeRequiresNewPaintsAndFreshFrames(t *testing.T) {
	if len(captureIntervals) != 3 || !captureIntervals[0].animate || captureIntervals[1].animate ||
		!captureIntervals[2].animate || captureIntervals[2].duration < 5*time.Second {
		t.Fatal("expected animated → static → at least five seconds of animation")
	}
	start := time.Unix(1000, 0)
	makeSample := func(offset time.Duration, fps float64) captureRates {
		at := start.Add(offset)
		stage := 0.125
		return captureRates{
			State: "current", SampleSeconds: 2, ObservedAt: &at, LastFreshFrameAt: &at,
			PresentFPS: &fps, FreshFrameFPS: &fps, AcquireMS: &stage, ReleaseMS: &stage, SwapMS: &stage,
		}
	}
	resumed := captureIntervals[2]
	end := start.Add(6 * time.Second)
	old := makeSample(time.Second, 60)
	live := makeSample(3*time.Second, 5)
	p95, largest := 175.0, 325.0
	live.FreshIntervalP95MS, live.FreshIntervalMaxMS = &p95, &largest
	idle := makeSample(5*time.Second, 6)
	stale := start.Add(-3 * time.Second)
	zero := 0.0
	idle.FreshFrameFPS, idle.LastFreshFrameAt = &zero, &stale
	summary, err := summarizeCapture(resumed, start, end, 100, 460, []captureRates{old, live, idle})
	if err != nil || summary["median_fresh_interval_p95_ms"] != 175.0 || summary["fresh_interval_max_ms"] != 325.0 ||
		summary["testcard_paints_per_second"] != 60.0 || summary["median_present_fps"] != 5.5 ||
		summary["median_fresh_frame_fps"] != 2.5 || summary["median_release_ms"] != 0.125 || summary["complete_windows"] != 2 {
		t.Fatalf("incorrect source rate, median or window filtering: %+v %v", summary, err)
	}
	if _, err = summarizeCapture(captureIntervals[1], start, end, 100, 100, []captureRates{idle}); err != nil {
		t.Fatal("static window must allow no paints", err)
	}
	for _, tc := range []struct {
		paints  uint64
		samples []captureRates
	}{
		{100, []captureRates{live}}, {99, []captureRates{live}},
		{200, []captureRates{old, idle}}, {200, []captureRates{old}}, {200, nil},
	} {
		if _, err := summarizeCapture(resumed, start, end, 100, tc.paints, tc.samples); err == nil {
			t.Fatalf("invalid resume accepted: %+v", tc)
		}
	}
}

func TestCaptureHealthRatesDistinguishIdleFromUnavailable(t *testing.T) {
	now := time.Date(2026, 10, 11, 12, 0, 0, 0, time.UTC)
	freshAt := now.Add(-2 * time.Second)
	present, fresh := 30.0, 0.0
	r := captureRates{State: "current", PresentFPS: &present, FreshFrameFPS: &fresh, SampleSeconds: 2, ObservedAt: &now, LastFreshFrameAt: &freshAt}
	if err := verifyCaptureRates(r, now); err != nil || !captureIdleReuseObserved(r, now) {
		t.Fatalf("valid presentation of idle source rejected: %+v %v", r, err)
	}
	fresh = 10 // WGC can emit duplicate pictures; valid but not evidence of idle reuse.
	r.LastFreshFrameAt = &now
	if err := verifyCaptureRates(r, now); err != nil || captureIdleReuseObserved(r, now) {
		t.Fatalf("valid repeated WGC output misclassified: %v", err)
	}
	for name, change := range map[string]func(*captureRates){
		"paused":       func(r *captureRates) { r.State = "stale" },
		"null capture": func(r *captureRates) { r.FreshFrameFPS = nil },
		"null present": func(r *captureRates) { r.PresentFPS = nil },
		"old":          func(r *captureRates) { r.ObservedAt = &freshAt },
		"warming":      func(r *captureRates) { r.SampleSeconds = 0.5 },
		"inverted":     func(r *captureRates) { x := 31.0; r.FreshFrameFPS = &x },
		"nan":          func(r *captureRates) { x := math.NaN(); r.PresentFPS = &x },
	} {
		t.Run(name, func(t *testing.T) {
			bad := r
			change(&bad)
			if verifyCaptureRates(bad, now) == nil || captureIdleReuseObserved(bad, now) {
				t.Fatal("invalid sample accepted")
			}
		})
	}
}
