package deej

import (
	"context"
	"encoding/binary"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"sync"
	"syscall"
	"time"

	"go.uber.org/zap"
)

type bleSnapshot struct {
	volume  [5]uint16
	mute    byte
	battery byte
}

func decodeBLE(data []byte) (bleSnapshot, bool) {
	var s bleSnapshot
	if len(data) != 12 || data[10]&0xe0 != 0 || (data[11] > 100 && data[11] != 255) {
		return s, false
	}
	for i := range s.volume {
		s.volume[i] = binary.LittleEndian.Uint16(data[i*2:])
		if s.volume[i] > 1023 {
			return bleSnapshot{}, false
		}
	}
	s.mute, s.battery = data[10], data[11]
	return s, true
}

type bleInput struct {
	config    *CanonicalConfig
	logger    *zap.SugaredLogger
	helper    string
	consumers []chan SliderMoveEvent
	connect   func(context.Context, string, func([]byte)) error
	retry     time.Duration

	mu     sync.Mutex
	cancel context.CancelFunc
	done   chan struct{}
}

func newBLEInput(d *Deej) (sliderInput, error) {
	exe, err := os.Executable()
	if err != nil {
		return nil, err
	}
	helper := filepath.Join(filepath.Dir(exe), "deej-ble.exe")
	if _, err := os.Stat(helper); err != nil {
		return nil, fmt.Errorf("BLE helper required next to deej.exe: %w", err)
	}
	b := &bleInput{config: d.config, logger: d.logger.Named("ble"), helper: helper, retry: time.Second}
	b.connect = b.receive
	return b, nil
}

func (b *bleInput) SubscribeToSliderMoveEvents() chan SliderMoveEvent {
	ch := make(chan SliderMoveEvent)
	b.consumers = append(b.consumers, ch)
	return ch
}

func (b *bleInput) Start() error {
	b.mu.Lock()
	defer b.mu.Unlock()
	if b.cancel == nil {
		b.startLocked()
	}
	return nil
}

func (b *bleInput) startLocked() {
	ctx, cancel := context.WithCancel(context.Background())
	b.cancel, b.done = cancel, make(chan struct{})
	go b.run(ctx, b.config.BLEAddress, b.config.generation, b.config.InvertSliders)
}

func (b *bleInput) stopLocked() {
	if b.cancel != nil {
		b.cancel()
		<-b.done
		b.cancel = nil
	}
}

func (b *bleInput) Stop() {
	b.mu.Lock()
	defer b.mu.Unlock()
	b.stopLocked()
}

func (b *bleInput) Reload() error {
	b.mu.Lock()
	defer b.mu.Unlock()
	if b.cancel != nil {
		b.stopLocked()
		b.startLocked()
	}
	return nil
}

func (b *bleInput) run(ctx context.Context, address string, generation uint64, invert bool) {
	defer close(b.done)
	for ctx.Err() == nil {
		link, disconnect := context.WithCancel(ctx)
		var last bleSnapshot
		seen := false
		// connect delivers frames synchronously and joins the helper before returning.
		err := b.connect(ctx, address, func(data []byte) {
			s, valid := decodeBLE(data)
			if !valid || (seen && last == s) {
				return
			}
			if !seen {
				b.logger.Infow("BLE synchronized", "address", address)
			}
			b.logger.Debugw("BLE snapshot", "volume", s.volume, "mute", s.mute, "battery", s.battery)
			frame := &wirelessFrame{link: link, mute: s.mute, switches: last.mute ^ s.mute, sync: !seen}
			for i, raw := range s.volume {
				if !seen || last.volume[i] != raw {
					frame.moved |= 1 << i
				}
				if invert {
					raw = 1023 - raw
				}
				frame.volume[i] = float32(raw) / 1023
			}
			last, seen = s, true
			if frame.moved == 0 && frame.switches == 0 {
				return // battery only
			}
			for _, ch := range b.consumers {
				select {
				case ch <- SliderMoveEvent{Frame: frame, Generation: generation}:
				case <-ctx.Done():
					return
				}
			}
		})
		disconnect()
		if ctx.Err() != nil {
			return
		}
		b.logger.Warnw("BLE disconnected, retrying", "error", err)
		select {
		case <-ctx.Done():
			return
		case <-time.After(b.retry):
		}
	}
}

type bleLog struct{ logger *zap.SugaredLogger }

func (l bleLog) Write(data []byte) (int, error) {
	l.logger.Info(string(data))
	return len(data), nil
}

func (b *bleInput) receive(ctx context.Context, address string, accept func([]byte)) error {
	cmd := exec.Command(b.helper, address)
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
	cmd.Stderr = bleLog{b.logger}
	in, err := cmd.StdinPipe()
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	defer out.Close()
	if err := cmd.Start(); err != nil {
		return err
	}
	// Give WinRT time to disable Notify. Bound shutdown even if a GATT
	// operation is stuck or the peripheral has gone out of range.
	done := make(chan struct{})
	defer close(done)
	go func() {
		select {
		case <-done:
			return
		case <-ctx.Done():
			in.Close()
		}
		select {
		case <-done:
		case <-time.After(3 * time.Second):
			cmd.Process.Kill()
		}
	}()

	var data [12]byte
	for {
		if _, err := io.ReadFull(out, data[:]); err != nil {
			break
		}
		if ctx.Err() == nil {
			accept(data[:])
		}
	}
	return cmd.Wait()
}
