//go:build windows

package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unsafe"

	"github.com/aiwaki/lumatape/internal/locale"
	"github.com/aiwaki/lumatape/internal/platform/win32"
)

func comparisonMode() string {
	if len(os.Args) == 2 {
		switch os.Args[1] {
		case "--compare-cpu":
			return "cpu"
		case "--compare-gpu":
			return "gpu"
		}
	}
	if len(os.Args) == 1 {
		exe, err := os.Executable()
		if err == nil {
			switch strings.ToLower(filepath.Base(exe)) {
			case "compare-cpu.exe":
				return "cpu"
			case "compare-gpu.exe":
				return "gpu"
			}
		}
	}
	return ""
}

func compareMain(mode string) int {
	err := compareCapture(mode == "cpu")
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
	}
	if len(os.Args) == 1 {
		fmt.Println(locale.Text("Нажми Enter, чтобы закрыть окно.", "Press Enter to close."))
		_, _ = bufio.NewReader(os.Stdin).ReadString('\n')
	}
	if err != nil {
		return 1
	}
	return 0
}

func checkDesktop() error {
	shell, _, _ := user32.NewProc("GetShellWindow").Call()
	if shell == 0 {
		return errors.New(locale.Text("Запусти проверку на рабочем столе Windows.", "Run this check on the interactive Windows desktop."))
	}
	processes, err := syscall.CreateToolhelp32Snapshot(syscall.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return err
	}
	defer syscall.CloseHandle(processes)
	var p syscall.ProcessEntry32
	p.Size = uint32(unsafe.Sizeof(p))
	for err = syscall.Process32First(processes, &p); err == nil; err = syscall.Process32Next(processes, &p) {
		switch strings.ToLower(syscall.UTF16ToString(p.ExeFile[:])) {
		case "lumatape.exe", "lumatape-engine.exe", "lumatape-controlled.exe":
			return errors.New(locale.Text("Сначала выйди из LumaTape через трей.", "Quit LumaTape from the tray first."))
		}
	}
	if !errors.Is(err, syscall.ERROR_NO_MORE_FILES) {
		return err
	}
	return nil
}

func compareCapture(cpu bool) error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	root := filepath.Dir(exe)
	engine := filepath.Join(root, "engine", "lumatape-engine.exe")
	card := filepath.Join(root, "engine", "lumatape-testcard.exe")
	for _, file := range []string{engine, card, filepath.Join(root, "engine", "lumatape_capture.dll"), filepath.Join(root, "engine", "glfw3.dll")} {
		if _, err := os.Stat(file); err != nil {
			return err
		}
	}
	if err = checkDesktop(); err != nil {
		return err
	}
	runs := comparisonRuns[:]
	prefix := "LumaTape-GPU-"
	if cpu {
		runs = []captureRun{{name: "cpu", cpu: true}}
		prefix = "LumaTape-CPU-"
	}
	out, err := os.MkdirTemp("", prefix)
	if err != nil {
		return err
	}
	if cpu {
		fmt.Println(locale.Text("Проверка CPU займёт около 30 секунд. Оставь тестовое окно на переднем плане.", "The CPU check takes about 30 seconds. Keep the test card in front."))
	} else {
		fmt.Println(locale.Text("Три прогона займут около полутора минут. Оставь тестовое окно на переднем плане.", "Three runs take about 90 seconds. Keep the test card in front."))
	}
	fmt.Println(locale.Text("Локальная папка проверки", "Local test directory"), out)
	var report []comparisonRow
	for i, r := range runs {
		fmt.Printf("%d/%d  %s\n", i+1, len(runs), r.name)
		if i > 0 {
			if err = checkDesktop(); err != nil {
				return err
			}
		}
		dir := filepath.Join(out, r.name)
		rows, err := r.measure(exe, engine, card, dir)
		if err != nil {
			return fmt.Errorf("%s: %w", r.name, err)
		}
		for _, row := range rows {
			fmt.Printf("  %-9s    Paints %5.1f    Fresh %5.1f    Presented %5.1f\n", row.Stage, row.Paints, row.Fresh, row.Presented)
		}
		report = append(report, rows...)
	}
	if !cpu && (report[0].WgcUs < 0 || report[3].WgcUs < 0 || report[0].WgcUs == report[3].WgcUs) {
		fmt.Println(locale.Text("Windows не подтвердила разницу интервалов захвата.", "Windows did not report two distinct capture intervals."))
	}
	if !cpu && report[3].Pacing == "timer" {
		fmt.Println(locale.Text("Во втором прогоне уже работал таймер.", "The second run already used timer pacing."))
	}
	path := filepath.Join(out, "comparison.json")
	if err = saveCapabilityEvidence(out, "comparison", report); err != nil {
		return err
	}
	fmt.Println(locale.Text("Для отчёта достаточно этого файла", "Share only this file"), path)
	return nil
}

func (r captureRun) measure(exe, engine, card, dir string) ([]comparisonRow, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 180*time.Second)
	defer cancel()
	test := exec.CommandContext(ctx, card, "--capture-smoke", "--smoke-fps", "240", "--width", "960", "--height", "720")
	test.Dir = filepath.Dir(card)
	if err := test.Start(); err != nil {
		return nil, err
	}
	done := make(chan error, 1)
	go func() { done <- test.Wait(); close(done) }()
	// On failure cancel only our own fixture via its process handle. The helper
	// closes its private control pipe on exit. Never close another app by name.
	defer func() { cancel(); <-done }()
	deadline := time.Now().Add(15 * time.Second)
	for {
		select {
		case <-done:
			return nil, errors.New("test card exited before startup")
		default:
		}
		hwnd := win32.Foreground()
		if hwnd != 0 && win32.SameProcess(hwnd, uint32(test.Process.Pid)) {
			if _, err := capturePaints(hwnd); err == nil {
				break
			}
		}
		if time.Now().After(deadline) {
			return nil, errors.New(locale.Text("Тестовое окно не стало активным. Запусти проверку ещё раз и нажми на него.", "The test card was not active. Try again and click the test card."))
		}
		time.Sleep(100 * time.Millisecond)
	}
	args := []string{"--case", "capture-health", "--engine", engine, "--target-pid", strconv.Itoa(test.Process.Pid), "--target-exe", card, "--output", dir, "--transfer", r.transfer()}
	if r.timer {
		args = append(args, "--gpu-pacing", "timer")
	}
	child := exec.CommandContext(ctx, exe, args...)
	child.Dir = filepath.Dir(exe)
	child.Env = r.environment(os.Environ())
	result, err := child.CombinedOutput()
	if err != nil {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		for _, line := range bytes.Split(result, []byte{'\n'}) {
			var msg struct{ Event, Data string }
			if json.Unmarshal(line, &msg) == nil && msg.Event == "failed" {
				return nil, errors.New(msg.Data)
			}
		}
		return nil, err
	}
	select {
	case err := <-done:
		if err != nil {
			return nil, err
		}
	case <-time.After(10 * time.Second):
		return nil, errors.New("test card did not close")
	}
	data, err := os.ReadFile(filepath.Join(dir, "capture-health-summary.json"))
	if err != nil {
		return nil, err
	}
	return r.rows(data)
}
