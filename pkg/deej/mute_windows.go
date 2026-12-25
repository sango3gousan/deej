package deej

import (
	"errors"
	"syscall"
	"unsafe"

	ole "github.com/go-ole/go-ole"
	wca "github.com/moutend/go-wca"
)

// The pinned go-wca uses a uint32 for an LPWSTR output and a Go bool
// for a Win32 BOOL output. Use the native widths on both 386 and amd64.
func audioID(object unsafe.Pointer, method uintptr) (string, error) {
	var id *uint16
	hr, _, _ := syscall.Syscall(method, 2, uintptr(object), uintptr(unsafe.Pointer(&id)), 0)
	if hr != 0 {
		return "", ole.NewError(hr)
	}
	if id == nil {
		return "", errors.New("missing audio ID")
	}
	defer ole.CoTaskMemFree(uintptr(unsafe.Pointer(id)))
	if value := ole.LpOleStrToString(id); value != "" {
		return value, nil
	}
	return "", errors.New("empty audio ID")
}

func readMute(object unsafe.Pointer, method uintptr) (bool, error) {
	var muted int32
	hr, _, _ := syscall.Syscall(method, 2, uintptr(object), uintptr(unsafe.Pointer(&muted)), 0)
	if hr != 0 {
		return false, ole.NewError(hr)
	}
	return muted != 0, nil
}

func (s *wcaSession) muteID() string {
	if s.instanceID == "" {
		id, err := audioID(unsafe.Pointer(s.control), s.control.VTable().GetSessionInstanceIdentifier)
		if err != nil {
			s.logger.Warnw("Cannot identify audio session", "error", err)
			return ""
		}
		s.instanceID = "session:" + id
	}
	return s.instanceID
}

func (s *wcaSession) getMute() (bool, error) {
	var state uint32
	if err := s.control.GetState(&state); err != nil {
		return false, err
	}
	if state == wca.AudioSessionStateExpired {
		return false, errRefreshSessions
	}
	return readMute(unsafe.Pointer(s.volume), s.volume.VTable().GetMute)
}

func (s *wcaSession) setMute(on bool) error {
	return s.volume.SetMute(on, s.eventCtx)
}

func (s *masterSession) muteID() string { return s.deviceID }

func (s *masterSession) getMute() (bool, error) {
	if s.stale {
		return false, errRefreshSessions
	}
	return readMute(unsafe.Pointer(s.volume), s.volume.VTable().GetMute)
}

func (s *masterSession) setMute(on bool) error {
	if s.stale {
		return errRefreshSessions
	}
	return s.volume.SetMute(on, s.eventCtx)
}
