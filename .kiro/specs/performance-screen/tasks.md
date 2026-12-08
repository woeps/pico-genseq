# Implementation Plan: Performance screen

## Overview

The plan goes from the bottom up. First the function-key layout, which is a small change that
every later task depends on. Then the core1 pending table and its tests, then the wire commands and
telemetry, then the core0 state, then the view, then host control and the bench run. Each task ends
in a commit on the feature branch with the host tests green. Hardware work is in task 8 only.

All host tests run with `cmake --build test/build && ctest --test-dir test/build` and
`tests/build/genseq_tests`. Firmware builds use the existing `GENSEQ_HOST_CONTROL=ON` scratch build.

## Tasks

- [ ] 1. Function keys and view order
  - [ ] 1.1 Add F7 and the Q key to the input path
    - `KeyId::F7 = 0x40` and `KeyId::Q` in `src/ui/Types.h`; names in `src/ui/KeyNames.cpp` and the
      host-control name table; check that the HID decoder passes usages `F7` and `Q`
    - Example test: both keys round-trip through the name table and the decoder
    - _Requirements: 1.2_

  - [ ] 1.2 Reorder `ViewId` and the function-key table
    - `ViewId`: `SETTINGS, PERFORMANCE, INSTRUMENTS, PATTERNS, GATE_SET, PITCH_SET, VELOCITY_SET`;
      `FUNCTION_KEY_VIEWS` in `Reducer.cpp`; the Patterns page toggle moves from F3 to F4;
      `UIState::currentView` defaults to `PERFORMANCE`; `H:view` accepts 1 to 7
    - Register a blank `PerformanceView` (clears the matrix) so the view array has no gap
    - Update every existing test, bench script and doc string that sends `view N`, F3, F4, F5 or F6
    - _Requirements: 1.1, 1.3, 1.4_

  - [ ] 1.3 Test the layout
    - Example test: F1 to F7 open the seven views from each view, F4 toggles the Patterns pages and
      F3 does not, and Esc is unchanged in every existing view
    - Property 10
    - _Requirements: 1.1, 1.4_

- [ ] 2. Core1 pending table
  - [ ] 2.1 `PendingOps`
    - `src/sequencer/PendingOps.h`, SDK-free: fixed arrays as in the design, `set`, `clear`,
      `due(tick)` iterating the set bits, one entry per target
    - Example tests: replace, clear, and capacity (15 patterns, 16 Instruments)
    - _Requirements: 6.6, 9.2_

  - [ ] 2.2 Request and apply in `Sequencer`
    - `requestPatternActive`, `requestInstrument`, `applyDue`, `applyAllPending`; resolve with
      `timing_policy::effectiveTick`; compare against the applied state to cancel; apply at once when
      stopped or Immediate; `applyDue` runs at the start of `serviceTick`, also for reconciled ticks
    - `play()` applies every pending entry before the first tick; `stop()` keeps them; the immediate
      `PATTERN_ACTIVATE`, `PATTERN_DEACTIVATE` and `INSTRUMENT_SET` paths clear their target's entry
    - The table lives at file scope in the core1 task, as `g_commandSnapshot` does
    - _Requirements: 5.3, 5.4, 5.5, 6.3, 6.4, 6.7, 9.4, 9.5_

  - [ ] 2.3 Inactive patterns keep their gate phase
    - In `serviceTick`, an inactive pattern advances its gate position and skips emission, random
      draws and pitch and velocity stepping, also on a reconciled tick
    - Update the tests and the golden stream that assumed a frozen inactive pattern
    - _Requirements: 4.4_

  - [ ] 2.4 Property tests for the sequencer
    - Property 1 (boundary), 2 (cancel), 3 (note safety with random mute, Stop and Play), 4 (phase),
      5 (independence), 6 (Stop keeps pending)
    - Files `test/property1_mute_boundary.cpp` and following; tag each with its property
    - _Requirements: 4.4, 5.4, 5.5, 5.6, 6.3, 6.4, 9.3, 9.4, 9.5_

- [ ] 3. Wire commands and telemetry
  - [ ] 3.1 Commands
    - Add `PATTERN_ACTIVE_AT`; extend `INSTRUMENT_SET` `param2` with the muted bit and policy bits
      and update `sendInstrumentSet`, `isValid`, the receive path and `hasMaskWord`
    - Existing senders pass the Instrument's muted flag and Immediate
    - Example tests: encode and decode round trip for every field combination, and the old
      `INSTRUMENT_SET` meaning is unchanged for policy Immediate
    - _Requirements: 4.2, 4.3, 5.4_

  - [ ] 3.2 Telemetry
    - `g_activePatternMask`, `g_instrumentMutedMask`, `g_pendingPatternMask`,
      `g_pendingInstrumentMask`, `g_muteRequestsDone`, `g_patternStep[16]` in
      `sequencer_telemetry.h`, defined in every build, with host definitions for the tests
    - Core1 publishes the applied mask before it clears the pending bit; steps are published per
      tick and on play, stop, add and remove
    - Example tests: the publish order, steps of 0 while stopped, and shifted masks after a pattern
      is removed
    - _Requirements: 2.3, 2.4, 6.5, 9.2_

  - [ ] 3.3 Checkpoint
    - Build the host suites and the firmware; commit

- [ ] 4. Core0 state and mirror
  - [ ] 4.1 `UIState` fields and reducer functions
    - Fields from the design; `requestPatternMuteToggle`, `requestInstrumentMuteToggle`,
      `cancelPending`, `cycleQuantize`; the effective mask for the wanted muted flag; immediate edits
      clear the armed and pending bits of their target
    - Example tests: toggle twice cancels, the displayed target logic, an invalid index is ignored,
      Q cycles beat, bar, immediate and back
    - _Requirements: 4.1, 4.2, 4.3, 4.8, 5.1, 5.2, 5.3, 5.7, 6.3, 6.4, 6.6, 6.7_

  - [ ] 4.2 Mirror
    - A pure function `mirrorMuteState(state, telemetry)` and `UIController::servicePerformance`:
      read pending, then applied, then done; resolve armed targets; copy the playhead; toggle
      `blinkOn` every 400 ms; clear `quantizeOverlay` after 1.5 s; notify at most every 33 ms
    - _Requirements: 2.3, 2.4, 5.2, 6.1, 6.2, 6.5, 6.8_

  - [ ] 4.3 Property tests for state
    - Property 7 (saved state ignores pending) and 8 (mirror converges, never early)
    - _Requirements: 6.5, 8.1, 8.2, 8.3_

- [ ] 5. PerformanceView
  - [ ] 5.1 Rendering
    - Rows, playhead, muted colours, brightness levels, filter by Selected_Instrument, pending
      blink on pixel (0, p), the Instrument strip, the quantize overlay; the load pixel stays as is
    - Pixel tests with the matrix recorder for each rule, and property 9
    - _Requirements: 2.1, 2.2, 2.3, 2.4, 2.5, 2.6, 2.7, 3.1, 3.3, 4.5, 4.6, 6.1, 6.2_

  - [ ] 5.2 Keys
    - Up, Down, Ctrl+Left, Ctrl+Right, M, Shift+M, Q, Esc, Enter as in the design; Space and Ctrl+S
      reach the existing global handlers; the INSTRUMENTS view keeps its own M
    - Example tests for each key, including the shared Instrument selection and `selectedPattern`
      shared with the PATTERNS view
    - _Requirements: 3.2, 3.4, 4.1, 4.2, 4.3, 4.7, 6.4, 7.1, 7.2, 7.3, 7.4_

  - [ ] 5.3 Wire it up
    - Register the view in `UIController`, boot into it, call `servicePerformance` from the UI loop
    - _Requirements: 1.3, 9.1_

  - [ ] 5.4 Checkpoint
    - Host suites and the firmware build; commit

- [ ] 6. Host control
  - [ ] 6.1 Verbs and dump fields
    - `H:mute pattern N`, `H:mute instrument N`, `H:quantize beat|bar|now`; `D:quantize`,
      `D:pending`, `D:applied`, `D:playhead`
    - _Requirements: 9.5_

- [ ] 7. Documentation
  - [ ] 7.1 User manual
    - New section for the Performance screen with keys and screenshots from `tools/manual_screens`;
      renumber the view sections and every F-key reference; the quick start boots into the new screen
    - _Requirements: 1.5_

  - [ ] 7.2 Other docs
    - `test/bench/README.md`, `docs/architecture/repository-structure.md` if a file list changes,
      the `ROADMAP.md` status of milestone 4
    - _Requirements: 1.5_

- [ ] 8. Hardware verification
  - [ ] 8.1 Bench script
    - `test/bench/performance_mute.py`: for each policy, mute and unmute with `H:midilog` and check
      that the first change in the capture is on the boundary; mute during a held note and check for
      the Note Off; Stop with a pending change and Play; Ctrl+S with a pending change, then reboot
      and check the saved state
    - Run it hands-off over host control and record the numbers in `test/bench/README.md`
    - _Requirements: 5.4, 5.6, 8.1, 8.2, 9.3, 9.4, 9.5_

  - [ ] 8.2 Timing check
    - `H:resetmetrics`, run with the Performance screen showing and muting at 255 BPM for 60 s;
      check `maxUiGapUs`, `maxLatenessUs`, `missedTicks` and `core1Fault`
    - _Requirements: 9.1_

- [ ] 9. Final checkpoint
  - All host tests, the firmware build and the bench results are green; the working tree is clean
