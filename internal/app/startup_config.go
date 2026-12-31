package app

import (
	"errors"
	"os"

	"github.com/aiwaki/lumatape/internal/config"
)

// The automatic desktop profile is armed, but no filter runs on the desktop.
// CLI defaults and existing explicit choices are independent of this policy.
func loadStartupConfig(path string, controlled bool) (config.Config, error) {
	load := config.LoadExisting
	if controlled {
		load = config.LoadDesktop
	}
	c, err := load(path)
	if errors.Is(err, os.ErrNotExist) {
		c = config.Default()
		if controlled {
			c.Enabled = false
			c.AutoWindow = true
			c.Mode = "full"
			c.Target = config.Target{Kind: "window"}
			c.Preset = "VHS Tape"
			c.Effects, _ = config.Preset(c.Preset)
			c.Capture.Transfer = config.TransferDirect
			c.Hotkeys = config.Hotkeys{Toggle: "Ctrl+Shift+9", Emergency: "Ctrl+Shift+0"}
		}
		return c, nil
	}
	return c, err
}
