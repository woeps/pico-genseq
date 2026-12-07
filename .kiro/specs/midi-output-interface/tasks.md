# Implementation Plan: MIDI Output Interface

## Overview

This plan decouples MIDI byte transmission from `sequencer::Sequencer` by introducing the
`IMidiOutput` interface, a UART-backed implementation, and dependency injection into the
sequencer. Work proceeds bottom-up: define the SDK-free interface first, add the concrete
transport, refactor the sequencer to depend on the interface, rewire the core1 bootstrap,
split the multicore bootstrap into its own translation unit so the emission logic is
host-compilable, then stand up a host test harness with property/example/smoke tests. Each
step builds on the previous and ends wired into the firmware. The firmware CMake is left
untouched — its `GLOB_RECURSE src/sequencer/*.cpp` auto-discovers the new `.cpp` files.

Implementation language: **C++17** (matches the existing firmware and the design's concrete code).

## Tasks

- [x] 1. Define the `IMidiOutput` interface
  - [x] 1.1 Create `src/sequencer/IMidiOutput.h`
    - Header-only abstract base class in namespace `sequencer`
    - Include only `<cstdint>`; no direct or transitive Pico SDK includes
    - Declare pure virtual `void write(uint8_t byte) = 0` (single byte-write operation)
    - Declare `virtual ~IMidiOutput() = default` for safe destruction through a base pointer/reference
    - _Requirements: 1.1, 1.2, 1.3, 1.4, 5.1, 5.5_

- [x] 2. Provide the UART-backed implementation
  - [x] 2.1 Create `src/sequencer/UartMidiOutput.h`
    - Declare `class UartMidiOutput : public IMidiOutput` in namespace `sequencer`
    - Include `<cstdint>`, `"hardware/uart.h"`, and `"IMidiOutput.h"`
    - Constructor signature `UartMidiOutput(uart_inst_t* uart, uint txPin, uint rxPin)`; `void write(uint8_t byte) override`; private `uart_inst_t* uart` member
    - Migrate `MIDI_BAUD_RATE` from `sequencer.h` into this header as `static constexpr uint MIDI_BAUD_RATE = 31250;`
    - _Requirements: 2.1, 2.3_

  - [x] 2.2 Create `src/sequencer/UartMidiOutput.cpp`
    - Include `"UartMidiOutput.h"` and `"hardware/gpio.h"`
    - Constructor stores `uart`, calls `uart_init(uart, MIDI_BAUD_RATE)` first, then `gpio_set_function(txPin, GPIO_FUNC_UART)`, then `gpio_set_function(rxPin, GPIO_FUNC_UART)` (init-then-TX-then-RX ordering)
    - `write` calls `uart_putc_raw(uart, byte)` with the byte unaltered, unmasked, unreordered
    - _Requirements: 2.1, 2.2, 2.3, 2.4, 2.5_

  - [x] 2.3 Write example test for destruction through the base interface
    - Heap-allocate a derived `IMidiOutput` that sets a flag in its destructor; `delete` it through an `IMidiOutput*`; assert the derived destructor ran
    - Host-side test double, compiled without Pico SDK
    - _Requirements: 1.2_

- [x] 3. Refactor `Sequencer` to depend on `IMidiOutput`
  - [x] 3.1 Update `src/sequencer/sequencer.h`
    - Replace `#include "hardware/uart.h"` with `#include "IMidiOutput.h"`
    - Remove the `#define MIDI_BAUD_RATE 31250` (now lives in `UartMidiOutput.h`)
    - Change constructor to `Sequencer(IMidiOutput& output)`; replace private member `uart_inst_t* uart` with `IMidiOutput& output`
    - Keep the public API (`init`, `update`, `processCommand`) and all other members unchanged
    - _Requirements: 3.2, 3.3, 5.4_

  - [x] 3.2 Update `Sequencer` constructor and `sendMidiByte` in `src/sequencer/sequencer.cpp`
    - Initialize the `output` reference member from the constructor parameter; keep the remaining member initializers (`bpm`, `playing`, `lastTickTime`, `midiClockEnabled`, `patterns`) unchanged
    - Remove `uart_init`/`gpio_set_function` from the constructor body
    - Change `sendMidiByte` to a one-line delegation `output.write(byte);` (no `uart_putc_raw`, `uart_init`, or `uart_inst_t` in emission logic)
    - Leave `sendMidiNoteOn`, `sendMidiNoteOff`, `play` (START), and `stop` (note-offs) call paths unchanged so the emitted byte stream is identical
    - _Requirements: 3.1, 3.2, 3.3, 3.4, 3.5_

  - [x]* 3.3 Write property test for byte-stream order and value preservation
    - **Property 1: Byte-stream order and value preservation through IMidiOutput**
    - **Validates: Requirements 1.4, 2.4, 5.2**
    - Generate a random `std::vector<uint8_t>`; write each byte through an `IMidiOutput&` bound to `RecordingMidiOutput`; assert `record() == input` (same length, values, order). Single-byte generator covers the 1.4 dispatch case
    - ≥100 iterations; tag with `// Feature: midi-output-interface, Property 1`
    - _Requirements: 1.4, 2.4, 5.2_

- [x] 4. Split the core1 bootstrap into its own translation unit
  - [x] 4.1 Move `createSequencerTask`, `sequencer_task`, and `globalSequencer` into a new `src/sequencer/sequencer_task.cpp`
    - Relocate the multicore bootstrap (`pico/multicore.h`, `multicore_launch_core1`) out of `sequencer.cpp` so the `Sequencer` emission TU compiles without `pico/multicore.h`
    - Keep the declaration `void createSequencerTask(uart_inst_t* uart, uint txPin, uint rxPin)` in `sequencer.h`; add any shared declarations (e.g. `globalSequencer`) needed by both TUs
    - Firmware CMake `GLOB_RECURSE` auto-picks up the new `.cpp`; do not edit CMakeLists.txt
    - _Requirements: 3.2, 5.5_

  - [x] 4.2 Rewire `createSequencerTask` in `sequencer_task.cpp`
    - Declare `static UartMidiOutput midiOutput(uart, txPin, rxPin)` BEFORE `static Sequencer sequencer(midiOutput)` so the transport outlives the sequencer
    - Set `globalSequencer = &sequencer` and call `globalSequencer->init()` before launching (init-then-launch ordering)
    - Add a `static bool launched = false` guard so `multicore_launch_core1(sequencer_task)` runs exactly once across repeated calls
    - Keep the signature unchanged so `genseq.cpp`'s call site needs no edit
    - _Requirements: 4.1, 4.2, 4.3, 4.4_

  - [x]* 4.3 Write example test for the exactly-once launch guard
    - Drive the launch path twice against a testable seam; assert exactly one launch and no second `UartMidiOutput`/`Sequencer` construction
    - _Requirements: 4.4_

- [x] 5. Checkpoint - firmware builds after refactor
  - Build the firmware with the existing Pico SDK CMake build and confirm zero errors
  - Ensure all tests pass, ask the user if questions arise.
  - _Requirements: 2.1, 2.2, 2.3, 3.1, 4.1, 4.2_

- [x] 6. Stand up the host test harness
  - [x] 6.1 Create `test/RecordingMidiOutput.h`
    - Header-only `RecordingMidiOutput : public sequencer::IMidiOutput`; `write` appends to a private `std::vector<uint8_t>`; expose `const std::vector<uint8_t>& record() const`
    - Include only `"IMidiOutput.h"`, `<vector>`, `<cstdint>` (no Pico SDK)
    - _Requirements: 5.2_

  - [x] 6.2 Create `test/CMakeLists.txt` (standalone host project)
    - Standalone CMake project separate from the firmware build; C++17 toolchain
    - Fetch/configure RapidCheck for property-based testing
    - Compile `IMidiOutput.h`, the sequencer emission TU, `RecordingMidiOutput.h`, and the test sources; link none of `hardware_uart`, `hardware_gpio`, `pico_multicore`
    - _Requirements: 5.3, 5.5_

  - [x] 6.3 Implement Property 2 test — sequencer musical-state equivalence and exclusive output path
    - **Property 2: Sequencer musical-state equivalence and exclusive output path**
    - **Validates: Requirements 3.1, 3.4, 5.3**
    - Generate a random command/musical-state sequence; drive a `Sequencer` constructed with a `RecordingMidiOutput`; build the expected stream from a reference model of the documented byte tables (note-on `0x90|ch,note&0x7F,vel&0x7F`; note-off `0x80|ch,note&0x7F,0x00`; play `0xFA`; stop note-offs iterated ch 0..15, note 0..127); assert `record() == expected` and that the recording output is the only emission sink
    - ≥100 iterations; tag with `// Feature: midi-output-interface, Property 2`
    - _Requirements: 3.1, 3.4, 5.3_

  - [x]* 6.4 Add a host-compilation smoke test target
    - A test target that includes `IMidiOutput.h` plus the sequencer emission TU with zero Pico SDK libs; the build succeeding with zero errors is the check
    - _Requirements: 1.3, 3.2, 5.1, 5.5_

- [x] 7. Final checkpoint - host tests and firmware build pass
  - Run the host property/example/smoke tests and confirm they pass; rebuild the firmware and confirm zero errors
  - Ensure all tests pass, ask the user if questions arise.
  - _Requirements: 3.4, 5.2, 5.3, 5.5_

## Hardware-Only Integration Tests (not automatable on host)

These validate real UART transmission and core1 wiring and require hardware or a logic
analyzer; they are out of scope for the host harness and are performed manually on-device.

- Integration (Req 2.1, 2.2, 2.3): confirm `UartMidiOutput` emits the expected bytes on the wire at 31250 baud with correct constructor init order.
- Integration (Req 4.1, 4.2): confirm `createSequencerTask` constructs and injects the transport, initializes, then launches the sequencer on core1.

## Notes

- Tasks marked with `*` are optional and can be skipped for a faster MVP; core implementation tasks are never optional.
- Each task references specific requirement acceptance-criteria clauses for traceability.
- Checkpoints (tasks 5 and 7) ensure incremental validation of both the firmware build and the host tests.
- Property tests validate the two universal guarantees (byte-stream preservation, musical-state equivalence) against a recording `IMidiOutput`.
- Example and smoke tests cover the destructor-through-base case, the exactly-once launch guard, and host compilability.
- The firmware CMakeLists.txt is intentionally left untouched; `GLOB_RECURSE` discovers `UartMidiOutput.cpp` and `sequencer_task.cpp` automatically.

## Task Dependency Graph

```json
{
  "waves": [
    { "id": 0, "tasks": ["1.1"] },
    { "id": 1, "tasks": ["2.1", "2.3"] },
    { "id": 2, "tasks": ["2.2", "3.1"] },
    { "id": 3, "tasks": ["3.2"] },
    { "id": 4, "tasks": ["3.3", "4.1"] },
    { "id": 5, "tasks": ["4.2", "6.1"] },
    { "id": 6, "tasks": ["4.3", "6.2"] },
    { "id": 7, "tasks": ["6.3", "6.4"] }
  ]
}
```
