# Design: Rework the relations between Sets, Patterns and Instruments

## 1. Overview

Today a Set carries values and playback settings. This design moves the playback settings into the
Pattern, adds a gate playing order, and edits the settings on a new page of the Patterns view. The
Instrument layer does not change.

The change is smaller than it looks because three things already exist:

- core1 keeps a **private copy of each Set per pattern** (`Pattern` holds its own `PitchSet`,
  `VelocitySet`, `GateSet` objects, and multicast commands copy a Set into every user). A traversal
  position is therefore already per pattern. Only the *order* is currently copied from the shared Set.
- **`GEN_PARAMS_SET` is already a per-pattern command** carrying scale, root, quantize, pattern
  probability, humanize, seed and coupling. The UI today assembles it from three different Sets
  (`sendGenParamsFrom(patternIndex, pitchSet, gateSet, velocitySet)` in `Reducer.cpp`). After this
  change it is assembled from the Pattern alone.
- The save format is a versioned record with a migration chain (v1 to v4 load today).

### Target structure

| Layer | Owns |
|---|---|
| Set (library slot) | **Gate:** algorithm, steps, pulses, rotation, note length, gate length, per-step gate states, per-step probability. **Note:** count, pitches. **Velocity:** count, velocities. |
| Pattern | Active flag, three Set references, and the **playback settings**: `gateOrder`, `pitchOrder`, `velocityOrder`, `scale`, `scaleRoot`, `quantize`, `patternProbability`, `humanizeRange`, `seedSet`, `seed`, `coupling`. |
| Instrument | Channel, mute, member patterns (unchanged). |

Per-step probability stays with the Gate Set because it is indexed by the Set's programmed steps. If
a Set with 8 steps is replaced by one with 16, the probabilities travel with the steps they belong to.

## 2. Data model (core0)

### 2.1 `PatternSettings` (new, in `src/ui/state/UIState.h`)

```cpp
struct PatternSettings {
    common::PlayingOrder gateOrder = common::PlayingOrder::FORWARDS;      // FORWARDS..PENDULUM only
    common::PlayingOrder pitchOrder = common::PlayingOrder::FORWARDS;
    common::PlayingOrder velocityOrder = common::PlayingOrder::FORWARDS;
    common::ScaleId scale = common::ScaleId::CHROMATIC;
    uint8_t scaleRoot = 0;                                                // 0..11
    common::QuantizeMode quantize = common::QuantizeMode::NEAREST;
    uint8_t patternProbability = 100;                                     // 0..100
    uint8_t humanizeRange = 0;
    bool seedSet = false;
    uint32_t seed = 0;
    common::CouplingMode coupling = common::CouplingMode::INDEPENDENT;
};
```

`UIState` gets `std::array<PatternSettings, MAX_PATTERNS> patternSettings{}`, parallel to
`patternRefs`. `addPattern`, `removePattern` and the boot restore treat it exactly like `patternRefs`
(a removed pattern shifts the higher entries down; a new pattern gets defaults, R2.4, R2.5).

The defaults equal the values the old Set configs had, so a default pattern is behaviour-preserving.

### 2.2 Set configs lose fields

| Struct | Removed |
|---|---|
| `GateSetConfig` | `patternProbability` |
| `PitchSetConfig` | `order`, `scale`, `scaleRoot`, `quantize` |
| `VelocitySetConfig` | `order`, `humanizeRange`, `seedSet`, `seed`, `coupling` |

The field-index constants for the set editors (`PITCH_SET_FIELD_SCALE`, `_ROOT`, `_QUANTIZE`,
`_ORDER`, `VELOCITY_SET_FIELD_HUMANIZE`, `_SEED`, `_COUPLING`, `_ORDER`) and the gate editor's
pattern-probability property are removed with them, and the remaining field indices are renumbered.
The `operator==` of each config shrinks accordingly, so a change to a playback setting no longer
marks a Set dirty.

### 2.3 Common types

`common::PlayingOrder` moves from `pitch_set.h` to a new header-only `src/common/PlayingOrder.h`
(`pitch_set.h` includes it, so existing includes keep working). `GenerationParameters.h` needs the
enum, and `pitch_set.h` should not be a dependency of it.

## 3. Cross-core protocol

### 3.1 `GEN_PARAMS_SET` carries the orders

`common::GenerationParameters` gains

```cpp
PlayingOrder gateOrder = PlayingOrder::FORWARDS;
PlayingOrder pitchOrder = PlayingOrder::FORWARDS;
PlayingOrder velocityOrder = PlayingOrder::FORWARDS;
```

`sendGenParams` pushes one more FIFO word (word 8): `gateOrder | pitchOrder<<8 | velocityOrder<<16`.
`decodeGenParamsPayload` pops it. `PatternSnapshot::footprintBytes()` is unchanged in practice (the
struct already rides the snapshot; three bytes fit in existing padding, and the test that pins the
footprint is updated to the new value).

`GenerationParameters::isDefault()` does **not** include the orders. `isDefault()` is the emission
lens short-circuit, and orders do not affect which note a step emits, only which step comes next.
A comment on the struct says so.

### 3.2 Set commands lose the order

`PATTERN_PITCH_SET`, `PATTERN_VELOCITY_SET` and their `_MULTI` variants today pack `order << 24` into
the header. This is removed: `sendPitchSet`, `sendVelocitySet`, `sendPitchSetMulti`,
`sendVelocitySetMulti` lose their `order` parameter, `CommandMessage::pitchOrder/velocityOrder` and
`PatternSnapshot::pitchOrder_/velocityOrder_` are deleted. When core1 applies a new Set to a
pattern, the new `PitchSet`/`VelocitySet` is constructed with the order of the object it replaces, so
a Set swap never resets a Pattern's order. The same is done for the gate order.

### 3.3 When core0 sends

Every edit of the settings draft sends gen-params built from the draft. A commit, a discard, leaving
the settings page, a Set reference change and boot restore send gen-params built from the committed
`state.patternSettings[p]`, plus
`stepLength` and `stepProbability` from the Pattern's Gate Set. A Set value edit that changes
`noteLength`, `steps` or `stepProbability` still sends gen-params to every user of that Set
(existing `sendGenParamsToUsers`), because those fields remain Set values.
The `previewPitchGenParams` and `previewVelocityGenParams` preview functions are removed: those
editors no longer own any gen-param field.

## 4. Engine (core1)

### 4.1 Pitch and velocity order

`Sequencer::setPatternGenParamsFromSnapshot` additionally calls `pitchSet.setOrder(...)` and
`velocitySet.setOrder(...)` on the pattern's own objects. `advanceStreams` and `advanceSeeded` are
unchanged because they already read `stream.getOrder()`.

### 4.2 Gate order

`GateSet` gains `setOrder(PlayingOrder)`, `setStepLength(uint8_t)`, a `stepDirection_` (+1/-1) and
`advance()`, which replaces the inline `(position + 1) % size` in `Sequencer::serviceTick`.

Definitions: `L` = step length in ticks (`GenerationParameters::stepLength`, from the Gate Set's
note length), `size` = `gates.size()`, `n` = `size / L` programmed steps, `block = position / L`,
`offset = position % L`.

`advance()` rules:

1. **Forward fast path.** If the order is FORWARDS, or `L == 0`, or `size % L != 0`, or `n < 2`, the
   position advances by one tick modulo `size`, as today. This guarantees R2.8 (forwards plays
   exactly as before) and a safe fallback for sets built outside the grid (v1/v2 migrated gates).
2. Otherwise, inside a block (`offset < L - 1`) the position advances by one tick.
3. At the end of a block, the next block is chosen from the order:
   - BACKWARDS: `block - 1`, wrapping to `n - 1`.
   - PENDULUM: the same turn-around rule as `PitchSet::advance` (the end blocks are visited once per
     sweep; direction flips at the ends).
   - The new position is `nextBlock * L`.

`GateSet::setPosition` already derives the flank from the previous tick's gate and the new tick's
gate, so a jump between blocks needs no new code. When the last tick of one block and the first tick
of the next are both high (gate length 100 percent), the flank is HIGH and the note is held across
the boundary, which is what a forward 100 percent gate does today.

`GateSet::reset()` sets `stepDirection_ = +1` and position 0. `continueFrom(previous)` (mid-play
set replacement) additionally copies `stepDirection_` and the order, so a replaced gate keeps its
phase and direction. A change of order mid-play takes effect at the next block boundary; the current
block finishes, so no gate is cut and no Note Off is stranded (R4.2).

`PatternSnapshot` and the per-tick path do not allocate: orders are three bytes, `advance()` uses
integer arithmetic only (R5.1).

### 4.3 Seeded replay

Seeded RANDOM already draws from the per-pattern `PatternRng` in `advanceSeeded`; this is untouched.
The gate order has no random value, so it draws nothing. A migrated setup with a seed therefore
produces the same stream (R5.3).

## 5. Persistence: format v5

`FORMAT_VERSION` becomes 5. v1 to v4 stay loadable.

```cpp
struct PatternConfig {          // v5
    uint8_t active, gateRef, noteRef, velocityRef;
    uint8_t gateOrder, pitchOrder, velocityOrder;
    uint8_t scale, scaleRoot, quantize;
    uint8_t patternProbability, humanizeRange, seedSet, coupling;
    uint32_t seed;
};
```

`GateSetRecord` loses `patternProbability`; `NoteSetRecord` loses `order`, `scale`, `scaleRoot`,
`quantize`; `VelocitySetRecord` loses `order`, `humanizeRange`, `seedSet`, `seed`, `coupling`.

**Migration (R6.1, R6.2).** The v1 to v4 decoders keep their current record layouts in a legacy
section (`LegacyNoteSetRecordV4` and so on). After decoding, one step builds the v5
`PatternConfig::*` fields of pattern `p` from the legacy Sets it references:
`pitchOrder, scale, scaleRoot, quantize` from its Note Set, `velocityOrder, humanizeRange, seedSet,
seed, coupling` from its Velocity Set, `patternProbability` from its Gate Set, `gateOrder = FORWARDS`.
Set slots and references are copied unchanged, so no Set is duplicated. This is deterministic and
reproduces today's behaviour because every pattern sharing a Set already shared those values.

Validation (R6.4): a stored order, scale, quantize or coupling outside its enum range, a root above
11, a probability above 100, or a `gateOrder` of RANDOM makes the record invalid, handled like the
other invalid-record cases (defaults plus the NOT_LOADED banner).

`PersistMapping.cpp` maps `UIState::patternSettings` to and from `PatternConfig`.

The record grows by about 15 bytes per pattern and shrinks by roughly 8 bytes per Set; the existing
capacity guard (`property5_capacity_guard`) is re-run with the maximum setup (15 patterns, 16 Sets
of each type) to confirm it still fits the flash record.

## 6. User interface

### 6.1 Patterns view: two pages

The Patterns view (F3) keeps its grid page unchanged and gets a second page, the **settings page**
for the selected Pattern.

- **Switching pages:** **Tab** and **F3** both toggle between the grid page and the settings page.
  F3 is the Patterns view's own function key, so pressing it while the Patterns view is shown
  toggles the page, and pressing it from another view opens the Patterns view on the page that was
  last shown. The reducer handles this in `applyGlobal` (see 6.3). On the settings page **Esc** also
  returns to the grid page (when there is no draft change, see below). Tab on the grid page with the
  "new pattern" slot selected does nothing.
- **Keys on the settings page** follow the Set editors: **Left/Right** move between fields,
  **Up/Down** change the value by one, **Shift+Up/Down** change it by a coarse step (probability and
  humanize by 10, seed by 16).
- **Draft and commit, like the Set editors.** Opening the settings page copies the Pattern's
  committed settings into a draft. Every change edits the draft and is sent to core1 at once
  (`GEN_PARAMS_SET` built from the draft), so it is audible immediately. The change is not yet part
  of the setup:
  - **Enter** commits: the draft becomes the Pattern's settings (what Ctrl+S saves and what the grid
    page and Set editors read).
  - **Esc** discards while the draft differs from the committed settings: the committed settings
    are sent to core1 again and the draft is reset. With no difference, Esc leaves the page.
  - Leaving the page (Tab, F3, another F-key) discards a pending draft, exactly as leaving a Set
    editor restores its draft (`setCurrentView`).
  - Ctrl+S saves the committed settings only, never the draft.
  - A dirty draft is shown by the same green pixel at (15, 0) that the Set editors use.
  - **Performance use:** a player can switch a Pattern to Bwd or Pnd, listen, and press Esc to go
    back to the committed order, or Enter to keep it. Because the draft is only sent to core1, a
    gate-order change made this way follows the block-boundary rule of 4.2, so it never cuts a
    note.
- **Fields, in order:** Gate order, Pitch order, Velocity order, Scale, Root, Quantize, Probability,
  Humanize, Seed (off / value), Coupling. Gate order cycles Fwd, Bwd, Pnd; the others use the
  existing four-letter labels (`Fwd/Bwd/Pnd/Rnd`, scale labels, root names).
- **Display:** the label row shows the field name (`GOrd`, `POrd`, `VOrd`, `Scl`, `Root`, `Qnt`,
  `Prb`, `Hum`, `Seed`, `Cpl`, drawn with the existing 3 to 4 character label font), and the value
  area shows the value, with the existing `drawLabel` and `drawValueText`. The Pattern number is
  drawn in the same position as on the grid (selected cell row/column highlight), so the page shows
  which Pattern is being edited (R4.4). The LCD line, where present, repeats pattern number, field
  and value.
- The grid page's set-reference rows 13 to 15 are unchanged.

State: `UIState` gets `patternPage` (GRID or SETTINGS), `patternSettingsDraft`,
`patternSettingsDirty` and `selectedPatternSettingField`. The draft belongs to `selectedPattern`;
the settings page does not change the selected Pattern.

New reducer actions, all pure and SDK-free: `togglePatternPage`, `movePatternSettingField`,
`adjustPatternSetting(delta, coarse)`, `commitPatternSettings`, `undoPatternSettings`. Every change
calls `sendGenParamsFrom` with the draft; `undoPatternSettings` and leaving the page send the
committed settings.

### 6.2 Set editors

The Gate, Note and Velocity editors lose the removed fields (section 2.2). The pitch editor's
scale-membership cue (a pixel showing whether the displayed pitch is in scale) keeps working: the
Note editor reads the scale from `state.patternSettings[state.setContextPattern]`, where
`setContextPattern` is set by `openSetView` when the user enters from the Patterns view (Enter) or the
go-to picker, and is 0xFF when the editor was opened with F4 to F6. With 0xFF the cue is hidden
(R4.5). The `setContextPattern` is cleared when the editor closes.

### 6.3 F3 and the Instruments view

In `applyGlobal`, F3 when `currentView == PATTERNS` calls `togglePatternPage` instead of
`setCurrentView`. Every other F-key behaves as before. The Instruments view does not change.

## 7. Documentation

The user manual gets a new section on the Pattern settings page (with screenshots generated by the
existing host script, `genseq-led-matrix-doc-screenshots` skill). The Sets section (5) drops the
removed fields and states that order, scale and probability belong to the Pattern. The manual's
legacy-save section lists the v4 to v5 migration. The README stays free of any plan, spec or task
reference.

## 8. Testing

All host tests in `/home/chris/Projects/pico/pico-genseq/test` and `tests`.

| Area | Test |
|---|---|
| Pattern settings isolation (R2.2, R2.3) | Two patterns on one Note Set with different `pitchOrder`: each follows its own order; changing one leaves the other. Extend `example_sequencer_sharing.cpp`. |
| Gate order (R2.7, R2.8) | Golden: FORWARDS equals the current golden stream. BACKWARDS and PENDULUM on a 16-step set produce the expected onset sequence, including 100 percent gate length (held note) and a set with `size % L != 0` (falls back to forward). |
| Mid-play order change (R4.2) | Change `gateOrder` during a held note; `example_note_balance` shows every On has an Off. |
| Wire (R5.2) | `property7_genparams_roundtrip` extended with the three orders. Set command tests updated for the removed order field. |
| Replacement keeps order | Swap a Pattern's Note Set while playing; order unchanged. |
| Allocation (R5.1) | `example_steady_state_allocation` covers order changes and gate backwards/pendulum. |
| Persistence (R6) | v5 round trip with random settings (`property1_persist_roundtrip` generators in `PersistGen.h`); v4 and v3 fixtures migrate to identical per-pattern settings and unchanged Set references; invalid values rejected. |
| UI (R1, R4) | `test_reducer`, `test_patternsview` (Tab and F3 toggle, field navigation, adjust, clamp), `test_setdetailviews` (removed fields). |
| Draft and commit (R4.6 to R4.9) | A draft change is sent to core1 and changes the played order; Enter makes it committed; Esc and leaving the page restore and resend the committed settings; Ctrl+S with a pending draft saves the committed settings. |
| Timing (R5.1) | Re-run the existing 600 s hardware soak and the shared-gate-set performance case once at the end. |
