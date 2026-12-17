package deej

import (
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

	ble := inputFixture(t, "input: ble\n")
	if ble.config.ConnectionInfo.COMPort != "" || ble.config.ConnectionInfo.BaudRate != 0 {
		t.Fatal("BLE inherited serial defaults")
	}
	if src, err := newInput(ble); err == nil || src != nil || !strings.Contains(err.Error(), "BLE") {
		t.Fatalf("expected explicit BLE error without serial fallback, got %T, %v", src, err)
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
			if event.SliderID != 0 || event.PercentValue != value {
				t.Fatalf("got %+v, want slider 0 at %v", event, value)
			}
		case <-time.After(2 * time.Second):
			t.Fatal("missing slider event")
		}
	}
	send("0\r\n30\r\n1023\r\n")
	expect(0)
	expect(1) // 2% movement suppressed by high noise reduction

	d.config.onConfigReloaded()
	send("1023\r\n")
	expect(1)
	d.config.InvertSliders = true
	d.config.onConfigReloaded()
	send("1023\r\n")
	expect(0)
	if len(opens) != 1 || opens[0].PortName != "COM4" || opens[0].BaudRate != 9600 {
		t.Fatalf("unexpected opens: %v", opens)
	}

	old := peer
	d.config.ConnectionInfo.COMPort = "COM8"
	d.config.onConfigReloaded()
	if len(opens) != 2 || opens[1].PortName != "COM8" {
		t.Fatalf("port change not applied: %v", opens)
	}
	old.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := old.Read(make([]byte, 1)); err != io.EOF {
		t.Fatalf("old port still open: %v", err)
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
	d.config.onConfigReloaded()
	if len(opens) != 2 {
		t.Fatal("reload reopened a stopped input")
	}
}
