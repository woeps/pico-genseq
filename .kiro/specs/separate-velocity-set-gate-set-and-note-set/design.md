# Design Document

## Overview

Today a pattern's material exists as one copy per pattern in three places:

- core0 `UIState`: `gateSetConfigs[15]`, `pitchSetConfigs[15]`, `velocitySetConfigs[15]`,
  indexed by pattern, plus one draft per type.
- core1 `sequencer::Sequencer::patterns`: each `common::Pattern` owns a `GateSet`, `PitchSet`
  and `VelocitySet`. These classes hold both the material and the playback cursor
  (`position`, `previousPosition`, `pendulumDirection`, `randomState`, gate `flank`).
- The Save Record: `persistence::PatternConfig` stores the material inline per pattern.

This feature moves the **authoritative, editable material on core0 and in the Save Record**
into three libraries of 16 slots, and gives each pattern three slot references. core1 keeps
one material copy per pattern (as today) and core0 **fans every set edit out to all
referencing patterns** inside one atomic batch. This keeps the proven real-time core
(cursors per pattern, `PatternSnapshot` handoff, `continueFrom`, `NoteLifecycle`) untouched
and satisfies per-pattern playback state (R3.4, R3.5) by construction.

### Decision: fan-out vs. libraries on core1

| | Fan-out (chosen) | Libraries on core1 |
|---|---|---|
| Sequencer change | small: one new batch frame | split cursor from material in three classes, `Scheduler`, `PatternSnapshotApply` |
| Per-pattern cursor (R3.4/3.5) | already true | must be extracted |
| core1 RAM | same as today (one copy per pattern) | lower when shared |
| FIFO traffic on edit | N x payload for N users | 1 x payload |
| Risk | FIFO load on core0 | core1 fragility (BUG B history) |

Fan-out is chosen because the RP2040 core1 path has a record of fragile faults and the memory
saving is not needed: a set is no larger than a pattern's copy is today. The cost is FIFO
traffic, mitigated in "Risks".

## Architecture

```
core0 UI                                         core1 Sequencer
UIState                                          patterns[i] (unchanged shape)
  gateSets[16]  noteSets[16]  velocitySets[16]     GateSet/PitchSet/VelocitySet copies + cursors
  patternRefs[i] = {gate, note, velocity}
        |  edit set S of type T
        v
  users = patterns whose ref_T == S
  BATCH_BEGIN(n) -> existing per-pattern sync cmd x n -> BATCH_END   ---FIFO--->  apply all, then tick
```

## Components and Interfaces

### 1. State model (`src/ui/state/UIState.h`)

```cpp
constexpr uint8_t SET_LIBRARY_SIZE = 16;          // slots 0..15
static_assert(SET_LIBRARY_SIZE >= MAX_PATTERNS);  // migration needs one set per pattern

struct PatternRefs { uint8_t gate = 0; uint8_t note = 0; uint8_t velocity = 0; };

template <class Cfg> struct SetLibrary {
    std::array<Cfg, SET_LIBRARY_SIZE> slots{};
    uint16_t occupied = 0x0001;                   // bit s set == slot s holds a set
};
```

`UIState` replaces the three per-pattern arrays with
`SetLibrary<GateSetConfig> gateLib; SetLibrary<PitchSetConfig> noteLib;
SetLibrary<VelocitySetConfig> velocityLib;` and adds
`std::array<PatternRefs, MAX_PATTERNS> patternRefs{}`. `GateSetConfig`, `PitchSetConfig` and
`VelocitySetConfig` keep their fields and `operator==`, so generation parameters stay where
they are (R9.2): probability in the gate set, scale/root/quantize in the note set, humanize/
seed/coupling in the velocity set.

The `selectedPattern`-keyed drafts become slot-keyed: add `selectedGateSlot`,
`selectedNoteSlot`, `selectedVelocitySlot` (uint8_t). The existing `*Draft`, `*Dirty`,
`selected*Field` members stay; a draft always belongs to the selected slot of its view.

Defaults: one set per library (slot 0) and every pattern referencing slot 0, matching a
single default pattern today. `PatternsView`'s `addPattern` gives the new pattern the lowest
occupied slot per library (R2.4).

Helper (pure, in a new `src/ui/state/SetLibrary.h`):

```cpp
enum class SetType : uint8_t { GATE, NOTE, VELOCITY };
uint16_t usersOf(const UIState&, SetType, uint8_t slot);       // bitmask of patterns
uint8_t  nextOccupied(const UIState&, SetType, uint8_t from, int dir);  // wraps
bool     createSet(UIState&, SetType, uint8_t& newSlot);       // lowest free, defaults
bool     copySet(UIState&, SetType, uint8_t src, uint8_t& newSlot);
bool     deleteSet(UIState&, SetType, uint8_t slot);           // refuses in-use / last
bool     assignRef(UIState&, uint8_t pattern, SetType, uint8_t slot);  // occupied only
```

These are host-testable, SDK-free and never touch `commands::`; the reducer calls them and
then sends commands (same split as today's reducer).

### 2. Reducer (`src/ui/state/Reducer.cpp`)

- Every function that reads `gateSetConfigs[state.selectedPattern]` (and the pitch/velocity
  analogues) now reads `gateLib.slots[state.selectedGateSlot]` etc. The `sendGenParamsFrom`
  preview helpers compute the generation parameters **per user pattern** from that pattern's
  three referenced configs, because the gen-params block combines all three sets.
- Edit, commit and discard of a set (`adjust*`, `commit*`, `restore*Draft`) call `usersOf` for
  the selected slot and send the existing `sendGateSet`/`sendPitchSetConfig`/
  `sendVelocitySetConfig` and/or `sendPatternGenParams` for each user pattern, bracketed by one
  batch frame when more than one command goes out (section 5). `syncGateSet/PitchSet/
  VelocitySet(state, pattern)` keep their per-pattern meaning, used by boot restore and
  `addPattern`.
- Draft preview while editing (today `sendGateSet(selectedPattern, draft)`) fans out the same
  way, so a live edit is heard on all users (R3.3, R4.5).
- `assignRef` changes one pattern's reference and sends the changed set type plus the
  pattern's gen params as one batch (R5.3, R8.3). The set commands use the existing replacement
  path, which already preserves phase (`GateSet::continueFrom`) and the sounding note
  (`NoteLifecycle`).
- `removePattern` removes only the pattern's refs row (shifting rows above it, as the arrays
  shift today) and never touches the libraries (R2.5).
- Opening a set view from the PatternsView sets `selected*Slot` to the selected pattern's
  reference (R4.2).

### 3. Views

`GateSetView`, `PitchSetView`, `VelocitySetView` (`src/ui/views/`):

- The 16x16 LED matrix has no room for numbers beside the field label and value, so a shared
  overlay (`src/ui/views/SetViewCommon.cpp`) draws two pixel rows after the view's own
  rendering: row 15 is the slot map (one pixel per slot, occupied dim, selected bright) and
  row 14 is the user map (one lit pixel per pattern that references the selected set; more
  than one lit pixel means the set is shared) (R4.4, R4.5). While the go-to picker is open
  the overlay replaces the display with the label `gto`, the cursor pattern number and the
  candidate pixels. A pending `SetNotice` is written in the value area as `ful`, `use`, `lst`
  or `unu`, and clears on the next key press.
- Slot navigation, create, copy, delete, go-to key bindings (proposed, to be checked against
  existing bindings in task 1; `KeyId::G` is currently unused in all views):

  | Action | Key |
  |---|---|
  | previous / next occupied slot | Ctrl+Left / Ctrl+Right |
  | new set | Ctrl+N |
  | copy set | Ctrl+D |
  | delete set | Ctrl+Delete |
  | go to pattern | Ctrl+G |

  Audit result (task 1.2): all five bindings are unused in the three set views (they
  mask only SHIFT, which means coarse step, so Ctrl+Left/Right and the Ctrl+letter keys fall
  through today), and Ctrl+S is the only global Ctrl binding. Space and F1-F12 are reserved
  globally and are not used here.

  Changing slot, create, copy, and delete discard an uncommitted draft first (R4.6).
- A refused action (library full, set in use, last set) sets a transient `SetNotice` enum on
  `UIState` (`NONE, LIBRARY_FULL, IN_USE, LAST_SET, UNUSED`) that the view renders for a
  short time; this mirrors the existing `SaveBanner` pattern.

`PatternsView`: rows 13, 14 and 15 show the selected pattern's gate, note and velocity slot maps
(referenced slot bright, other occupied slots dim).
`selectedPatternSet` (already present, `GATE/PITCH/VELOCITY`) chooses which reference is
adjusted. Shift+Left / Shift+Right (unmatched in this view today, audited in task 1.2) step that reference to
the previous/next occupied slot with wrap (R5.2). The view keeps its existing keys.

### 4. Go-to pattern (R10)

New plain state in `UIState`:

```cpp
struct GotoPicker {
    bool active = false;
    SetType type = SetType::GATE;
    uint16_t candidates = 0;   // bitmask of referencing patterns
    uint8_t cursor = 0;        // currently highlighted pattern
};
GotoPicker gotoPicker;
```

Flow, implemented in the reducer so it is identical for the three views. `reduce()` routes
Ctrl+G to `openGotoPattern` while a set view is active and, while the picker is open, handles
its keys before the view sees them (global keys such as Ctrl+S, Space and F1-F12 still work;
switching view closes the picker):

1. Ctrl+G: `candidates = usersOf(type, selectedSlot)`.
   - `0`: set `SetNotice::UNUSED`, nothing else (R10.6).
   - one bit: jump immediately (R10.7).
   - more: `active = true`, `cursor` = `selectedPattern` if it is in `candidates`, else the
     lowest candidate (R10.2).
2. While `active`, the view renders the candidate list; Left/Right (and Up/Down) move
   `cursor` over set bits in ascending order; Escape sets `active = false` and leaves the
   draft and slot untouched (R10.4).
3. Enter: discard the draft (as slot change does), `selectedPattern = cursor`,
   `setCurrentView(PATTERNS)`, `active = false` (R10.3, R10.5).

While `active`, the picker consumes all key events so other editing keys cannot change the
set underneath it.

### 5. Core0 -> core1 transport

Fan-out uses the existing commands (`PATTERN_GATE_SET`, `PATTERN_PITCH_SET`,
`PATTERN_VELOCITY_SET`, `GEN_PARAMS_SET`) addressed per pattern. One addition:

- `Command::BATCH_BEGIN` (`param1` = number of following commands, 1..60) and
  `Command::BATCH_END` in `commands/command.h`. The reducer sends the frames with
  `commands::sendCommand` (one FIFO word each).
- core1 (`Sequencer::processCommand`): `BATCH_BEGIN` sets `batchRemaining = n`; each
  following command decrements it, and the sequencer **skips `serviceTick` while
  `batchRemaining > 0`**, so no tick observes some users updated and others not (R8.2). The
  skip is bounded: if `batchRemaining > 0` has persisted for more than one tick period
  without a new command arriving, core1 abandons the batch (clears `batchRemaining`), counts
  it in `PerformanceMetrics` as `batchTimeouts`, and resumes ticking. A stalled batch can
  therefore never freeze playback.
- `BATCH_END` is the normal terminator and sets `batchRemaining = 0`. A batch of a single
  command is sent without framing (the common non-shared case costs nothing extra).
- The 60-command ceiling is 15 patterns x 4 commands (gate, pitch, velocity, gen params).

No heap allocation is added: the receive path still decodes into the reused
`PatternSnapshot` (R8.1).

**Multicast set commands (added after bench task 10.2).** Sending the set once per user made the
cost grow with users x set size: 15 users of a 6144-tick gate set gave a 53 ms UI gap and 51 ms
of held ticks. A shared set is therefore sent ONCE as `PATTERN_GATE_SET_MULTI`,
`PATTERN_PITCH_SET_MULTI` or `PATTERN_VELOCITY_SET_MULTI`: the header word has the same layout as
the single-pattern command (pattern byte unused), followed by a mask word (bit p = pattern p),
then the payload. core1 decodes once, builds the set once and copies it into each masked
pattern; a gate copy takes over that pattern's phase with `continueFrom`, exactly like the
single apply. A mask with a bit at or beyond the pattern count is rejected whole. A set with one
user still uses the single-pattern command, so unshared behaviour and the golden stream are
unchanged. One command is atomic by itself, so set-only edits need no batch frame; frames remain
where the per-user generation parameters go with the set (discard, reference change, commit).
Measured worst case afterwards: 8.9 ms UI gap, 3.8 ms lateness, no missed ticks.

### 6. Persistence (`src/persistence/`)

`FORMAT_VERSION` becomes 3. The v3 payload (all little-endian, same codec style as v2):

```
bpm, midiClockEnabled, patternCount
gateOccupied (u16), noteOccupied (u16), velocityOccupied (u16)
for each occupied gate slot (ascending):     gate material + gate gen params
for each occupied note slot:                 note material + scale/root/quantize
for each occupied velocity slot:             velocity material + humanize/seed/coupling
for each pattern: active, midiChannel, gateRef, noteRef, velocityRef
```

`PersistableConfig` gains `SetRecord` arrays (`gateSets[16]`, `noteSets[16]`,
`velocitySets[16]`, the three occupancy masks) and `PatternConfig` is reduced to
`{active, midiChannel, refs}` for v3. The v1/v2 `PatternConfig` layout stays as a decode-only
`LegacyPatternConfig`.

- **Decode v1/v2 (R7.4):** read legacy patterns, then for pattern `i` create gate/note/
  velocity set `i` from its fields and set `refs = {i, i, i}`. Occupancy masks have bits
  `0..patternCount-1` set. The result equals the old per-pattern data.
- **Validate v3 (R7.5):** reject if any ref is `>= 16` or points at an unoccupied slot, if a
  mask has no bits set, or if a count field exceeds its maximum. Rejection uses the existing
  `LoadStatus` mechanism (`BAD_VERSION`/`TRUNCATED`/`CRC_MISMATCH` unchanged; add
  `INVALID_REFERENCE`).
- **Size (R7.6):** the worst case is 3 x 16 sets plus 15 pattern rows. A gate set carries up
  to 64 explicit steps and 16 step probabilities, so about 120 bytes; a note/velocity set
  about 40 bytes. Measured worst case (all 48 sets at maximum size, 15 patterns): 2257 bytes, inside the 4096-byte
  RecordStore slot buffer. `SaveSnapshot` and `RecordStore` are unchanged apart from the
  payload they carry; serialization still writes into the existing static buffer.
- `PersistMapping` (`toPersistableConfig` / `applyPersistableConfig`) maps libraries and
  refs instead of per-pattern copies. `restoreSequencerFromState` replays, for each pattern,
  its three referenced sets through the existing sync commands (each pattern is its own
  batch of one set of commands).

### 7. Sequencer (`src/sequencer/`)

- `Sequencer::processCommand` handles `BATCH_BEGIN/END` and the tick-skip described above.
- `PerformanceMetrics` gains `batchTimeouts`.
- No change to `common::Pattern`, `GateSet`, `PitchSet`, `VelocitySet`,
  `PatternSnapshotApply`, `Scheduler`, or `NoteLifecycle`.

## Data Models

| Name | Where | Fields |
|---|---|---|
| `PatternRefs` | `UIState`, `PersistableConfig` | `gate`, `note`, `velocity` (0..15) |
| `SetLibrary<Cfg>` | `UIState` | 16 `Cfg` slots, `occupied` mask |
| `GotoPicker` | `UIState` | `active`, `type`, `candidates`, `cursor` |
| `SetNotice` | `UIState` | enum for refusal feedback |
| `SetRecord<T>` | `PersistableConfig` | occupancy mask + up to 16 serialized sets |

## Error Handling

- Refused UI operations never partially apply: each helper checks its precondition first and
  returns `false` with the state unchanged (R1.3, R1.5, R2.3, R6.1, R6.4).
- A pattern reference can never point at a free slot: `assignRef` and `deleteSet` enforce it,
  and the v3 decoder rejects a record that violates it (R7.5).
- A stalled core1 batch is abandoned after one tick period (section 5), so a lost or delayed
  command cannot stop the clock.

## Testing Strategy

Host tests (`test/`, `tests/`), run under ASan+UBSan:

- `SetLibrary` helpers: create lowest-free, library full, copy, delete refused when in use /
  last set, `assignRef` rejects free slot, `usersOf`, `nextOccupied` wrap.
- Reducer: slot-keyed editing, draft discarded on slot change, edit fans out to all users
  (recording `commands` stub), go-to picker (0, 1, many users; start cursor; cancel keeps
  draft; confirm switches view and selected pattern).
- Persistence: v3 round-trip including shared refs; v1 and v2 fixtures migrate to
  per-pattern sets with identical `PersistableConfig`-derived UI state; reject invalid refs,
  zero masks, truncation, CRC.
- Sequencer (host `RecordingMidiOutput`): three patterns, one note set, three gate sets ->
  each emits its own rhythm with the shared pitches; two patterns sharing a set keep
  independent cursors (including RANDOM order); a batched edit never yields a tick with
  mixed old/new material; batch timeout resumes ticking; behaviour preservation: the MIDI
  stream for per-pattern sets equals the pre-feature golden stream (R9.1).
- View render tests (`tests/test_setdetailviews.cpp`, `tests/test_patternsview.cpp`) for the
  slot/user-count header and the pattern row.

Hardware (bench, existing watchdog-reset flow, no manual power-cycle needed): measure
scheduler lateness and the core0 UI gap while editing a set shared by 15 patterns, against the
performance-safe-foundation limits (R8.4).

## Risks

- **FIFO traffic on shared edits.** An edit to a gate set used by 15 patterns sends 15 gate
  payloads. Mitigation: only the changed set type is sent (gate edit does not resend pitch
  or velocity); the drafts for continuous editing fan out only on value change; measured in
  the bench task. If the UI gap exceeds the limit, a follow-up can add a "set-library on
  core1" variant, which this design does not block.
- **Gen-params coupling across sets.** `GenerationParameters` per pattern combines values
  from the three sets, so any set edit must resend gen params for each user. Covered in
  section 2 and by tests.
- **Key-binding conflicts.** The proposed keys are checked in the first task before
  implementation.
