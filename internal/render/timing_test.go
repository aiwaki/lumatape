package render

import "testing"

func TestGPUResultsCannotCrossMetricsReset(t *testing.T) {
	var timing gpuTimings
	timing.pending[0] = timingPending
	timing.completeTiming(0, 5_000_000)
	if timing.GPUTimeSequence != 1 || timing.GPUTimeMS != 5 {
		t.Fatal("first measurement missing")
	}
	for i := range timing.pending {
		timing.pending[i] = timingPending
	}
	timing.ResetTiming()
	timing.ResetTiming() // settings change followed by a resize
	for i := range timing.pending {
		if timing.pending[i] != timingRetired {
			t.Fatalf("slot %d reused before its result was available", i)
		}
	}
	timing.completeTiming(0, 100_000_000)
	if timing.pending[0] != timingFree || timing.GPUTimeSequence != 1 || timing.GPUTimeMS != -1 {
		t.Fatal("old result reported as a fresh sample", timing)
	}
	timing.pending[0] = timingPending
	timing.completeTiming(0, 2_500_000)
	for i := 1; i < querySlots; i++ {
		timing.completeTiming(i, 100_000_000)
	}
	if timing.GPUTimeSequence != 2 || timing.GPUTimeMS != 2.5 {
		t.Fatal("a late result overwrote a newer measurement", timing)
	}
}
