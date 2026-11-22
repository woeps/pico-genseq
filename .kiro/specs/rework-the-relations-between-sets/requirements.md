# Requirements: Rework the relations between Sets, Patterns and Instruments

## Introduction

GenSeq (`/home/chris/Projects/pico/pico-genseq`) has three layers today:

- **Sets** live in three libraries of 16 slots each (Gate, Note, Velocity). A Set holds both the
  *values* (the pitches, the velocities, the gate steps) and *playback settings* that describe how
  those values are walked or constrained. Playing order is stored in `PitchSetConfig` and
  `VelocitySetConfig`. Scale, root and quantize are stored in `PitchSetConfig`. Humanize, seed and
  coupling are stored in `VelocitySetConfig`, although they apply to the whole pattern. Pattern
  probability is stored in `GateSetConfig`.
- **Patterns** (up to 15) hold only three Set references and an active flag.
- **Instruments** (up to 16) hold a MIDI channel, a mute flag and the patterns that sound on that
  channel.

Because several Patterns can share one Set, a playback setting stored in a Set is shared with them.
Two Patterns that use the same Note Set must play it in the same order, and changing a Pattern's
humanize range changes every Pattern that shares that Velocity Set. The user cannot reuse the same
pitches with a different order.

This feature separates the two kinds of data. **A Set keeps only values.** The playback settings
move to the Pattern, which already decides which Sets it combines. The Instrument layer is unchanged.
Playback of a setup that was saved before this change must sound the same after it.

Decided: scale, root and quantize belong to the Pattern. Each of the three Sets (gate, pitch,
velocity) gets its own playing order, configured at the Pattern. The settings are edited in the
Patterns view. The one open decision is the meaning of a gate playing order (see "Open decisions").

## Glossary

- **Set**: one entry of a Gate, Note or Velocity library, referenced by slot number.
- **Values**: the content of a Set: Note Set pitches and count, Velocity Set velocities and count,
  Gate Set steps, pulses, rotation, algorithm, note length, gate length, per-step gate states and
  per-step probability.
- **Playback settings**: how a Pattern traverses or shapes the values it references: playing order
  of the gate stream, of the pitch stream and of the velocity stream, scale, scale root, quantize mode,
  pattern probability, humanize range, seed and coupling.
- **Pattern**: one of up to 15 entries that references one Gate, one Note and one Velocity Set and
  carries the playback settings.
- **Instrument**: a MIDI channel with a mute flag and a set of member Patterns.
- **Legacy save**: a save in flash format v3 (and older), which stores playback settings inside the
  Sets.

## Requirements

### R1. Sets hold values only

**User story:** As a player, I want a Set to describe only its content, so that I can reuse it in
several Patterns without inheriting settings I did not choose.

Acceptance criteria:

1. WHEN the user opens a Note Set, Velocity Set or Gate Set for editing THEN the editor SHALL offer
   only value fields of that Set and SHALL NOT offer playing order, scale, root, quantize, pattern
   probability, humanize, seed or coupling.
2. WHEN two Patterns reference the same Set THEN editing a value of the Set SHALL change what both
   Patterns play, as it does today.
3. WHEN a Set is created, copied, deleted or replaced THEN no playback setting SHALL be copied,
   created or lost with it.
4. The set-library rules (16 slots per type, in-use refusal, last-set refusal, library-full refusal)
   SHALL remain unchanged.

### R2. Patterns own the playback settings

**User story:** As a player, I want to play the same pitches forwards in one Pattern and backwards in
another, so that I can get variation from one Set.

Acceptance criteria:

1. Each Pattern SHALL own its own gate playing order, pitch playing order, velocity playing order, scale, scale root,
   quantize mode, pattern probability, humanize range, seed and coupling.
2. WHEN two Patterns reference the same Note Set and have different pitch playing orders THEN each
   Pattern SHALL traverse the pitches in its own order, and the traversal position of one Pattern
   SHALL NOT affect the other.
3. WHEN the user changes a playback setting of one Pattern THEN no other Pattern SHALL change.
4. WHEN a new Pattern is created THEN its playback settings SHALL have the behaviour-preserving
   defaults used today: forwards, chromatic scale, root C, nearest quantize, probability 100,
   humanize 0, no seed, independent coupling.
5. WHEN a Pattern is deleted THEN the playback settings of the remaining Patterns SHALL stay with
   their own Patterns (they shift with the Pattern index, as the Set references do).
6. The pitch and velocity `PlayingOrder` values (forwards, backwards, pendulum, random) and their
   behaviour SHALL be unchanged. With the random order, the same element MAY be selected again.
7. The three orders SHALL be independent: any combination of gate, pitch and velocity order SHALL be
   selectable on one Pattern.
8. The gate playing order is new behaviour (a Gate Set has only a forward position today). Its
   default SHALL be forwards, which SHALL play exactly as today. The gate order applies to the
   programmed steps, not to single ticks: the Gate Set's steps are visited forwards, backwards or in
   pendulum, and each visited step keeps its own length, gate shape and probability. The gate order
   offers no random value, because a random step order cannot keep a steady pulse.

### R3. Instruments are unchanged

**User story:** As a player, I want the channel routing to behave as before.

Acceptance criteria:

1. Instrument fields (channel, mute, member Patterns), the unique-channel rule and the routing of a
   Pattern's notes to every Instrument it belongs to SHALL be unchanged.
2. A Pattern that belongs to several Instruments SHALL sound the same notes, with the same playback
   settings, on each of them.

### R4. Editing the playback settings

**User story:** As a player, I want to find a Pattern's playback settings where I pick that Pattern.

Acceptance criteria:

1. The Patterns view (F3) SHALL show and change every playback setting of the selected Pattern from
   the keyboard, and the Set editors (F4 to F6) SHALL NOT.
2. WHEN a playback setting is changed during playback THEN the new setting SHALL take effect at the
   next step of that Pattern without a restart and without a missed or hanging note.
3. The control vocabulary (move between fields, adjust a value, coarse step with Shift) SHALL match
   the existing set editors.
4. The LED matrix and LCD feedback for a playback setting SHALL show which Pattern it belongs to.
5. WHEN a Set editor needs context for a value (for example the Note Set editor showing which pitches
   are in the scale) THEN it SHALL use the settings of the Pattern the user came from, or no
   constraint when it was opened without a Pattern.
6. A change on the settings page SHALL be audible at once but SHALL stay a draft until the user
   commits it with Enter. Esc, and leaving the page, SHALL discard the draft and restore the
   committed settings, also on core1.
7. WHILE a draft is pending, the LED matrix SHALL show the same dirty indicator as the Set editors.
8. Saving (Ctrl+S) SHALL store the committed settings only, never a pending draft.
9. Both Tab and the F3 key SHALL switch the Patterns view between its grid page and its settings
   page.

### R5. Engine and timing

**User story:** As a player, I want timing to stay as tight as before.

Acceptance criteria:

1. Moving the settings SHALL NOT add heap allocation on core1 in steady state, and SHALL NOT change
   the performance gates of the existing performance-safe-foundation spec (scheduler lateness, UI
   gap, missed ticks).
2. The command that carries a Pattern's playback settings to core1 SHALL be applied atomically with
   respect to a step of that Pattern.
3. The deterministic output of a Pattern with a seed SHALL be unchanged for a migrated setup.

### R6. Persistence and migration

**User story:** As a player, I want my saved setups to survive the update.

Acceptance criteria:

1. WHEN GenSeq loads a legacy save THEN each Pattern SHALL take the playback settings stored in the
   Sets it references, so that every Pattern plays the same notes as before.
2. WHEN a legacy save is migrated THEN no Set SHALL be duplicated, and the Set references SHALL be
   preserved.
3. WHEN the user saves THEN the new format SHALL store the playback settings per Pattern and SHALL
   NOT store them in the Sets.
4. WHEN a saved setup is inconsistent THEN GenSeq SHALL treat it as it treats other invalid saves
   today (default setup, banner "not loaded").
5. Round-trip tests SHALL show that save, reboot and load reproduce every Pattern's playback
   settings.

### R7. Documentation

Acceptance criteria:

1. The user manual SHALL describe the Set / Pattern / Instrument split in the new terms, with the
   settings listed under the Pattern.
2. The README SHALL stay self-contained and SHALL NOT mention this spec.
