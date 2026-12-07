# Design Document

## Overview

This feature decouples MIDI byte transmission from the `sequencer::Sequencer` class by
introducing a thin abstraction, `IMidiOutput`, that exposes a single byte-writing operation.
Today the sequencer owns a `uart_inst_t*`, performs UART initialization and pin configuration
inside its constructor, and calls `uart_putc_raw` directly from its private `sendMidiByte`
method. Every MIDI byte the sequencer produces — note-on, note-off, the `START` real-time
message on play, and the flurry of note-offs on stop — funnels through that one method.

The refactor moves the transport concern out of the sequencer and behind an interface:

- `IMidiOutput` — a pure-virtual interface with one operation, `write(uint8_t)`, and a virtual
  destructor. It includes nothing from the Pico SDK, so it compiles anywhere.
- `UartMidiOutput` — the concrete implementation that owns the `uart_inst_t*`, does
  `uart_init` + `gpio_set_function` in its constructor, and writes bytes via `uart_putc_raw`.
  This preserves the exact current hardware behavior.
- `Sequencer` — refactored to hold an `IMidiOutput&` injected via its constructor. Its
  `sendMidiByte` becomes a one-line delegation to `output.write(byte)`. The sequencer no
  longer references any Pico SDK UART symbol, so its translation unit can be compiled on a
  host machine.
- `createSequencerTask` — wires a `static UartMidiOutput` from the UART/pin parameters,
  injects it into the `static Sequencer`, and launches core1 exactly as before.

The guiding invariant is **byte-stream equivalence**: for any given musical state, the
refactored sequencer must produce the identical MIDI byte stream (same bytes, same order) as
the pre-refactor implementation. The refactor is purely structural; it changes *where* the
bytes go through, not *what* bytes are produced.

A secondary goal is host-side testability. Once the sequencer depends only on `IMidiOutput`,
a recording test double can capture the emitted byte stream in memory, letting us assert the
sequencer's musical output without any hardware.

## Architecture

### Current structure

```mermaid
graph TD
    genseq[genseq.cpp main] -->|MIDI_UART, TX, RX| CST[createSequencerTask]
    CST -->|constructs static| SEQ[Sequencer]
    SEQ -->|owns uart_inst_t*| UART[(Pico SDK UART)]
    SEQ -->|sendMidiByte -> uart_putc_raw| UART
    CST -->|multicore_launch_core1| CORE1[sequencer_task on core1]
    CORE1 --> SEQ
```

The `Sequencer` is bound directly to the Pico SDK UART API through both construction
(`uart_init`, `gpio_set_function`) and emission (`uart_putc_raw`).

### Target structure

```mermaid
graph TD
    genseq[genseq.cpp main] -->|MIDI_UART, TX, RX| CST[createSequencerTask]
    CST -->|constructs static| UMO[UartMidiOutput]
    CST -->|constructs static, injects IMidiOutput&| SEQ[Sequencer]
    UMO -.implements.-> IMO[IMidiOutput interface]
    SEQ -->|holds IMidiOutput&| IMO
    UMO -->|owns uart_inst_t*, uart_putc_raw| UART[(Pico SDK UART)]
    CST -->|multicore_launch_core1| CORE1[sequencer_task on core1]
    CORE1 --> SEQ
```

The dependency arrow from `Sequencer` now points at the abstract `IMidiOutput`, not at the
Pico SDK. Only `UartMidiOutput` touches hardware. The `sequencer_task` on core1 continues to
drive the same `Sequencer` instance through the `globalSequencer` pointer.

### Layering and compilation boundaries

| Component        | Pico SDK dependency | Host-compilable |
| ---------------- | ------------------- | --------------- |
| `IMidiOutput`    | none                | yes             |
| `Sequencer`      | none (after refactor, for MIDI output) | yes for the emission logic |
| `UartMidiOutput` | `hardware/uart.h`, `hardware/gpio.h` | no (firmware only) |
| `createSequencerTask` | `pico/multicore.h`, UART | no (firmware only) |

A note on the `Sequencer` translation unit: `sequencer.cpp` currently also includes
`pico/multicore.h` and `hardware/gpio.h` and uses `get_absolute_time()` /
`absolute_time_diff_us()` for its timing loop, and `multicore_launch_core1` lives in the same
file via `createSequencerTask`. Requirement 3.2 targets the *MIDI output* coupling
specifically: after this refactor the sequencer's MIDI emission no longer references any Pico
SDK UART symbol. To make the sequencer's *emission logic* host-testable (Requirement 5), the
design separates the pure sequencing/emission logic from the core1 bootstrap so a host build
can compile the emission logic against `IMidiOutput` and a mock. See "Testing Strategy" for
how the host build scopes what it compiles.

## Components and Interfaces

### 1. IMidiOutput (new: `src/sequencer/IMidiOutput.h`)

**Location rationale.** The interface lives alongside its sole current consumer
(`Sequencer`) and its implementation (`UartMidiOutput`) under `src/sequencer/`. This keeps the
MIDI transport contract next to the code that defines the MIDI semantics
(`midi_messages.h` is already there) and avoids inventing a new top-level module for a single
header. It is header-only (pure virtual class, no out-of-line definitions needed besides the
defaulted destructor), so no `.cpp` is required.

```cpp
#pragma once

#include <cstdint>

namespace sequencer {

    // Abstract transport for MIDI bytes. Deliberately free of Pico SDK includes
    // so it compiles in any standard C++ toolchain (firmware or host tests).
    class IMidiOutput {
    public:
        virtual ~IMidiOutput() = default;

        // Write exactly one MIDI byte to the underlying transport, unaltered.
        virtual void write(uint8_t byte) = 0;
    };

} // namespace sequencer
```

- `write(uint8_t)` is the single pure virtual operation (Req 1.1, 5.1).
- The defaulted virtual destructor allows safe destruction through a base reference/pointer
  (Req 1.2).
- Only `<cstdint>` is included; nothing from the Pico SDK (Req 1.3, 5.5).
- Calling `write` through an `IMidiOutput&` dispatches to the concrete transport without the
  caller naming the concrete type (Req 1.4).

### 2. UartMidiOutput (new: `src/sequencer/UartMidiOutput.h` + `.cpp`)

Owns the UART instance and reproduces the current hardware setup and transmission behavior
verbatim.

```cpp
// UartMidiOutput.h
#pragma once

#include <cstdint>
#include "hardware/uart.h"
#include "IMidiOutput.h"

namespace sequencer {

    // MIDI serial rate (moved here from sequencer.h; this is the only
    // component that needs it).
    static constexpr uint MIDI_BAUD_RATE = 31250;

    class UartMidiOutput : public IMidiOutput {
    public:
        UartMidiOutput(uart_inst_t* uart, uint txPin, uint rxPin);
        void write(uint8_t byte) override;

    private:
        uart_inst_t* uart;
    };

} // namespace sequencer
```

```cpp
// UartMidiOutput.cpp
#include "UartMidiOutput.h"
#include "hardware/gpio.h"

namespace sequencer {

    UartMidiOutput::UartMidiOutput(uart_inst_t* uart, uint txPin, uint rxPin)
        : uart(uart) {
        // Init at MIDI baud FIRST, then configure pins (Req 2.3 ordering).
        uart_init(uart, MIDI_BAUD_RATE);
        gpio_set_function(txPin, GPIO_FUNC_UART); // TX before RX (Req 2.3)
        gpio_set_function(rxPin, GPIO_FUNC_UART);
    }

    void UartMidiOutput::write(uint8_t byte) {
        uart_putc_raw(uart, byte); // exactly one byte, unmodified (Req 2.2, 2.4)
    }

} // namespace sequencer
```

- Constructor order matches Req 2.3 exactly: `uart_init` at `MIDI_BAUD_RATE`, then TX pin,
  then RX pin. This is the identical sequence the current `Sequencer` constructor performs.
- `write` calls `uart_putc_raw` with the byte untouched (Req 2.2). Successive calls emit in
  invocation order because `uart_putc_raw` is a synchronous FIFO push (Req 2.4).
- Req 2.5 ("write before construction emits nothing") is satisfied structurally: `write` is a
  non-static member, so it cannot execute unless a `UartMidiOutput` object exists. There is no
  code path that transmits without a constructed instance.

**`MIDI_BAUD_RATE` migration.** The `#define MIDI_BAUD_RATE 31250` currently in `sequencer.h`
moves to `UartMidiOutput.h` as a `constexpr`, since `UartMidiOutput` is now the only code that
initializes the UART. Removing it from `sequencer.h` also removes a reason for the sequencer
header to carry transport concerns.

### 3. Sequencer refactor (`src/sequencer/sequencer.h` + `.cpp`)

Header changes:

```cpp
// sequencer.h  (MIDI-output-relevant parts)
#pragma once

#include <vector>
#include <cstdint>
#include <map>
#include "IMidiOutput.h"
#include "../commands/command.h"
#include "../common/pattern.h"
// NOTE: "hardware/uart.h" include and the MIDI_BAUD_RATE #define are removed.

namespace sequencer {

    class Sequencer {
    public:
        Sequencer(IMidiOutput& output);   // <-- injected transport, no uart/pins
        // ... unchanged public API: init(), update(), processCommand() ...

    private:
        IMidiOutput& output;               // <-- replaces uart_inst_t* uart
        // ... all other members unchanged ...
        void sendMidiByte(uint8_t byte);
    };

    void createSequencerTask(uart_inst_t* uart, uint txPin, uint rxPin);
}
```

Implementation changes (`sequencer.cpp`):

```cpp
Sequencer::Sequencer(IMidiOutput& output) :
    output(output),
    bpm(120),
    playing(false),
    lastTickTime(get_absolute_time()),
    midiClockEnabled(true),
    patterns({ common::Pattern() }) {
    // No UART init, no gpio_set_function here anymore.
}

void Sequencer::sendMidiByte(uint8_t byte) {
    output.write(byte);   // replaces uart_putc_raw(uart, byte)
}
```

- The constructor now takes `IMidiOutput&` and stores it as a reference member, held for the
  sequencer's lifetime (Req 3.3). UART/pin setup is gone from the constructor.
- `sendMidiByte` delegates to `output.write` (Req 3.1). Every existing caller
  (`sendMidiNoteOn`, `sendMidiNoteOff`, `play`'s `START`, `stop`'s note-offs) is unchanged and
  continues to route through `sendMidiByte`, so the emitted byte sequence is untouched
  (Req 3.4).
- No `uart_putc_raw`, `uart_init`, or `uart_inst_t` remains in the emission logic, satisfying
  the "no Pico SDK UART symbol" requirement for the sequencer (Req 3.2).

**On Req 3.5 / 5.4 (no valid output).** A C++ reference member cannot be rebound and cannot be
null once bound, so the sequencer can never hold an "invalid" `IMidiOutput` after
construction — every `write` goes to a live object, and there is no separate "emit before
output is set" state to guard. Req 5.4 ("reject construction without an implementing object")
is enforced at compile time: the only constructor requires an `IMidiOutput&`, so it is
impossible to construct a `Sequencer` without supplying an output. There is no
default/output-less constructor. This makes the "emit no bytes / leave active-note tracking
unchanged" clauses of Req 3.5 and 5.4 vacuously true — the disallowed state is unrepresentable
rather than handled at runtime. This design decision (reference member + single mandatory
constructor) is the mechanism that satisfies these requirements; it is called out here as a
deliberate choice over a nullable pointer with runtime guards.

### 4. createSequencerTask wiring (`sequencer.cpp`)

```cpp
void createSequencerTask(uart_inst_t* uart, uint txPin, uint rxPin) {
    // Transport constructed first; lifetime >= Sequencer lifetime (Req 4.3).
    static UartMidiOutput midiOutput(uart, txPin, rxPin);
    static Sequencer sequencer(midiOutput);   // inject the transport (Req 4.1)
    globalSequencer = &sequencer;
    globalSequencer->init();                  // init BEFORE launch (Req 4.2)

    multicore_launch_core1(sequencer_task);   // launch on core1 (Req 4.2)
}
```

- The signature of `createSequencerTask` is unchanged, so `genseq.cpp`'s call site
  (`createSequencerTask(MIDI_UART, MIDI_UART_PIN_TX, MIDI_UART_PIN_RX)`) needs no edit.
- Both `midiOutput` and `sequencer` are function-local `static`s. Their storage lasts for the
  program's lifetime, and `midiOutput` is declared before `sequencer`, so it is constructed
  first and destroyed last — its lifetime encloses the sequencer's (Req 4.3). The injected
  reference stays valid for every sequencer operation, including all calls from core1.
- Function-local `static` initialization runs exactly once (guarded by the compiler). A second
  call to `createSequencerTask` re-runs `multicore_launch_core1` — see Error Handling for the
  guard that keeps the launch to exactly once (Req 4.4).

### Multicore lifetime and ownership

`sequencer_task` runs on core1 and dereferences `globalSequencer`, which in turn calls
`output.write` on core1. The `UartMidiOutput` instance therefore must outlive all core1
activity. Function-local `static` storage guarantees this: neither the transport nor the
sequencer is ever destroyed while the program runs. Ownership is unambiguous — `createSequencerTask`
owns both statics; the sequencer merely borrows the transport by reference. No dynamic
allocation, no shared ownership, no destruction ordering hazard across cores.

The `uart_putc_raw` call from core1 is the same cross-core access pattern as today (the
current code already calls `uart_putc_raw` from the core1 task via `sendMidiByte`). The
refactor does not change which core touches the UART, so it introduces no new concurrency
concern.

## Data Models

This feature introduces no persistent data structures. The relevant "data" is the transient
MIDI byte stream and the objects that carry it.

- **MIDI_Byte**: `uint8_t`, one octet in `[0, 255]`. The unit of transfer across
  `IMidiOutput::write`.
- **IMidiOutput**: abstract, stateless contract. One method, `write(uint8_t)`.
- **UartMidiOutput**: holds a single non-owning `uart_inst_t*`. Stateless beyond that handle.
- **Sequencer**: holds `IMidiOutput& output` (reference member) plus its existing musical
  state (`patterns`, `bpm`, `playing`, `activeNotes[16][128]`, `patternNotes`,
  `lastTickTime`, `midiClockEnabled`). Only the transport member changes type
  (`uart_inst_t*` → `IMidiOutput&`).

Byte-stream shape (unchanged by this feature, reproduced here as the equivalence reference):

| Musical event            | Bytes emitted (in order)                                   |
| ------------------------ | ---------------------------------------------------------- |
| Note-on (ch, note, vel)  | `0x90 \| channelIndex`, `note & 0x7F`, `vel & 0x7F`        |
| Note-off (ch, note)      | `0x80 \| channelIndex`, `note & 0x7F`, `0x00`             |
| Play (clock enabled)     | `0xFA` (START)                                             |
| Stop                     | note-off triple for each active note, iterated ch 0..15, note 0..127 |

where `channelIndex = (channel > 0 ? channel - 1 : 0) & 0x0F`. This table is the contract the
equivalence property (below) checks against.

## Correctness Properties

*A property is a characteristic or behavior that should hold true across all valid executions
of a system — essentially, a formal statement about what the system should do. Properties
serve as the bridge between human-readable specifications and machine-verifiable correctness
guarantees.*

Most acceptance criteria in this feature are compile-time contracts (the interface shape,
host-compilability), one-time wiring/ordering guarantees (constructor init order, core1
launch), or hardware-transmission behavior (`uart_putc_raw` on a real UART) — none of which
vary meaningfully with input. Those are covered by smoke, example, and integration tests in
the Testing Strategy. Two guarantees, however, are genuinely universal over input and are
stated here as properties. They are verified host-side against a recording `IMidiOutput` test
double, with no hardware.

### Property 1: Byte-stream order and value preservation through IMidiOutput

*For any* finite sequence of MIDI bytes written one at a time through an `IMidiOutput`
reference into a recording implementation, the recorded sequence equals the written sequence
exactly — same length, same values, same order, with no byte dropped, duplicated, altered, or
reordered. (The single-byte case establishes that a write through the base reference dispatches
exactly that one byte to the concrete implementation.)

**Validates: Requirements 1.4, 2.4, 5.2**

### Property 2: Sequencer musical-state equivalence and exclusive output path

*For any* sequence of commands / musical state driven through the refactored `Sequencer`
constructed with a recording `IMidiOutput`, the bytes recorded by that output equal, in value
and order, the byte stream the pre-refactor implementation produces for the identical musical
state (as specified by the note-on / note-off / START-on-play / note-offs-on-stop byte
tables), and that recorded stream is the complete MIDI output — the sequencer emits no MIDI
byte by any path other than the injected `IMidiOutput`.

**Validates: Requirements 3.1, 3.4, 5.3**

## Error Handling

This refactor deliberately makes the error-prone states unrepresentable rather than handling
them at runtime:

- **No output-less sequencer (Req 3.5, 5.4).** `Sequencer` has exactly one constructor, and it
  requires an `IMidiOutput&`. A reference member is non-null and cannot be rebound, so there is
  no runtime state in which the sequencer "has no output." Attempting to construct a
  `Sequencer` without an `IMidiOutput` is a compile error. The "emit nothing / leave
  active-note state unchanged" clauses are vacuously satisfied because the disallowed state
  cannot be reached.

- **No transmit without a transport (Req 2.5).** `UartMidiOutput::write` is a non-static member
  function; it cannot execute unless an instance exists. There is no static/free path to
  `uart_putc_raw` in the refactor.

- **Double invocation of createSequencerTask (Req 4.4).** Function-local `static`
  initialization runs exactly once, so the `UartMidiOutput` and `Sequencer` are constructed
  only on the first call regardless of how many times `createSequencerTask` runs. However,
  `multicore_launch_core1` itself is not guarded by static-init and would run on every call. To
  guarantee "launch core1 exactly once," the function adds a `static bool launched = false;`
  guard:

  ```cpp
  void createSequencerTask(uart_inst_t* uart, uint txPin, uint rxPin) {
      static UartMidiOutput midiOutput(uart, txPin, rxPin);
      static Sequencer sequencer(midiOutput);
      static bool launched = false;
      globalSequencer = &sequencer;
      globalSequencer->init();
      if (!launched) {
          launched = true;
          multicore_launch_core1(sequencer_task);
      }
  }
  ```

  The statics ensure no second `UartMidiOutput`/`Sequencer` is constructed; the `launched`
  guard ensures core1 is launched exactly once.

- **Cross-core UART access.** Unchanged from today — the byte write happens on core1 via the
  injected transport, exactly as `sendMidiByte` -> `uart_putc_raw` did before. No new locking
  is introduced because no new sharing is introduced.

- **Value masking.** The sequencer already masks note/velocity/channel bytes (`& 0x7F`,
  `& 0x0F`) before calling `sendMidiByte`. `UartMidiOutput::write` performs no masking, exactly
  matching the pre-refactor `sendMidiByte`, which also passed bytes straight to
  `uart_putc_raw`. Byte values are therefore preserved end to end.

## Testing Strategy

### Dual approach

- **Property tests** cover the two universal guarantees (byte-stream preservation and
  musical-state equivalence) against a recording `IMidiOutput` on the host.
- **Unit / example tests** cover the destructor-through-base case and the double-invocation
  guard.
- **Integration / smoke tests** cover hardware UART transmission and the core1 wiring, which
  cannot run on the host.

### Recording test double

```cpp
// test/RecordingMidiOutput.h  (host-only)
#include "IMidiOutput.h"
#include <vector>
#include <cstdint>

class RecordingMidiOutput : public sequencer::IMidiOutput {
public:
    void write(uint8_t byte) override { bytes_.push_back(byte); }
    const std::vector<uint8_t>& record() const { return bytes_; }
private:
    std::vector<uint8_t> bytes_;
};
```

This double satisfies Req 5.2 directly: every received byte is appended to an ordered,
retrievable `std::vector<uint8_t>`.

### Host build approach (pragmatic — no harness exists yet)

The firmware is built with the Pico SDK via the existing CMake `genseq` target, and
`UartMidiOutput.cpp` / `createSequencerTask` depend on the SDK (UART, multicore). The host test
build must compile only the SDK-free translation units.

Recommended approach — a separate host CMake project under `test/` (kept out of the firmware
build), using a standard desktop C++17 toolchain and a lightweight PBT library:

- **PBT library**: [RapidCheck](https://github.com/emil-e/rapidcheck) (C++ property-based
  testing). We do not implement property testing from scratch. Alternatively
  [Catch2](https://github.com/catchorg/Catch2) with its generators, but RapidCheck gives
  first-class `for-all` shrinking. *Content was rephrased for compliance with licensing
  restrictions.*
- **What it compiles**: `IMidiOutput.h` (header-only, SDK-free), the sequencer's *emission
  logic*, `RecordingMidiOutput.h`, and the test sources. It links **none** of
  `hardware_uart`, `hardware_gpio`, `pico_multicore`.
- **Config each property test for ≥100 iterations** (RapidCheck defaults to 100; keep or raise
  via `RC_PARAMS`/config).
- **Tag each property test** with a comment of the form
  `// Feature: midi-output-interface, Property {n}: {property text}`.

**Compilation note / prerequisite.** `sequencer.cpp` today also uses `get_absolute_time()`,
`absolute_time_diff_us()`, `delayed_by_us()` (Pico time API) in `update()`, and defines
`createSequencerTask` (multicore). To compile the *emission* logic host-side, the
practical options are, in order of preference:

1. **Thin time seam** — factor the Pico time calls behind a tiny inline shim so the host build
   can supply a stub clock. The MIDI-emission methods (`sendMidiNoteOn`, `sendMidiNoteOff`,
   `play`, `stop`, `sendMidiByte`) are already independent of the time API and can be exercised
   directly by driving `processCommand` and calling `stop()`/`play()`, which is enough for both
   properties without running the tick loop.
2. **Keep `createSequencerTask` in a separate TU** — move `createSequencerTask` (and the
   `sequencer_task`/`globalSequencer` multicore bits) into their own `.cpp` so the host build
   can compile the `Sequencer` class TU without pulling in `pico/multicore.h`. This is the
   cleanest way to satisfy Req 3.2 / 5.5 and is recommended as part of this feature.

Given no harness exists yet, the minimum viable step is: add `test/` with a standalone
`CMakeLists.txt`, RapidCheck, `RecordingMidiOutput.h`, and the two property tests, compiling
`IMidiOutput.h` plus the sequencer emission TU (after option 2's split). This keeps firmware
CMake untouched (its `GLOB_RECURSE src/sequencer/*.cpp` still picks up `UartMidiOutput.cpp`
automatically).

### Property test mapping

| Property | Test sketch |
| -------- | ----------- |
| P1 (Req 1.4, 2.4, 5.2) | Generate a random `std::vector<uint8_t>`; write each byte through an `IMidiOutput&` bound to `RecordingMidiOutput`; assert `record() == input`. Single-byte generator covers the 1.4 dispatch case. |
| P2 (Req 3.1, 3.4, 5.3) | Generate a random command/musical-state sequence; drive the `Sequencer` (constructed with a `RecordingMidiOutput`); build the expected stream from a reference model of the documented byte tables; assert `record() == expected` and that no other output sink exists. Model-based comparison, ≥100 iterations. |

### Example / smoke / integration tests

- **Example (Req 1.2)**: delete a heap-allocated derived `IMidiOutput` through an
  `IMidiOutput*`; assert the derived destructor ran (set a flag). Also relies on
  compile-time + sanitizer.
- **Example (Req 4.4)**: invoke the launch path twice against a seam; assert exactly one launch
  and no second construction (the `launched` guard + static init).
- **Smoke (Req 1.3, 3.2, 5.1, 5.5)**: the host build compiling at all is the check — it
  includes `IMidiOutput.h` and the sequencer emission TU with zero Pico SDK libs and reports
  zero errors.
- **Integration (Req 2.1, 2.2, 2.3, 4.1, 4.2)**: on-hardware (or logic-analyzer) verification
  that `UartMidiOutput` emits the expected bytes on the wire at 31250 baud, that the
  constructor init order is correct, and that `createSequencerTask` constructs-injects-then-
  launches core1. 1–3 representative examples; these exercise the real Pico SDK and cannot run
  on the host.
