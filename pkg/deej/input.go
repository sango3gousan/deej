package deej

import (
	"fmt"
	"runtime"
)

const (
	inputSerial = "serial"
	inputBLE    = "ble"
)

// Subscribe before Start. Reload preserves subscriptions across reconnects.
type sliderInput interface {
	Start() error
	Stop()
	Reload() error
	SubscribeToSliderMoveEvents() chan SliderMoveEvent
}

// SliderMoveEvent represents a single slider move captured by deej
type SliderMoveEvent struct {
	SliderID     int
	PercentValue float32
	Generation   uint64
}

func newInput(d *Deej) (sliderInput, error) {
	switch d.config.Input {
	case inputSerial:
		return NewSerialIO(d, d.logger)
	case inputBLE:
		if runtime.GOOS != "windows" {
			return nil, fmt.Errorf("BLE input requires Windows")
		}
		return nil, fmt.Errorf("BLE input is not implemented yet (issue #4)")
	default:
		return nil, fmt.Errorf("unknown input %q", d.config.Input)
	}
}
