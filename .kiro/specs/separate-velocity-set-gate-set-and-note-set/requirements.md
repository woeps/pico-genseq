# Requirements Document

## Introduction

Today every pattern in pico-genseq owns its own gate, pitch and velocity material. The UI
holds three parallel arrays indexed by pattern (`UIState::gateSetConfigs`, `pitchSetConfigs`,
`velocitySetConfigs`, each `MAX_PATTERNS` = 15 long), the save record stores the material
inline per pattern (`persistence::PatternConfig`), and the set views (GateSetView,
PitchSetView, VelocitySetView) edit "the selected pattern's" set. Reusing a melody in a
different rhythm therefore means retyping the notes into a second pattern.

This feature turns the three set types into independent, named-by-index libraries. Each
Gate Set, Note Set and Velocity Set is created, edited, and stored on its own. A Pattern
holds only three references (one Gate Set, one Note Set, one Velocity Set) plus its existing
per-pattern fields (active flag, MIDI channel). Several patterns may reference the same set,
for example three patterns sharing one Note Set under three different Gate Sets.

"Note Set" is the user-facing name of what the code calls `PitchSet` / `PitchSetConfig`. This
feature uses "Note Set" for the user-visible concept and keeps `PitchSet` as the code
identifier.

The feature does not change how a pattern sounds when its references are set up to match
today's per-pattern data, and it does not add new musical parameters.

## Glossary

- **Pattern**: A sequencer pattern. After this feature: an active flag, a MIDI channel, and
  exactly one reference each to a Gate Set, a Note Set and a Velocity Set.
- **Gate Set**: The rhythm material now held in `GateSetConfig` (algorithm, steps, pulses,
  rotation, note length, gate length, per-step gate states, per-step probability, Pattern
  Probability).
- **Note Set**: The pitch material now held in `PitchSetConfig` (count, order, pitches, scale,
  scale root, quantize mode).
- **Velocity Set**: The velocity material now held in `VelocitySetConfig` (count, order,
  velocities, humanize range, seed, coupling).
- **Set Library**: The fixed-size collection of all sets of one type. There are three
  libraries (Gate, Note, Velocity).
- **Set Slot**: One position, `0..SET_LIBRARY_SIZE-1`, in a Set Library. A slot is either
  occupied (holds a set) or free.
- **Set Reference**: A pattern's Set Slot index into one library.
- **Referencing Patterns**: The patterns whose Set Reference points at a given Set Slot.
- **Working State**: The in-RAM state edited by the UI (the `UIState`) and mirrored to core1.
- **Save Record**: The persisted configuration written by Ctrl+S (`persistence::` format).

## Requirements

### Requirement 1: Independent set libraries

**User Story:** As a performer, I want gate, note and velocity sets to exist on their own, so
that I can build and keep them independently of any pattern.

#### Acceptance Criteria

1. THE Working State SHALL hold three independent Set Libraries (Gate, Note, Velocity), each
   with SET_LIBRARY_SIZE = 16 Set Slots (0..15; at least MAX_PATTERNS = 15, the minimum that lets a
   pattern-per-set migration of a full v2 save fit, plus one spare slot).
2. WHEN the user creates a set of a given type, THE Working State SHALL place it in the lowest
   free Set Slot of that library, initialised with the same defaults a new pattern receives
   today for that set type.
3. IF a library has no free Set Slot, THEN THE UI SHALL refuse the creation and leave the
   Working State unchanged.
4. THE three libraries SHALL be independent: creating, editing or deleting a set in one
   library SHALL NOT change any set in another library.
5. WHERE a library has exactly one occupied slot, THE UI SHALL refuse to delete that slot, so
   every library always has at least one set.

### Requirement 2: Pattern references exactly one set of each type

**User Story:** As a performer, I want a pattern to combine one gate set, one note set and one
velocity set, so that I can assemble patterns from reusable parts.

#### Acceptance Criteria

1. THE Pattern SHALL hold exactly one Set Reference per set type, and each Set Reference SHALL
   point at an occupied Set Slot at all times.
2. WHEN the user changes a pattern's Set Reference for a type, THE Working State SHALL point
   that pattern at the chosen occupied slot and SHALL NOT modify the set contents or any other
   pattern's references.
3. IF the user selects a free Set Slot as a pattern's Set Reference, THEN THE UI SHALL reject
   the selection and keep the previous reference.
4. WHEN the user adds a pattern, THE Working State SHALL give it references to the lowest
   occupied slot of each library.
5. WHEN the user removes a pattern, THE Working State SHALL remove only that pattern's
   references and SHALL leave every set in the libraries unchanged.

### Requirement 3: Sharing a set between patterns

**User Story:** As a performer, I want several patterns to use the same note set with
different rhythms, so that I can vary rhythm without retyping notes.

#### Acceptance Criteria

1. THE Working State SHALL allow any number of patterns to reference the same Set Slot of the
   same library.
2. WHEN three patterns reference one Note Set and three different Gate Sets, THE Sequencer
   SHALL play each pattern with that Note Set's pitches under its own Gate Set's rhythm.
3. WHEN a set is edited, THE Working State and the Sequencer SHALL apply the edit to every
   Referencing Pattern, including patterns that are playing, without restarting playback.
4. THE playback position within a set (note position, velocity position, pendulum direction,
   gate position) SHALL be kept per pattern, not per set, so that two patterns sharing a set
   advance independently.
5. WHEN two patterns share a Note Set in RANDOM order, THE Sequencer SHALL keep each
   pattern's random sequence independent of the other's.

### Requirement 4: Editing sets independently of patterns

**User Story:** As a performer, I want to open the gate, note and velocity editors on a set
directly, so that I edit the material, not a particular pattern's copy.

#### Acceptance Criteria

1. THE GateSetView, PitchSetView and VelocitySetView SHALL each edit the Set Slot selected in
   that view's library, independent of the selected pattern.
2. WHEN the user opens a set view from the PatternsView, THE view SHALL start on the Set Slot
   that the selected pattern references for that type.
3. THE set views SHALL provide the existing edit, commit and undo behaviour (draft, dirty
   flag, revert to committed) unchanged, applied to the selected set.
4. THE set view SHALL show which Set Slot is selected (its position in a 16-pixel slot map,
   occupied slots dim) and which patterns reference it (one lit pixel per Referencing
   Pattern).
5. WHILE a set has more than one Referencing Pattern, THE set view SHALL show that the edit
   affects several patterns. Edits SHALL apply in place to the set (no copy-on-write fork).
6. WHEN the user changes the selected Set Slot in a set view while a draft is uncommitted,
   THE view SHALL discard the draft, as the pattern change does today.

### Requirement 5: Assigning sets to a pattern

**User Story:** As a performer, I want to choose a pattern's gate, note and velocity set from
the PatternsView, so that I can combine them quickly.

#### Acceptance Criteria

1. THE PatternsView SHALL show, for the selected pattern, the Set Slot of its Gate Set, Note
   Set and Velocity Set (one 16-pixel slot map per set type with the referenced slot bright).
2. WHEN the user steps a Set Reference with the existing next/previous input, THE PatternsView
   SHALL move it to the next/previous occupied slot of that library, wrapping at the ends.
3. WHEN a Set Reference changes on a playing pattern, THE Sequencer SHALL switch to the new
   set from the next event boundary of that pattern and SHALL NOT leave a note stuck or emit a
   spurious onset (same guarantee as `GateSet::continueFrom` gives mid-play edits today).

### Requirement 6: Deleting and copying sets

**User Story:** As a performer, I want to delete sets I no longer need and copy a set to vary
it, without breaking patterns that use it.

#### Acceptance Criteria

1. IF the user deletes a set that has one or more Referencing Patterns, THEN THE UI SHALL
   refuse the deletion, show that the set is in use, and leave the Working State unchanged.
2. WHEN the user deletes a set with no Referencing Patterns, THE Working State SHALL mark its
   slot free and SHALL NOT renumber any other slot.
3. WHEN the user copies a set, THE Working State SHALL create a new set in the lowest free
   slot of the same library with contents equal to the source, and SHALL NOT change any
   pattern's references.
4. IF the library has no free slot when copying, THEN THE UI SHALL refuse the copy and leave
   the Working State unchanged.

### Requirement 7: Persistence

**User Story:** As a performer, I want Ctrl+S to save the libraries and each pattern's
references, so that shared sets are still shared after a power cycle.

#### Acceptance Criteria

1. WHEN Ctrl+S is recognised, THE Save Record SHALL contain every occupied set of the three
   libraries, the occupancy of each slot, and each pattern's three Set References.
2. WHEN the device boots with a valid Save Record, THE Working State SHALL restore the
   libraries, slot occupancy and all Set References exactly as saved, so patterns that shared
   a set before saving still share it.
3. THE Save Record format version SHALL be incremented, and THE Save Record codec SHALL
   continue to load version 1 and version 2 records.
4. WHEN the codec loads a version 1 or version 2 record, THE Working State SHALL create one
   Gate Set, one Note Set and one Velocity Set per saved pattern, in the same slot index as
   the pattern, and set each pattern to reference its own three slots, so the loaded device
   plays identically to the old firmware.
5. IF a version 3 record contains a Set Reference to a free slot or to a slot index
   >= SET_LIBRARY_SIZE, THEN THE codec SHALL reject the record with the existing invalid-record
   status and THE firmware SHALL fall back to defaults, as for any other invalid record.
6. THE save SHALL keep the existing guarantees: the serialized record fits the FRAM record
   capacity, serialization allocates nothing on core1, and a failed save leaves the previous
   record intact.

### Requirement 8: Cross-core transport and real-time safety

**User Story:** As a performer, I want editing shared sets to stay glitch-free, so that
timing is unaffected by the new structure.

#### Acceptance Criteria

1. THE core0-to-core1 command path SHALL carry set content and Set Reference changes without
   heap allocation on core1 in steady state (performance-safe-foundation Req 7.9).
2. WHEN a set that has several Referencing Patterns is edited, THE command path SHALL deliver
   one update that is applied to all of them within the same scheduling cycle, so patterns
   sharing a set never play from different versions of it.
3. WHEN a pattern's Set Reference changes, THE command path SHALL deliver it as one atomic
   command for that pattern.
4. THE Sequencer SHALL NOT increase its measured scheduler lateness or core0 UI-loop gap
   beyond the performance-safe-foundation limits as a result of this feature.
5. THE host test suite SHALL cover shared-set playback, per-pattern playback position,
   in-use delete refusal, v1/v2 migration and v3 round-trip, and SHALL stay clean under
   ASan and UBSan.

### Requirement 9: Behaviour preservation

**User Story:** As a performer, I want existing patches to sound the same after the change.

#### Acceptance Criteria

1. WHEN every pattern references its own set of each type with the contents it has today, THE
   Sequencer SHALL emit the same MIDI event stream (notes, velocities, timing, channels) as
   the firmware before this feature, for the same seed.
2. THE per-pattern generation parameters SHALL keep their present editing location and effect:
   Pattern Probability and per-step probability with the Gate Set; scale, root and quantize
   with the Note Set; humanize, seed and coupling with the Velocity Set.
3. WHERE a set is shared, THE generation parameters of that set SHALL apply to all Referencing
   Patterns, each using its own playback state.

### Requirement 10: Jump from a set to a pattern that uses it

**User Story:** As a performer, I want to jump from the set I am editing to one of the
patterns that uses it, so that I can hear or adjust it in context.

#### Acceptance Criteria

1. THE GateSetView, PitchSetView and VelocitySetView SHALL each provide a "go to pattern"
   action for the selected Set Slot.
2. WHEN the user triggers the action, THE view SHALL list the Referencing Patterns of the
   selected slot in ascending pattern order and let the user choose one with the existing
   next/previous input, starting on the pattern that was selected before the view was opened
   if it references the slot, otherwise on the lowest-numbered Referencing Pattern.
3. WHEN the user confirms a chosen pattern, THE UI SHALL set it as the selected pattern and
   switch to the PatternsView.
4. WHEN the user cancels the list, THE view SHALL stay on the same Set Slot with any
   uncommitted draft unchanged.
5. WHEN the user confirms a chosen pattern while a draft is uncommitted, THE UI SHALL discard
   the draft, consistent with Requirement 4.6.
6. IF the selected Set Slot has no Referencing Pattern, THEN THE action SHALL do nothing and
   THE view SHALL indicate that the set is unused.
7. WHERE the selected Set Slot has exactly one Referencing Pattern, THE action SHALL jump to
   it without showing the list.

## Out of Scope

- Naming sets with text labels (sets are identified by slot number).
- Importing/exporting sets, or sets shared across devices.
- Raising the 15-pattern or 16-element set-length limits.
- New musical parameters or generation algorithms.
