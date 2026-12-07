# Requirements Document

## Introduction

This feature decouples MIDI byte transmission from the sequencer core in the pico-genseq
firmware. Today the `Sequencer` class holds a `uart_inst_t*`, performs UART initialization
in its constructor, and calls `uart_putc_raw` directly through its `sendMidiByte` method.
This tight coupling makes the sequencer's MIDI emission logic impossible to unit-test on a
host machine and impossible to redirect to an alternate transport such as USB MIDI.

This feature introduces a thin abstract interface, `IMidiOutput`, that exposes a single
byte-writing operation. The sequencer will depend on this interface rather than on the
concrete Pico SDK UART API. A UART-backed implementation will satisfy the interface for the
current hardware behavior. The design leaves room for a future USB MIDI implementation and a
test/mock implementation, without altering the sequencer's musical behavior (the exact MIDI
byte stream produced for a given musical state must remain unchanged).

## Glossary

- **Sequencer**: The existing `sequencer::Sequencer` class that generates MIDI events from
  patterns and timing, running on core1 of the RP2040.
- **IMidiOutput**: The new abstract base class (interface) defining the contract for writing
  MIDI bytes to a transport. Exposes a single byte-write operation and a virtual destructor.
- **UartMidiOutput**: A concrete implementation of IMidiOutput that writes bytes to a Pico SDK
  UART instance, reproducing the current UART transmission behavior.
- **MIDI_Byte**: A single 8-bit value (`uint8_t`) representing one byte of a MIDI message.
- **Transport**: The underlying mechanism (UART, USB MIDI, in-memory buffer) that carries
  MIDI bytes out of the Sequencer.
- **createSequencerTask**: The existing factory function in `genseq.cpp` that constructs the
  Sequencer and launches it on core1.
- **MIDI_BAUD_RATE**: The standard MIDI serial rate of 31250 baud.

## Requirements

### Requirement 1: Define the MIDI output interface

**User Story:** As a firmware developer, I want an abstract MIDI output interface, so that the
sequencer can emit MIDI bytes without depending on a concrete transport.

#### Acceptance Criteria

1. THE IMidiOutput SHALL declare a pure virtual operation that accepts one MIDI_Byte (an unsigned 8-bit value in the range 0 to 255) parameter and returns no value.
2. THE IMidiOutput SHALL declare a virtual destructor such that a derived Transport can be safely destroyed through an IMidiOutput base pointer or reference without leaking resources.
3. THE IMidiOutput SHALL compile as a standalone header with no direct or transitive inclusion of Pico SDK UART headers.
4. WHERE a caller holds a reference or pointer to IMidiOutput, THE IMidiOutput SHALL dispatch a single MIDI_Byte write to the concrete Transport via the pure virtual operation without the caller referencing the concrete type.

### Requirement 2: Provide a UART-backed implementation

**User Story:** As a firmware developer, I want a UART-backed implementation of the interface,
so that the current hardware MIDI output continues to work unchanged.

#### Acceptance Criteria

1. THE UartMidiOutput SHALL implement the IMidiOutput byte-write operation.
2. WHEN the UartMidiOutput byte-write operation is invoked with one MIDI_Byte in the range 0 to 255, THE UartMidiOutput SHALL transmit exactly that one MIDI_Byte on the configured UART instance using the Pico SDK raw byte-write call, without altering, masking, or reordering its value.
3. WHEN a UartMidiOutput is constructed with a UART instance, a transmit pin, and a receive pin, THE UartMidiOutput SHALL initialize the UART instance at MIDI_BAUD_RATE (31250 baud) before configuring pins, and THEN configure the transmit pin followed by the receive pin for UART function.
4. WHEN the byte-write operation is invoked multiple times in succession, THE UartMidiOutput SHALL transmit each MIDI_Byte on the configured UART instance in the exact order the operations were invoked and with each value unchanged.
5. IF the byte-write operation is invoked before a UartMidiOutput has been constructed with a UART instance, THEN THE UartMidiOutput SHALL NOT transmit any byte.

### Requirement 3: Sequencer depends on the interface

**User Story:** As a firmware developer, I want the sequencer to depend on IMidiOutput, so that
its MIDI emission logic is decoupled from the transport and can be tested and redirected.

#### Acceptance Criteria

1. WHEN the Sequencer emits any MIDI_Byte for a note-on, a note-off, a START message on play, or a note-off during stop, THE Sequencer SHALL write that MIDI_Byte solely by invoking the pure virtual byte-write operation of its IMidiOutput.
2. WHEN the Sequencer translation unit is compiled in a host build that excludes Pico SDK hardware libraries, THE Sequencer SHALL compile without referencing any Pico SDK UART symbol.
3. WHEN the Sequencer is constructed, THE Sequencer SHALL receive a reference to an IMidiOutput and SHALL retain that reference for the lifetime of the Sequencer for use in all subsequent MIDI output.
4. WHEN the Sequencer processes a given musical state, THE Sequencer SHALL produce the same MIDI_Byte values, in the same order, that the pre-refactor implementation produced for that identical musical state.
5. IF the Sequencer is requested to emit MIDI output before it holds a valid IMidiOutput reference, THEN THE Sequencer SHALL emit no MIDI_Byte and SHALL leave its active-note tracking state unchanged.

### Requirement 4: Preserve wiring on the second core

**User Story:** As a firmware developer, I want the existing core1 startup path to keep working,
so that the firmware behaves identically after the refactor.

#### Acceptance Criteria

1. WHEN createSequencerTask is invoked with a UART instance, a transmit pin, and a receive pin, THE createSequencerTask SHALL construct a UartMidiOutput from those parameters and provide that UartMidiOutput to the Sequencer before the Sequencer is launched on core1.
2. WHEN createSequencerTask launches the Sequencer, THE createSequencerTask SHALL run the Sequencer on core1 and SHALL complete Sequencer initialization before the launch, matching the initialization-then-launch ordering of the pre-refactor implementation.
3. WHILE the Sequencer exists, THE createSequencerTask SHALL retain the injected UartMidiOutput instance in storage whose lifetime equals or exceeds the Sequencer's lifetime, such that the Sequencer's UartMidiOutput reference remains valid for every Sequencer operation.
4. IF createSequencerTask is invoked more than once, THEN THE createSequencerTask SHALL launch the Sequencer on core1 exactly once and SHALL not construct a second Sequencer or UartMidiOutput instance.

### Requirement 5: Host-side testability

**User Story:** As a firmware developer, I want a mockable MIDI output, so that I can unit-test
the sequencer's MIDI emission logic on a host machine without hardware.

#### Acceptance Criteria

1. THE IMidiOutput SHALL expose an interface that accepts a MIDI_Byte, where a MIDI_Byte is a single 8-bit octet in the range 0 to 255 inclusive.
2. WHEN a test double implementing IMidiOutput receives a MIDI_Byte, THE test double SHALL append that byte to an ordered, retrievable record such that the recorded sequence matches the received bytes exactly in value and order with no bytes dropped, duplicated, or reordered.
3. WHERE the Sequencer is constructed with an object implementing IMidiOutput, THE Sequencer SHALL emit every MIDI byte it produces exclusively through that IMidiOutput and SHALL emit no MIDI byte by any other path.
4. IF the Sequencer is constructed without an object implementing IMidiOutput, THEN THE Sequencer SHALL reject construction with an error indication and SHALL emit no MIDI bytes.
5. WHEN the IMidiOutput header is compiled in a host build that excludes all Pico SDK hardware libraries and headers using a standard C++ toolchain, THE build SHALL complete with zero compilation errors.
