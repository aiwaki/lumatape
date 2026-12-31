package main

import (
	"math"
	"testing"
)

func intensity(value float64) *float64 { return &value }

func TestInputEvidenceRequiresReceiptAndActualState(t *testing.T) {
	good := inputObservation{Registered: true, SurfaceVisible: true, EffectActive: true, ConfigEnabled: true, RuntimeEnabled: true, FormatRequested: true, FormatActive: true, Toggle: 2, Emergency: 0, Sequence: 0, Backend: "full-compatibility", Phase: "active", EffectiveIntensity: intensity(1)}
	if err := verifyInputObservation(good, 2, 0, 0, true, true); err != nil {
		t.Fatal(err)
	}
	for _, mutate := range []func(*inputObservation){
		func(s *inputObservation) { s.Toggle = 1 },              // keys sent but never delivered
		func(s *inputObservation) { s.Toggle = 3 },              // duplicate delivery
		func(s *inputObservation) { s.Backend = "none" },        // configured but hidden
		func(s *inputObservation) { s.Backend = "lightweight" }, // silent fallback
		func(s *inputObservation) { s.RuntimeEnabled = false },
		func(s *inputObservation) { s.FormatActive = false },
		func(s *inputObservation) { s.Registered = false },
		func(s *inputObservation) { s.Sequence = 1 }, // out-of-band emergency
		func(s *inputObservation) { s.Phase = "bypass" },
		func(s *inputObservation) { s.EffectiveIntensity = intensity(0) },
		func(s *inputObservation) { s.EffectiveIntensity = nil },
	} {
		bad := good
		mutate(&bad)
		if verifyInputObservation(bad, 2, 0, 0, true, true) == nil {
			t.Fatalf("accepted insufficient input evidence: %+v", bad)
		}
	}
}

func TestPhysicalEmergencyRequiresReceiptSequenceAndRestoration(t *testing.T) {
	good := inputObservation{Registered: true, Toggle: 2, Emergency: 1, Sequence: 1, Phase: "disabled", EffectiveIntensity: intensity(0)}
	if err := verifyInputObservation(good, 2, 1, 1, false, false); err != nil {
		t.Fatal(err)
	}
	for _, mutate := range []func(*inputObservation){
		func(s *inputObservation) { s.Emergency = 0 },
		func(s *inputObservation) { s.Sequence = 0 },
		func(s *inputObservation) { s.ConfigEnabled = true },
		func(s *inputObservation) { s.FormatRequested = true },
		func(s *inputObservation) { s.FormatActive = true },
		func(s *inputObservation) { s.RecoveryPending = true },
		func(s *inputObservation) { s.Backend = "full-compatibility" },
		func(s *inputObservation) { s.Phase = "bypass" },
		func(s *inputObservation) { s.EffectiveIntensity = intensity(1) },
	} {
		bad := good
		mutate(&bad)
		if verifyInputObservation(bad, 2, 1, 1, false, false) == nil {
			t.Fatalf("accepted incomplete physical emergency: %+v", bad)
		}
	}
}

func TestFilterOffKeepsWindowFormatWithoutRendering(t *testing.T) {
	good := inputObservation{Registered: true, Toggle: 1, FormatRequested: true, FormatActive: true,
		Backend: "", Phase: "disabled", EffectiveIntensity: intensity(0)}
	if err := verifyInputObservation(good, 1, 0, 0, false, true); err != nil {
		t.Fatal(err)
	}
	for _, mutate := range []func(*inputObservation){
		func(s *inputObservation) { s.ConfigEnabled = true },
		func(s *inputObservation) { s.RuntimeEnabled = true },
		func(s *inputObservation) { s.Toggle = 0 },
		func(s *inputObservation) { s.Toggle = 2 },
		func(s *inputObservation) { s.FormatRequested = false },
		func(s *inputObservation) { s.FormatActive = false },
		func(s *inputObservation) { s.Backend = "full-compatibility" },
		func(s *inputObservation) { s.EffectActive = true },
		func(s *inputObservation) { s.SurfaceVisible = true },
		func(s *inputObservation) { s.Backend = "lightweight" },
		func(s *inputObservation) { s.Phase = "active" },
		func(s *inputObservation) { s.Phase = "ready" },
		func(s *inputObservation) { s.EffectiveIntensity = intensity(.01) },
		func(s *inputObservation) { s.EffectiveIntensity = intensity(math.NaN()) },
		func(s *inputObservation) { s.EffectiveIntensity = nil },
	} {
		bad := good
		mutate(&bad)
		if verifyInputObservation(bad, 1, 0, 0, false, true) == nil {
			t.Fatalf("accepted incomplete filter-off evidence: %+v", bad)
		}
	}
}

func TestNewDesktopWaitsForDirectHostBeforeOptIn(t *testing.T) {
	cfg := idleProfile("input")
	cfg["auto_window"], cfg["preset"] = true, "VHS Tape"
	ok := inputObservation{Registered: true, Phase: "waiting-source"}
	if err := verifyDirectWaiting(cfg, ok, false); err != nil {
		t.Fatal(err)
	}
	if verifyDirectWaiting(cfg, ok, true) == nil {
		t.Fatal("unexpected automatic source accepted")
	}
	for _, mutate := range []func(*inputObservation){
		func(s *inputObservation) { s.Backend = "full-gpu" },
		func(s *inputObservation) { s.EffectActive = true },
		func(s *inputObservation) { s.RuntimeEnabled = true },
		func(s *inputObservation) { s.SurfaceVisible = true },
		func(s *inputObservation) { s.Phase = "disabled" },
		func(s *inputObservation) { s.RecoveryPending = true },
		func(s *inputObservation) { s.Registered = false },
	} {
		bad := ok
		mutate(&bad)
		if verifyDirectWaiting(cfg, bad, false) == nil {
			t.Fatalf("bad startup accepted: %+v", bad)
		}
	}
	cfg["capture"] = captureChoice("auto")
	if verifyDirectWaiting(cfg, ok, false) == nil {
		t.Fatal("WGC accepted as default")
	}
}

func TestPresetsRequireConsistentLiveWGCBackend(t *testing.T) {
	available := capabilityStatus{State: "available"}
	noGPU := capabilityStatus{State: "unavailable", Code: "gpu_interop_unavailable"}
	unknown := capabilityStatus{State: "unknown"}
	for _, tc := range []struct {
		backend          string
		gpu, cpu         capabilityStatus
		parallels, valid bool
	}{
		{"full-gpu", available, unknown, false, true},
		{"full-compatibility", noGPU, available, false, true},
		{"full-compatibility", noGPU, available, true, true},
		{"full-compatibility", capabilityStatus{State: "failed", Code: "hdr_gpu_interop_unavailable"}, available, false, true},
		{"full-gpu", available, unknown, true, false},
		{"full-gpu", noGPU, available, false, false},
		{"full-compatibility", unknown, available, false, false},
		{"full-compatibility", noGPU, unknown, true, false},
		{"lightweight", available, available, false, false},
		{"d3d11", available, available, false, false},
		{"", available, available, false, false},
	} {
		got := inputObservation{Backend: tc.backend}
		if err := verifyPresetBackend(got, tc.gpu, tc.cpu, tc.parallels); (err == nil) != tc.valid {
			t.Fatalf("%+v: %v", tc, err)
		}
	}
	got := inputObservation{Registered: true, Phase: "active", ConfigEnabled: true, RuntimeEnabled: true, SurfaceVisible: true, EffectActive: true, EffectiveIntensity: intensity(1), Backend: "full-gpu"}
	if err := verifyPresentation(got, 0, 0, 0, true, false, "full-gpu"); err != nil {
		t.Fatal(err)
	}
	if verifyPresentation(got, 0, 0, 0, true, false, "full-compatibility") == nil {
		t.Fatal("backend changed between presets")
	}
}
