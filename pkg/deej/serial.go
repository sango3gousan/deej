package deej

import (
	"bufio"
	"errors"
	"fmt"
	"io"
	"os"
	"regexp"
	"strconv"
	"strings"
	"sync"

	"github.com/jacobsa/go-serial/serial"
	"go.uber.org/zap"

	"github.com/omriharel/deej/pkg/deej/util"
)

// SerialIO provides a deej-aware abstraction layer to managing serial I/O
type SerialIO struct {
	deej   *Deej
	logger *zap.SugaredLogger

	mu          sync.Mutex
	stopped     bool
	open        func(serial.OpenOptions) (io.ReadWriteCloser, error)
	connOptions serial.OpenOptions
	conn        io.ReadWriteCloser
	cancel      chan struct{}
	done        chan struct{}

	filterMu   sync.Mutex
	generation uint64
	reset      bool
	invert     bool
	noise      string

	lastKnownNumSliders        int
	currentSliderPercentValues []float32

	sliderMoveConsumers []chan SliderMoveEvent
}

var expectedLinePattern = regexp.MustCompile(`^\d{1,4}(\|\d{1,4})*\r\n$`)

// NewSerialIO creates a SerialIO instance that uses the provided deej
// instance's connection info to establish communications with the arduino chip
func NewSerialIO(deej *Deej, logger *zap.SugaredLogger) (*SerialIO, error) {
	logger = logger.Named("serial")

	sio := &SerialIO{
		deej:   deej,
		logger: logger,
		open:   serial.Open,
	}

	logger.Debug("Created serial i/o instance")

	return sio, nil
}

// Start attempts to connect to our arduino chip
func (sio *SerialIO) Start() error {
	sio.mu.Lock()
	defer sio.mu.Unlock()
	sio.stopped = false
	return sio.start()
}

func (sio *SerialIO) start() error {
	if sio.conn != nil {
		return errors.New("serial: connection already active")
	}

	// set minimum read size according to platform (0 for windows, 1 for linux)
	// this prevents a rare bug on windows where serial reads get congested,
	// resulting in significant lag
	minimumReadSize := 0
	if util.Linux() {
		minimumReadSize = 1
	}

	sio.connOptions = serial.OpenOptions{
		PortName:        sio.deej.config.ConnectionInfo.COMPort,
		BaudRate:        uint(sio.deej.config.ConnectionInfo.BaudRate),
		DataBits:        8,
		StopBits:        1,
		MinimumReadSize: uint(minimumReadSize),
	}

	sio.logger.Debugw("Attempting serial connection",
		"comPort", sio.connOptions.PortName,
		"baudRate", sio.connOptions.BaudRate,
		"minReadSize", minimumReadSize)

	conn, err := sio.open(sio.connOptions)
	if err != nil {

		sio.logger.Warnw("Failed to open serial connection", "error", err)
		switch {
		case errors.Is(err, os.ErrPermission):
			return fmt.Errorf("%s is busy. Close other serial monitors or deej instances: %w", sio.connOptions.PortName, err)
		case errors.Is(err, os.ErrNotExist):
			return fmt.Errorf("%s not found. Check com_port in config.yaml: %w", sio.connOptions.PortName, err)
		}
		return fmt.Errorf("open serial connection: %w", err)
	}

	sio.conn = conn
	namedLogger := sio.logger.Named(strings.ToLower(sio.connOptions.PortName))

	namedLogger.Infow("Connected", "conn", sio.conn)
	sio.cancel = make(chan struct{})
	sio.done = make(chan struct{})
	sio.resetFilter()

	go func() {
		defer close(sio.done)
		lines := sio.readLine(namedLogger, bufio.NewReader(sio.conn), sio.cancel)
		for {
			select {
			case <-sio.cancel:
				return
			case frame, ok := <-lines:
				if !ok {
					return
				}
				sio.handleFrame(namedLogger, frame)
			}
		}
	}()
	return nil
}

// Stop prevents a pending config reload from reopening the port.
func (sio *SerialIO) Stop() {
	sio.mu.Lock()
	defer sio.mu.Unlock()
	sio.stopped = true
	sio.disconnect()
}

func (sio *SerialIO) disconnect() {
	if sio.conn == nil {
		return
	}
	close(sio.cancel)
	<-sio.done
	if err := sio.conn.Close(); err != nil {
		sio.logger.Warnw("Failed to close serial connection", "error", err)
	}
	sio.conn = nil
}

// SubscribeToSliderMoveEvents returns an unbuffered channel that receives
// a sliderMoveEvent struct every time a slider moves
func (sio *SerialIO) SubscribeToSliderMoveEvents() chan SliderMoveEvent {
	ch := make(chan SliderMoveEvent)
	sio.sliderMoveConsumers = append(sio.sliderMoveConsumers, ch)

	return ch
}

// Reload keeps existing subscriptions and retries failed connections.
func (sio *SerialIO) Reload() error {
	sio.mu.Lock()
	defer sio.mu.Unlock()
	if sio.stopped {
		return nil
	}
	info := sio.deej.config.ConnectionInfo
	if sio.conn != nil && info.COMPort == sio.connOptions.PortName && uint(info.BaudRate) == sio.connOptions.BaudRate {
		select {
		case <-sio.done:
			// EOF or a read error ended delivery. Reopen even on the same port.
		default:
			sio.resetFilter()
			return nil
		}
	}
	sio.disconnect()
	return sio.start()
}

func (sio *SerialIO) resetFilter() {
	sio.filterMu.Lock()
	defer sio.filterMu.Unlock()
	sio.generation = sio.deej.config.generation
	sio.reset = true
	sio.invert = sio.deej.config.InvertSliders
	sio.noise = sio.deej.config.NoiseReductionLevel
}

type serialFrame struct {
	line       string
	generation uint64
}

func (sio *SerialIO) readLine(logger *zap.SugaredLogger, reader *bufio.Reader, cancel <-chan struct{}) chan serialFrame {
	ch := make(chan serialFrame)

	go func() {
		defer close(ch)
		for {
			line, err := reader.ReadString('\n')
			if err != nil {

				if sio.deej.Verbose() {
					logger.Warnw("Failed to read line from serial", "error", err, "line", line)
				}

				// just ignore the line, the read loop will stop after this
				return
			}

			// Stamp before queuing. Delivery may block across a config reload.
			sio.filterMu.Lock()
			frame := serialFrame{line: line, generation: sio.generation}
			sio.filterMu.Unlock()
			if sio.deej.Verbose() {
				logger.Debugw("Read new line", "line", line)
			}

			select {
			case ch <- frame:
			case <-cancel:
				return
			}
		}
	}()

	return ch
}

func (sio *SerialIO) handleFrame(logger *zap.SugaredLogger, frame serialFrame) {
	line := frame.line

	// this function receives an unsanitized line which is guaranteed to end with LF,
	// but most lines will end with CRLF. it may also have garbage instead of
	// deej-formatted values, so we must check for that! just ignore bad ones
	if !expectedLinePattern.MatchString(line) {
		return
	}

	// trim the suffix
	line = strings.TrimSuffix(line, "\r\n")

	// split on pipe (|), this gives a slice of numerical strings between "0" and "1023"
	splitLine := strings.Split(line, "|")
	numSliders := len(splitLine)

	sio.filterMu.Lock()
	if frame.generation != sio.generation {
		sio.filterMu.Unlock()
		return
	}
	if sio.reset {
		sio.lastKnownNumSliders = 0
		sio.reset = false
	}
	invert, noise := sio.invert, sio.noise
	sio.filterMu.Unlock()

	// update our slider count, if needed - this will send slider move events for all
	if numSliders != sio.lastKnownNumSliders {
		logger.Infow("Detected sliders", "amount", numSliders)
		sio.lastKnownNumSliders = numSliders
		sio.currentSliderPercentValues = make([]float32, numSliders)

		// reset everything to be an impossible value to force the slider move event later
		for idx := range sio.currentSliderPercentValues {
			sio.currentSliderPercentValues[idx] = -1.0
		}
	}

	// for each slider:
	moveEvents := []SliderMoveEvent{}
	for sliderIdx, stringValue := range splitLine {

		// convert string values to integers ("1023" -> 1023)
		number, _ := strconv.Atoi(stringValue)

		// turns out the first line could come out dirty sometimes (i.e. "4558|925|41|643|220")
		// so let's check the first number for correctness just in case
		if sliderIdx == 0 && number > 1023 {
			sio.logger.Debugw("Got malformed line from serial, ignoring", "line", line)
			return
		}

		// map the value from raw to a "dirty" float between 0 and 1 (e.g. 0.15451...)
		dirtyFloat := float32(number) / 1023.0

		// normalize it to an actual volume scalar between 0.0 and 1.0 with 2 points of precision
		normalizedScalar := util.NormalizeScalar(dirtyFloat)

		// if sliders are inverted, take the complement of 1.0
		if invert {
			normalizedScalar = 1 - normalizedScalar
		}

		// check if it changes the desired state (could just be a jumpy raw slider value)
		if util.SignificantlyDifferent(sio.currentSliderPercentValues[sliderIdx], normalizedScalar, noise) {

			// if it does, update the saved value and create a move event
			sio.currentSliderPercentValues[sliderIdx] = normalizedScalar

			moveEvents = append(moveEvents, SliderMoveEvent{
				SliderID:     sliderIdx,
				PercentValue: normalizedScalar,
				Generation:   frame.generation,
			})

			if sio.deej.Verbose() {
				logger.Debugw("Slider moved", "event", moveEvents[len(moveEvents)-1])
			}
		}
	}

	// deliver move events if there are any, towards all potential consumers
	if len(moveEvents) > 0 {
		for _, consumer := range sio.sliderMoveConsumers {
			for _, moveEvent := range moveEvents {
				select {
				case consumer <- moveEvent:
				case <-sio.cancel:
					return
				}
			}
		}
	}
}
