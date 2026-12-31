package app

import (
	"errors"
	"strings"
	"testing"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/capture"
)

func TestLocalizedFailuresKeepProtocolAndOriginalCause(t *testing.T) {
	cause := capture.ErrGPUInteropUnavailable
	for _, language := range []string{"ru", "en"} {
		t.Run(language, func(t *testing.T) {
			t.Setenv(locale.Environment, language)
			err := gpuUnavailable(cause, true)
			failure := mutationFailure(err, false)
			if failure.Code != "gpu_interop_unavailable" || failure.SuggestedBackend != "full-compatibility" || !errors.Is(err, cause) {
				t.Fatalf("localized copy changed protocol/cause: %+v", failure)
			}
			want := "Fast GPU transfer"
			if language == "ru" {
				want = "Быстрый GPU-перенос"
			}
			if !strings.HasPrefix(failure.Message, want) {
				t.Fatalf("wrong UI language: %s", failure.Message)
			}
			capability := initialGPUCapability(cause, true)
			if capability.State != "unavailable" || capability.Code != failure.Code || capability.Reason != failure.Message {
				t.Fatalf("capability protocol/copy differs: %+v", capability)
			}
			const userDetail = "Игра & Game: пользовательский шейдер"
			applied := &AppliedSettingsError{Err: errors.New(userDetail)}
			message := mutationFailure(applied, true)
			if message.Code != "save_failed" || !message.Applied || !message.Unsaved || !strings.HasSuffix(message.Message, userDetail) {
				t.Fatalf("save semantics or user detail changed: %+v", message)
			}
		})
	}
}

func TestDisplayFailuresKeepNativeCauseOutOfUI(t *testing.T) {
	for _, language := range []string{"ru", "en"} {
		t.Setenv(locale.Environment, language)
		for _, tc := range []struct{ native, code, ru, en string }{
			{"capture open: Full mode supports SDR only; HDR/Advanced Color is enabled on a source display", "capture_color_legacy", "Старая библиотека", "older capture library"},
			{"capture frame: Cannot determine source display color mode: no visible monitor", "display_color_unknown", "один монитор", "one monitor"},
			{"capture open: Cannot prepare HDR capture on a source display: FP16 GPU interop unavailable", "hdr_gpu_interop_unavailable", "переносом через CPU", "CPU transfer"},
			{"HDR present: Cannot prepare HDR output (HRESULT -1)", "hdr_unavailable", "видеодрайвер", "graphics driver"},
			{"capture open: Cannot prepare HDR capture on a source display (HRESULT -2)", "hdr_unavailable", "видеодрайвер", "graphics driver"},
		} {
			cause := errors.New(tc.native)
			err := displayFailure(cause)
			failure := mutationFailure(err, false)
			if failure.Code != tc.code || !errors.Is(err, cause) || !strings.Contains(failure.Message, locale.Text(tc.ru, tc.en)) || strings.Contains(failure.Message, "HRESULT") || strings.Contains(failure.Message, "capture open") || isMissingGPUInterop(err) {
				t.Fatalf("%s: %s: %+v", language, tc.native, failure)
			}
		}
	}
	other := errors.New("GPU removed")
	if displayFailure(other) != other || displayFailure(nil) != nil {
		t.Fatal("unrelated error reclassified")
	}
}
