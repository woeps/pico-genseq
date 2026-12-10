# Design Document

## Overview

The feature builds on the mute path that the Performance screen already has: core0 sends a
request with a timing policy, core1 keeps it in the fixed-size `PendingOps` table and applies it at
a Boundary, and core0 mirrors what core1 applied (`mirrorMuteState`). Nothing in that path is
replaced. The feature adds:

1. **A fourth policy, Manual.** Core1 stores a request without a Boundary (a staged entry) and
   applies the staged entries when it receives a new `PENDING_RELEASE` command.
2. **Compound operations on core0.** Undo, Revert, Solo and Unmute all are computed on core0 as a
   *target mute state*. Core0 sends one ordinary mute request per target that has to change, inside
   a batch frame, so all of them see the same timeline.
3. **Three small pieces of core0 state.** The Undo_Slot, the Saved_State and the display
   marker. None is saved, and core1 knows nothing about them.
4. **Four keys and one trigger** in `PerformanceView`, with host-control verbs and a manual
   section.

Decisions taken from the requirements and the code:

| Topic | Decision |
|---|---|
| Where Undo, Revert and Solo live | Core0 only. They are target-state computations that end in the existing request calls (Requirement 6.1). |
| Target state of a target | Applied state XOR "has a pending or staged request". A request always differs from the applied state, because an equal one is a cancel and clears the entry. So the displayed target is always known from `activePatterns`, `instruments[].muted` and the two pending masks. |
| Atomic boundary for many flags | `BATCH_BEGIN` and `BATCH_END` already hold core1's tick path while a batch is open. All requests of one gesture go inside one frame, so `effectiveTick` is computed from one timeline position (Requirement 3.8). |
| Manual on core1 | A staged flag per entry and one release command. The pending table does not grow in size or kind. |
| Solo | A function that builds a target state and calls the common apply function. It leaves no state behind (Requirement 3.1). |
| Save format | Unchanged (version 5). |

## Architecture

```mermaid
flowchart LR
  subgraph core0
    K[PerformanceView keys] --> G[Reducer: gesture]
    G --> T[targetState: patterns + Instruments]
    T --> D[applyTarget: diff against displayed state]
    D -->|BATCH_BEGIN, N requests, BATCH_END| F[(FIFO)]
    G --> U[Undo_Slot]
    SV[successful save / load] --> SS[Saved_State]
    SS --> MK[marker pixel]
    M[mirrorMuteState] --> S[(UIState applied + pending)]
  end
  subgraph core1
    F --> X[Sequencer::processCommand]
    X -->|policy Manual| ST[staged entries]
    X -->|timed policy| PO[timed entries]
    X -->|PENDING_RELEASE| RL[releaseStaged]
    RL --> PO
    PO -->|at Boundary| AP[applyDue]
    ST -. skipped by applyDue and Play .-> AP
  end
```

## Components and Interfaces

### 1. Manual policy (Requirement 8)

**Wire format** (`src/commands/command.h`)

- `PATTERN_ACTIVE_AT` param2 bits 1-2 already carry the policy. Value 3 now means Manual.
- `INSTRUMENT_SET` param2 bits 5-6 carry the mode (0 plain set, 1 to 3 are policy + 1). Manual is
  mode 4, which needs a third bit, so the mode field widens to bits 5-7. Bit 7 is unused today.
  `packInstrumentFlags` masks with `0x07`, and `instrumentMode` reads `(flags >> 5) & 0x07`.
- New command `PENDING_RELEASE`, no parameters. It is not a mute request and does not change
  `g_muteRequestsDone`.

**`TimingPolicy`** gets no new value, because `effectiveTick` has no meaning for Manual. The wire
policy 3 is decoded in `Sequencer` before `effectiveTick` is called, through a
`commands::kPolicyManual` constant.

**`PendingOps`** gets two masks, `stagedPatternMask` and `stagedInstrumentMask`, both subsets of
the pending masks. Memory grows by 4 bytes.

- `setPattern` and `setInstrument` take a `staged` argument. A staged entry stores
  `tick = UINT64_MAX`, so even code that forgets the flag never applies it early.
- `clearPattern`, `clearInstrument` and `removePattern` also clear or shift the staged bits.
- `PendingOps::releaseStaged(tick)` clears the staged bits and sets every released entry's tick
  to `tick`.

**`Sequencer`**

- `requestPatternActive` and `requestInstrument` keep their first step: a request equal to the
  applied state clears the entry (cancel, also clears the staged bit). The next step is new: a
  Manual request stores a staged entry **before** the `!playing` shortcut, so a request made while
  stopped stays staged as well.
- `applyDue` skips staged entries. `applyAllPending` (called by `play()`) therefore leaves them
  alone (Requirement 8.8).
- `releaseStaged()`:
  - while playing: `pending.releaseStaged(0)`. Tick 0 is always due, so the next `serviceTick`
    applies all released entries before it emits a note, in one `applyDue` pass (Requirement 8.4).
  - while stopped: apply the released entries at once through `activatePattern`,
    `deactivatePattern` and `applyInstrument` (Requirement 8.5). Timed entries that were already
    pending stay pending.
- Telemetry gets `g_stagedPatternMask` and `g_stagedInstrumentMask`, written by core1 next to the
  pending masks. The UI does not need them. Host control and the bench do.

**Core0 mirror.** `mirrorMuteState` is unchanged. A staged target stays in `pendingPatterns` or
`pendingInstruments` because core1's pending bit stays set. After a release the pending bit clears
when the entry applies, and the mirror copies the applied bit as it does today.

### 2. UIState additions (Requirements 1 to 5, 8)

None is persisted, so `PersistMapping` is unchanged.

```cpp
enum class Quantize : uint8_t { IMMEDIATE = 0, NEXT_BEAT = 1, NEXT_BAR = 2, MANUAL = 3 };

struct MuteSnapshot {            // 4 bytes
    uint16_t patternsActive;     // bit p: pattern p wanted active
    uint16_t instrumentsMuted;   // bit s: slot s wanted muted
};

MuteSnapshot undoSlot;           // the state before the last Operation
bool         undoValid = false;
MuteSnapshot saved;              // Saved_State
OverlayKind  overlay = NONE;     // replaces quantizeOverlay: QUANTIZE, UNDO, REVERT, SOLO, ALL
```

About 14 bytes in total. `UIState` is mutated in place, so the 2 KB core0 stack is unaffected.

**Saved_State upkeep**

- Set from the applied state after a successful Ctrl+S (the `SAVED` banner point in
  `UIController`) and after `applyPersistableConfig` at boot.
- A pattern created later sets its saved bit to active. A pattern removed shifts the higher saved
  bits down. An Instrument created later clears its saved muted bit, and one deleted clears it
  too. This is how Requirement 2.5 holds without a count.
- Pending and staged changes are not part of it, because the snapshot is taken from the applied
  state.

### 3. Reducer functions (Requirements 1 to 4)

All are pure functions on `UIState` plus the command senders already used by the mute path, and all
sit in `Reducer.cpp` with declarations in `Reducer.h`.

```cpp
MuteSnapshot displayedMuteState(const UIState&);   // applied XOR pending, per target
void applyMuteTarget(UIState&, MuteSnapshot target, bool remember);
void undoMute(UIState&);        // U
void revertMutes(UIState&);     // Shift+U
void soloPattern(UIState&, uint8_t p);      // S
void soloInstrument(UIState&, uint8_t s);   // Shift+S
void unmuteAll(UIState&);       // A
void releaseStaged(UIState&);   // Shift+Q
```

`applyMuteTarget(state, target, remember)` is the one place that sends requests:

1. `before = displayedMuteState(state)`. If `target == before`, return. Nothing is sent and the
   Undo_Slot is untouched (Requirements 3.5 and 4.3).
2. Send `BATCH_BEGIN` with the number of differing targets, then one `requestPattern` or
   `requestInstrument` per differing target, then `BATCH_END`. A request for a target whose
   displayed state is already wanted is never sent. A target that is pending but wanted back at
   its applied value is sent too, and that is what makes it a cancel. At most 15 + 16 = 31
   requests, below `MAX_BATCH_COMMANDS` (60). The FIFO has to hold the batch, which the existing
   batch code for set fan-out already relies on.
3. If `remember`, `undoSlot = before; undoValid = true`.
4. `state.overlay` is set by the calling gesture.

Gestures:

| Gesture | Target state | `remember` |
|---|---|---|
| `soloPattern(p)` | pattern p active, all other patterns inactive, Instrument mutes as displayed | yes |
| `soloInstrument(s)` | Instrument s unmuted, all other Instruments muted, pattern flags as displayed | yes |
| `unmuteAll` | all patterns active, all Instruments unmuted | yes |
| `revertMutes` | `saved`, with bits for patterns and Instruments that did not exist unmuted | yes |
| `undoMute` | `undoSlot` | no. It writes `undoSlot = before` itself, so a second U redoes (Requirement 1.2). |

`undoMute` does nothing when `!undoValid`. After boot and after a load `undoValid` is false.

M and Shift+M stay `requestPatternMuteToggle` and `requestInstrumentMuteToggle`. They now also
fill the Undo_Slot with the displayed state before the toggle, so U undoes a hand mute
(Requirement 1.1). They change only their own target (Requirement 3.4).

The Undo_Slot is recorded when the request is made, from the *displayed* state. That is what makes
Undo of a still-pending change a cancel (Requirement 1.4): the displayed state before the request
differs from the new target for exactly the pending targets, so the requests that follow ask for
their applied values.

`cycleQuantize` becomes a four-step cycle (Next beat, Next bar, Immediate, Manual). It sets
`overlay = QUANTIZE`. `releaseStaged(state)` sends `PENDING_RELEASE` when any pending bit is set
and does nothing otherwise (Requirement 8.9). It sets no overlay. The released changes blink until
they apply.

Esc and the toggle keys cancel a staged change through the existing request path, because the
request equals the applied state (Requirement 8.6). `cancelPending` is unchanged.

### 4. Marker pixel and overlay (Requirement 5)

- `markerLit = applied mute flags differ from saved`. It is computed in `render`, from
  `activePatterns`, `instruments[].muted`, `patternCount` and `saved`, so it needs no state of its
  own. Only existing targets are compared.
- Pixel (15,15) is drawn after the strip, and only when Instrument slot 15 is not occupied
  (Requirement 5.1). Colour: dim amber, which the existing views do not use on row 15.
- The overlay uses `drawLabel` as the Q overlay does. Texts: `bea`, `bar`, `imm`, `man`, `und`,
  `rev`, `sol`, `all`. `UIController` clears `overlay` after 1.5 s, using the timer it has for
  `quantizeOverlay` now.

### 5. PerformanceView keys

| Key | Action |
|---|---|
| U | `undoMute` |
| Shift+U | `revertMutes` |
| S | `soloPattern(selectedPattern)` |
| Shift+S | `soloInstrument(selectedInstrument)` |
| A | `unmuteAll` |
| Q | `cycleQuantize` |
| Shift+Q | `releaseStaged` |

All are matched with `combo(KeyId, mods)`, which already separates Q from Shift+Q. Only key
presses count, not repeats, as with M. S, U and A need no decoder change. They already exist in
`KeyId` and in `KeyNames`. Ctrl+S is matched earlier by the save combo in the reducer and never
reaches the view. The view's `S` has no modifier, so there is no clash.

### 6. Host control and bench (Requirement 6.5)

- `H:key` already accepts every `KeyId` name with modifiers. The bench can press
  `u`, `shift+u`, `s`, `shift+s`, `a` and `shift+q`.
- `H:quantize beat|bar|now|manual`.
- `H:dump` gains `D:staged` (both staged masks from telemetry), `D:saved` (the Saved_State), and
  `D:undo` (`valid` and the snapshot).
- A bench script covers: a staged set is silent until Shift+Q and audible within one tick; Solo
  applies all flags at the same tick in the MIDI capture; Undo after a Solo returns to the earlier
  state; Revert after a save.

## Data Models

`CommandMessage`, `PersistableConfig`, `SaveRecord` and `FORMAT_VERSION` are unchanged. `PendingOps`
grows by two masks. `PENDING_RELEASE` is one new enum value. The `INSTRUMENT_SET` mode field widens
by one bit.

## Correctness Properties

1. **Manual is silent.** For any sequence of requests under Manual, no applied state changes
   until a release, and the pending table holds the requested entries. This covers 8.2.
2. **Release is atomic.** Staged entries released together all apply on the same serviced tick, and
   a Note Off or Note On from any of them never lands on an earlier tick. This covers 8.4.
3. **Stopped release.** While stopped, release applies the staged entries at once and leaves timed
   pending entries pending. This covers 8.5.
4. **Staged survives Stop and Play.** Play does not apply staged entries, and Stop does not drop
   them. This covers 8.8 together with the existing Stop rule.
5. **Cancel under Manual.** A request equal to the applied state removes a staged entry. M twice,
   Esc and U on a staged target all end with the applied state and no entry. This covers 8.6, 8.7.
6. **Target state.** For any `UIState` and target, after the mirror has converged,
   `displayedMuteState` equals the target, and each flag changed. This covers Solo, Unmute all and
   Revert.
7. **Single undo level.** U after any Operation gives the state before it. U twice gives the state
   after it. U with no Operation changes nothing. This covers 1.1, 1.2, 1.6.
8. **Pending undo.** Undo of an Operation that has not applied leaves the applied state
   unchanged and clears its pending bits. This covers 1.4.
9. **No-op does not fill the slot.** A target equal to the displayed state sends nothing and keeps
   the Undo_Slot. This covers 3.5 and 4.3.
10. **Hand mute is independent.** After Solo, M or Shift+M changes exactly one target. This covers
    3.4.
11. **Revert and saved state.** After Ctrl+S, Revert returns the mute flags to those of the save,
    and creates or deletes no pattern or Instrument. A pattern created after the save ends up
    active. This covers 2.1 to 2.5.
12. **Not persisted.** `toPersistableConfig` of a state with staged changes, an Undo_Slot and a
    Saved_State equals the same state without them. This covers 6.4 and 8.10.
13. **Marker.** The marker is lit exactly when the applied flags differ from the Saved_State, ignores
    staged changes, and is not drawn when slot 15 is occupied. This covers 5.1 and 8.10.
14. **Wire round trip.** Every combination of channel, muted flag and mode 0 to 4 survives
    `packInstrumentFlags` and its accessors. Policy 0 to 3 survives `packActiveAt`.
15. **Counters.** For any mix of single and batched requests and releases, `muteRequestsSent`
    equals `g_muteRequestsDone` once the FIFO is empty, and no target stays armed. This covers 6.6.

## Error Handling

| Situation | Behaviour |
|---|---|
| Batch of mute requests does not fit the FIFO | `sendCommand` behaves as it does today for set fan-out. The batch frame times out on core1 after one tick period and is abandoned (existing `batchTimeouts`). The mirror then leaves the unacknowledged targets armed. The next request for a target replaces its sequence number, so the state recovers. Known gap, shared with set edits. |
| Release while nothing is staged | Core1 does nothing. Core0 does not send it when no pending bit is set. |
| Pattern or Instrument deleted while a change is staged | The entry and the staged bit are cleared, as for a timed pending entry. |
| Pattern removed | Staged bits shift down together with the pending masks (`removePattern`). The Saved_State bits shift in `UIState`. |
| Immediate edit of a target (INSTRUMENTS view, set edits) | The immediate command clears the entry, including a staged one. Core0 already drops the pending bit (`dropPendingInstrument`). |
| Quantize changed away from Manual with staged entries | They stay staged. Later requests use the new policy. A later request on a staged target replaces its entry, and it is timed from then on. |
| Timing fault latched | Requests are stored as today. Release while a fault is latched applies on the first tick after the explicit Play that clears it. |

## Testing Strategy

- **Host property tests** (`test/`): properties 1 to 5 and 14 and 15 against `Sequencer`, `PendingOps`
  and the command packers. Properties 6 to 13 against the reducer with fake telemetry and a fake
  command sink.
- **Host example tests** (`tests/`): key handling in `PerformanceView` for U, Shift+U, S, Shift+S,
  A, Q and Shift+Q, the four-step Q cycle, overlay texts, the marker pixel with slot 15 free and
  occupied, and a staged blink.
- **Updated tests**: the Q cycle tests (Req 5.7 of the earlier screen), `INSTRUMENT_SET` flag tests
  and any test that lists all commands.
- **Bench** (hardware, hands-off): the four checks listed under Host control. The existing 60 s
  random-request run at 255 BPM is extended with Manual, Release and Solo requests, with the same
  limits on `maxUiGapUs`, `maxLatenessUs` and missed ticks.
- **Screenshots**: regenerate the Performance screen SVG, and add one with a staged change and one
  with the marker lit.

## Risks

| Risk | Mitigation |
|---|---|
| A batch frame might not freeze `timeline.tickIndex()`, so two requests of one gesture could resolve to different ticks. | The first task of the implementation writes a host test that sends a batch across a beat boundary and checks the resolved ticks. If it fails, `applyMuteTarget` stages every request under Manual and follows them with a policy-carrying release (`PENDING_RELEASE` with a 2-bit policy argument). The core0 API stays the same. |
| Shift+Q is decoded without the shift flag on some keyboards. | `KeyId::Q` with `mod::SHIFT` is the same path as Shift+M today, which the bench already drives. The USB HID decoder is checked in the key tests. |
| Marker pixel is hidden when all 16 Instrument slots are used. | The cost is limited to that case. `D:saved` and `D:dump` show the difference for the bench. |
| Undo of a hand mute changes what M did before the feature (the Undo_Slot is now filled by M). | M and Shift+M behave as before for the sound. Only U is new. |
| Widening the mode field of `INSTRUMENT_SET` breaks existing senders. | Modes 0 to 3 keep their bit values, and bit 7 is zero in every existing sender. The round-trip property covers it. |
