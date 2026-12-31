package main

import "fmt"

// These assertions are shared with portable tests. Input success means the
// engine actually received each hotkey and reached the corresponding state;
// successful SendInput/registration alone cannot satisfy the contract.
type inputObservation struct {
	Registered, ConfigEnabled, RuntimeEnabled, FormatRequested, FormatActive, RecoveryPending bool
	Toggle, Emergency, Sequence                                                               uint64
	SurfaceVisible, EffectActive                                                              bool
	Backend, Phase                                                                            string
	EffectiveIntensity                                                                        *float64
}

func verifyInputObservation(got inputObservation, toggle, emergency, sequence uint64, enabled, formatted bool) error {
	return verifyPresentation(got, toggle, emergency, sequence, enabled, formatted, "full-compatibility")
}

func verifyPresentation(got inputObservation, toggle, emergency, sequence uint64, enabled, formatted bool, backend string) error {
	if !got.Registered || got.Toggle != toggle || got.Emergency != emergency || got.Sequence != sequence {
		return fmt.Errorf("hotkey receipt/sequence mismatch: got=%+v want toggle=%d emergency=%d sequence=%d", got, toggle, emergency, sequence)
	}
	if got.ConfigEnabled != enabled || got.RuntimeEnabled != enabled || got.FormatRequested != formatted || got.FormatActive != formatted || got.RecoveryPending {
		return fmt.Errorf("requested/actual input transition mismatch: got=%+v enabled=%v formatted=%v", got, enabled, formatted)
	}
	// A window resize belongs to Windows. When only a window format is
	// left there is no reason to keep capturing or presenting frames.
	wantBackend, wantPhase, wantIntensity := "", "disabled", float64(0)
	if enabled {
		wantBackend = backend
		wantPhase, wantIntensity = "active", 1 // This fixture applies 100% intensity.
	}
	if got.SurfaceVisible != enabled || got.EffectActive != enabled {
		return fmt.Errorf("presentation mismatch: visible=%v active=%v want=%v", got.SurfaceVisible, got.EffectActive, enabled)
	}
	if got.Backend != wantBackend {
		return fmt.Errorf("actual backend %q, want %q", got.Backend, wantBackend)
	}
	if got.Phase != wantPhase || got.EffectiveIntensity == nil || *got.EffectiveIntensity != wantIntensity {
		return fmt.Errorf("actual effect state mismatch: phase=%q intensity=%v, want phase=%q intensity=%v", got.Phase, got.EffectiveIntensity, wantPhase, wantIntensity)
	}
	return nil
}

func verifyPresetBackend(got inputObservation, gpu, cpu capabilityStatus, requireUnavailableGPU bool) error {
	if requireUnavailableGPU && (gpu.State != "unavailable" || gpu.Code != "gpu_interop_unavailable" || got.Backend != "full-compatibility") {
		return fmt.Errorf("expected Parallels CPU fallback with unavailable GPU, got %q, GPU=%+v", got.Backend, gpu)
	}
	switch got.Backend {
	case "full-gpu":
		if gpu.State == "available" {
			return nil
		}
	case "full-compatibility":
		if cpu.State == "available" && (gpu.State == "unavailable" || gpu.State == "failed") {
			return nil
		}
	}
	return fmt.Errorf("preset has no confirmed capture backend: %q, GPU=%+v CPU=%+v", got.Backend, gpu, cpu)
}

func verifyDirectWaiting(cfg map[string]any, got inputObservation, selected bool) error {
	capture, _ := cfg["capture"].(map[string]any)
	if cfg["auto_window"] != true || cfg["mode"] != "full" || cfg["enabled"] != false || cfg["preset"] != "VHS Tape" ||
		capture["transfer"] != "direct" || capture["allow_window_capture"] != false || !got.Registered ||
		got.Phase != "waiting-source" || selected || got.RuntimeEnabled || got.Backend != "" || got.EffectActive ||
		got.SurfaceVisible || got.FormatActive || got.FormatRequested || got.RecoveryPending {
		return fmt.Errorf("expected a fresh in-game profile waiting without capture, got %+v capture=%v", got, capture)
	}
	return nil
}
