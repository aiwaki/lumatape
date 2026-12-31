package app

import (
	"slices"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/geometry"
)

// Version 2 exchanges only integers through the participants' own windows.
// The low byte carries preset, shape and layout flags (command) or status (ack).
// A controller generation prevents late acknowledgements after a switch.
// The high DWORD uses the same wrapping Windows uptime clock on both sides.
const (
	dxGenerationMask uint32 = 0x7fffff00
	dxOptionsMask    uint32 = 0xff
)

func dxOptions(c config.Config) uint32 {
	if !c.Enabled || c.Mode != "full" || c.Target.Kind != "window" || c.Capture.Transfer != config.TransferDirect ||
		c.Capture.AllowWindowCapture || c.DirectRestriction() != "" {
		return 0
	}
	i := slices.Index(config.PresetNames, c.Preset)
	if i < 0 || i >= 5 {
		return 0
	}
	v := uint32(i + 1)
	switch c.Screen.Shape {
	case config.ShapeRounded:
		v |= 8
	case config.ShapeConvex:
		v |= 16
	}
	if c.Aspect.SourceDAR == 4.0/3 {
		v |= 32
	}
	switch c.Aspect.Scale {
	case geometry.Crop:
		v |= 64
	case geometry.Stretch:
		v |= 128
	}
	return v
}

// A game can outlive the controller. Never reuse the generation currently
// acknowledged on its HWND, even on a restart within the same clock tick.
func dxNextGeneration(previous, now, acknowledged uint32) uint32 {
	if previous == 0 {
		previous = now & dxGenerationMask
	}
	for {
		previous = (previous + dxOptionsMask + 1) & dxGenerationMask
		if previous != 0 && previous != acknowledged&dxGenerationMask {
			return previous
		}
	}
}

func dxFeedback(ticket uint32, ack uint64, now uint32) string {
	if ticket&dxGenerationMask == 0 || uint32(ack)&^dxOptionsMask != ticket&dxGenerationMask {
		return ""
	}
	if now-uint32(ack>>32) > 600 {
		return ""
	}
	// Swap chain status reports the requested mode, not display ownership.
	switch uint32(ack) & dxOptionsMask {
	case 9:
		return "d3d9"
	case 10:
		return "d3d9-fullscreen"
	case 1:
		return "d3d11"
	case 2:
		return "d3d11-fullscreen"
	case 6:
		return "d3d12"
	case 7:
		return "d3d12-fullscreen"
	case 5:
		return "vulkan"
	case 11:
		return "opengl"
	case 4:
		return "error"
	case 8:
		return "windowed-incompatible"
	}
	return ""
}

// Use the same success conditions for the render loop and its UI snapshot.
func directPresented(result string) bool {
	switch result {
	case "d3d9", "d3d9-fullscreen", "d3d11", "d3d11-fullscreen", "d3d12", "d3d12-fullscreen", "vulkan", "opengl":
		return true
	}
	return false
}

// A numeric acknowledgement is only meaningful in its own property namespace.
// OpenGL and Vulkan do not report DXGI window format rejections.
type directKeys struct {
	api                           string
	host, command, target, result *uint16
}

func (k *directKeys) feedback(ticket uint32, ack uint64, now uint32) string {
	result := dxFeedback(ticket, ack, now)
	switch k.api {
	case "D3D9":
		if result == "d3d9" || result == "d3d9-fullscreen" || result == "error" || result == "windowed-incompatible" {
			return result
		}
	case "D3D11":
		if result == "d3d11" || result == "d3d11-fullscreen" || result == "error" || result == "windowed-incompatible" {
			return result
		}
	case "D3D12":
		if result == "d3d12" || result == "d3d12-fullscreen" || result == "error" || result == "windowed-incompatible" {
			return result
		}
	case "Vulkan":
		if result == "vulkan" {
			return result
		}
	case "OpenGL":
		if result == "opengl" || result == "error" {
			return result
		}
	}
	return ""
}

type directEndpoint struct {
	keys         *directKeys
	host, target uintptr
}

type directSession struct {
	directEndpoint
	rejected           directEndpoint
	ticket, generation uint32
	waiting            time.Time
}

// Keep a format rejection across focus loss and preference edits.
// A failed preflight for another target must not revoke it.
func (d *directSession) available(e directEndpoint) bool {
	return e.keys != nil && e != d.rejected
}

func (d *directSession) observe(e directEndpoint) bool {
	if d.rejected != e {
		d.rejected = directEndpoint{}
	}
	return d.available(e)
}

func (d *directSession) clearCommand() {
	*d = directSession{generation: d.generation, rejected: d.rejected}
}

func frameTimedOut(start, now time.Time) bool {
	return !start.IsZero() && now.Sub(start) >= 8*time.Second
}
