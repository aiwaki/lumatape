package app

import (
	"encoding/json"
	"errors"
	"fmt"
	"math/rand"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/aiwaki/lumatape/internal/config"
	"github.com/aiwaki/lumatape/internal/geometry"
)

func TestAutomaticTemporaryErrorsAreAllowlisted(t *testing.T) {
	code := func(hr uint32) error {
		return fmt.Errorf("capture open: Сбой устройства.\r\n (HRESULT %d)", int32(hr))
	}
	for _, err := range []error{
		errAutomaticNoFrames,
		errors.New("capture open: Capture source has an empty size"),
		displayFailure(errors.New("capture frame: Cannot determine source display color mode: no matching active output")),
		fmt.Errorf("open candidate: %w", code(0x887a0005)),
		code(0x887a0007), code(0x887a0022), code(0x887a0026), code(0x887a0027),
	} {
		if !temporaryCaptureFailure(err) {
			t.Errorf("transient capture failure not recognized: %v", err)
		}
	}
	for _, err := range []error{
		nil, code(0x80070005), code(0x887a002b), code(0x887a0004), code(0x887a0006),
		errors.New("capture open: Windows Graphics Capture is unavailable on this system"),
		errors.New("capture open: Cannot determine source display color mode: unknown active color space"),
		errors.New("capture open: unexpected (HRESULT -1)"),
		errors.New("capture open: invalid (HRESULT -2005270523) other failure"),
		errors.New("close capture: DXGI (HRESULT -2005270523)"),
		errors.Join(errAutomaticNoFrames, errors.New("release capture texture failed")),
		errors.Join(errors.New("capture open: cleanup failed"), code(0x887a0005)),
	} {
		if temporaryCaptureFailure(err) {
			t.Errorf("unsafe retry: %v", err)
		}
	}
}

func TestAutomaticOpenRetryBudget(t *testing.T) {
	src := automaticSource{handle: 7, pid: 3, created: 4, bounds: geometry.Rect{W: 800, H: 600}}
	now := time.Unix(100, 0)
	var g automaticWindow
	if g.observe(src, now) || !g.observe(src, now.Add(autoSettle)) {
		t.Fatal("expected a single stable candidate")
	}
	now = now.Add(autoSettle)
	err := errors.New("capture open: Capture source has an empty size")
	for _, delay := range []time.Duration{time.Second, 2 * time.Second} {
		if !g.openFailed(err, now) || g.observe(src, now.Add(delay-1)) || !g.observe(src, now.Add(delay)) {
			t.Fatalf("incorrect preflight retry at %s", delay)
		}
		now = now.Add(delay)
	}
	if g.openFailed(err, now) || g.observe(src, now.Add(time.Hour)) {
		t.Fatal("retry budget did not stop a permanently empty source")
	}
	src.direct = true
	if g.observe(src, now) || !g.observe(src, now.Add(autoSettle)) {
		t.Fatal("new direct path did not receive its own stable preflight")
	}
	if g.openFailed(errors.New("capture open: Access denied (HRESULT -2147024891)"), now) {
		t.Fatal("retry scheduled after access denial")
	}
	g.reset() // transient focus loss
	src.bounds.W++
	if g.observe(src, now) || g.observe(src, now.Add(time.Hour)) {
		t.Fatal("previous denial bypassed by focus/resize")
	}
	src.created++
	if g.observe(src, now) || !g.observe(src, now.Add(autoSettle)) {
		t.Fatal("denial transferred across process identity change")
	}
}

func TestAutomaticFrameRetryNeedsAChangeAndCleanTeardown(t *testing.T) {
	src := automaticSource{handle: 7, pid: 3, created: 4, bounds: geometry.Rect{W: 800, H: 600}}
	cfg := config.Default()
	cfg.AutoWindow = true
	cfg = automaticDraft(cfg, "test")
	for _, tc := range []struct {
		err                  error
		clean, blocked, want bool
	}{
		{errAutomaticNoFrames, true, false, true},
		{errAutomaticNoFrames, false, false, false},
		{errAutomaticNoFrames, true, true, false},
		{errors.New("capture frame: Access denied (HRESULT -2147024891)"), true, false, false},
		{errors.New("capture frame: The captured game window has closed"), true, false, true},
	} {
		var g automaticWindow
		g.frameFailed(tc.clean, tc.err, captureRecoveryGate{blocked: tc.blocked, sourceSize: src.bounds.Size()})
		if g.canRetryFrame(src) || g.allowed(cfg, true, true, false) != tc.clean {
			t.Fatalf("wrong initial suspension: %+v", tc)
		}
		moved := src
		moved.bounds.X++
		if g.canRetryFrame(moved) {
			t.Fatal("movement alone must not trigger recovery")
		}
		resized, direct := src, src
		resized.bounds.W++
		direct.direct = true
		if g.canRetryFrame(resized) != tc.want || g.canRetryFrame(direct) != tc.want {
			t.Fatalf("wrong resize/direct recovery: %+v", tc)
		}
		g.lostFocus = true
		g.reset()
		if g.canRetryFrame(src) != tc.want {
			t.Fatalf("wrong focus recovery: %+v", tc)
		}
		off := cfg
		off.Enabled = false
		g.committed(cfg, off)
		if g.canRetryFrame(direct) || g.allowed(off, true, true, false) {
			t.Fatal("off did not cancel failed-frame recovery")
		}
	}
}

func TestAutomaticStartupMigrationAndPrivacy(t *testing.T) {
	for _, tc := range []struct {
		input string
		want  bool
	}{
		{`{"enabled":false}`, true},
		{`{"enabled":true,"target":{"kind":"monitor"}}`, false},
		{`{"mode":"full","target":{"kind":"window","window_title":"private tab"}}`, true},
		{`{"enabled":true,"auto_window":false,"target":{"kind":"window","window_title":"private tab"}}`, false},
		{`{"auto_window":false,"enabled":false}`, false},
		{`{"AUTO_WINDOW":false,"enabled":false}`, false},
		{`{"enabled":false,"auto_window":true,"mode":"full","screen":{"shape":"convex"},"target":{"kind":"window","window_title":"private tab"}}`, true},
	} {
		path := filepath.Join(t.TempDir(), "config.json")
		if err := os.WriteFile(path, []byte(tc.input), 0600); err != nil {
			t.Fatal(err)
		}
		c, err := loadStartupConfig(path, true)
		if err != nil || c.AutoWindow != tc.want {
			t.Fatalf("migration %s: %+v %v", tc.input, c, err)
		}
		d := desktopStartup(c, true)
		if !tc.want && d != c || desktopStartup(c, false) != c {
			t.Fatalf("non-auto or CLI profile changed %s", tc.input)
		}
		if tc.want && (d.Enabled || d.Target.Kind != "window" || d.Target.WindowTitle != "") {
			t.Fatalf("restored an automatic title or enabled a saved source %s", tc.input)
		}
		if c.Screen.Shape == config.ShapeConvex && (d.Capture.Transfer != config.TransferDirect || d.Screen.Shape != c.Screen.Shape || dxOptions(automaticDraft(d, "game"))&16 == 0) {
			t.Fatal("automatic direct profile lost its curved screen")
		}
		if err := d.Validate(); err != nil {
			t.Fatal(err)
		}
		data, err := os.ReadFile(path)
		if err != nil || string(data) != tc.input {
			t.Fatal("migration eagerly rewrote user profile")
		}
	}
}

func TestAutomaticActiveWindowNotPersisted(t *testing.T) {
	for _, mode := range []string{"overlay", "full"} {
		for _, transfer := range []string{config.TransferGPU, config.TransferAuto, config.TransferCompatibility} {
			c := config.Default()
			c.AutoWindow, c.Enabled = true, false
			c.Mode, c.Capture.Transfer = mode, transfer
			c.Capture.AllowWindowCapture = mode == "full" || transfer == config.TransferAuto
			c.Target = config.Target{Kind: "window"}
			c.Effects.Intensity = 0.4
			next := automaticDraft(c, "private tab")
			want := c
			want.Enabled, want.Target.WindowTitle = true, "private tab"
			if transfer == config.TransferAuto {
				want.Mode = "full"
			}
			if next != want || next.Validate() != nil {
				t.Fatalf("unexpected automatic settings %+v", next)
			}
			next.Aspect.Enabled = true
			for _, emergency := range []bool{false, true} {
				disk := withoutAutomaticTarget(next)
				disk.AutoWindow = !emergency
				data, err := json.Marshal(disk)
				if err != nil || strings.Contains(string(data), "private tab") || disk.Enabled || disk.Aspect.Enabled {
					t.Fatalf("auto capture persisted source or active state %s", data)
				}
				got, err := config.Decode(data)
				if err != nil || got != disk {
					t.Fatalf("automatic profile cannot reload %s: %v", data, err)
				}
			}
		}
	}
}

func TestAutomaticPolicyAllCombinations(t *testing.T) {
	for flags := 0; flags < 256; flags++ {
		c := config.Default()
		c.AutoWindow = flags&1 != 0
		controlled := flags&2 != 0
		g := automaticWindow{paused: flags&4 != 0}
		suspended, recovery := flags&8 != 0, flags&16 != 0
		c.Aspect.Enabled = flags&32 != 0
		if flags&64 != 0 {
			c.Target.Kind = "window"
		}
		c.Enabled = flags&128 != 0
		want := flags == 3 || flags == 67 || flags == 195
		if got := g.allowed(c, controlled, suspended, recovery); got != want {
			t.Fatalf("automatic policy %08b = %t, want %t", flags, got, want)
		}
	}
}

func TestAutomaticFocusStabilityAndOff(t *testing.T) {
	var g automaticWindow
	src := automaticSource{handle: 1, pid: 2, created: 3, bounds: geometry.Rect{X: -640, W: 640, H: 480}}
	now := time.Unix(100, 0)
	changes := []automaticSource{src, src, src, src}
	changes[0].handle++
	changes[1].pid++
	changes[2].created++
	changes[3].bounds.X++
	for _, other := range changes {
		g.reset()
		if g.observe(src, now) || g.observe(src, now.Add(autoSettle-1)) || g.observe(other, now.Add(autoSettle)) {
			t.Fatal("changed HWND, PID, creation time, or geometry inherited old stability")
		}
		if !g.observe(other, now.Add(2*autoSettle)) || g.observe(other, now.Add(3*autoSettle)) {
			t.Fatal("must attempt exactly once per stable source")
		}
		if g.observe(src, now.Add(4*autoSettle)) || !g.observe(src, now.Add(5*autoSettle)) {
			t.Fatal("returning to the previous foreground did not stabilize")
		}
		if g.observe(automaticSource{}, now.Add(6*autoSettle)) || g.observe(src, now.Add(7*autoSettle)) {
			t.Fatal("excluded or hidden foreground retained stability")
		}
	}
	c := config.Default()
	c.AutoWindow = true
	active := automaticDraft(c, "Private window")
	off := active
	off.Enabled = false
	g.committed(active, off)
	for range 200 {
		g.committed(off, off)
		if g.allowed(off, true, false, false) {
			t.Fatal("settings resurrected auto after session off")
		}
	}
	g.committed(off, active)
	if !g.allowed(active, true, false, false) {
		t.Fatal("explicit On failed to resume")
	}
	g.committed(active, off)
	if !(&automaticWindow{}).allowed(off, true, false, false) {
		t.Fatal("session-only off prevented startup in another session")
	}
}

func TestAutomaticRapidFocusSeeded(t *testing.T) {
	const seed = 482716
	r := rand.New(rand.NewSource(seed))
	var g automaticWindow
	now := time.Unix(100, 0)
	var last automaticSource
	var started time.Time
	fired := false
	for i := 0; i < 10000; i++ {
		now = now.Add(time.Duration(r.Intn(170)) * time.Millisecond)
		src := last
		switch r.Intn(10) {
		case 0:
			src = automaticSource{}
		case 1, 2:
			src = automaticSource{handle: uintptr(r.Intn(5) + 1), pid: 4, created: uint64(r.Intn(3) + 1), bounds: geometry.Rect{W: 960, H: 720}}
		case 3:
			src.bounds.X++
		}
		if src != last || src.handle == 0 {
			last, started, fired = src, now, false
		}
		want := src.handle != 0 && !fired && now.Sub(started) >= autoSettle
		if got := g.observe(src, now); got != want {
			t.Fatalf("seed=%d step=%d got=%t want=%t", seed, i, got, want)
		}
		fired = fired || want
	}
}

func TestAutomaticFailureDoesNotRearmOrdinaryOff(t *testing.T) {
	c := config.Default()
	c.AutoWindow = true
	active := automaticDraft(c, "game")
	g := automaticWindow{sourceFailed: true}
	if !g.allowed(active, true, true, false) || g.allowed(active, true, true, true) {
		t.Fatal("a clean per-window failure only allows switching to a new source without recovery")
	}
	off := active
	off.Enabled = false
	g.committed(active, off)
	if g.allowed(off, true, false, false) || g.sourceFailed {
		t.Fatal("a per-window failure overrode explicit Off")
	}
	if !staleAutomaticSource(active, active, true) || staleAutomaticSource(active, active, false) {
		t.Fatal("same-title switch was not distinguished")
	}
	manual := active
	manual.AutoWindow = false
	if staleAutomaticSource(active, manual, true) {
		t.Fatal("explicit window selection blocked")
	}
}

func TestAutomaticStreamRecoveryAfterDelayedStart(t *testing.T) {
	var g automaticWindow
	c := config.Default()
	c.AutoWindow = true
	c = automaticDraft(c, "loading")
	now := time.Unix(100, 0)
	for i, delay := range []time.Duration{time.Second, 2 * time.Second} {
		g.frameFailed(true, errAutomaticNoFrames, captureRecoveryGate{})
		if !g.scheduleFrameRetry(now) || g.scheduleFrameRetry(now) {
			t.Fatal("expected one pending retry")
		}
		g.reset() // transient focus/geometry observation
		if g.frameRetryDue(now.Add(delay-1)) || !g.frameRetryDue(now.Add(delay)) {
			t.Fatalf("bad stream backoff %d", i)
		}
		now = now.Add(delay)
		g.committedSource(c, c, true)
		g.presented(now)
		if g.streamRetries != i+1 || g.frameRetryDue(now.Add(time.Hour)) || !g.retryFrameAt.IsZero() {
			t.Fatal("an open or a single frame must not reset the budget or requeue a deadline")
		}
	}
	g.frameFailed(true, errAutomaticNoFrames, captureRecoveryGate{})
	if g.scheduleFrameRetry(now) {
		t.Fatal("unbounded automatic restarts")
	}
	g.committedSource(c, c, true)
	g.presented(now)
	g.presented(now.Add(captureRelapseWindow))
	if g.streamRetries != 0 {
		t.Fatal("healthy stream did not renew retry budget")
	}
	g.frameFailed(true, errAutomaticNoFrames, captureRecoveryGate{})
	if !g.scheduleFrameRetry(now) {
		t.Fatal("next failure after recovery not retried")
	}
	g.committedSource(c, c, false)
	if g.streamRetries != 0 || !g.retryFrameAt.IsZero() {
		t.Fatal("new source inherited a failed stream")
	}
}

func TestAutomaticStreamRecoverySafety(t *testing.T) {
	for _, tc := range []struct {
		clean, blocked, paused bool
		err                    error
	}{
		{false, false, false, errAutomaticNoFrames},
		{true, true, false, errAutomaticNoFrames},
		{true, false, true, errAutomaticNoFrames},
		{true, false, false, errors.New("capture frame: access denied")},
		{true, false, false, errors.Join(errAutomaticNoFrames, errors.New("close failed"))},
	} {
		g := automaticWindow{paused: tc.paused}
		g.frameFailed(tc.clean, tc.err, captureRecoveryGate{blocked: tc.blocked})
		if g.scheduleFrameRetry(time.Now()) || g.frameRetryDue(time.Now().Add(time.Hour)) {
			t.Fatalf("retry permitted after unsafe failure %+v", tc)
		}
	}
}
