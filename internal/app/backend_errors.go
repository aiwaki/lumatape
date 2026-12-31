package app

import (
	"errors"
	"strings"

	"github.com/aiwaki/lumatape/internal/control"
	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/capture"
)

// BackendUnavailableError separates an actionable UI error from its technical
// cause. The latter belongs in diagnostics, not the primary product message.
type BackendUnavailableError struct {
	Code, Message, SuggestedBackend string
	Cause                           error
}

func (e *BackendUnavailableError) Error() string { return e.Message }
func (e *BackendUnavailableError) Unwrap() error { return e.Cause }

// Keep native details in diagnostics. In particular older DLLs could not
// distinguish Windows automatic color management in SDR from active HDR.
func displayFailure(cause error) error {
	if cause == nil {
		return nil
	}
	text := cause.Error()
	failure := &BackendUnavailableError{Cause: cause}
	switch {
	case text == "capture open: BGRA GPU sharing refused on all available adapters":
		failure.Code = "bgra_sharing_unavailable"
		failure.SuggestedBackend = "full-compatibility"
		failure.Message = locale.Text("Видеодрайвер не смог передать кадр в OpenGL. Выберите перенос через CPU.", "The graphics driver couldn't share frames with OpenGL. Choose CPU transfer.")
	case strings.Contains(text, "FP16 GPU interop unavailable"):
		failure.Code = "hdr_gpu_interop_unavailable"
		failure.SuggestedBackend = "full-compatibility"
		failure.Message = locale.Text("Видеодрайвер не смог передать HDR-кадр. Попробуйте Full с переносом через CPU.", "The graphics driver couldn't share an HDR frame. Try Full with CPU transfer.")
	case strings.Contains(text, "Cannot prepare HDR capture"), strings.Contains(text, "Cannot prepare HDR output"):
		failure.Code = "hdr_unavailable"
		failure.Message = locale.Text("Не удалось запустить HDR. Обновите видеодрайвер или выберите Lightweight.", "HDR couldn't start. Update your graphics driver or choose Lightweight.")
	case strings.Contains(text, "Cannot determine source display color mode"), strings.Contains(text, "Cannot verify SDR"), strings.Contains(text, "Cannot determine capture monitor color mode"), strings.Contains(text, "display topology for HDR detection"), strings.Contains(text, "Display topology changed during HDR detection"), strings.Contains(text, "Cannot match capture monitor"):
		failure.Code = "display_color_unknown"
		failure.Message = locale.Text("Не удалось определить цветовой режим. Переместите игру целиком на один монитор и включите эффект снова.", "Couldn't determine the display color mode. Move the entire game window onto one monitor and try again.")
	case strings.Contains(text, "Full mode supports SDR only"):
		failure.Code = "capture_color_legacy"
		failure.Message = locale.Text("Старая библиотека захвата блокирует HDR и некоторые режимы SDR. Обновите весь комплект LumaTape.", "This older capture library blocks HDR and some SDR modes. Update the entire LumaTape package.")
	default:
		return cause
	}
	return failure
}

func gpuUnavailable(cause error, compatibilitySupported bool) *BackendUnavailableError {
	e := &BackendUnavailableError{Code: "gpu_interop_unavailable", Cause: cause,
		Message: locale.Text("Быстрый GPU-перенос недоступен в этом драйвере.", "Fast GPU transfer is unavailable with this driver.")}
	if compatibilitySupported {
		e.SuggestedBackend = "full-compatibility"
		e.Message += locale.Text(" Для эффектов VHS и CRT выберите «Full · CPU (совместимость)».", " For VHS and CRT effects, choose “Full · CPU (compatibility)”.")
	} else {
		e.Message += locale.Text(" В этом комплекте доступен Lightweight. Для Full CPU требуется обновлённый комплект LumaTape.", " This package supports Lightweight. Full CPU requires an updated LumaTape package.")
	}
	return e
}

func initialGPUCapability(probeErr error, compatibilitySupported bool) CapabilityStatus {
	if errors.Is(probeErr, capture.ErrGPUInteropUnavailable) {
		failure := gpuUnavailable(probeErr, compatibilitySupported)
		return CapabilityStatus{State: "unavailable", Code: failure.Code, Reason: failure.Message}
	}
	// Metadata support is necessary, but only opening the chosen source proves
	// that its WGC/D3D texture can be shared with this GL context.
	c := CapabilityStatus{State: "unknown", Reason: locale.Text("GPU-захват будет проверен после выбора окна и включения.", "GPU capture will be checked after selecting a window and enabling the effect.")}
	if probeErr != nil {
		c.Code = "gpu_probe_failed"
		c.Reason = locale.Text("Возможности GPU пока не удалось проверить. Захват будет проверен при включении для выбранного окна.", "GPU capabilities could not be checked yet. Capture will be checked for the selected window when enabled.")
	}
	return c
}

func isMissingGPUInterop(err error) bool {
	if err == nil {
		return false
	}
	if errors.Is(err, capture.ErrGPUInteropUnavailable) {
		return true
	}
	// ABI v1 reports strings. These two native prerequisite failures are known
	// and global to the current GL context; source/HDR/device failures must not
	// be mislabeled as missing extensions or trigger an automatic CPU choice.
	return strings.Contains(err.Error(), "this OpenGL driver lacks WGL_NV_DX_interop2") ||
		strings.Contains(err.Error(), "driver advertises WGL interop but required entry points are missing")
}

func mutationFailure(err error, unsaved bool) *control.Failure {
	if err == nil {
		return nil
	}
	f := &control.Failure{Code: "apply_failed", Message: err.Error(), Unsaved: unsaved}
	var applied *AppliedSettingsError
	var backend *BackendUnavailableError
	var shader *ShaderError
	if errors.As(err, &applied) {
		f.Code, f.Applied = "save_failed", true
	} else if errors.As(err, &shader) {
		f.Code = shader.Code
	} else if errors.As(err, &backend) {
		f.Code, f.Message, f.SuggestedBackend = backend.Code, backend.Message, backend.SuggestedBackend
	}
	return f
}
