# Tasks: Rework the relations between Sets, Patterns and Instruments

Work on a feature branch `feature/pattern-settings` in `/home/chris/Projects/pico/pico-genseq`.
Every task ends with its tests passing and one commit. Host tests are built with the existing CMake
targets in `test/` and `tests/`; the firmware build is checked at the tasks that say so. Requirement
and design references are in brackets (`R` = requirements.md, `D` = design.md section).

- [x] 1. Baseline and audit
  - [x] 1.1 Create `feature/pattern-settings` from `master`. Build and run all host tests (`test/`, `tests/`) and the firmware build; record the result as the baseline.
  - [x] 1.2 List every use of `order`, `scale`, `scaleRoot`, `quantize`, `patternProbability`, `humanizeRange`, `seedSet`, `seed` and `coupling` on `PitchSetConfig`, `VelocitySetConfig`, `GateSetConfig`, `PitchSet`, `VelocitySet`, `CommandMessage` and `PatternSnapshot` (grep over `src/`, `test/`, `tests/`) in the commit message of the audit commit, so later tasks can tick them off. Confirm that Tab is unused in `src/ui` apart from `KeyNames.cpp`. [D1, D6.1]

- [x] 2. Extract `PlayingOrder`
  - [x] 2.1 Move `common::PlayingOrder` from `src/common/pitch_set.h` to a new header-only `src/common/PlayingOrder.h`; `pitch_set.h` and `GenerationParameters.h` include it. No behaviour change. Build firmware and host tests. [D2.3]

- [x] 3. Gate playing order in the engine
  - [x] 3.1 Add to `GateSet` (`src/common/gate_set.h/.cpp`): `setOrder`, `getOrder`, `setStepLength`, a step direction, and `advance()` with the rules of D4.2 (forward fast path when order is FORWARDS, `L == 0`, `size % L != 0` or fewer than 2 steps; backwards and pendulum at block boundaries only). `reset()` restores direction +1; `continueFrom()` copies direction and order. [R2.7, R2.8, D4.2]
  - [x] 3.2 Replace the inline `(position + 1) % size` in `Sequencer::serviceTick` with `gateSet.advance()`. Verify the existing golden stream test (`example_golden_stream.cpp`) is unchanged.
  - [x] 3.3 Write host tests: backwards and pendulum onset sequences on a 16-step Euclidean set; gate length 100 percent holds the note across a block jump (flank HIGH); a set whose size is not a multiple of `L` falls back to forwards; order change mid-block takes effect at the next block boundary; `example_note_balance` shows every Note On has a Note Off across an order change.

- [x] 4. Orders travel in `GEN_PARAMS_SET`
  - [x] 4.1 Add `gateOrder`, `pitchOrder`, `velocityOrder` to `common::GenerationParameters` (not part of `isDefault()`, with a comment saying why). Add word 8 to `commands::sendGenParams` and `decodeGenParamsPayload`; update `PatternSnapshot::footprintBytes()` and the test that pins it. [D3.1]
  - [x] 4.2 In `Sequencer::setPatternGenParamsFromSnapshot` apply the three orders with `setOrder` on the pattern's gate, pitch and velocity objects and set the gate step length from `stepLength`. Extend `property7_genparams_roundtrip` and add a host test with two patterns on one Note Set and different `pitchOrder`: each follows its own order and a change to one leaves the other unchanged. [R2.2, R2.3, D4.1]
  - [x] 4.3 Extend `example_steady_state_allocation` with order changes and gate backwards/pendulum playback. [R5.1]

- [x] 5. Set commands no longer carry an order
  - [x] 5.1 Remove the `order` parameter from `sendPitchSet`, `sendVelocitySet` and the `_MULTI` variants, the `order << 24` packing, `CommandMessage::pitchOrder/velocityOrder` and `PatternSnapshot::pitchOrder_/velocityOrder_`. When core1 applies a Set to a pattern it constructs the new `PitchSet`, `VelocitySet` (and `GateSet` via `continueFrom`) with the order of the object it replaces. Update `tests/stubs/command_stub.cpp` and every test that passed an order. [D3.2]
  - [x] 5.2 Add a host test: replace a pattern's Note Set while playing; its order is unchanged. [R2, D3.2]

- [x] 6. Pattern settings in the UI state
  - [x] 6.1 Add `PatternSettings` and `UIState::patternSettings` (D2.1); `addPattern`, `removePattern` and boot restore handle it like `patternRefs` (defaults for a new pattern, shift on removal). Tests in `test_reducer` / `test_setlibrary_reducer`. [R2.4, R2.5]
  - [x] 6.2 Build `sendGenParamsFrom` from `patternSettings` plus the Gate Set's `stepLength` and `stepProbability`. Set references, commits, undo and boot restore send the committed settings. While the Set configs still carry their old fields, copy those into `patternSettings` at the single place that loads state, so playback is unchanged until task 7. [D3.3]

- [x] 7. Remove the playback settings from the Sets
  - [x] 7.1 Remove `patternProbability` from `GateSetConfig`, `order`/`scale`/`scaleRoot`/`quantize` from `PitchSetConfig`, and `order`/`humanizeRange`/`seedSet`/`seed`/`coupling` from `VelocitySetConfig`, with their `operator==`, field-index constants and renumbered fields. Remove the corresponding rows from the Gate, Note and Velocity editors and the reducer adjust functions, and remove `previewPitchGenParams` and `previewVelocityGenParams`. Update `test_setdetailviews`, `test_reducer`, `test_setlibrary_reducer`, `example_pitchset_scale_view`, `example_velocity_genparams_view`, `example_gateset_grid_view`. A pattern setting no longer marks a Set dirty. [R1, D2.2, D3.3]
  - [x] 7.2 Add `UIState::setContextPattern` (0xFF when none). `openSetView` called from the Patterns view or the go-to picker sets it; F4 to F6 and closing the editor clear it. The Note editor's scale-membership cue reads the scale from `patternSettings[setContextPattern]` and is hidden when there is none. Test both cases. [R4.5, D6.2]

- [x] 8. Persistence format v5
  - [x] 8.1 Add the v5 `PatternConfig` fields and remove the playback settings from `GateSetRecord`, `NoteSetRecord`, `VelocitySetRecord`; keep the v1 to v4 layouts as legacy record types in the decoder. `FORMAT_VERSION = 5`. Encode and decode v5 in `SaveRecord.cpp`; map `patternSettings` in `PersistMapping.cpp`. [D5]
  - [x] 8.2 Migration: after decoding a v1 to v4 record, fill each pattern's settings from the legacy Sets it references (`gateOrder` = FORWARDS); Set slots and references are unchanged and no Set is duplicated. Tests: v4 and v3 fixtures give identical per-pattern settings as before the change and identical Set references (`example_set_persistence`, `example_instrument_persistence`). [R6.1, R6.2]
  - [x] 8.3 Validation: out-of-range order, scale, quantize, coupling, root above 11, probability above 100 and `gateOrder` RANDOM make the record invalid (defaults plus NOT_LOADED banner). Tests in `property4_invalid_records`. [R6.4]
  - [x] 8.4 Round trip: `PersistGen.h` generates random per-pattern settings; `property1_persist_roundtrip` shows save and load reproduce them (R6.5). Re-run `property5_capacity_guard` with 15 patterns and 16 Sets of each type and confirm the record fits. [R6.3, R6.5]

- [ ] 9. Settings page in the Patterns view
  - [x] 9.1 Reducer: add `patternPage`, `patternSettingsDraft`, `patternSettingsDirty`, `selectedPatternSettingField` and the actions `togglePatternPage`, `movePatternSettingField`, `adjustPatternSetting(delta, coarse)`, `commitPatternSettings`, `undoPatternSettings` (D6.1). Every draft change sends gen-params built from the draft; undo and `setCurrentView` away from Patterns, or toggling to the grid page, discard a pending draft and send the committed settings. Gate order clamps to Fwd..Pnd; the other orders to Fwd..Rnd. Tests for each field's range, coarse step, draft sent, commit, undo, Ctrl+S saving only committed settings. [R4.1, R4.2, R4.6, R4.8]
  - [ ] 9.2 `PatternsView`: handle Tab to toggle the page; on the settings page Left/Right move the field, Up/Down adjust (Shift coarse), Enter commits, Esc discards a pending draft or returns to the grid page. In `applyGlobal`, F3 while `currentView == PATTERNS` calls `togglePatternPage`. Test in `test_patternsview` and `test_decoder`/`test_reducer` for the F3 behaviour (other F-keys unchanged). [R4.3, R4.9, D6.3]
  - [ ] 9.3 Render the settings page: field label, value, the Pattern number position as on the grid, and the dirty pixel at (15, 0) while a draft is pending. Labels `GOrd`, `POrd`, `VOrd`, `Scl`, `Root`, `Qnt`, `Prb`, `Hum`, `Seed`, `Cpl` fitted to the existing label font; reuse `ORDER_LABELS`, scale labels and root names from the Set editors' shared code. Add a render test (pixel-level, as in `test_setlibraryviews`). [R4.4, R4.7]

- [ ] 10. Whole-system verification on the host
  - [ ] 10.1 Build the firmware and every host test target; run all tests. Run `example_sequencer_integration` and `example_stream_coupling` and confirm no output change for default settings. [R5.3]
  - [ ] 10.2 Update the host-control bench verbs, if any set the order or scale through a Set (`HostControl.cpp`, `test/bench`), so a bench script can set the Pattern settings instead. Grep for the removed fields first; skip if none are used.

- [ ] 11. Documentation
  - [ ] 11.1 Update `docs/user/user-manual.md`: the Pattern settings page (keys, fields, draft and commit, use as a performance control), the Sets section without the removed fields, the structure overview (Instrument, Pattern, Set), and the legacy-save section for v4 to v5. Generate the new LED screenshots with the `genseq-led-matrix-doc-screenshots` skill. [R7.1]
  - [ ] 11.2 Update `docs/architecture` and `README.md` to the new structure. Verify that no document mentions this spec, a plan or later iterations. [R7.2]

- [ ] 12. Hardware verification (needs you at the board)
  - [ ] 12.1 Flash the firmware. Load a v4 save from before the change and confirm by ear that every pattern plays as before, then Ctrl+S and reboot to confirm v5 loads. Report the result before continuing.
  - [ ] 12.2 Two patterns on one Note Set with different pitch orders, and a gate set played backwards and in pendulum; confirm by ear and on the MIDI monitor, and that Esc restores the committed order at once.
  - [ ] 12.3 Run the existing 600 s soak at 250 MHz and the shared-gate-set performance case (`test/bench`) and confirm the same gates as before (0 underruns, 0 missed ticks, UI gap and lateness within the earlier limits). [R5.1]

- [ ] 13. Wrap-up
  - [ ] 13.1 Merge `feature/pattern-settings` into local `master` by fast-forward (no push to the protected branch) after the user approves; open the pull request from the feature branch. Remove any copy of this spec from the repository so it stays only in git history.
