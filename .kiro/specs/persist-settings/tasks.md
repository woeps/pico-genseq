# Implementation Plan: Persist Settings

## Overview

This plan adds durable, versioned, CRC-protected storage of the sequencer's musical
configuration to a reserved region at the top of RP2040 flash, restored on boot. Work proceeds
bottom-up so each step compiles and is testable before the next depends on it: define the plain
`PersistableConfig` snapshot and the SDK-free `IFlashStore` interface first; implement the pure
`SaveRecord` codec (serialize / deserialize / validate / CRC-32); add the host-testable
`PersistenceManager` orchestration over `IFlashStore`; then add the firmware-only `FlashStore`
that drives the real RP2040 erase/program under multicore lockout; wire core1 to make itself a
lockout victim; intercept `Ctrl + S` in the pure reducer and add the `UIState`↔`PersistableConfig`
mapping plus the sync-command restore path; wire load-on-boot, save-on-request, and LCD feedback
into the core0 UI loop; and finally extend the CMake builds. Each step ends integrated into the
firmware with no orphaned code.

The persistence codec and orchestration are pure (`<cstdint>`, `<vector>`) and are built and
tested in the existing host harness under `test/` (RapidCheck, `pico_stubs` shadow headers). The
design document's Testing Strategy refers to this harness as `tests/`; this repo's live host
harness is `test/` (the sibling midi-output-interface feature's harness), so the persistence host
tests are added there. `FlashStore.cpp` is firmware-only and is **never** added to the host build.

Implementation language: **C++17** (matches the existing firmware and the design's concrete code).

## Tasks

- [x] 1. Define the persistable snapshot and the flash-store interface
  - [x] 1.1 Create `src/persistence/PersistableConfig.h`
    - Plain aggregate in namespace `persistence`; include `<cstdint>` and `"../common/pitch_set.h"` (for `common::PlayingOrder`); no Pico SDK includes
    - Define `constexpr uint8_t MAX_PATTERNS = 15;` and `constexpr uint8_t MAX_SET_LEN = 16;` mirroring `ui::state` constants
    - `struct PatternConfig`: `gateAlgorithm, gateSteps, gatePulses, gateRotation, gateNoteLength, gateLength` (all `uint8_t`); `pitchCount` (`uint8_t`), `pitchOrder` (`uint8_t`), `pitches[MAX_SET_LEN]`; `velocityCount`, `velocityOrder`, `velocities[MAX_SET_LEN]`; `midiChannel` (`uint8_t`), `active` (`uint8_t` 0/1)
    - `struct PersistableConfig`: `patternCount` (`uint8_t`), `bpm` (`uint16_t`), `midiClockEnabled` (`uint8_t` 0/1), `PatternConfig patterns[MAX_PATTERNS]`
    - Only durable fields — no transient `position` / `randomState`
    - _Requirements: 2.3, 3.2_

  - [x] 1.2 Create `src/persistence/IFlashStore.h`
    - Pure interface in namespace `persistence`; include only `<cstddef>` and `<cstdint>`; no Pico SDK includes
    - `enum class FlashResult { OK, ERASE_FAILED, PROGRAM_FAILED, VERIFY_MISMATCH };`
    - `class IFlashStore` with `virtual ~IFlashStore() = default;`
    - `virtual std::size_t capacity() const = 0;`
    - `virtual void read(std::size_t offset, uint8_t* dst, std::size_t len) const = 0;` (offsets relative to region base, never absolute flash addresses)
    - `virtual FlashResult eraseAndProgram(const uint8_t* data, std::size_t len) = 0;` (returns OK only if erase, program, and read-back verify all succeed)
    - _Requirements: 4.1, 4.6_

- [x] 2. Implement the SaveRecord codec (pure, host-compilable)
  - [x] 2.1 Create `src/persistence/SaveRecord.h`
    - Namespace `persistence`; include `<cstdint>`, `<vector>`, `<cstddef>`, `"PersistableConfig.h"`; no SDK
    - `constexpr uint8_t MAGIC[2] = {'G','S'};`, `constexpr uint8_t FORMAT_VERSION = 1;`, `constexpr std::size_t HEADER_SIZE = 2 + 1 + 1 + 4 + 4;` (= 12)
    - `enum class LoadStatus { OK, ABSENT, BAD_MAGIC, BAD_VERSION, TRUNCATED, CRC_MISMATCH };`
    - Declare `std::vector<uint8_t> serialize(const PersistableConfig& cfg);`
    - Declare `LoadStatus deserialize(const uint8_t* bytes, std::size_t len, PersistableConfig& out);`
    - Declare `uint32_t crc32(const uint8_t* data, std::size_t len);`
    - _Requirements: 3.1_

  - [x] 2.2 Implement `crc32` and `serialize` in `src/persistence/SaveRecord.cpp`
    - `crc32`: table-driven CRC-32, polynomial `0xEDB88320` (reflected), computed entirely in RAM
    - `serialize`: emit 12-byte header — magic `{'G','S'}` (2B), version `1` (1B), reserved `0` (1B), `payloadLength` uint32 LE (4B), `crc32` uint32 LE (4B) — then the count-driven little-endian payload: `patternCount` (u8), `bpm` (u16 LE), `midiClockEnabled` (u8), then per pattern `gateAlgorithm, gateSteps, gatePulses, gateRotation, gateNoteLength, gateLength, pitchCount, pitchOrder, pitches[pitchCount], velocityCount, velocityOrder, velocities[velocityCount], midiChannel, active`
    - CRC computed over payload bytes only, stored in the header (Req 3.3)
    - Deterministic output for a given snapshot
    - _Requirements: 3.1, 3.2, 3.3_

  - [x] 2.3 Implement `deserialize` (validate-in-order) in `src/persistence/SaveRecord.cpp`
    - Validate in strict order, returning on first failure and never mutating `out`: `len < HEADER_SIZE` → `TRUNCATED`; magic `!= {'G','S'}` → `BAD_MAGIC` (all-`0xFF` erased region falls here → mapped to defaults); version `!= FORMAT_VERSION` → `BAD_VERSION`; `len < HEADER_SIZE + payloadLength` → `TRUNCATED`; `crc32(payload) != header.crc32` → `CRC_MISMATCH`
    - On success decode the count-driven payload into `out` and return `OK`
    - _Requirements: 3.4, 3.6, 3.7, 5.6, 5.7, 6.1, 6.2, 6.3, 6.4_

  - [x]* 2.4 Write property test for the serialization round-trip
    - **Property 1: Serialization round-trip preserves every field**
    - **Validates: Requirements 2.3, 3.2, 3.3, 3.4, 5.3**
    - New file `test/property1_persist_roundtrip.cpp`; generate random valid `PersistableConfig` (patternCount 0..15; per pattern gate params in range, pitch/velocity counts 0..16 with random contents/order, channel 1..16, active 0/1); assert `deserialize(serialize(cfg)) == cfg` field-by-field
    - ≥100 iterations; tag `// Feature: persist-settings, Property 1: serialization round-trip`
    - _Requirements: 2.3, 3.2, 3.3, 3.4, 5.3_

  - [x]* 2.5 Write property test for CRC corruption detection
    - **Property 3: CRC detects payload corruption**
    - **Validates: Requirements 3.6, 6.2**
    - New file `test/property3_crc_detection.cpp`; serialize a random cfg, mutate ≥1 payload byte to a different value, assert `deserialize` returns `CRC_MISMATCH` and leaves `out` untouched
    - ≥100 iterations; tag `// Feature: persist-settings, Property 3: CRC detects corruption`
    - _Requirements: 3.6, 6.2_

  - [x]* 2.6 Write property test for invalid/absent records
    - **Property 4: Any invalid or absent record yields defaults without mutating state**
    - **Validates: Requirements 3.7, 5.6, 5.7, 6.1, 6.3, 6.4**
    - New file `test/property4_invalid_records.cpp`; generate all-`0xFF` spans, wrong-magic, bad-version, sub-header-length, and sub-payload-length spans; assert the correct non-OK `LoadStatus` and that `out` is unchanged
    - ≥100 iterations; tag `// Feature: persist-settings, Property 4: invalid records yield defaults`
    - _Requirements: 3.7, 5.6, 5.7, 6.1, 6.3, 6.4_

  - [x]* 2.7 Write example test for the fixed header layout
    - New file `test/example_header_layout.cpp`; serialize a fixed known config and assert the 12-byte header — magic `{'G','S'}`, version `1`, little-endian `payloadLength`, little-endian `crc32` — precedes the payload at the documented offsets
    - _Requirements: 3.1_

- [x] 3. Implement PersistenceManager orchestration (pure, host-compilable)
  - [x] 3.1 Create `src/persistence/PersistenceManager.h`
    - Namespace `persistence`; include `"IFlashStore.h"`, `"SaveRecord.h"`, `"PersistableConfig.h"`; no SDK
    - `enum class SaveOutcome { SUCCESS, FAIL_CAPACITY, FAIL_SNAPSHOT, FAIL_FLASH };`
    - `class PersistenceManager` with `explicit PersistenceManager(IFlashStore& store)`, `SaveOutcome save(const PersistableConfig& snapshot);`, `LoadStatus load(PersistableConfig& out);`, private `IFlashStore& store_;`
    - _Requirements: 4.7_

  - [x] 3.2 Implement `save` in `src/persistence/PersistenceManager.cpp`
    - `serialize(snapshot)` first; if `bytes.size() > store_.capacity()` return `FAIL_CAPACITY` with no flash access (checked before any erase/program — Req 3.5, 4.2)
    - Otherwise call `store_.eraseAndProgram(bytes.data(), bytes.size())` and map `FlashResult`: `OK`→`SUCCESS`; `ERASE_FAILED`/`PROGRAM_FAILED`/`VERIFY_MISMATCH`→`FAIL_FLASH`
    - _Requirements: 3.5, 4.2, 4.7, 4.8_

  - [x] 3.3 Implement `load` in `src/persistence/PersistenceManager.cpp`
    - Read `HEADER_SIZE` bytes via `store_.read`, parse declared `payloadLength`, read `HEADER_SIZE + payloadLength` bytes (clamped to `store_.capacity()`), then `deserialize(...)`
    - Return the `LoadStatus`; on any non-OK leave `out` at its caller-provided defaults and perform zero writes (read-only)
    - _Requirements: 5.2, 6.5_

  - [x] 3.4 Create the in-memory fake flash store for the host build
    - New file `test/persistence/FakeFlashStore.h`; `class FakeFlashStore : public persistence::IFlashStore` backed by `std::vector<uint8_t> bytes_(cap, 0xFF)`
    - `read` = memcpy from `bytes_ + off`; `eraseAndProgram` models erase (fill `0xFF`) + program (memcpy), increments `writeCount_`, supports fault injection via `injectFailure(FlashResult)`; expose `writeCount()`, `raw()`
    - Include only `"persistence/IFlashStore.h"`, `<vector>`, `<cstring>`; no Pico SDK
    - _Requirements: 4.6, 4.8_

  - [x]* 3.5 Write property test for the store round-trip
    - **Property 2: Save-then-load store round-trip equals the saved config**
    - **Validates: Requirements 4.6, 5.4, 5.5**
    - New file `test/property2_store_roundtrip.cpp`; generate random valid cfg, `save(cfg)` into a `FakeFlashStore`, then `load()`, assert equal to `cfg` field-by-field
    - ≥100 iterations; tag `// Feature: persist-settings, Property 2: store round-trip`
    - _Requirements: 4.6, 5.4, 5.5_

  - [x]* 3.6 Write property test for the capacity guard
    - **Property 5: Oversized records never touch flash**
    - **Validates: Requirements 1.6, 3.5, 4.2**
    - New file `test/property5_capacity_guard.cpp`; use a `FakeFlashStore` with a tiny capacity, write a valid record first, then attempt a `save(cfg)` whose serialized size exceeds capacity; assert `FAIL_CAPACITY`, `writeCount()` unchanged, `raw()` unchanged
    - ≥100 iterations; tag `// Feature: persist-settings, Property 5: capacity guard`
    - _Requirements: 1.6, 3.5, 4.2_

  - [x]* 3.7 Write property test for read-only loading
    - **Property 6: Loading is read-only**
    - **Validates: Requirements 6.5, 6.6**
    - New file `test/property6_load_readonly.cpp`; for random region contents call `load()`, assert `writeCount() == 0` and `raw()` byte-for-byte unchanged
    - ≥100 iterations; tag `// Feature: persist-settings, Property 6: load is read-only`
    - _Requirements: 6.5, 6.6_

  - [x]* 3.8 Write example tests for outcome mapping
    - New file `test/example_outcome_mapping.cpp`; fake store returns `OK` → `save` returns `SUCCESS`; inject each `FlashResult` failure → `FAIL_FLASH`; oversized → `FAIL_CAPACITY`
    - _Requirements: 4.7, 4.8_

- [x] 4. Checkpoint - codec and manager verified on host
  - Configure and build the host harness (`cmake -B test/build -S test`, `cmake --build test/build`) and run `ctest --test-dir test/build`; confirm the new persistence property/example tests pass
  - Ensure all tests pass, ask the user if questions arise.
  - _Requirements: 3.4, 4.6, 4.7, 4.8, 5.4_

- [x] 5. Implement the firmware-only FlashStore (Pico SDK)
  - [x] 5.1 Create `src/persistence/FlashStore.h`
    - Namespace `persistence`; include `"IFlashStore.h"`
    - `constexpr std::size_t STORAGE_SECTORS = 2;` and `constexpr std::size_t STORAGE_SIZE = STORAGE_SECTORS * 4096u;` (8192 bytes)
    - `class FlashStore : public IFlashStore` with `FlashStore();` (computes region offset), `std::size_t capacity() const override { return STORAGE_SIZE; }`, `read(...) override`, `eraseAndProgram(...) override`, private `std::size_t regionOffset_;`
    - _Requirements: 4.1_

  - [x] 5.2 Implement `FlashStore` in `src/persistence/FlashStore.cpp`
    - Include `"FlashStore.h"`, `"hardware/flash.h"`, `"hardware/sync.h"`, `"pico/multicore.h"`, `<cstring>`
    - Constructor: `regionOffset_ = PICO_FLASH_SIZE_BYTES - STORAGE_SIZE` (sector-aligned)
    - `read`: `memcpy(dst, (const uint8_t*)(XIP_BASE + regionOffset_ + offset), len)`
    - `eraseAndProgram`: pad the buffer to whole pages (`FLASH_PAGE_SIZE = 256`) / sectors (`FLASH_SECTOR_SIZE = 4096`) with `0xFF`; `multicore_lockout_start_blocking()` to park core1 (Req 4.4); `save_and_disable_interrupts()`; call `flash_range_erase(regionOffset_, sectorSpan)` + `flash_range_program(regionOffset_, buffer, pageSpan)` inside a `__no_inline_not_in_flash_func` RAM routine; `restore_interrupts(irq)`; `multicore_lockout_end_blocking()` (Req 4.5); read back via `XIP_BASE + regionOffset_` and `memcmp` against the intended bytes → return `OK` only on exact match, else `VERIFY_MISMATCH`/`ERASE_FAILED`/`PROGRAM_FAILED` (Req 4.6)
    - All offsets clamped to `STORAGE_SIZE` so no write reaches the program image (Req 4.1)
    - _Requirements: 4.1, 4.3, 4.4, 4.5, 4.6, 4.8_

  - [x] 5.3 Make core1 a multicore lockout victim
    - Read the current core1 entry (`src/sequencer/sequencer_task.cpp`, function `sequencer_task()`); call `multicore_lockout_victim_init()` at the start of `sequencer_task()` (core1 context) before entering the command/update loop, so `multicore_lockout_start_blocking()` on core0 can park it
    - _Requirements: 4.4, 4.5_

- [x] 6. Intercept Ctrl+S and add the UIState mapping / restore path
  - [x] 6.1 Add save-status fields to `src/ui/state/UIState.h`
    - Add a `bool saveRequested` flag (set by the reducer, drained by the UI loop), a small `SaveStatus`/banner state sufficient to represent success/failure/not-loaded, and a boot `configNotLoaded` flag
    - Keep existing fields and layout otherwise unchanged
    - _Requirements: 1.4, 6.7, 7.2_

  - [x] 6.2 Recognize the Save_Combo in `src/ui/state/Reducer.cpp`
    - In the anonymous namespace add `bool isSaveCombo(const events::Event& e)` returning true for `KEY_PRESSED` with `id == KeyId::S` and `(mods & mod::CTRL) != 0`
    - In `reduce()`, before the active-view routing and alongside/before the existing `isReserved` path: if `isSaveCombo(event)` copy state, call a `requestSave(next)` helper that sets `saveRequested` (pure — no flash access, no blocking), and return `next` without routing to any view (Req 1.2)
    - Plain `S` (no CTRL) is not reserved and must still fall through to the active view (Req 1.3)
    - _Requirements: 1.1, 1.2, 1.3_

  - [x] 6.3 Add the UIState ↔ PersistableConfig mapping and restore helpers in `src/ui/state/Reducer.cpp` (or a small helper TU)
    - `toPersistableConfig(const UIState&) -> PersistableConfig`: `patternCount` ← `patternCount`; per pattern `active` ← bit of `activePatterns`; gate fields ← `gateSetConfigs[i]`; pitch fields ← `pitchSetConfigs[i]`; velocity fields ← `velocitySetConfigs[i]`; `bpm` ← `bpm`; `midiChannel`/`midiClockEnabled` per current firmware convention
    - `applyPersistableConfig(UIState&, const PersistableConfig&)`: populate `UIState` from a loaded config (inverse mapping)
    - Restore replay: reuse the existing sync path — `syncGateSet` / `syncPitchSet` / `syncVelocitySet` plus `PATTERN_ADD` and `BPM_SET` — to seed core1 from the restored `UIState`
    - _Requirements: 5.3, 5.4_

  - [x]* 6.4 Write property test for non-CTRL S routing
    - **Property 7: An S press without CTRL always routes to the active view**
    - **Validates: Requirements 1.3**
    - New file `test/property7_s_routing.cpp`; for any `mods` bitmask without the CTRL bit, `reduce()` a `KEY_PRESSED` S with a recording view; assert the view received the event and `saveRequested` is false
    - ≥100 iterations; tag `// Feature: persist-settings, Property 7: non-CTRL S routes to view`
    - _Requirements: 1.3_

  - [x]* 6.5 Write example test for Ctrl+S recognition and debounce
    - New file `test/example_save_combo.cpp`; `reduce()` a `KEY_PRESSED` S with `mod::CTRL` and a recording view → assert `saveRequested` set and the view did NOT receive the event (Req 1.1, 1.2); with a save already in progress a second Ctrl+S is ignored (Req 1.4)
    - _Requirements: 1.1, 1.2, 1.4_

- [x] 7. Wire load-on-boot, save-on-request, and LCD feedback into the UI loop
  - [x] 7.1 Load and restore on boot in `src/ui/UIController` (initialize)
    - Construct a `persistence::FlashStore` + `persistence::PersistenceManager`; call `load()` during `UIController::initialize()` BEFORE any `PLAY` can be dispatched (Req 5.1)
    - On `LoadStatus::OK` apply the config into `UIState` and replay the sync commands (task 6.3); on any non-OK keep defaults, leave the Storage_Region untouched, and set the `configNotLoaded` banner flag (Req 6.5, 6.7)
    - _Requirements: 5.1, 5.3, 6.5, 6.7_

  - [x] 7.2 Drain the save request and drive timing in `src/ui/UIController` update (and/or the `ui.cpp` loop)
    - When `saveRequested` is set and no save is in progress, build a snapshot copy of `UIState`, map to `PersistableConfig`, call `PersistenceManager::save(snapshot)`; set `saveInProgress` while running and honor the in-progress debounce (Req 1.4)
    - Track the request time; drive the outcome banner within the 2000 ms completion limit, and a hard 5000 ms watchdog that forces a failure banner and clears `saveInProgress` so a subsequent Ctrl+S is accepted (Req 1.1, 7.5)
    - _Requirements: 1.1, 1.4, 1.5, 1.6, 7.5_

  - [x] 7.3 Present save/boot banners via `hardware::Display`
    - Add a transient banner mechanism to the UI update path: on success/failure use `Display` `clear` + `setCursor` + `print` with distinct text for success vs failure (Req 7.1, 7.2); on boot fallback show a distinct "saved config not loaded" banner (Req 6.7)
    - Record the shown time; clear it and restore prior display content between 1 s and 2 s after it appeared (Req 7.3)
    - _Requirements: 6.7, 7.1, 7.2, 7.3_

  - [x]* 7.4 Write example test for banner-text distinctness and FlashResult mapping
    - New file `test/example_banner_mapping.cpp`; assert the success, failure, and "not loaded" banner texts are mutually distinct (Req 7.2, 6.7); assert each `FlashResult` maps to the documented `SaveOutcome` and to the failure banner (Req 4.7, 4.8)
    - _Requirements: 4.7, 4.8, 6.7, 7.2_

- [x] 8. Extend the CMake builds
  - [x] 8.1 Add persistence sources and libs to the firmware `CMakeLists.txt`
    - Add `file(GLOB_RECURSE PERSISTENCE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/persistence/*.cpp")` (mirroring `SEQUENCER_SOURCES`) and include `${PERSISTENCE_SOURCES}` in `add_executable(genseq ...)`
    - Add `src/persistence` to `target_include_directories(genseq PRIVATE ...)`
    - Add `hardware_flash` and `hardware_sync` to `target_link_libraries(genseq ...)`
    - _Requirements: 4.1, 4.3_

  - [x] 8.2 Add the persistence codec to the host `test/CMakeLists.txt`
    - Add `src/persistence/SaveRecord.cpp` and `src/persistence/PersistenceManager.cpp` (both SDK-free) to the host test build/include path; add `${SRC_DIR}/persistence` and `${TEST_DIR}/persistence` to the include dirs so `FakeFlashStore.h` and the new `test/property*_persist*.cpp` / `test/example_*.cpp` sources compile and are swept into `genseq_property_tests`
    - Do NOT add `src/persistence/FlashStore.cpp` to the host build (it is the only SDK-dependent persistence TU)
    - _Requirements: 4.6_

- [x] 9. Final checkpoint - host tests and firmware build pass
  - Run the host property/example tests (`ctest --test-dir test/build`) and confirm they pass; build the firmware with the Pico SDK CMake build and confirm zero errors
  - Ensure all tests pass, ask the user if questions arise.
  - _Requirements: 3.4, 4.6, 4.7, 5.3, 5.4_

## Hardware-Only Integration Tests (not automatable on host)

These validate the real RP2040 flash write path, multicore lockout, and real-time timing and
require hardware (and, for timing, a logic analyzer / MIDI monitor). They are out of scope for
the host harness and are performed manually on-device over 1–3 representative runs.

- Integration (Req 5.5): perform a `Ctrl+S` save, power-cycle the device, and confirm the saved configuration is restored on the next boot.
- Integration (Req 2.4): confirm no MIDI tick interval deviates by more than 1 ms from its nominal period while a save (erase+program) is in progress.
- Integration (Req 4.4, 4.5): confirm core1 is parked for the full erase/program window and resumes clean execution from flash afterward.
- Integration (Req 4.1): confirm a write only ever touches the reserved Storage_Region and never the program image.
- Integration (Req 5.1): confirm load-and-restore completes before the sequencer emits any MIDI on boot.
- Integration (Req 7.1, 7.3, 7.4, 7.5): confirm the LCD success/failure banner appears within 200 ms, stays visible 1–2 s, input is processed within 50 ms and the display refreshes at least every 100 ms during the save, and the 5 s watchdog forces a failure banner if no outcome arrives.

## Notes

- Tasks marked with `*` are optional and can be skipped for a faster MVP; core implementation tasks are never optional.
- Each task references specific requirement acceptance-criteria clauses for traceability.
- Checkpoints (tasks 4 and 9) ensure incremental validation of both the host tests and the firmware build.
- Property tests validate the seven universal guarantees (round-trip, store round-trip, CRC detection, defaults-on-invalid, capacity guard, read-only load, non-CTRL S routing) against the pure codec/manager and an in-memory `FakeFlashStore`.
- Example tests cover the fixed header layout, Ctrl+S recognition and debounce, outcome→banner mapping, and FlashResult→SaveOutcome mapping.
- The persistence codec and orchestration are SDK-free and built in the existing `test/` host harness (RapidCheck; falls back to a seeded ≥100-iteration loop if the library is unavailable). `FlashStore.cpp` is firmware-only and is never added to the host build.
- The firmware `GLOB_RECURSE` does not cover `src/persistence`, so task 8.1 adds a `PERSISTENCE_SOURCES` glob, the include dir, and the `hardware_flash` / `hardware_sync` link libraries.

## Task Dependency Graph

```json
{
  "waves": [
    { "id": 0, "tasks": ["1.1", "1.2"] },
    { "id": 1, "tasks": ["2.1"] },
    { "id": 2, "tasks": ["2.2", "2.3"] },
    { "id": 3, "tasks": ["2.4", "2.5", "2.6", "2.7", "3.1", "5.1"] },
    { "id": 4, "tasks": ["3.2", "3.3", "3.4", "5.2", "5.3"] },
    { "id": 5, "tasks": ["3.5", "3.6", "3.7", "3.8", "6.1"] },
    { "id": 6, "tasks": ["6.2", "6.3"] },
    { "id": 7, "tasks": ["6.4", "6.5", "7.1", "7.2"] },
    { "id": 8, "tasks": ["7.3", "8.1", "8.2"] },
    { "id": 9, "tasks": ["7.4"] }
  ]
}
```
