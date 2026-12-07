# Implementation Plan

Each task ends with the host suite green (ASan+UBSan clean) and the firmware linking. Commit
after each numbered task. Requirement and design references are in brackets.

- [x] 1. Baseline and key-binding audit
  - [x] 1.1 Record a golden MIDI event stream from the current firmware logic with
    `RecordingMidiOutput` for a fixed seed, 3 patterns, per-pattern sets (used by 9.4). [R9.1]
  - [x] 1.2 Audit the key maps of PatternsView, GateSetView, PitchSetView and VelocitySetView
    and fix the final bindings for slot prev/next, new, copy, delete, go-to, and reference
    stepping. Record the table in design.md section 3. [Design 3]

- [x] 2. Library data model and helpers
  - [x] 2.1 Add `SET_LIBRARY_SIZE = 16`, `PatternRefs`, `SetLibrary<Cfg>`, `SetType`,
    `SetNotice`, `GotoPicker` and the slot-selection fields to `src/ui/state/UIState.h`;
    replace the per-pattern config arrays with the three libraries and `patternRefs`.
    [R1.1, R2.1]
  - [x] 2.2 Create `src/ui/state/SetLibrary.h/.cpp` with `usersOf`, `nextOccupied`,
    `createSet`, `copySet`, `deleteSet`, `assignRef` (SDK-free). [R1.2-1.5, R2.2-2.3, R6]
  - [x]* 2.3 Host tests: lowest-free creation, library full, copy, delete refused when in use
    and when last, `assignRef` rejects a free slot, `usersOf`, wrap in `nextOccupied`.
  - [x] 2.4 Default state: slot 0 occupied in every library, every pattern referencing it;
    `addPattern` uses the lowest occupied slot; `removePattern` drops only the refs row.
    [R2.4, R2.5]

- [x] 3. Core1 batch framing
  - [x] 3.1 Add `Command::BATCH_BEGIN/BATCH_END` and `sendBatchBegin/End` to
    `src/commands/command.h/.cpp`; decode them in `receiveCommandInto` without allocation.
    [R8.1]
  - [x] 3.2 In `Sequencer::processCommand` track `batchRemaining`, skip `serviceTick` while
    it is non-zero, and abandon a stalled batch after one tick period, counting
    `PerformanceMetrics::batchTimeouts`. [R8.2, Design 5]
  - [x]* 3.3 Host tests: no tick between BEGIN and END; timeout resumes ticking; a single
    command is accepted without framing; steady-state allocation test
    (`example_steady_state_allocation`) still passes.

- [x] 4. Reducer: slot-keyed editing and fan-out
  - [x] 4.1 Re-key begin/move/adjust/commit/undo/sync functions for gate, pitch and velocity
    from `selectedPattern` to the selected slot; drafts belong to the selected slot.
    [R4.1, R4.3]
  - [x] 4.2 Implement fan-out: on edit, commit and draft preview, send the set command and
    `sendPatternGenParams` to every user pattern, wrapped in one batch when more than one
    command is sent. Compute generation parameters per user from that pattern's three
    referenced configs. [R3.3, R8.2, R9.2, R9.3]
  - [x] 4.3 Implement `assignRef` command sending: one batch per pattern containing its three
    set commands and gen params; the existing replacement path preserves phase and the
    sounding note. [R5.3, R8.3]
  - [x] 4.4 Implement create/copy/delete reducer actions with draft discard and `SetNotice`
    feedback for refusals. [R1.3, R4.6, R6]
  - [x]* 4.5 Reducer host tests with a recording `commands` stub: an edit reaches all users
    in one batch, a non-shared edit is not framed, slot change discards a draft, refusals
    leave state unchanged.

- [x] 5. Go-to pattern
  - [x] 5.1 Implement the `GotoPicker` flow in the reducer: 0 users -> `UNUSED`, 1 user ->
    jump, many -> picker starting on the previous selected pattern if it is a user, else the
    lowest; cursor movement over candidates; Escape cancels keeping slot and draft; Enter
    discards the draft, selects the pattern and switches to PatternsView; the picker consumes
    all other keys while active. [R10]
  - [x]* 5.2 Host tests for each branch of 5.1.

- [x] 6. Views
  - [x] 6.1 GateSetView, PitchSetView, VelocitySetView: slot number and user-count header,
    shared marker, slot navigation, new/copy/delete, Ctrl+G, picker rendering, `SetNotice`
    rendering. [R4.4, R4.5, R6, R10]
  - [x] 6.2 PatternsView: show `G n  N n  V n` for the selected pattern and step the
    reference chosen by `selectedPatternSet` to the previous/next occupied slot with wrap;
    opening a set view starts on the pattern's slot. [R4.2, R5.1, R5.2]
  - [x]* 6.3 Update and extend `tests/test_setdetailviews.cpp` and `tests/test_patternsview.cpp`
    for the new headers, rows and keys.

- [x] 7. Persistence format v3
  - [x] 7.1 Extend `PersistableConfig` with the three set record arrays, occupancy masks and
    `PatternConfig` refs; keep the v1/v2 layout as decode-only `LegacyPatternConfig`.
    [Design 6]
  - [x] 7.2 Bump `FORMAT_VERSION` to 3; implement v3 serialize/deserialize with validation
    (refs < 16 and occupied, non-zero masks, count bounds) and add
    `LoadStatus::INVALID_REFERENCE`. [R7.1, R7.3, R7.5]
  - [x] 7.3 v1/v2 migration: create one set of each type per saved pattern with refs
    `{i, i, i}` and occupancy bits `0..patternCount-1`. [R7.4]
  - [x] 7.4 Update `PersistMapping` (`toPersistableConfig`, `applyPersistableConfig`) and
    `restoreSequencerFromState` to the libraries and refs; confirm the worst-case record
    fits the FRAM record capacity and serialization still uses the static buffer. [R7.2,
    R7.6]
  - [x]* 7.5 Tests: v3 round-trip with shared refs; v1 and v2 fixtures migrate to per-pattern
    sets; reject bad refs, zero masks, truncation, CRC; `property4_invalid_records` extended.

- [x] 8. Checkpoint: full host suite green under ASan+UBSan; firmware builds for the default
  configuration; fix any failure before continuing.
  - Status: host suites green (`test/` 45/45 incl. ASan+UBSan, `tests/` 126/126). `HostControl.cpp`
    syntax-checks against the host stubs and the `fram_save_trace` worst-case config round-trips
    (2257 bytes). The full firmware link still needs a machine with the Pico SDK and the ARM
    toolchain; built by Chris in `build/` at 01:49 after commit 43fce5d: `genseq.elf/.bin/.uf2` link cleanly
    (.text 161 KB, .data 11.9 KB, .bss 20 KB). Boot behaviour is checked in task 10.1.

- [x] 9. Sequencer behaviour tests
  - [x]* 9.1 Three patterns share one Note Set with three Gate Sets and each plays its own
    rhythm with the shared pitches. [R3.2]
  - [x]* 9.2 Two patterns share a set in PENDULUM and RANDOM order and keep independent
    cursors and random sequences. [R3.4, R3.5]
  - [x]* 9.3 A batched edit never yields a tick with mixed old and new material. [R8.2]
  - [x] 9.4 Behaviour preservation: with per-pattern sets the MIDI stream equals the golden
    stream from 1.1. [R9.1]
    (`genseq_example_golden_stream` still passes: the sequencer's emission path is unchanged, and the
    reducer-to-sequencer path with per-pattern copies equals the shared-set stream in 9.1/9.2.)

- [x] 10. Hardware validation (bench, using the existing flash + watchdog-reset flow)
  - [x] 10.1 Flash the build; confirm boot, banner and `H:pong`; migrate an existing v2 save
    from FRAM and confirm it plays as before. [R7.4, R9.1]
    Result 2026-11-21: old (5eeb177) and new (HEAD) host-control builds, same FRAM v2 save
    (2 patterns, bpm 140, scale/probability/humanize set): `H:dump` identical, and the 5 s MIDI
    capture after boot is byte-identical (98 events, 347 clock bytes) for both capture runs.
    Migrated to slots 0,1 per library, refs `0.0.0,1.1.1`.
  - [x] 10.2 Share one gate set across 15 patterns and edit it while playing; measure
    scheduler lateness and the core0 UI-loop gap against the performance-safe-foundation
    limits, and record `batchTimeouts` (expected 0). [R8.4]
    Result 2026-11-21 (host-control build, pulses scrubbed up/down every 30 ms for ~10 s while
    playing; limits: UI gap <= 50 ms, no missed ticks; one tick = 9.8 ms at 255 BPM):

    | Gate set (ticks) | Users | BPM | Max UI gap | Max lateness | Missed ticks | Batch timeouts |
    |---|---|---|---|---|---|---|
    | 96 (16 x 1/16, baseline 2 unshared) | 2 | 120 | 2.7 ms | 0.01 ms | 0 | 0 |
    | 96 (16 x 1/16) | 15 | 120 | 6.9 ms | 0.65 ms | 0 | 0 |
    | 384 (64 x 1/16) | 15 | 255 | 8.7 ms | 3.8 ms | 0 | 0 |
    | 1536 (64 x 1/4) | 15 | 255 | 17.8 ms | 13.0 ms | 95 | 0 |
    | 6144 (64 x 1/1) | 15 | 255 | 53.1 ms | 51.0 ms | 2605 | 0 |
    | 6144 (64 x 1/1) | 1 | 255 | 8.4 ms | 3.2 ms | 0 | 0 |

    NOT PASSED. Cost is linear in users x gate length (~3.4 ms per user for a 6144-tick gate):
    every user gets its own expanded payload (core0) and its own decode + GateSet rebuild
    (core1), and core1 holds ticks for the whole batch, so any batch longer than one tick period
    skips ticks. No timing fault latched (lateness stayed below one beat).

    Fix (task 10.5, commit 89bd96c): multicast set commands. Re-run 2026-11-21, same script:

    | Set shared by 15 patterns | BPM | Max UI gap | Max lateness | Missed ticks | Batch timeouts |
    |---|---|---|---|---|---|
    | gate 6144 ticks (64 x 1/1), run 1 | 255 | 8.9 ms | 3.8 ms | 0 | 0 |
    | gate 6144 ticks (64 x 1/1), run 2 | 255 | 8.8 ms | 3.7 ms | 0 | 0 |
    | gate 1536 ticks (64 x 1/4) | 255 | 6.2 ms | 1.2 ms | 0 | 0 |
    | gate 384 ticks (64 x 1/16) | 255 | 5.6 ms | 0.54 ms | 0 | 0 |
    | note set (pitch value scrub) | 255 | 5.6 ms | 0.29 ms | 0 | 0 |
    | velocity set (value scrub) | 255 | 5.4 ms | 0.22 ms | 0 | 0 |
    | gate probability scrub (15 per-user gen-params, batched) | 255 | 2.8 ms | 0.24 ms | 0 | 0 |

    PASSED: the worst case now costs the same as one unshared 6144-tick gate set (8.4 ms /
    3.2 ms before the feature), below the 50 ms UI limit and below one tick (9.8 ms).
  - [x] 10.3 Save with Ctrl+S, reset, and confirm sharing survived. [R7.1, R7.2]
    Result 2026-11-21: from the migrated v2 save, built 4 patterns at bpm 133 with refs
    `0.1.0,1.1.1,0.1.0,0.1.0` (note set 1 shared by all, gate set 0 by patterns 0/2/3, gate set 0
    edited to 7 steps) plus an unused velocity set (velocity occupancy 0x0007). `H:save` took
    11.6 ms; after a full watchdog reboot all 24 compared `H:dump` fields were identical
    (occupancy and refs included) and the 5 s MIDI capture (47 events, 330 clock bytes) was
    byte-identical to the capture taken before the save.
  - [x] 10.4 If 10.2 exceeds the limits, record the numbers and raise the libraries-on-core1
    variant as a follow-up decision; do not mark the task passed. [Design Risks]
    Done: 10.2 exceeded the limits for large shared gate sets; recorded, decided (multicast,
    not libraries on core1) and fixed in 10.5; 10.2 re-run passed.

- [x] 10.5 Multicast set commands (10.2 follow-up, R8.1, R8.2, R8.4)
  - [x] 10.5.1 `PATTERN_{GATE,PITCH,VELOCITY}_SET_MULTI` with a 16-bit pattern mask word after the
    header; both receive paths decode them; `Sequencer` builds the set once and copies it into
    each masked pattern (gate keeps per-pattern phase via `continueFrom`); a mask naming a
    missing pattern is rejected whole.
  - [x] 10.5.2 Reducer: a set with one user is still sent with the single-pattern command; a
    shared set is sent once as multicast. Set-only edits need no batch frame any more; frames
    remain where per-user gen-params accompany the set.
  - [x]* 10.5.3 Tests: `example_multicast_sets` (wire round-trip both paths, singles unchanged,
    multicast == per-pattern singles mid-play, bad mask rejected); reducer tests updated.

- [x] 11. Documentation
  - [x] 11.1 Update `docs/user/user-manual.md` for the set libraries, slot navigation, sharing
    and go-to, and note the save format change in the README/docs. [R4, R10]
