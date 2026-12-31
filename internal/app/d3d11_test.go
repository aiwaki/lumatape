package app

import (
	"encoding/json"
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/geometry"
)

func TestDirectOutputPolicy(t *testing.T) {
	c := config.Default()
	c.Target.Kind = "window"
	c.Mode = "full"
	c.Capture.Transfer = config.TransferDirect
	for i, p := range config.PresetNames {
		c.Preset = p
		c.Effects, _ = config.Preset(p)
		for _, shape := range config.ScreenShapes {
			c.Screen.Shape = shape
			want := uint32(i + 1)
			if shape == config.ShapeConvex {
				want |= 16
			} else if shape == config.ShapeRounded {
				want |= 8
			}
			if got := dxOptions(c); got != want {
				t.Fatalf("%s %s %d", p, shape, got)
			}
		}
	}
	c.Screen.Shape = config.ShapeFlat
	for _, mutate := range []func(*config.Config){
		func(c *config.Config) { c.Capture.AllowWindowCapture = true },
		func(c *config.Config) { c.Capture.Transfer = config.TransferAuto; c.Capture.AllowWindowCapture = true },
		func(c *config.Config) { c.Capture.Transfer = config.TransferGPU; c.Capture.AllowWindowCapture = true },
		func(c *config.Config) { c.Enabled = false }, func(c *config.Config) { c.Target.Kind = "monitor" },
		func(c *config.Config) { c.Capture.Transfer = config.TransferCompatibility },
		func(c *config.Config) { c.Mode = "overlay" }, func(c *config.Config) { c.Aspect.SourceDAR = 4.0 / 3 },
		func(c *config.Config) { c.Shader.ID = "custom" }, func(c *config.Config) { c.Aspect.Enabled = true },
		func(c *config.Config) { c.Effects.Intensity = 0 }, func(c *config.Config) { c.Preset = "custom" },
		func(c *config.Config) { c.Effects.FreezeNoise = true },
		func(c *config.Config) { c.Screen.Shape = config.ShapeRounded; c.Screen.Glass = .4 },
	} {
		tmp := c
		mutate(&tmp)
		if dxOptions(tmp) != 0 {
			t.Fatal("silently changing the requested effect")
		}
	}
}

// Exercise a saved automatic profile through the same gate, startup policy,
// source draft and commit plan as a game that registers after gaining focus.
func TestDirectV2AutomaticGeometryMatrix(t *testing.T) {
	commands := make(map[uint32]bool)
	var checked, accepted int
	for i, preset := range config.PresetNames {
		for _, shape := range config.ScreenShapes {
			for _, scale := range []geometry.ScaleMode{geometry.Fit, geometry.Crop, geometry.Stretch} {
				for _, dar := range []float64{0, 4.0 / 3} {
					for _, input := range []string{"mouse-exact", "keyboard-gamepad"} {
						c := config.Default()
						c.Enabled, c.AutoWindow, c.Target = false, true, config.Target{Kind: "window"}
						c.Mode, c.Capture.Transfer = "full", config.TransferDirect
						c.Preset, c.Screen.Shape, c.InputMode = preset, shape, input
						c.Effects, _ = config.Preset(preset)
						c.Aspect.Scale, c.Aspect.SourceDAR = scale, dar
						checked++
						raw, err := json.Marshal(c)
						if err != nil {
							t.Fatal(err)
						}
						loaded, err := config.Decode(raw)
						if input == "mouse-exact" && (dar != 0 || scale != geometry.Fit) {
							if err == nil || dxOptions(automaticDraft(c, "game")) != 0 {
								t.Fatalf("unguarded DAR or scaling %s %s %v", shape, scale, dar)
							}
							continue
						}
						if err != nil || loaded != c {
							t.Fatalf("cannot reload direct profile: %+v %v", c, err)
						}
						start := desktopStartup(loaded, true)
						var g automaticWindow
						if !g.allowed(start, true, false, false) || dxOptions(start) != 0 || start != c {
							t.Fatalf("startup disabled automatic direct registration or changed preferences: %+v", start)
						}
						now := time.Unix(1, 0)
						source := automaticSource{handle: 12, pid: 34, created: 56, bounds: geometry.Rect{W: 3440, H: 1440}, direct: true}
						if g.observe(automaticSource{}, now) || g.observe(source, now) || !g.observe(source, now.Add(autoSettle)) {
							t.Fatal("late source registration did not settle")
						}
						next := automaticDraft(start, "game")
						p, err := planTransition(start, next, false)
						if err != nil || !p.Source || p.ApplySystem || p.ApplyWindow || windowCaptureAllowed(next, true) || next.Aspect.Enabled {
							t.Fatalf("unexpected source transition: %+v %+v %v", next, p, err)
						}
						if _, ok := projectedPointerMap(next, presentation{}, geometry.Size{W: 1920, H: 1080}, "", 0); ok {
							t.Fatal("direct scene intercepted the system cursor")
						}
						want := uint32(i + 1)
						if shape == config.ShapeRounded {
							want |= 8
						}
						if shape == config.ShapeConvex {
							want |= 16
						}
						if dar != 0 {
							want |= 32
						}
						if scale == geometry.Crop {
							want |= 64
						}
						if scale == geometry.Stretch {
							want |= 128
						}
						if got := dxOptions(next); got != want {
							t.Fatalf("direct command %s %s %s DAR=%v %s: got 0x%x, want 0x%x", preset, shape, scale, dar, input, got, want)
						}
						original := next
						original.Screen.Shape, original.Aspect.Scale, original.Aspect.SourceDAR = config.ShapeFlat, geometry.Fit, 0
						if change, err := planTransition(original, next, true); err != nil || change != (transitionPlan{}) {
							t.Fatalf("direct frame edit touched capture, window or display: %+v %v", change, err)
						}
						if withoutAutomaticTarget(next) != c {
							t.Fatal("automatic profile lost direct geometry on disk")
						}
						commands[want] = true
						accepted++
					}
				}
			}
		}
	}
	if checked != 180 || accepted != 105 || len(commands) != 90 {
		t.Fatalf("lost direct coverage: %d / %d / %d", checked, accepted, len(commands))
	}
}

func TestDirectFeedbackGenerationAndLease(t *testing.T) {
	if dxNextGeneration(0, 0x100, 0x202) != 0x300 || dxNextGeneration(dxGenerationMask, 500, 0x104) != 0x200 {
		t.Fatal("restart or wrap reused the host's previous generation")
	}
	for _, tc := range []struct {
		ticket, status, tick, now uint32
		want                      string
	}{
		{0x105, 0x109, 1, 601, "d3d9"}, {0x105, 0x10a, 1, 601, "d3d9-fullscreen"},
		{0x105, 0x10a, 1, 602, ""}, {0x105, 0x209, 1, 601, ""},
		{0x105, 0x102, 100, 100, "d3d11-fullscreen"}, {0x105, 0x101, 1, 601, "d3d11"},
		{0x105, 0x101, 1, 602, ""}, {0x105, 0x201, 100, 100, ""}, {0x105, 0x103, 100, 100, ""},
		{0x105, 0x101, ^uint32(0) - 30, 5, "d3d11"}, {0x105, 0x104, 0, 5000, ""}, {0, 1, 3, 3, ""},
		{0x105, 0x105, 0, 600, "vulkan"}, {0x105, 0x105, 0, 601, ""}, {0x105, 0x205, 100, 100, ""},
		{0x105, 0x10b, 0, 600, "opengl"}, {0x105, 0x10b, 0, 601, ""}, {0x105, 0x20b, 100, 100, ""},
		{0x105, 0x104, 4500, 5000, "error"},
		{0x105, 0x80000101, 1, 601, ""},
		{0x105, 0x106, 1, 601, "d3d12"}, {0x105, 0x107, 1, 601, "d3d12-fullscreen"},
		{0x105, 0x108, 1, 601, "windowed-incompatible"}, {0x105, 0x108, 1, 602, ""},
		{0x105, 0x208, 1, 601, ""}, {0x105, 0x206, 1, 601, ""}, {0x105, 0x207, 1, 601, ""},
	} {
		if got := dxFeedback(tc.ticket, uint64(tc.status)|uint64(tc.tick)<<32, tc.now); got != tc.want {
			t.Errorf("%+v => %s", tc, got)
		}
	}
	t0 := time.Unix(1, 0)
	if frameTimedOut(time.Time{}, t0) || frameTimedOut(t0, t0.Add(7*time.Second)) || !frameTimedOut(t0, t0.Add(8*time.Second)) {
		t.Error("capture deadline")
	}
}

func TestDirectFeedbackNamespaces(t *testing.T) {
	for _, tc := range []struct {
		api   string
		valid map[uint64]string
	}{
		{"D3D9", map[uint64]string{9: "d3d9", 10: "d3d9-fullscreen", 4: "error", 8: "windowed-incompatible"}},
		{"D3D11", map[uint64]string{1: "d3d11", 2: "d3d11-fullscreen", 4: "error", 8: "windowed-incompatible"}},
		{"D3D12", map[uint64]string{6: "d3d12", 7: "d3d12-fullscreen", 4: "error", 8: "windowed-incompatible"}},
		{"Vulkan", map[uint64]string{5: "vulkan"}},
		{"OpenGL", map[uint64]string{11: "opengl", 4: "error"}},
		{"unknown", nil},
	} {
		keys := &directKeys{api: tc.api}
		for code := uint64(0); code < 256; code++ {
			ack := uint64(15)<<32 | 0x400 | code
			got := keys.feedback(0x4b5, ack, 615)
			if got != tc.valid[code] {
				t.Errorf("%s code=%d got %q", tc.api, code, got)
			}
			if directPresented(got) != (tc.valid[code] != "" && code != 4 && code != 8) {
				t.Errorf("incorrect presentation state for %s code=%d", tc.api, code)
			}
			if keys.feedback(0x4b5, ack, 616) != "" || keys.feedback(0x3b5, ack, 615) != "" {
				t.Fatalf("accepted stale %s code=%d", tc.api, code)
			}
		}
	}
}

func TestDirectWindowedRejectionScope(t *testing.T) {
	keys := &directKeys{api: "D3D12"}
	current := directEndpoint{keys: keys, host: 11, target: 22}
	for _, replacement := range []directEndpoint{
		{keys: keys, host: 12, target: 22},
		{keys: keys, host: 11, target: 23},
		{keys: &directKeys{api: "D3D9"}, host: 11, target: 22},
		{keys: &directKeys{api: "D3D11"}, host: 11, target: 22},
		{keys: &directKeys{api: "OpenGL"}, host: 11, target: 22},
		{},
	} {
		d := directSession{directEndpoint: current, rejected: current, ticket: 0x4b5, generation: 0x400, waiting: time.Now()}
		d.clearCommand()
		if d.ticket != 0 || !d.waiting.IsZero() || d.keys != nil || d.target != 0 || d.host != 0 || d.generation != 0x400 {
			t.Fatal("command or generation not reset correctly")
		}
		// Looking at another target during preflight is not a commit.
		_ = d.available(replacement)
		for i := 0; i < 120; i++ {
			if d.observe(current) || d.available(current) {
				t.Fatal("repeated the incompatible direct attempt")
			}
		}
		if d.observe(replacement) != (replacement.keys != nil) || !d.observe(current) {
			t.Fatal("replacement host did not retire the rejection")
		}
	}
}
