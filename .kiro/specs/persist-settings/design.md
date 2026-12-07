# Design Document

## Overview

This feature adds durable storage of the sequencer's musical configuration to the on-chip
RP2040 flash and restores it on boot. Today every field lives only in RAM and is split across
two cores: the `sequencer::Sequencer` on **core1** owns the authoritative
`std::vector<common::Pattern>` plus `bpm`, `playing`, and `midiClockEnabled`, while
`ui::state::UIState` on **core0** already mirrors the full *editable* configuration (BPM,
pattern count, active mask, and per-pattern `GateSetConfig` / `PitchSetConfig` /
`VelocitySetConfig`). A reset or power loss drops all of it and the device returns to the
hardcoded defaults.

The feature introduces a global `Ctrl + S` combination, recognized in the existing reducer's
reserved-key path, that triggers a **Save_Operation**: capture a consistent snapshot of the
persistable configuration, serialize it into a versioned, CRC-protected **Save_Record**, and
write that record into a reserved **Storage_Region** at the top of flash. On boot, the firmware
reads the record, validates it (magic / version / CRC / length), and either restores the saved
configuration or falls back to the firmware defaults. The user sees success, failure, or
"saved config not loaded" feedback on the LCD.

The dominant constraint that shapes the entire design is the **RP2040 flash-execution rule**:
flash is XIP-mapped and code executes directly from it, so during a sector erase or page
program *both* cores must be prevented from fetching instructions from flash, or they fault.
This forces the design toward a model where exactly one core drives the flash write while the
other is parked, and where the writing routine itself runs from RAM. That single fact also
drives the most important architectural decision — *where the config lives at save time* —
covered in the Architecture section.

Scope: this feature adds the save trigger, the serialization format, the flash storage, the
boot load/restore path, the corruption/first-boot fallback, and the user feedback. It does not
change the sequencer's musical behavior, add editable settings, or introduce off-chip storage.

### How it fits the existing dual-core architecture

```mermaid
graph TD
    subgraph core0 [core0 - UI]
        KB[UsbKeyboard] --> SM[StateManager.dispatch]
        SM --> RED["reduce() reserved-key path"]
        RED -->|Ctrl+S| PM[Persistence_Manager]
        UIST[(UIState mirror of config)] --> PM
        PM --> DISP[Display LCD feedback]
    end
    subgraph core1 [core1 - Sequencer]
        SEQ[Sequencer authoritative state]
    end
    PM -. multicore lockout during write .-> SEQ
    PM --> FLASH[(Storage_Region - top of flash)]
    FLASH -. boot load .-> PM
    PM -->|replay sync commands| FIFO[multicore FIFO] --> SEQ
```

- **Save** is triggered on core0 (where the keystroke arrives) and driven by core0 (which owns
  the LCD for feedback and already holds a serializable mirror of the config in `UIState`).
- **Restore** happens on core0 during UI initialization, *before* core1 begins producing MIDI,
  by replaying the loaded configuration through the same `commands::` FIFO sync path
  (`sendGateSet` / `sendPitchSet` / `sendVelocitySet` / `PATTERN_ADD` / `BPM_SET`) that the UI
  already uses to keep the sequencer in sync.

## Architecture

### Decision: where the persistable config lives at save time

Requirement 2 demands a "consistent cross-core snapshot" of the Persistable_State. There are
two candidate sources:

**Option A — round-trip through core1 (authoritative state).** Add a request/response over the
multicore FIFO: core0 asks core1 to serialize its `std::vector<common::Pattern>` + `bpm` +
`midiClockEnabled` and hand the bytes back (or perform the save itself).

**Option B — serialize core0's `UIState` mirror directly.** `ui::state::UIState` already holds
the complete editable configuration: `bpm`, `patternCount`, `activePatterns`, and the
per-pattern `gateSetConfigs` / `pitchSetConfigs` / `velocitySetConfigs` arrays
(`MAX_PATTERNS = 15`). Every edit the user makes flows through the reducer, which updates
`UIState` **and** pushes the equivalent sync command to core1 — so `UIState` and the
sequencer's state are kept in lock-step by construction. On restore, core0 already knows how to
reconstruct the sequencer from `UIState` by replaying those same sync commands.

**Chosen: Option B, driven by core0.** Rationale:

1. **Flash-execution constraint favors one active core (Req 4.4).** During erase/program the
   non-writing core must be parked via multicore lockout. Whichever core produces the bytes,
   the *other* one is frozen. If core1 produced the bytes it would then have to be the writer
   (or hand a large buffer back across the FIFO) while core0 is parked — but core0 owns the
   LCD needed for feedback (Req 7) and the keyboard loop (Req 7.4). Having core0 both serialize
   and write, and parking core1, keeps the feedback owner alive and the frozen core idle.
2. **Snapshot consistency is free (Req 2.1, 2.2).** `reduce()` runs to completion on core0's
   single-threaded UI loop; a save initiated from the reducer reads a `UIState` that is never
   mid-update. Copying the `UIState` (a plain-old-data aggregate of fixed arrays) yields a
   non-torn Snapshot without any locking or FIFO handshake, so the 500 ms snapshot bound
   (Req 2.5) is trivially met and core1's MIDI timing is undisturbed (Req 2.4) because core1
   is not involved in producing the snapshot.
3. **Restore already exists as a code path.** The reducer's `syncGateSet` / `syncPitchSet` /
   `syncVelocitySet` plus `PATTERN_ADD` / `BPM_SET` commands are exactly how the UI seeds core1
   at startup (`UIController::initialize` already calls the sync functions for pattern 0).
   Restoring = populating `UIState` from the loaded record, then replaying those commands.
4. **Transient runtime fields are correctly excluded.** The sequencer's `PitchSet`/`VelocitySet`
   carry transient `position` / `randomState` and `GateSet` carries `position` — these must
   **not** be persisted. `UIState` holds only the durable configuration (euclidean params,
   pitch/velocity contents + order, counts, active mask), so serializing it naturally omits
   runtime position state.

The one thing `UIState` does not store explicitly is per-pattern **MIDI channel** and
`midiClockEnabled`; today `UIState` has no field for either. See Data Models — these are
persisted using the current defaults (channel derived per the existing convention, MIDI clock
enabled) and the format reserves fields for them so the schema is complete and future-proof.

### Save flow (Ctrl+S) across cores

```mermaid
sequenceDiagram
    participant KB as USB Keyboard (core0)
    participant R as reduce() (core0)
    participant PM as Persistence_Manager (core0)
    participant FS as FlashStore (core0, RAM-resident)
    participant C1 as core1 (Sequencer)
    participant D as Display (core0)

    KB->>R: KEY_PRESSED S, mods=CTRL
    R->>R: isReserved(S)+CTRL -> global Save_Combo (Req 1.2)
    alt save already in progress
        R-->>KB: ignore (Req 1.4)
    else idle
        R->>PM: requestSave(snapshot = copy of UIState) (Req 2.1,2.2)
        PM->>PM: serialize -> Save_Record (Req 3.1-3.3)
        alt record larger than Storage_Region
            PM-->>D: FAILURE (capacity) (Req 3.5,4.2)
        else fits
            PM->>C1: multicore_lockout_start_blocking (park core1) (Req 4.4)
            PM->>FS: disable IRQs; erase sector(s); program pages (from RAM) (Req 4.3)
            FS-->>PM: erase/program status
            PM->>FS: read-back via XIP_BASE, compare bytes (Req 4.6)
            PM->>C1: multicore_lockout_end_blocking (resume core1) (Req 4.5)
            PM-->>D: SUCCESS or FAILURE (Req 4.7,4.8,7.1,7.2)
        end
    end
```

Key points:
- The Save_Combo is recognized and consumed in `reduce()` before any view sees it (Req 1.2, 1.3).
- The record is built and its size checked **before** any sector is touched, so an oversized
  record never erases flash (Req 3.5, 4.2).
- core1 is parked for the *entire* erase+program window and released immediately after
  (Req 4.4, 4.5). The read-back verify happens after program (Req 4.6) and gates the outcome.

### Boot load-and-restore flow

```mermaid
sequenceDiagram
    participant M as main() (core0)
    participant CST as createSequencerTask (core0)
    participant C1 as core1 (Sequencer)
    participant UI as createUITask / UIController.initialize (core0)
    participant PM as Persistence_Manager (core0)

    M->>CST: createSequencerTask(...)
    Note over CST,C1: core1 launched; Sequencer idle (playing=false), no MIDI yet
    M->>UI: createUITask(...)
    UI->>PM: load()  (before syncing/producing MIDI) (Req 5.1)
    PM->>PM: read header+payload from XIP_BASE+offset
    PM->>PM: validate magic, version, length, CRC (Req 5.2,6.1-6.4)
    alt valid
        PM-->>UI: restored UIState (Req 5.3,5.4)
        UI->>C1: replay sync commands (PATTERN_ADD, gate/pitch/velocity, BPM_SET) (Req 5.3)
    else invalid / absent
        PM-->>UI: default UIState; Storage_Region untouched (Req 6.1-6.6)
        UI->>UI: raise "saved config not loaded" indication (Req 6.7)
        UI->>C1: replay default sync commands
    end
```

The critical ordering guarantee (Req 5.1): the sequencer is launched with `playing == false`
and produces **no** MIDI until it receives a `PLAY` command (only issued by a user pressing
SPACE). Loading and restoring happen inside `UIController::initialize()` on core0 before any
`PLAY` can be dispatched, so the restore completes before the sequencer ever emits MIDI. The
100 ms `sleep_ms` in `main()` between launching core1 and starting the UI is unrelated to
correctness here — the guarantee comes from `playing == false` at launch plus restore-before-play.

### Layering and compilation boundaries

The serialization / validation / CRC logic is **pure** and must be host-testable (see Testing
Strategy). Flash access is isolated behind an interface so tests substitute an in-memory fake.

| Component | SDK dependency | Host-compilable |
| --- | --- | --- |
| `SaveRecord` codec (serialize / deserialize / CRC / validate) | none (`<cstdint>`, `<vector>`) | yes |
| `IFlashStore` (read / eraseAndProgram / capacity) | none (pure interface) | yes |
| `FlashStore` (concrete: `hardware/flash.h`, `hardware/sync.h`, `pico/multicore.h`) | firmware only | no |
| `PersistenceManager` (orchestration) | depends only on `IFlashStore` + codec | yes (with fake store) |
| Ctrl+S hook in `reduce()` | none | yes (already host-tested) |

### CMake changes

`CMakeLists.txt` currently links `pico_stdlib pico_multicore hardware_pio hardware_uart
hardware_gpio hardware_i2c hardware_dma tinyusb_host tinyusb_board`. This feature adds
`hardware_flash` and `hardware_sync` to the `genseq` target. New `.cpp` files under
`src/persistence/` are picked up by adding a `PERSISTENCE_SOURCES` glob (mirroring the existing
`SEQUENCER_SOURCES` pattern) or by extending an existing glob. The pure codec sources are added
to `tests/CMakeLists.txt` for the host build.

## Components and Interfaces

### 1. IFlashStore (new: `src/persistence/IFlashStore.h`)

Pure interface isolating flash access so the codec and orchestration are host-testable against
an in-memory fake. No Pico SDK includes.

```cpp
#pragma once
#include <cstddef>
#include <cstdint>

namespace persistence {

    // Result of a flash write attempt.
    enum class FlashResult { OK, ERASE_FAILED, PROGRAM_FAILED, VERIFY_MISMATCH };

    // Abstract, byte-addressed view of the Storage_Region only (offsets are
    // relative to the region base, never absolute flash addresses).
    class IFlashStore {
    public:
        virtual ~IFlashStore() = default;

        // Total usable capacity of the Storage_Region in bytes.
        virtual std::size_t capacity() const = 0;

        // Copy `len` bytes starting at region offset `offset` into `dst`.
        // On hardware this is a memcpy from XIP_BASE + regionOffset + offset.
        virtual void read(std::size_t offset, uint8_t* dst, std::size_t len) const = 0;

        // Erase the sector(s) covering [0, len) and program `data` from the
        // region base. Parks the other core and disables IRQs internally.
        // Returns OK only if erase, program, and read-back verify all succeed.
        virtual FlashResult eraseAndProgram(const uint8_t* data, std::size_t len) = 0;
    };

} // namespace persistence
```

### 2. FlashStore (new: `src/persistence/FlashStore.h` + `.cpp`, firmware only)

Concrete implementation over the Pico SDK. This is the **only** component that touches flash,
interrupts, or multicore lockout.

```cpp
// FlashStore.h
#pragma once
#include "IFlashStore.h"

namespace persistence {

    // Storage_Region reserved at the TOP of flash so it never collides with
    // the program image growing from the bottom.
    // Size = STORAGE_SECTORS * FLASH_SECTOR_SIZE (4096).
    constexpr std::size_t STORAGE_SECTORS = 2;               // 8 KiB, see capacity check
    constexpr std::size_t STORAGE_SIZE = STORAGE_SECTORS * 4096u;

    class FlashStore : public IFlashStore {
    public:
        FlashStore();                                        // computes region offset
        std::size_t capacity() const override { return STORAGE_SIZE; }
        void read(std::size_t offset, uint8_t* dst, std::size_t len) const override;
        FlashResult eraseAndProgram(const uint8_t* data, std::size_t len) override;
    private:
        std::size_t regionOffset_;  // = PICO_FLASH_SIZE_BYTES - STORAGE_SIZE
    };

} // namespace persistence
```

The `eraseAndProgram` implementation follows the RP2040 rules precisely (see Error Handling and
"Flash write procedure"). The flash-touching inner routine is marked
`__no_inline_not_in_flash_func` so it executes from RAM while flash is inaccessible.

### 3. SaveRecord codec (new: `src/persistence/SaveRecord.h` + `.cpp`, host-compilable)

Pure serialization, deserialization, CRC, and validation. No SDK, no flash. This is where the
round-trip and CRC properties live.

```cpp
#pragma once
#include <cstdint>
#include <vector>
#include "PersistableConfig.h"   // the plain snapshot struct (see Data Models)

namespace persistence {

    constexpr uint8_t  MAGIC[2]        = {'G', 'S'};   // "GS"
    constexpr uint8_t  FORMAT_VERSION  = 1;
    constexpr std::size_t HEADER_SIZE  = 2 + 1 + 1 + 4 + 4; // magic+ver+reserved+len+crc = 12

    enum class LoadStatus {
        OK,
        ABSENT,          // erased flash / magic never written
        BAD_MAGIC,
        BAD_VERSION,
        TRUNCATED,       // shorter than header, or shorter than declared payload
        CRC_MISMATCH
    };

    // Serialize a snapshot into a full Save_Record (header + payload). Deterministic.
    std::vector<uint8_t> serialize(const PersistableConfig& cfg);

    // Parse+validate a raw byte span. On OK, writes the decoded config to `out`.
    // On any failure, `out` is left untouched (Req 3.6, 3.7, 6.x).
    LoadStatus deserialize(const uint8_t* bytes, std::size_t len, PersistableConfig& out);

    // Standard CRC-32 (IEEE 802.3, polynomial 0xEDB88320, reflected), table-driven,
    // computed entirely in RAM. Chosen over DMA-sniff CRC to keep the codec SDK-free
    // and host-testable.
    uint32_t crc32(const uint8_t* data, std::size_t len);

} // namespace persistence
```

### 4. PersistenceManager (new: `src/persistence/PersistenceManager.h` + `.cpp`, host-compilable)

Orchestrates a Save_Operation and a boot load. Holds an `IFlashStore&` (injected), so it is
testable against the in-memory fake. Runs on core0.

```cpp
#pragma once
#include "IFlashStore.h"
#include "SaveRecord.h"
#include "PersistableConfig.h"

namespace persistence {

    enum class SaveOutcome { SUCCESS, FAIL_CAPACITY, FAIL_SNAPSHOT, FAIL_FLASH };

    class PersistenceManager {
    public:
        explicit PersistenceManager(IFlashStore& store) : store_(store) {}

        // Capture-time snapshot is passed in by the caller (a copy of UIState-derived
        // config), so the manager itself performs no cross-core access.
        SaveOutcome save(const PersistableConfig& snapshot);

        // Boot load: read region, validate, decode. Returns the status; on OK,
        // `out` holds the restored config, otherwise `out` is defaults (Req 6.x).
        LoadStatus load(PersistableConfig& out);

    private:
        IFlashStore& store_;
    };

} // namespace persistence
```

- `save`: `serialize(snapshot)` → capacity check against `store_.capacity()` (Req 3.5, 4.2) →
  `store_.eraseAndProgram(...)` (which parks the other core, erases, programs, read-back
  verifies) → map `FlashResult` to `SaveOutcome` (Req 4.7, 4.8).
- `load`: read `HEADER_SIZE` then payload length from `store_.read`, then
  `deserialize(...)` → map `LoadStatus`. On any non-OK, `out` stays at defaults and the region
  is untouched (Req 6.5).

### 5. Ctrl+S interception in `reduce()` / `applyGlobal()` (`src/ui/state/Reducer.cpp`)

The reducer already intercepts reserved keys, but only calls `applyGlobal` when
`event.data.key.mods == mod::NONE`. Ctrl+S needs a modified-key path. The design extends the
reserved handling to recognize `combo(KeyId::S, mod::CTRL)`:

```cpp
// In the anonymous namespace: recognize the Save_Combo explicitly.
bool isSaveCombo(const events::Event& e) {
    return e.type == events::EventType::KEY_PRESSED &&
           e.data.key.id == KeyId::S &&
           (e.data.key.mods & mod::CTRL) != 0;         // Req 1.1 (CTRL bit set)
}

// reduce():
UIState reduce(const UIState& state, const events::Event& event, ui::IView* activeView) {
    if (isSaveCombo(event)) {
        UIState next = state;
        requestSave(next);          // sets a "save requested" flag consumed by the UI loop
        return next;                // consumed globally; never routed to a view (Req 1.2)
    }
    if (isReserved(event.data.key.id)) {
        UIState next = state;
        if (event.type == events::EventType::KEY_PRESSED &&
            event.data.key.mods == mod::NONE) {
            applyGlobal(next, event.data.key.id);
        }
        return next;
    }
    if (activeView) return activeView->handleEvent(state, event);
    return state;
}
```

`S` without CTRL falls through to the active view unchanged (Req 1.3) because `S` is not in
`isReserved`. The reducer is a pure function and must not block on flash, so it does not perform
the save itself; it records intent (a `saveRequested` flag / small `SaveStatus` on `UIState`)
that the UI loop drains. See Error Handling for the in-progress debounce (Req 1.4) and the
completion bounds (Req 1.1, 7.5). The actual `PersistenceManager::save` call is made from the
core0 UI update loop (owner of the LCD and the flash write), not from inside `reduce()`.

### 6. Feedback via Display (core0, `UIController::update` / `ui.cpp` loop)

core0 owns `hardware::Display` (16x2 HD44780 over I2C). A small timed-indication mechanism is
added to the UI update path:

- On save success/failure the manager returns an outcome; the UI sets a transient banner on the
  LCD (`clear` + `setCursor` + `print`) with distinct text for success vs failure (Req 7.1, 7.2).
- The banner records the time it was shown; the UI loop (ticking ~1 ms) clears it and restores
  prior content between **1 s and 2 s** after it appeared (Req 7.3). Because the loop refreshes
  every tick, the "display at least every 100 ms" and "process input within 50 ms" bounds
  (Req 7.4) hold as long as the flash write does not stall core0 longer than that — the write is
  bounded (see Error Handling / timing budget).
- On boot fallback the same mechanism shows a "saved config not loaded" banner (Req 6.7).

## Data Models

### PersistableConfig (new: `src/persistence/PersistableConfig.h`, host-compilable)

The in-memory Snapshot the codec serializes. It is a plain aggregate derived from `UIState`,
holding only durable fields (no transient position/random state).

```cpp
#pragma once
#include <cstdint>
#include "../common/pitch_set.h"   // common::PlayingOrder

namespace persistence {

    constexpr uint8_t MAX_PATTERNS   = 15;   // mirrors ui::state::MAX_PATTERNS
    constexpr uint8_t MAX_SET_LEN    = 16;   // mirrors MAX_PITCHES / MAX_VELOCITIES
    constexpr uint16_t MAX_GATE_STEPS = 64;  // euclidean steps clamp is 1..64

    struct PatternConfig {
        // Gate set: persisted as the euclidean generator parameters (the source of
        // truth in UIState::gateSetConfigs), not the expanded boolean vector.
        uint8_t  gateAlgorithm;   // GateAlgorithm
        uint8_t  gateSteps;       // 1..64
        uint8_t  gatePulses;      // 0..steps
        uint8_t  gateRotation;    // 0..steps-1
        uint8_t  gateNoteLength;  // NoteLength enum
        uint8_t  gateLength;      // 0..100

        uint8_t  pitchCount;                 // 0..MAX_SET_LEN
        uint8_t  pitchOrder;                 // common::PlayingOrder
        uint8_t  pitches[MAX_SET_LEN];       // only [0,pitchCount) meaningful

        uint8_t  velocityCount;              // 0..MAX_SET_LEN
        uint8_t  velocityOrder;              // common::PlayingOrder
        uint8_t  velocities[MAX_SET_LEN];    // only [0,velocityCount) meaningful

        uint8_t  midiChannel;   // 1..16 (reserved; defaulted from convention today)
        uint8_t  active;        // 0/1 (from UIState::activePatterns bit)
    };

    struct PersistableConfig {
        uint8_t       patternCount;          // 0..MAX_PATTERNS
        uint16_t      bpm;                   // sequencer-level
        uint8_t       midiClockEnabled;      // 0/1 (reserved; defaults to 1 today)
        PatternConfig patterns[MAX_PATTERNS];
    };

} // namespace persistence
```

Mapping to/from `UIState` (done by the UI layer, not the codec):
- `patternCount` ← `UIState::patternCount`; per pattern `active` ← bit of `UIState::activePatterns`.
- gate fields ← `UIState::gateSetConfigs[i]`; pitch fields ← `pitchSetConfigs[i]`; velocity
  fields ← `velocitySetConfigs[i]`; `bpm` ← `UIState::bpm`.
- `midiChannel` / `midiClockEnabled`: `UIState` has no field for these today, so they persist
  with the current firmware convention (channel per existing default, clock enabled). The
  fields exist in the schema so a future UI that edits them needs no format change.

**Why store gate params, not the expanded gate vector.** The sequencer's `GateSet` is a
`std::vector<bool>` up to `64 * 96` ticks, but the UI's source of truth is the compact
euclidean generator params (`steps`, `pulses`, `rotation`, `noteLength`, `gateLength`). On
restore, the reducer's existing `sendGateSet` regenerates the identical boolean vector via
`GateSet::createEuclidean`. Persisting the 6 params instead of thousands of booleans keeps the
record tiny and makes the round-trip exact by construction. This is consistent with the
capacity analysis below.

### Save_Record binary layout (all little-endian)

```
Offset  Size  Field
------  ----  -----------------------------------------------------------
0       2     magic            = {'G','S'}                         (Req 3.1)
2       1     version          = 1                                 (Req 3.1)
3       1     reserved         = 0        (alignment/future flags)
4       4     payloadLength    uint32 LE  (bytes of payload only)  (Req 3.1)
8       4     crc32            uint32 LE  (CRC-32 over payload)     (Req 3.1,3.3)
------  ----  header size = 12 bytes ------------------------------------
12      ...   payload (see below)
```

Payload encoding (variable length, driven by counts so exact element counts are recoverable —
Req 3.2):

```
1     patternCount      uint8   (0..15)                            (Req 3.2)
2     bpm               uint16 LE
1     midiClockEnabled  uint8   (0/1)
  repeated patternCount times:
    1   gateAlgorithm   uint8
    1   gateSteps       uint8
    1   gatePulses      uint8
    1   gateRotation    uint8
    1   gateNoteLength  uint8
    1   gateLength      uint8
    1   pitchCount      uint8   (0..16)
    1   pitchOrder      uint8
    N   pitches[pitchCount]     uint8 each   (N = pitchCount)      (Req 3.2)
    1   velocityCount   uint8   (0..16)
    1   velocityOrder   uint8
    M   velocities[velocityCount] uint8 each (M = velocityCount)   (Req 3.2)
    1   midiChannel     uint8
    1   active          uint8   (0/1)
```

The CRC is computed over the payload bytes only and stored in the header (Req 3.3). `crc32` is a
table-driven CRC-32 (poly `0xEDB88320`) computed in RAM.

### Storage_Region placement and capacity

- **Location:** top of flash. `regionOffset = PICO_FLASH_SIZE_BYTES - STORAGE_SIZE`, sector
  aligned (`STORAGE_SIZE` is a multiple of `FLASH_SECTOR_SIZE = 4096`). The program image grows
  from offset 0 upward; reserving the top guarantees no collision (Req 4.1). Read-back uses
  memory-mapped reads at `XIP_BASE + regionOffset`.
- **Size:** `STORAGE_SECTORS = 2` → **8192 bytes** capacity.
- **Max record size check:** worst case is 15 patterns each with the maximum
  variable-length content:
  - fixed header: 12 bytes
  - payload fixed prefix: `patternCount(1) + bpm(2) + midiClockEnabled(1)` = 4 bytes
  - per pattern worst case: 6 (gate params) + `pitchCount(1)+pitchOrder(1)+16` +
    `velCount(1)+velOrder(1)+16` + `midiChannel(1)+active(1)` = 6 + 18 + 18 + 2 = **44 bytes**
  - 15 patterns × 44 = 660 bytes
  - total worst case = 12 + 4 + 660 = **676 bytes**

  676 bytes ≪ 8192 bytes, so a single 4096-byte sector would already suffice; two sectors are
  reserved for comfortable headroom for schema growth. The capacity guard
  (`serialize(...).size() > store_.capacity()`) can therefore never trip under the current
  schema, but is retained to satisfy Req 3.5 / 4.2 unconditionally and to protect future schema
  changes.

## Correctness Properties

*A property is a characteristic or behavior that should hold true across all valid executions
of a system — essentially, a formal statement about what the system should do. Properties serve
as the bridge between human-readable specifications and machine-verifiable correctness
guarantees.*

The serialization, CRC, validation, and orchestration logic is pure and host-testable against
an in-memory fake `IFlashStore`. The real flash write, multicore lockout, and all real-time
timing bounds (Req 2.4, 2.5, 4.3–4.5, 7.1, 7.3–7.5) are hardware/timing concerns verified by
integration and on-target checks, not property tests. The following properties capture the
universal, input-varying guarantees of the persistence logic.

### Property 1: Serialization round-trip preserves every field

*For any* valid `PersistableConfig` snapshot, serializing it into a Save_Record and then
deserializing that record produces a `PersistableConfig` in which the pattern count, sequencer
BPM, MIDI clock enable flag, and — for every pattern — the gate parameters, pitch count/order/
contents, velocity count/order/contents, MIDI channel, and active flag are each bitwise
identical to the original snapshot.

**Validates: Requirements 2.3, 3.2, 3.3, 3.4, 5.3**

### Property 2: Save-then-load store round-trip equals the saved config

*For any* valid `PersistableConfig`, performing a successful `save(cfg)` into an
`IFlashStore` and then a `load()` from the same store yields a config equal in every field to
`cfg`. (This exercises the full serialize → program → read-back → deserialize path through the
store boundary.)

**Validates: Requirements 4.6, 5.4, 5.5**

### Property 3: CRC detects payload corruption

*For any* valid Save_Record and *any* mutation of its payload bytes that changes the payload,
deserialization recomputes a CRC that does not match the stored CRC, returns a CRC-mismatch
load failure, and does not populate the output config.

**Validates: Requirements 3.6, 6.2**

### Property 4: Any invalid or absent record yields defaults without mutating state

*For any* byte span that is not a valid Save_Record — wrong magic, unsupported version, a
length shorter than the header, a length shorter than the declared payload, or an erased
(all-`0xFF`) region — deserialization returns the corresponding non-OK load status and leaves
the output config unchanged, so the caller retains the firmware defaults.

**Validates: Requirements 3.7, 5.6, 5.7, 6.1, 6.3, 6.4**

### Property 5: Oversized records never touch flash

*For any* snapshot whose serialized Save_Record exceeds the Storage_Region capacity, `save`
reports a capacity failure, performs no erase or program, and leaves the previously stored
bytes unchanged.

**Validates: Requirements 1.6, 3.5, 4.2**

### Property 6: Loading is read-only

*For any* Storage_Region contents, `load` performs zero writes to the flash store, leaving the
region byte-for-byte unchanged.

**Validates: Requirements 6.5, 6.6**

### Property 7: An S press without CTRL always routes to the active view

*For any* modifier bitmask that does not have the CTRL bit set, a `KEY_PRESSED` event for key
`S` is routed to the active view for view-specific handling and never initiates a
Save_Operation.

**Validates: Requirements 1.3**

## Error Handling

All error paths converge on two invariants: **a failed save never corrupts the previously
stored configuration**, and **a failed load never corrupts the in-memory configuration**
(defaults are used instead).

### Save-path errors

- **Capacity exceeded (Req 3.5, 4.2).** `save` calls `serialize` first and compares the size to
  `store_.capacity()` *before* any flash access. If it would not fit, it returns
  `FAIL_CAPACITY` with no erase or program. Under the current schema (max 676 bytes vs 8192
  capacity) this cannot trip, but the guard is unconditional for future schema growth.
- **Snapshot unavailable (Req 2.5).** In the chosen design the snapshot is a synchronous copy
  of core0's `UIState`, so it cannot time out; the `FAIL_SNAPSHOT` outcome exists for
  completeness and future designs.
- **Erase/program failure (Req 4.8).** `FlashStore::eraseAndProgram` returns `ERASE_FAILED` or
  `PROGRAM_FAILED`, which the manager maps to `FAIL_FLASH`. Because erase happens before program
  and the record is fully validated first, a failure leaves the sector either fully erased or
  partially written — but the *previously reported* configuration is only considered valid once
  read-back verify passes, so a partial write is treated as no valid save (the old record, if
  any, is gone but the outcome is failure and the UI says so).
- **Read-back mismatch (Req 4.6, 4.8).** After programming, `eraseAndProgram` reads the region
  back via `XIP_BASE + regionOffset` and compares to the intended bytes. Any difference returns
  `VERIFY_MISMATCH` → `FAIL_FLASH`.
- **In-progress debounce (Req 1.4).** A `saveInProgress` flag guards the trigger: while set, the
  reducer's `requestSave` is a no-op for additional Ctrl+S events. It is cleared when the
  outcome is reported or the completion bound elapses.
- **Completion / watchdog bounds (Req 1.1, 1.6, 7.5).** The UI loop tracks when the save was
  requested. If the save routine returns within 2000 ms, its outcome drives the banner. A
  hard watchdog at 5000 ms forces a failure banner and clears `saveInProgress` so a subsequent
  Ctrl+S is accepted, even in the (not-expected) case the write routine never returns an
  outcome.

### Flash write procedure (RP2040 rules)

`FlashStore::eraseAndProgram` executes this sequence, with the flash-touching core marked so it
runs from RAM:

1. Round the write length up to whole pages (`FLASH_PAGE_SIZE = 256`) and sectors
   (`FLASH_SECTOR_SIZE = 4096`); pad the buffer with `0xFF`.
2. `multicore_lockout_start_blocking()` to park the other core (core1). core1 must have called
   `multicore_lockout_victim_init()` during its startup so it can be locked out. This satisfies
   "prevent both cores executing from flash" (Req 4.4).
3. `uint32_t irq = save_and_disable_interrupts();` on the writing core.
4. `flash_range_erase(regionOffset, sectorSpan)` then
   `flash_range_program(regionOffset, buffer, pageSpan)`. These calls live in a
   `__no_inline_not_in_flash_func` routine so the writing core fetches instructions from RAM,
   not XIP, while flash is inaccessible.
5. `restore_interrupts(irq);`
6. `multicore_lockout_end_blocking()` to resume core1 (Req 4.5).
7. Read back `[regionOffset, len)` via `XIP_BASE` and `memcmp` against the intended bytes
   (Req 4.6). Return `OK` only on an exact match.

Address bounds (Req 4.1): all offsets are relative to `regionOffset = PICO_FLASH_SIZE_BYTES -
STORAGE_SIZE` and clamped to `STORAGE_SIZE`, so no write can reach the program image.

### Load-path errors (Req 3.6, 3.7, 5.7, 6.1–6.4)

`deserialize` validates in order and returns a specific `LoadStatus` on the first failure,
never mutating `out`:

1. Length `< HEADER_SIZE` → `TRUNCATED`.
2. Magic `!= {'G','S'}` → `BAD_MAGIC`. An erased region reads as all `0xFF`, whose first two
   bytes are not the magic → treated as `ABSENT`/`BAD_MAGIC` and mapped to defaults (Req 6.1,
   5.6).
3. Version unsupported → `BAD_VERSION` (Req 6.3).
4. Available bytes `< HEADER_SIZE + payloadLength` → `TRUNCATED` (Req 6.4).
5. `crc32(payload) != header.crc32` → `CRC_MISMATCH` (Req 3.6, 6.2).
6. Otherwise decode into `out` and return `OK`.

On any non-OK status the manager keeps the firmware defaults in memory, leaves the
Storage_Region untouched (Req 6.5, 6.6 — `load` never writes), and the UI raises the "saved
config not loaded" banner (Req 6.7).

## Testing Strategy

### Dual approach

- **Property tests** cover the seven universal guarantees above, host-side, against the pure
  codec and the `PersistenceManager` wired to an in-memory fake `IFlashStore`. No hardware.
- **Unit / example tests** cover deterministic mappings and specific scenarios (header layout,
  Ctrl+S recognition, outcome→banner mapping, in-progress debounce).
- **Integration / on-target tests** cover the real flash write, multicore lockout, power-cycle
  persistence, and all real-time timing bounds — none of which can run on the host.

### PBT applicability

PBT **is** appropriate here: the serializer/deserializer/CRC/validation form a pure,
input-varying transformation over a large structured input space (up to 15 patterns × variable
sets), and the canonical parser/serializer round-trip and corruption-detection properties apply
directly. The flash I/O layer itself (multicore lockout, XIP execution rules, LCD timing) is
**not** PBT-suitable and is covered by integration tests instead.

### In-memory fake flash store (host-only)

```cpp
// tests/persistence/FakeFlashStore.h
#include "persistence/IFlashStore.h"
#include <vector>
#include <cstring>

class FakeFlashStore : public persistence::IFlashStore {
public:
    explicit FakeFlashStore(std::size_t cap) : bytes_(cap, 0xFF), cap_(cap) {}
    std::size_t capacity() const override { return cap_; }
    void read(std::size_t off, uint8_t* dst, std::size_t len) const override {
        std::memcpy(dst, bytes_.data() + off, len);
    }
    persistence::FlashResult eraseAndProgram(const uint8_t* data, std::size_t len) override {
        if (len > cap_) return persistence::FlashResult::PROGRAM_FAILED;
        if (failNext_) { failNext_ = false; return injected_; } // fault injection
        writeCount_++;
        std::fill(bytes_.begin(), bytes_.end(), 0xFF);          // model erase
        std::memcpy(bytes_.data(), data, len);                  // model program
        return persistence::FlashResult::OK;
    }
    // test helpers
    int writeCount() const { return writeCount_; }
    void injectFailure(persistence::FlashResult r) { failNext_ = true; injected_ = r; }
    const std::vector<uint8_t>& raw() const { return bytes_; }
private:
    std::vector<uint8_t> bytes_;
    std::size_t cap_;
    int writeCount_ = 0;
    bool failNext_ = false;
    persistence::FlashResult injected_ = persistence::FlashResult::OK;
};
```

### Host build integration

An existing host test harness lives under `tests/` (`tests/CMakeLists.txt`, a standard
desktop C++17 build with `-Wall -Wextra` and hand-written stubs). This feature adds to that
harness:

- Source: `src/persistence/SaveRecord.cpp`, `src/persistence/PersistenceManager.cpp` (both
  SDK-free) plus the new test files and `FakeFlashStore.h`. `FlashStore.cpp` is **not** added to
  the host build (it is the only SDK-dependent persistence TU).
- A property-based testing library for C++ is required; the harness currently uses hand-rolled
  assertions. Recommended: [RapidCheck](https://github.com/emil-e/rapidcheck) for first-class
  `for-all` generation and shrinking. *Content was rephrased for compliance with licensing
  restrictions.* If adding a dependency is undesirable, properties can be approximated with a
  seeded generator loop of ≥100 iterations using the existing harness, but a real PBT library is
  preferred.
- Each property test runs **≥100 iterations** and is tagged with a comment:
  `// Feature: persist-settings, Property {n}: {property text}`.

### Property test mapping

| Property | Generator / assertion sketch |
| --- | --- |
| P1 round-trip (Req 2.3, 3.2, 3.3, 3.4, 5.3) | Generate random valid `PersistableConfig` (patternCount 0..15; per pattern random gate params in range, pitch/velocity counts 0..16 with random contents/order, channel 1..16, active 0/1); assert `deserialize(serialize(cfg)) == cfg` field-by-field. |
| P2 store round-trip (Req 4.6, 5.4, 5.5) | Generate random valid cfg; `save(cfg)` into `FakeFlashStore`; `load()`; assert equal to cfg. |
| P3 CRC detection (Req 3.6, 6.2) | Serialize random cfg; flip/replace ≥1 payload byte to a different value; assert `deserialize` returns `CRC_MISMATCH` and `out` unchanged. |
| P4 defaults-on-invalid (Req 3.7, 5.6, 5.7, 6.1, 6.3, 6.4) | Generate invalid spans (all-`0xFF`; wrong magic; bad version; truncated below header; truncated below declared payload); assert correct non-OK status and `out` untouched. |
| P5 capacity guard (Req 1.6, 3.5, 4.2) | `FakeFlashStore` with tiny capacity; write a valid record first; attempt `save(cfg)` whose serialized size exceeds capacity; assert `FAIL_CAPACITY`, `writeCount()` unchanged, `raw()` unchanged. |
| P6 load read-only (Req 6.5, 6.6) | For random region contents, call `load()`; assert `writeCount() == 0` and `raw()` unchanged. |
| P7 non-CTRL S routing (Req 1.3) | For any `mods` without the CTRL bit, `reduce()` a `KEY_PRESSED` S with a recording view; assert the view received the event and no save was requested. |

### Example / smoke / integration tests

- **Example (Req 3.1):** serialize a fixed known config; assert the 12-byte header — magic
  `{'G','S'}`, version `1`, little-endian payload length, CRC field — precedes the payload.
- **Example (Req 1.1, 1.2):** `reduce()` a `KEY_PRESSED` S with `mod::CTRL` and a recording
  view; assert save is requested and the view did **not** receive the event.
- **Example (Req 1.4):** with `saveInProgress` set, a second Ctrl+S is ignored.
- **Example (Req 4.7, 4.8):** fake store returns `OK` → `save` returns `SUCCESS`; each
  `FlashResult` failure → a failure outcome.
- **Example (Req 7.2, 6.7):** assert the success, failure, and "not loaded" banner texts are
  mutually distinct.
- **Integration / on-target (Req 2.4, 2.5, 4.1, 4.3, 4.4, 4.5, 5.1, 5.5, 7.1, 7.3, 7.4, 7.5):**
  on real hardware verify a Ctrl+S save survives a power cycle; the sequencer's MIDI clock
  stays within 1 ms during the write; core1 is parked and resumes cleanly; the LCD banner
  timing bounds hold; and the write only ever touches the reserved region. 1–3 representative
  runs; these exercise the real Pico SDK and cannot run on the host.
