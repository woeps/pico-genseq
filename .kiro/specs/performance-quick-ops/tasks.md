# Implementation Plan

Each group ends with a commit and green host tests (`test/build` ctest, `tests/build` genseq_tests).
Tests are not optional. Property numbers refer to design.md.

## Group 1: Wire format and the batch assumption

- [ ] 1.1 Widen the `INSTRUMENT_SET` mode field to bits 5-7 in `src/commands/command.h`
  (`packInstrumentFlags`, `instrumentMode`), allow policy value 3 (Manual) in `packActiveAt`
  and add `kPolicyManual`.
  - Add `PENDING_RELEASE` to `Command`, with a sender in `command.cpp`.
  - Test: property 14 (round trip of every channel, muted and mode combination) and the existing
    command tests.
  - _Requirements: 8.11_
- [ ] 1.2 Write the batch-boundary host test before any feature code.
  - Send a batch of two mute requests so that the beat boundary falls between them. Check that
    both entries get the same tick.
  - If it fails, switch `applyMuteTarget` in group 4 to the fallback in design.md (stage every
    request, then one policy-carrying release), and note the change in design.md.
  - _Requirements: 3.8_
- [ ] 1.3 Commit.

## Group 2: Core1 staged entries and release

- [ ] 2.1 `PendingOps`: add `stagedPatternMask` and `stagedInstrumentMask`, a `staged` argument on
  `setPattern` and `setInstrument` (tick `UINT64_MAX`), `releaseStaged(tick)`, and make
  `clearPattern`, `clearInstrument` and `removePattern` handle the staged bits.
  - Test: unit tests for each function, including `removePattern` shifting the staged mask.
  - _Requirements: 8.11_
- [ ] 2.2 `Sequencer`: a Manual request stores a staged entry before the `!playing` shortcut
  (cancel by equal state stays first). `applyDue` and `applyAllPending` skip staged entries.
  `releaseStaged()` releases with tick 0 while playing and applies the released entries at once
  while stopped. Handle `PENDING_RELEASE` in `processCommand`, and decode policy 3 in both
  request paths.
  - Test: properties 1 to 5 against `Sequencer` with the fake clock and the recording output.
  - _Requirements: 8.2, 8.4, 8.5, 8.6, 8.8, 8.11_
- [ ] 2.3 Telemetry: `g_stagedPatternMask` and `g_stagedInstrumentMask`, written next to the
  pending masks.
  - _Requirements: 6.5_
- [ ] 2.4 Checkpoint: ctest and `genseq_tests` pass, and the default and host-control firmware
  build. Commit.

## Group 3: Core0 state

- [ ] 3.1 `UIState`: `Quantize::MANUAL`, `MuteSnapshot`, `undoSlot`, `undoValid`, `saved`, and
  `overlay` (replaces `quantizeOverlay`). Update every user of `quantizeOverlay`.
  - _Requirements: 1.5, 8.1_
- [ ] 3.2 Saved_State upkeep: set after a successful save and in `applyPersistableConfig`; shift
  and set bits when a pattern or Instrument is created or removed.
  - Test: property 11 and property 12 (`toPersistableConfig` ignores the new state).
  - _Requirements: 2.3, 2.5, 6.4_
- [ ] 3.3 Commit.

## Group 4: Reducer gestures

- [ ] 4.1 `displayedMuteState` and `applyMuteTarget` (batch frame, one request per differing
  target, Undo_Slot when `remember`). Property 6 and property 9 tests with a fake command sink.
  - _Requirements: 3.5, 3.7, 3.8, 4.3, 6.1, 6.2_
- [ ] 4.2 `soloPattern`, `soloInstrument`, `unmuteAll`, `revertMutes`, `undoMute`, and
  `releaseStaged`. Fill the Undo_Slot in `requestPatternMuteToggle` and
  `requestInstrumentMuteToggle`. Make `cycleQuantize` a four-step cycle with the overlay.
  - Test: properties 7, 8, 10 and 15, plus the Q cycle test.
  - _Requirements: 1.1 to 1.6, 2.1 to 2.4, 3.1 to 3.6, 4.1, 4.2, 8.1, 8.3, 8.7 to 8.9_
- [ ] 4.3 Checkpoint: ctest and `genseq_tests` pass. Commit.

## Group 5: PerformanceView

- [ ] 5.1 Key handling for U, Shift+U, S, Shift+S, A and Shift+Q. Overlay texts `man`, `und`, `rev`,
  `sol` and `all`. `UIController` clears the new `overlay` after 1.5 s.
  - Test: example tests for each key and each overlay.
  - _Requirements: 5.3, 8.1_
- [ ] 5.2 Marker pixel (15,15) in `render`, only while Instrument slot 15 is free.
  - Test: property 13, and a pixel test with the slot free and occupied.
  - _Requirements: 5.1, 5.2, 8.10_
- [ ] 5.3 Pixel test for a staged blink (a staged Solo shows every row it changes).
  - _Requirements: 8.3_
- [ ] 5.4 Checkpoint: ctest and `genseq_tests` pass, both firmwares build. Commit.

## Group 6: Host control

- [ ] 6.1 `H:quantize manual`, `D:staged`, `D:saved`, `D:undo` in `H:dump`.
  - Test: host-control example tests for the verb and the dump lines.
  - _Requirements: 6.5_
- [ ] 6.2 Commit.

## Group 7: Documentation

- [ ] 7.1 User manual: new keys in the Performance section and the key table, a section on Undo,
  Revert, Solo and Unmute all with an example, and a section on Manual and Shift+Q.
  - _Requirements: 7.1, 8.13_
- [ ] 7.2 Regenerate the Performance screenshot and add one with a staged change and one with the
  marker lit, using `tools/manual_screens`.
  - _Requirements: 7.2_
- [ ] 7.3 UI guide and README: key lists. ROADMAP: update the milestone 4 status line.
  - _Requirements: 7.3_
- [ ] 7.4 Commit.

## Group 8: Bench

- [ ] 8.1 Extend `test/bench/performance_mute.py` or add a sibling script. Checks:
  - A staged set is silent until Shift+Q and audible within one tick.
  - A Solo applies all flags at the same tick in the MIDI capture.
  - U after a Solo returns to the earlier state, and a second U redoes it.
  - Revert after Ctrl+S returns to the saved flags.
  - A staged change survives Stop and Play, and applies on Shift+Q.
  - No stray Note Off, and nothing sounding after Stop.
  - _Requirements: 6.3, 6.5, 8.12_
- [ ] 8.2 60 s random run at 255 BPM, extended with Manual, release, Solo, Undo and Revert. Limits:
  `maxUiGapUs` and `maxLatenessUs` as in the earlier run, 0 missed ticks, no fault.
  - _Requirements: 6.1_
- [ ] 8.3 Restore the board's FRAM to the state it had before the run (BPM 140, three patterns,
  nothing muted). Commit.

## Group 9: Final checkpoint

- [ ] 9.1 Full ctest, `genseq_tests`, both firmware builds, the bench script, and a search for
  leftover references to `quantizeOverlay` or to the old Q cycle.
