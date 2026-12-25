package deej

import (
	"errors"
	"io"
	"net"
	"strings"
	"testing"
	"time"

	"github.com/jacobsa/go-serial/serial"
	"go.uber.org/zap"
)

func inputFixture(t *testing.T, yaml string) *Deej {
	t.Helper()
	logger := zap.NewNop().Sugar()
	cfg, err := NewConfig(logger, nil)
	if err != nil {
		t.Fatal(err)
	}
	if err := cfg.userConfig.ReadConfig(strings.NewReader(yaml)); err != nil {
		t.Fatal(err)
	}
	if err := cfg.populateFromVipers(); err != nil {
		t.Fatal(err)
	}
	return &Deej{config: cfg, logger: logger}
}

func TestInputSelection(t *testing.T) {
	d := inputFixture(t, "slider_mapping:\n  0: master\ncom_port: COM7\nbaud_rate: 115200\n")
	src, err := newInput(d)
	if err != nil {
		t.Fatal(err)
	}
	if _, ok := src.(*SerialIO); !ok || d.config.ConnectionInfo.COMPort != "COM7" || d.config.ConnectionInfo.BaudRate != 115200 {
		t.Fatal("legacy USB configuration changed")
	}
	if targets, ok := d.config.SliderMapping.get(0); !ok || len(targets) != 1 || targets[0] != "master" {
		t.Fatalf("lost mapping: %v", targets)
	}
	for _, mode := range []string{"ble", "typo"} {
		d.config.userConfig.Set("input", mode)
		d.config.userConfig.Set("com_port", "COM9")
		if d.config.populateFromVipers() == nil || d.config.Input != inputSerial || d.config.ConnectionInfo.COMPort != "COM7" {
			t.Fatal("invalid reload replaced the active configuration")
		}
	}

	ble := inputFixture(t, "input: ble\nble_address: ABCDEF012345\n")
	if ble.config.ConnectionInfo.COMPort != "" || ble.config.ConnectionInfo.BaudRate != 0 {
		t.Fatal("BLE inherited serial defaults")
	}
	ble.config.userConfig.Set("ble_address", "1234")
	if ble.config.populateFromVipers() == nil {
		t.Fatal("accepted invalid BLE address")
	}
	if ble.config.BLEAddress != "ABCDEF012345" {
		t.Fatal("lost BLE address")
	}
}

func TestSerialInputLifecycle(t *testing.T) {
	d := inputFixture(t, "input: serial\nnoise_reduction: high\n")
	src, err := newInput(d)
	if err != nil {
		t.Fatal(err)
	}
	d.config.reloadInput = src.Reload
	var peer net.Conn
	var opens []serial.OpenOptions
	src.(*SerialIO).open = func(opts serial.OpenOptions) (io.ReadWriteCloser, error) {
		opens = append(opens, opts)
		local, remote := net.Pipe()
		peer = remote
		t.Cleanup(func() { remote.Close() })
		return local, nil
	}
	events := src.SubscribeToSliderMoveEvents()
	if err := src.Start(); err != nil {
		t.Fatal(err)
	}
	reload := func() {
		t.Helper()
		if err := d.config.onConfigReloaded(); err != nil {
			t.Fatal(err)
		}
	}
	send := func(line string) {
		t.Helper()
		peer.SetWriteDeadline(time.Now().Add(2 * time.Second))
		if _, err := io.WriteString(peer, line); err != nil {
			t.Fatal(err)
		}
	}
	expect := func(value float32) {
		t.Helper()
		select {
		case event := <-events:
			if event.Generation != d.config.generation || event.SliderID != 0 || event.PercentValue != value {
				t.Fatalf("got %+v, want slider 0 at %v", event, value)
			}
		case <-time.After(2 * time.Second):
			t.Fatal("missing slider event")
		}
	}
	send("0\r\n31\r\n1023\r\n")
	expect(0)
	expect(1) // 3% movement suppressed by high noise reduction

	d.config.NoiseReductionLevel = "default"
	reload()
	send("0\r\n31\r\n")
	expect(0)
	expect(0.03) // the same movement passes the default threshold

	reload()
	send("31\r\n")
	expect(0.03)
	d.config.InvertSliders = true
	reload()
	send("1023\r\n")
	expect(0)
	if len(opens) != 1 || opens[0].PortName != "COM4" || opens[0].BaudRate != 9600 {
		t.Fatalf("unexpected opens: %v", opens)
	}

	old := peer
	d.config.ConnectionInfo.COMPort = "COM8"
	reload()
	if len(opens) != 2 || opens[1].PortName != "COM8" {
		t.Fatalf("port change not applied: %v", opens)
	}
	old.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := old.Read(make([]byte, 1)); err != io.EOF {
		t.Fatalf("old port still open: %v", err)
	}
	sio := src.(*SerialIO)
	peer.Close()
	select {
	case <-sio.done:
	case <-time.After(2 * time.Second):
		t.Fatal("EOF did not terminate delivery")
	}
	open := sio.open
	busy := errors.New("port busy")
	sio.open = func(serial.OpenOptions) (io.ReadWriteCloser, error) {
		return nil, busy
	}
	if err := d.config.onConfigReloaded(); !errors.Is(err, busy) {
		t.Fatalf("missing reconnect failure: %v", err)
	}
	sio.open = open
	reload()
	if len(opens) != 3 || opens[2].PortName != "COM8" {
		t.Fatalf("same-port retry failed: %v", opens)
	}
	send("1023\r\n0\r\n")
	expect(0)
	// Stop must also work when the next event has no waiting receiver.
	done := make(chan struct{})
	go func() {
		src.Stop()
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("stop blocked")
	}
	reload()
	if len(opens) != 3 {
		t.Fatal("reload reopened a stopped input")
	}
}

func TestReloadOrdersSessionsBeforeInput(t *testing.T) {
	cfg := inputFixture(t, "input: serial\n").config
	ready := false
	failed := errors.New("session discovery failed")
	cfg.refreshSessions = func() error {
		return failed
	}
	cfg.reloadInput = func() error {
		if !ready {
			t.Fatal("input reset before session discovery completed")
		}
		ready = false
		return nil
	}
	if err := cfg.onConfigReloaded(); !errors.Is(err, failed) {
		t.Fatalf("missing session error: %v", err)
	}
	cfg.refreshSessions = func() error {
		ready = true
		return nil
	}
	if err := cfg.onConfigReloaded(); err != nil || ready {
		t.Fatalf("input was not reset after session discovery: %v", err)
	}
}

type reloadSession struct {
	key      string
	volume   float32
	released bool
}

func (s *reloadSession) Key() string        { return s.key }
func (s *reloadSession) GetVolume() float32 { return s.volume }
func (s *reloadSession) Release()           { s.released = true }
func (s *reloadSession) SetVolume(v float32) error {
	s.volume = v
	return nil
}

type reloadFinder struct {
	session Session
	err     error
}

func (f *reloadFinder) Release() error { return nil }
func (f *reloadFinder) GetAllSessions() ([]Session, error) {
	if f.err != nil {
		return nil, f.err
	}
	return []Session{f.session}, nil
}

func TestReloadPreservesSessionsAndRejectsOldEvents(t *testing.T) {
	d := inputFixture(t, "slider_mapping:\n  0: master\ncom_port: COM7\n")
	cfg := d.config
	old := &reloadSession{key: "master"}
	next := &reloadSession{key: "music.exe"}
	finder := &reloadFinder{session: old}
	m, err := newSessionMap(d, d.logger, finder)
	if err != nil {
		t.Fatal(err)
	}
	if err := m.getAndAddSessions(); err != nil {
		t.Fatal(err)
	}
	defer m.clear()
	cfg.refreshSessions = func() error { return m.refreshSessionsLocked(true) }
	load := func() error {
		if err := cfg.userConfig.ReadConfig(strings.NewReader("slider_mapping:\n  0: music.exe\ncom_port: COM8\ninvert_sliders: true\n")); err != nil {
			return err
		}
		return cfg.populateFromVipers()
	}

	pending := SliderMoveEvent{SliderID: 0, PercentValue: 0.5, Generation: cfg.generation}
	finder.err = errors.New("device unavailable")
	if err := cfg.applyReload(load); !errors.Is(err, finder.err) {
		t.Fatalf("expected discovery error, got %v", err)
	}
	if old.released || cfg.ConnectionInfo.COMPort != "COM7" || cfg.InvertSliders || cfg.generation != pending.Generation {
		t.Fatal("failed discovery changed the active configuration or released its session")
	}
	m.handleSliderMoveEvent(pending)
	if old.volume != 0.5 {
		t.Fatal("previous mapping stopped working after failed discovery")
	}

	finder.session, finder.err = next, nil
	if err := cfg.applyReload(load); err != nil {
		t.Fatal(err)
	}
	if !old.released || cfg.ConnectionInfo.COMPort != "COM8" || !cfg.InvertSliders {
		t.Fatal("successful retry did not replace the previous configuration")
	}
	m.handleSliderMoveEvent(pending)
	if next.volume != 0 {
		t.Fatal("old event reached the new target")
	}
	pending.Generation = cfg.generation
	m.handleSliderMoveEvent(pending)
	if next.volume != 0.5 {
		t.Fatal("current event did not reach the new target")
	}
}

func TestQueuedSerialFrameDoesNotConsumeReset(t *testing.T) {
	d := inputFixture(t, "input: serial\n")
	sio, err := NewSerialIO(d, d.logger)
	if err != nil {
		t.Fatal(err)
	}
	d.config.generation++
	sio.resetFilter()
	sio.handleFrame(d.logger, serialFrame{line: "512\r\n", generation: 0})
	if !sio.reset || sio.lastKnownNumSliders != 0 {
		t.Fatal("old frame changed filter state")
	}
	sio.handleFrame(d.logger, serialFrame{line: "512\r\n", generation: d.config.generation})
	if sio.reset || sio.lastKnownNumSliders != 1 {
		t.Fatal("new frame did not initialize the filter")
	}
}
