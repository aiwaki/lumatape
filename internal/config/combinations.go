package config

import (
	"errors"
	"fmt"

	"github.com/aiwaki/lumatape/internal/geometry"
	"github.com/aiwaki/lumatape/internal/locale"
)

// DirectRestriction applies to presentation, not idle editing. A user can
// restore a compatible preset, shape and format in any order while stopped.
func (c Config) DirectRestriction() string {
	// Aspect.Enabled owns OS geometry (or the legacy mask). Direct v2 only
	// changes the image inside the existing back buffer via SourceDAR/Scale.
	if c.Aspect.Enabled {
		return locale.Text("Сначала восстанови размер окна или разрешение Windows. Для 4:3 в игре выбери «Экран» → «Кадр в игре» → «Вписать 4:3».", "Restore the window size or Windows resolution first. For in-game 4:3, choose Screen → In-game framing → Fit 4:3.")
	}
	if c.Aspect.SourceDAR != 0 && c.Aspect.SourceDAR != 4.0/3 {
		return locale.Text("Для режима «В игре» выбери исходные пропорции или 4:3.", "For In-game mode, choose the original aspect ratio or 4:3.")
	}
	if c.Aspect.Scale != geometry.Fit && c.Aspect.Scale != geometry.Crop && c.Aspect.Scale != geometry.Stretch {
		return locale.Text("Выбери доступный способ масштабирования.", "Choose a supported scaling mode.")
	}
	if c.InputMode != "keyboard-gamepad" && (c.Aspect.SourceDAR != 0 || c.Aspect.Scale != geometry.Fit) {
		return locale.Text("Для смены пропорций или масштаба выбери «Разрешить произвольные искажения».", "To change the aspect ratio or scaling, select Allow arbitrary distortion.")
	}
	if !c.Screen.directSupported() {
		return locale.Text("Выбери форму экрана заново, чтобы вернуть стандартные настройки для режима «В игре».", "Select the screen shape again to restore the In-game defaults.")
	}
	if preset, err := Preset(c.Preset); err != nil || c.Effects != preset || c.Shader.ID != "" {
		return locale.Text("Выбери встроенный эффект или включи «Захват окна Windows» для своего шейдера.", "Choose a built-in effect or enable Windows capture for a custom shader.")
	}
	return ""
}

// The direct protocol carries a shape, not individual shader parameters.
// Inactive parameters (e.g. curvature for rounded corners) are immaterial.
func (s Screen) directSupported() bool {
	switch s.Shape {
	case ShapeFlat:
		return true
	case ShapeRounded, ShapeConvex:
		return s.CornerRadius == defaultCornerRadius && s.Glass == defaultGlass &&
			(s.Shape == ShapeRounded || s.Curvature == defaultCurvature)
	default:
		return false
	}
}

// ValidateCombinations is shared by JSON, CLI and interactive changes. Invalid
// input geometry must be rejected before replacing a working presentation.
func (c Config) ValidateCombinations() error {
	if c.Capture.Transfer == TransferDirect {
		if c.Mode != "full" || c.Capture.AllowWindowCapture {
			return errors.New(locale.Text("Прямой режим требует Full с отключённым захватом окна.", "Direct mode requires Full with window capture disabled."))
		}
		if c.Enabled || c.Aspect.Enabled {
			if reason := c.DirectRestriction(); reason != "" {
				return errors.New(reason)
			}
		}
	}
	if c.Shader.ID != "" && c.Mode != "full" {
		return fmt.Errorf(locale.Text("пользовательский шейдер требует Full", "custom shaders require Full"))
	}
	if c.Mode == "full" && c.Target.Kind != "window" {
		return fmt.Errorf(locale.Text("для Full выберите окно; захват монитора недоступен", "Full requires a selected window; monitor capture is unavailable"))
	}
	if c.InputMode == "mouse-exact" && (c.Aspect.SourceDAR != 0 || c.Aspect.Scale != geometry.Fit) {
		return fmt.Errorf(locale.Text("точные клики требуют Fit и квадратных исходных пикселей; для Crop, Stretch или DAR выберите «Искажения изображения → Разрешить произвольные искажения»", "accurate clicks require Fit and square source pixels; for Crop, Stretch or DAR choose “Image distortion → Allow arbitrary distortion”"))
	}
	if c.Aspect.Enabled && c.Aspect.Method == "window" && c.Target.Kind != "window" {
		return fmt.Errorf(locale.Text("для оконного 4:3 выберите окно", "window 4:3 requires a selected window"))
	}
	if c.Screen.Shape == ShapeConvex && c.Mode != "full" {
		return errors.New(locale.Text("Для выпуклого CRT выбери «В игре» или захват окна Windows.", "For Curved CRT, select In-game or Windows capture."))
	}
	return nil
}
