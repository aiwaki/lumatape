package capture

import (
	"testing"
	"unsafe"
)

func TestNativeFrameAndStatisticsABI(t *testing.T) {
	var frame Frame
	var stats Stats
	if unsafe.Sizeof(frame) != 56 || unsafe.Offsetof(frame.Timestamp100ns) != 32 || unsafe.Offsetof(frame.Serial) != 48 {
		t.Fatal("capture Frame no longer matches native ABI v1")
	}
	if unsafe.Sizeof(stats) != 40 || unsafe.Offsetof(stats.ReadbackWait100ns) != 8 || unsafe.Offsetof(stats.CPUTransfer100ns) != 24 || unsafe.Offsetof(stats.BytesPerFrame) != 32 {
		t.Fatal("capture Stats no longer matches additive native export")
	}
	if TransferGPU != 0 || TransferCompatibility != 1 {
		t.Fatal("transfer choices no longer match native ABI")
	}
}

func TestNativeTelemetryV1ABI(t *testing.T) {
	var s TelemetryV1
	if unsafe.Sizeof(s) != 136 || unsafe.Offsetof(s.AcquireSequence) != 8 ||
		unsafe.Offsetof(s.UploadsThisAcquire) != 32 || unsafe.Offsetof(s.IncomingAge100ns) != 40 ||
		unsafe.Offsetof(s.AcquireCall100ns) != 112 || unsafe.Offsetof(s.SourceIdle100ns) != 128 {
		t.Fatal("capture telemetry no longer matches optional native v1 export")
	}
}

func TestColorChangeNeverReturnsPreviousTexture(t *testing.T) {
	stale := Frame{Texture: 37, Serial: 13}
	for _, status := range []int32{0, 1, 2, 0, 1, 2, 3} {
		frame, owned, err := acquiredFrame(status, stale)
		if owned != (status == 1) || (owned && frame != stale) || (!owned && frame != (Frame{})) ||
			(err == ErrColorChanged) != (status == 2) || (err != nil) != (status >= 2) {
			t.Fatalf("status %d returned %+v, owned=%v, error=%v", status, frame, owned, err)
		}
	}
}
