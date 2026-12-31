//go:build windows

package win32

import (
	"fmt"
	"path/filepath"
	"syscall"
	"unsafe"
)

// CaptureSourceAllowed is shared by enumeration and the capture/selection
// boundary. The shell and projection worker live in other processes, so a
// current-PID exclusion alone cannot reject their service surfaces. Titles,
// visibility and cloaking do not affect this structural capture boundary.
func CaptureSourceAllowed(hwnd uintptr) bool {
	return captureWindowInfo(hwnd).captureAllowed()
}

// AutomaticWindow reads only the stable foreground source. Unknown process
// identity, inaccessible windows and explicit display exclusions fail closed.
// No executable path is retained or logged.
func AutomaticWindow(hwnd uintptr, controller uint32) (Window, uint64, bool) {
	if hwnd == 0 || controller == 0 || hwnd != Foreground() {
		return Window{}, 0, false
	}
	w := sourceInfo(hwnd)
	if !w.topLevelApp() || w.processID == controller || !Visible(hwnd) {
		return Window{}, 0, false
	}
	var affinity uint32
	if call("GetWindowDisplayAffinity", hwnd, uintptr(unsafe.Pointer(&affinity))) != 0 && affinity != 0 {
		return Window{}, 0, false
	}
	stamp, alive, err := ProcessIdentity(w.processID)
	image := processImageName(w.processID)
	if err != nil || !alive || stamp == 0 || !w.automatic(controller, image) {
		return Window{}, 0, false
	}
	if !SameProcess(hwnd, w.processID) || hwnd != Foreground() {
		return Window{}, 0, false
	}
	// Some borderless games keep their caption empty. This label is for
	// the current session only. It must never resolve by executable name.
	if !w.listed() {
		w.title = fmt.Sprintf("%s · PID %d", image, w.processID)
	}
	return Window{Handle: hwnd, Title: w.title, PID: w.processID}, stamp, true
}

func processImageName(pid uint32) string {
	h, _, _ := kernel32.NewProc("OpenProcess").Call(0x1000, 0, uintptr(pid)) // PROCESS_QUERY_LIMITED_INFORMATION
	if h == 0 {
		return ""
	}
	defer kernel32.NewProc("CloseHandle").Call(h)
	var name [32768]uint16
	n := uint32(len(name))
	ok, _, _ := kernel32.NewProc("QueryFullProcessImageNameW").Call(h, 0, uintptr(unsafe.Pointer(&name[0])), uintptr(unsafe.Pointer(&n)))
	if ok == 0 || n == 0 || n >= uint32(len(name)) {
		return ""
	}
	return filepath.Base(syscall.UTF16ToString(name[:n]))
}

func captureWindowInfo(hwnd uintptr) sourceWindowInfo {
	var class [256]uint16
	if call("GetClassNameW", hwnd, uintptr(unsafe.Pointer(&class[0])), uintptr(len(class))) == 0 {
		return sourceWindowInfo{}
	}
	return sourceWindowInfo{
		className:     syscall.UTF16ToString(class[:]),
		style:         call("GetWindowLongPtrW", hwnd, ^uintptr(15)), // GWL_STYLE
		extendedStyle: call("GetWindowLongPtrW", hwnd, ^uintptr(19)), // GWL_EXSTYLE
		shellWindow:   hwnd == call("GetShellWindow") || hwnd == call("GetDesktopWindow"),
	}
}
