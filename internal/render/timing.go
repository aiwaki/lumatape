package render

const querySlots = 4

type timingState uint8

const (
	timingFree timingState = iota
	timingPending
	timingRetired
)

// GPU results arrive several draws late. Discard samples from the previous
// source, geometry or effect without ever waiting on the driver for a reset.
type gpuTimings struct {
	pending         [querySlots]timingState
	GPUTimeMS       float64
	GPUTimeSequence uint64
}

func (t *gpuTimings) ResetTiming() {
	t.GPUTimeMS = -1
	for i, state := range t.pending {
		if state == timingPending {
			t.pending[i] = timingRetired
		}
	}
}

func (t *gpuTimings) completeTiming(i int, ns uint64) {
	if t.pending[i] == timingPending {
		t.GPUTimeMS = float64(ns) / 1e6
		t.GPUTimeSequence++
	}
	t.pending[i] = timingFree
}
