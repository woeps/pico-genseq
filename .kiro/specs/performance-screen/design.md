# Design Document

## Overview

The feature has three parts:

1. **A new view** (`PerformanceView`, F2) that draws 15 pattern rows and an Instrument strip.
2. **Quantized mute and unmute** of patterns and Instruments. Core0 sends a request with a timing
   policy. Core1 keeps it in a fixed-size pending table and applies it at the Boundary.
3. **A function-key shift.** The existing views move one key to the right and F7 is added.

Core1 owns the mute state that is audible. Core0 owns the copy that is saved and drawn. Core1
publishes what it has applied and what is pending, and core0 mirrors that into `UIState`. Core0
therefore never changes `activePatterns` or an Instrument's `muted` flag on its own for a
quantized request, and the Save_Record always holds the applied state (Requirement 8).

Decisions taken from the requirements and the code:

| Topic | Decision |
|---|---|
| Boundary maths | Reuse `timing_policy::effectiveTick` and `OperationKind::Mute/Unmute`. Neither is called anywhere yet. |
| Default policy | `NextBeat`, which is already `defaultPolicy(Mute)`. Core0 sends its Quantize_Setting with every request as the global override. |
| Phase of a muted pattern | A muted pattern still advances its gate position every tick. Today `serviceTick` skips inactive patterns, which freezes them. |
| Instrument mute | Already phase-preserving, because a pattern without a route still draws random numbers and advances. |
| Playhead | Core1 publishes each pattern's gate position. Core0 samples it at most every 33 ms. |
| Cancel | A request whose target equals the applied state clears the pending entry. A second M press and Esc both use this. |
| Save format | Unchanged (version 5). |

## Architecture

```mermaid
flowchart LR
  subgraph core0
    K[Keys] --> R[Reducer: requestMute / cancel / quantize]
    R --> C1[commands: PATTERN_ACTIVE_AT, INSTRUMENT_SET with policy]
    T[UI loop: servicePerformance] --> S[(UIState: applied, pending, playhead)]
    S --> V[PerformanceView.render]
    S --> P[PersistMapping: applied state only]
  end
  subgraph core1
    C1 -->|FIFO| X[Sequencer::processCommand]
    X --> Q[PendingOps table]
    Q -->|at Boundary| A[activate / deactivate / applyInstrument]
    A --> N[NoteLifecycle releases]
    A --> TM[(telemetry: masks, steps, done count)]
  end
  TM --> T
```

## Components and Interfaces

### 1. Function keys and views (Requirement 1)

- `ViewId` order becomes `SETTINGS, PERFORMANCE, INSTRUMENTS, PATTERNS, GATE_SET, PITCH_SET,
  VELOCITY_SET`, so the enum value equals the function key minus one.
- `KeyId` gets `F7 = 0x40`. `KeyNames.cpp` and the host-control name table get `f7`. The USB HID
  decoder already maps usages `F1..F12`.
- `FUNCTION_KEY_VIEWS` in `Reducer.cpp` gets the new order. The "F3 toggles the Patterns pages"
  rule moves to F4. Host-control `view N` accepts 1 to 7.
- `UIState::currentView` defaults to `PERFORMANCE`. Esc is not touched anywhere, apart from the new
  cancel inside the Performance view.
- The manual, `test/bench/*.py`, `tools/manual_screens` and the bench README use the new keys.

### 2. Commands and core1 (Requirements 4, 5, 6, 9)

New and changed wire commands (`src/commands/command.h`):

| Command | param1 | param2 | Extra |
|---|---|---|---|
| `PATTERN_ACTIVE_AT` (new) | pattern index | bit 0 wanted active, bits 1-2 policy | none |
| `INSTRUMENT_SET` (changed) | slot | bits 0-3 channel, bit 4 muted, bits 5-6 policy | mask word as today |

- Policy codes are the `TimingPolicy` values. `0` is Immediate, so every existing sender keeps its
  present meaning and sends the muted bit from the Instrument's flag.
- `PATTERN_ACTIVATE` and `PATTERN_DEACTIVATE` stay immediate and also clear any pending entry for
  that pattern.

`PendingOps` (new, `src/sequencer/PendingOps.h`, SDK-free, host-testable, file-scope POD in the
core1 task so no guarded static is constructed on core1):

```cpp
struct PendingOps {
    uint16_t patternMask;      // bit p: pattern p has a pending change
    uint16_t patternWant;      // bit p: wanted active state
    uint64_t patternTick[15];  // absolute tick at which it applies
    uint16_t instrumentMask;   // bit s: slot s has a pending change
    uint64_t instrumentTick[16];
    struct Inst { uint16_t mask; uint8_t channel; bool muted; } inst[16];
};
```

About 330 bytes of BSS. One entry per target gives Requirement 6.6 by construction.

`Sequencer` changes:

- `requestPatternActive(index, wantActive, policy)`:
  1. Ignore an index that does not exist.
  2. If `wantActive == pattern.isActive()`, clear the pending bit (cancel).
  3. Otherwise, if not playing or policy is Immediate, apply at once and clear the pending bit.
  4. Otherwise store `effectiveTick(policy, timeline)` and `wantActive` as pending.
- `requestInstrument(slot, channel, muted, mask, policy)` follows the same four steps, and compares
  `muted` with the slot's applied muted flag.
- `applyDue(tickIndex)` runs at the start of `serviceTick`, before any note is emitted. It walks
  the set bits of the two pending masks and applies the entries with `tick <= tickIndex` through the
  existing `deactivatePattern`, `activatePattern` and `applyInstrument`. These already release the
  notes that must end.
- `play()` calls `applyAllPending()` after the positions are reset, before the first tick
  (Requirement 9.5). `stop()` leaves the table alone (Requirement 9.4).
- `serviceTick`: an inactive pattern calls `gateSet.advance()` and skips emission, random draws and
  pitch and velocity stepping (Requirement 4.4). A reconciled tick does the same.
- A reconciled or late tick still calls `applyDue`, so a mute never slips past its Boundary.

Telemetry (`sequencer_telemetry.h`, built in every configuration, not only host control). Each
variable has one writer, core1, and is a single aligned 32-bit access:

| Variable | Content |
|---|---|
| `g_activePatternMask` | applied pattern active flags |
| `g_instrumentMutedMask` | applied Instrument muted flags |
| `g_pendingPatternMask`, `g_pendingInstrumentMask` | targets with a pending change |
| `g_muteRequestsDone` | count of mute requests processed (both command kinds) |
| `g_patternStep[16]` | `volatile uint8_t`, the step serviced at the last tick, 0 when stopped |

Core1 writes the applied mask first and clears the pending bit second, and core0 reads the pending
mask first and the applied mask second. This ordering means core0 never sees a pending bit gone
while the applied mask is still the old one.

### 3. Core0 state and reducer (Requirements 3, 4, 5, 6, 7)

`UIState` additions (none are persisted, so `PersistMapping` is unchanged):

```cpp
TimingPolicy quantize = TimingPolicy::NextBeat;   // Quantize_Setting
uint8_t  quantizeOverlay = 0;                      // 0 = off, else policy code + 1
uint16_t pendingPatterns, pendingInstruments;      // for drawing
uint16_t armedPatterns, armedInstruments;          // requested, not yet resolved
uint16_t patternRequestSeq[15], instrumentRequestSeq[16];
uint16_t muteRequestsSent;
uint8_t  playhead[15];
bool     blinkOn;
```

About 120 bytes. `UIState` is mutated in place everywhere, so there is no new copy on core0's 2 KB
stack.

Reducer functions (pure, host-tested, `Reducer.h`):

- `requestPatternMuteToggle(state, p)`: the wanted state is the opposite of the *displayed* target.
  The displayed target is the applied state, or its opposite while a change is pending. Pressing M
  twice therefore wants the applied state, which is the cancel path. The function arms the target,
  stores `++muteRequestsSent` as its sequence and sends `PATTERN_ACTIVE_AT` with
  `state.quantize`.
- `requestInstrumentMuteToggle(state, slot)`: the same, with `syncInstrument`'s effective mask for
  the *wanted* muted flag.
- `cancelPending(state)`: requests the applied value for the selected pattern and Instrument when
  they are armed.
- `cycleQuantize(state)`: Next beat, Next bar, Immediate. It sets `quantizeOverlay`, which
  `UIController` clears after 1.5 s the same way it clears save banners.
- Edits in the INSTRUMENTS and PATTERNS views that send an immediate command clear that target's
  armed bit and pending bit. The core1 side does the same, so both stay consistent.

Mirror step, `UIController::servicePerformance`, called from the UI loop next to
`serviceLoadAndFault`:

1. Read the pending masks, then the applied masks, then `g_muteRequestsDone`.
2. For each armed target whose request has been processed
   (`int16_t(done - seq) >= 0`) and whose pending bit is clear, copy the applied bit into
   `activePatterns` or `instruments[s].muted`, and clear the armed bit.
3. `pendingPatterns` and `pendingInstruments` are the armed targets that have not resolved.
4. Copy `g_patternStep` into `playhead`, and toggle `blinkOn` every 400 ms.
5. Call `notifyStateChanged()` only when something changed, and at most every 33 ms. A render
   redraws all 15 rows, as the other views do, so no pixel stays stale.

At boot `restoreSequencerFromState` sends immediate commands. Nothing is armed, so the mirror
leaves the restored state untouched (Requirement 8).

### 4. PerformanceView (Requirements 2, 3, 6, 7)

Constructed with the `LedMatrix` like the other views. Key handling:

| Key | Action |
|---|---|
| Up, Down | `selectedPattern` ± 1, clamped, shared with the PATTERNS view |
| Ctrl+Left, Ctrl+Right | `selectInstrumentStep`, shared with the INSTRUMENTS view |
| M | `requestPatternMuteToggle` |
| Shift+M | `requestInstrumentMuteToggle` |
| Q | `cycleQuantize` (needs `KeyId::Q` in the decoder, key names and host control) |
| Esc | `cancelPending` |
| Enter | `setCurrentView(PATTERNS)` with `selectedPattern` kept |

Rendering, per frame, in this order of precedence for each pixel:

- Row `p` for `p < patternCount`, step `x < gate steps`: base colour is green when the gate step is
  on and dark when it is off.
- Playhead: white at `x == playhead[p]`.
- Muted pattern (not active, or every Instrument that plays it is muted): steps in dim red and the
  playhead at half brightness.
- Brightness factor: the selected row 100%, rows of the Selected_Instrument's patterns 60%, all
  others 15%.
- Pending: while `blinkOn`, pixel `(0, p)` shows the pending colour (green unmute, red mute)
  instead of the step-0 colour.
- Row 15 is the Instrument strip with the colours of the INSTRUMENTS view. A pending slot blinks
  like a pattern row. The load pixel (15,4) is drawn last by the existing code.
- `quantizeOverlay` draws a label (`drawLabel`) over the screen for 1.5 s. The exact glyphs are
  checked against the font when the view is built.

### 5. Host control and bench (Requirement 9.5)

- `H:view N` accepts 7. New verbs: `H:mute pattern N`, `H:mute instrument N`,
  `H:quantize beat|bar|now`.
- `H:dump` gains `D:quantize`, `D:pending` (both masks), `D:playhead` and
  `D:applied` (both applied masks).
- A bench script mutes at each policy with `H:midilog` and checks that the first silent tick is on
  the boundary.

## Data Models

No change to `PersistableConfig`, `SaveRecord` or `FORMAT_VERSION`. Pending, armed, quantize and
playhead state are runtime only.

## Correctness Properties

1. **Boundary.** For any request tick, meter, bpm and policy, an applied change appears at
   `effectiveTick(policy)` and not one tick earlier. This covers 5.4 and 5.5.
2. **Cancel.** Any two requests on one target before its boundary leave the applied state and the
   pending table as they were. This covers 6.3, 6.4 and 6.6.
3. **Note safety.** For any random sequence of mute, unmute, Stop and Play with random policies, a
   muted target has no sounding note after its apply tick, `soundingNotes` is 0 after Stop, and no
   Note Off is sent without a Note On. This covers 5.6 and 9.3.
4. **Phase.** A pattern muted for N ticks has the same gate position as an identical pattern that
   was never muted. This covers 4.4.
5. **Independence.** Muting pattern A does not change the bytes the other patterns send, including
   seeded random ones. A pattern without a route keeps its random draws.
6. **Stop keeps pending.** Pending entries before Stop are all present after Stop, and all applied
   at the first tick after Play. This covers 9.4 and 9.5.
7. **Saved state.** `toPersistableConfig` of a state with pending changes equals the same state
   without them. This covers 8.1 and 8.2.
8. **Mirror.** For any interleaving of requests, boundaries and mirror steps, `UIState` converges
   to the core1 applied masks once nothing is pending, and shows no change before the boundary.
9. **Rendering.** For any state, pixels outside row `p` and columns beyond the step count of
   pattern `p` stay dark, and only pixel `(0, p)` changes with `blinkOn`. This covers 2.1 to 2.7 and
   6.1.
10. **Keys.** F1 to F7 map to the seven views, and no other view's key handling changes.

## Error Handling

| Situation | Behaviour |
|---|---|
| Index of a pattern or Instrument that does not exist | Ignored on core0 and again on core1 (`isValid`). |
| Request while a timing fault is latched | Stored and applied after the explicit Play that clears the fault. |
| Pattern removed while a change is pending | The pending bit and the armed bit of that index are cleared, and later bits shift down with the pattern. |
| Instrument deleted while a change is pending | Pending entry cleared, as for an immediate `INSTRUMENT_SET`. |
| FIFO full | `sendCommand` behaves as it does today. A request is one or two words. |
| Request never acknowledged | The armed bit stays set and the target keeps blinking. Boot with a fault already latched is the only known cause. |

## Testing Strategy

- **Host property tests** (RapidCheck, `test/`): properties 1 to 8 against `Sequencer` with a fake
  clock and recording output, and against the reducer and mirror with fake telemetry.
- **Host example tests** (`tests/`): `PerformanceView` pixel tests with the existing matrix
  recorder, key handling, the F-key layout, and the Q overlay.
- **Updated tests**: the tests that assumed a deactivated pattern is frozen, the golden stream
  where it covers inactive patterns, and every test that sends `view`, F3 or F4.
- **Bench** (hardware, hands-off via host control): the three policies against a MIDI capture, mute
  during a held note, Stop with a pending change, and a save with a pending change.
- **Screenshots**: new SVGs for the manual from `tools/manual_screens`.

## Risks

| Risk | Mitigation |
|---|---|
| Playhead aliases with the 33 ms sampling when steps are shorter than that (32nd notes at high BPM). | The playhead is advisory. The spec does not promise to show every step. Revisit after the first bench look. |
| `muteRequestsSent` and `g_muteRequestsDone` count the same command kinds, so a drift would leave a target blinking. | Both counters sit next to the send and the receive of exactly these two commands, and a host test sends a random mix through both. |
| Changing `serviceTick` for inactive patterns alters output when a pattern is deactivated and reactivated. | The golden-stream test and the sequencer tests are updated explicitly, and the property 4 test pins the new behaviour. |
| `UIState` grows by about 120 bytes. | It is held in static storage and mutated in place. The stack guard canary stays as the check. |
