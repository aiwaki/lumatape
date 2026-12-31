package config

import (
	"fmt"
	"path/filepath"
	"strings"
	"testing"
)

func TestDesktopMigrationRequiresExplicitCaptureConsent(t *testing.T) {
	for _, transfer := range []string{TransferAuto, TransferGPU, TransferCompatibility} {
		for _, marker := range []string{"", `,"allow_window_capture":false`, `,"allow_window_capture":true`} {
			data := []byte(fmt.Sprintf(`{"mode":"full","enabled":true,"auto_window":false,"target":{"kind":"window","window_title":"game"},"preset":"Soft TV","hotkeys":{"toggle":"Ctrl+Shift+9"},"capture":{"transfer":"%s"%s}}`, transfer, marker))
			cli, err := Decode(data)
			if err != nil || cli.Capture.Transfer != transfer {
				t.Fatalf("standalone %s: %v", data, err)
			}
			want := cli
			if !want.Capture.AllowWindowCapture {
				want.Capture.Transfer = TransferDirect
			}
			got, err := decode(data, true)
			if err != nil || got != want {
				t.Fatalf("unexpected migration %s: %+v %v", data, got, err)
			}
			path := filepath.Join(t.TempDir(), "config.json")
			if err := Save(path, got); err != nil {
				t.Fatal(err)
			}
			if again, err := LoadDesktop(path); err != nil || again != want {
				t.Fatalf("consent changed after reload: %+v %v", again, err)
			}
		}
	}
	for _, data := range []string{
		`{"enabled":false,"capture":{"transfer":"auto"}}`,
		`{"auto_window":true,"capture":{"transfer":"auto"}}`,
		`{"mode":"overlay","target":{"kind":"window","window_title":"game"},"capture":{"transfer":"auto"}}`,
	} {
		c, err := decode([]byte(data), true)
		if err != nil || c.Mode != "full" || c.Capture.Transfer != TransferDirect || c.Capture.AllowWindowCapture {
			t.Fatalf("legacy staged profile retained automatic capture: %s %v", data, err)
		}
	}
	for _, data := range []string{
		`{"mode":"overlay","target":{"kind":"window","window_title":"game"},"capture":{"transfer":"gpu"}}`,
		`{"mode":"overlay","enabled":true,"target":{"kind":"monitor"},"capture":{"transfer":"auto"}}`,
	} {
		c, err := decode([]byte(data), true)
		if err != nil || c.Mode != "overlay" || c.Capture.AllowWindowCapture {
			t.Fatalf("explicit Lightweight profile changed: %s %v", data, err)
		}
	}
	for _, data := range []string{
		`{"capture":{"transfer":"other"}}`,
		`{"capture":{"transfer":"direct","allow_window_capture":true}}`,
		`{"capture":{"transfer":"auto","allow_window_capture":"yes"}}`,
		`{"capture":{"transfer":"auto","allow_window_capture":null}}`,
	} {
		if _, err := decode([]byte(data), true); err == nil {
			t.Errorf("desktop migration accepted invalid profile %s", data)
		}
	}
}

func TestDirectProfileDormantUntilCompatible(t *testing.T) {
	for _, mutate := range []func(*Config){
		func(c *Config) { c.Screen.Shape, c.Screen.Curvature = ShapeConvex, .12 },
		func(c *Config) { c.Screen.Shape, c.Screen.CornerRadius = ShapeConvex, .05 },
		func(c *Config) { c.Screen.Shape, c.Screen.Glass = ShapeRounded, .42 },
		func(c *Config) { c.Preset = "Custom" },
		func(c *Config) { c.Shader.ID = strings.Repeat("a", 64) },
		func(c *Config) { c.Effects.Intensity = .5 },
		func(c *Config) { c.InputMode, c.Aspect.SourceDAR = "keyboard-gamepad", 5.0/4 },
	} {
		c := Default()
		c.Target = Target{Kind: "window", WindowTitle: "game"}
		c.Mode, c.Capture.Transfer, c.Enabled = "full", TransferDirect, false
		valid := c
		mutate(&c)
		if err := c.Validate(); err != nil || c.DirectRestriction() == "" {
			t.Fatalf("cannot edit incompatible, idle direct profile: %+v %v", c, err)
		}
		c.Enabled = true
		if err := c.Validate(); err == nil || err.Error() != c.DirectRestriction() {
			t.Fatalf("activated unsupported direct settings: %+v %v", c, err)
		}
		valid.Enabled = true
		if err := valid.Validate(); err != nil || valid.DirectRestriction() != "" {
			t.Fatalf("cannot resume supported profile: %+v %v", valid, err)
		}
	}
	old := []byte(`{"mode":"full","enabled":true,"auto_window":false,"target":{"kind":"window","window_title":"game"},"capture":{"transfer":"auto"},"aspect":{"enabled":true,"method":"window"},"screen":{"shape":"convex"},"preset":"Custom","effects":{"intensity":0.55}}`)
	c, err := decode(old, true)
	if err != nil || c.Capture.Transfer != TransferDirect || c.Enabled || c.Aspect.Enabled || c.Screen.Shape != ShapeConvex || c.Preset != "Custom" || c.Effects.Intensity != .55 || c.Aspect.Method != "window" {
		t.Fatalf("legacy settings lost or activated: %+v %v", c, err)
	}
	for _, method := range []string{"window", "mask", "system"} {
		c.Aspect.Enabled, c.Aspect.Method = true, method
		if err := c.Validate(); err == nil || !strings.Contains(err.Error(), "4:3") {
			t.Fatalf("active 4:3 accepted in direct mode: %s %v", method, err)
		}
	}
}
