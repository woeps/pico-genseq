# Requirements Document

## Introduction

This feature is the second part of roadmap milestone 4 (Musician Workflow). The Performance
screen already mutes and unmutes patterns and Instruments at a musical boundary. This feature
adds the three things the milestone still lacks on that screen: reversing a mistake quickly,
telling a temporary performance state from the saved one, and one-press access to the
operations a performer needs most while playing.

It adds four gestures to the Performance screen: **Undo** the last operation, **Revert** all
mutes to the last saved state, **Solo** a pattern or an Instrument, and **Unmute all**. All of
them apply at the Quantize_Setting boundary, like a mute. The Quantize_Setting gets a fourth
value, **Manual**, under which changes are staged ahead of time and take effect only when the
performer presses a trigger key. Editing views (gate, pitch, velocity
and settings editors) keep their own Enter and Esc behaviour and are not changed. Scenes,
arrangement and the removal of obsolete LCD and encoder code are not part of this feature.

## Glossary

- **Performance_Screen**, **Pending_Change**, **Quantize_Setting**, **Boundary**,
  **Selected_Pattern**, **Selected_Instrument**: as defined by the Performance screen.
- **Mute_State**: The set of applied pattern active flags and Instrument mute flags.
- **Operation**: One performer gesture that requests a change of the Mute_State: mute or unmute
  of one pattern or Instrument, Solo, Unmute all, Undo or Revert.
- **Undo_Slot**: Storage for exactly one Operation's previous Mute_State.
- **Saved_State**: The Mute_State in the record last loaded or last saved with Ctrl+S.
- **Manual**: The Quantize_Setting value that has no Boundary. A request made under Manual is a
  Staged_Change.
- **Staged_Change**: A Pending_Change that waits for the Trigger instead of a Boundary.
- **Trigger**: Shift+Q on the Performance_Screen. It releases every Staged_Change.
- **Solo**: A shortcut Operation that requests the Mute_State in which only the chosen pattern
  (or Instrument) is unmuted. It leaves no state behind.

## Requirements

### Requirement 1: Undo the last operation

**User Story:** As a performer, I want one key that takes back my last mute change, so that a
slip does not cost me the groove.

#### Acceptance Criteria

1. WHEN the performer presses U on the Performance_Screen, THE system SHALL request the
   Mute_State that existed before the last Operation, at the Quantize_Setting boundary.
2. THE Undo_Slot SHALL hold only the last Operation. Pressing U twice in a row SHALL undo and
   then redo that Operation.
3. THE system SHALL record an Operation in the Undo_Slot when it is requested, not when it
   applies, so that Undo works on a Pending_Change that has not reached its Boundary yet.
4. IF the last Operation is still pending, THEN Undo SHALL cancel it, and THE Pending_Change
   SHALL stop blinking.
5. THE Undo_Slot SHALL NOT be saved, and it SHALL be empty after boot and after a load.
6. IF the Undo_Slot is empty, THEN U SHALL do nothing.

### Requirement 2: Revert to the saved state

**User Story:** As a performer, I want to return to the sound I saved, so that I can recover
after several changes without remembering each one.

#### Acceptance Criteria

1. WHEN the performer presses Shift+U on the Performance_Screen, THE system SHALL request the
   Saved_State mute flags for every pattern and Instrument, at the Quantize_Setting boundary.
2. Revert SHALL change mute flags only. It SHALL NOT change patterns, sets, tempo or routing.
3. THE Saved_State SHALL be updated by a successful Ctrl+S and by a load at boot.
4. Revert SHALL be an Operation and can be undone with U.
5. WHERE a pattern or Instrument was created after the Saved_State was taken, Revert SHALL
   leave it unmuted.

### Requirement 3: Solo

**User Story:** As a performer, I want one press that leaves only the selected pattern or
Instrument sounding, so that I can isolate it live without muting everything else by hand.

#### Acceptance Criteria

1. Solo SHALL be a shortcut to a Mute_State and SHALL NOT be a mode. THE system SHALL keep no
   Solo flag and no memory of the state before the Solo.
2. WHEN the performer presses S on the Performance_Screen, THE system SHALL request that the
   Selected_Pattern is unmuted and every other pattern is muted, at the Quantize_Setting
   boundary.
3. WHEN the performer presses Shift+S, THE system SHALL request the same for the
   Selected_Instrument and the other Instruments, using Instrument mutes.
4. Muting or unmuting a single pattern or Instrument by hand (M, Shift+M) SHALL change only that
   target, whether or not S was pressed before. It SHALL NOT mute or unmute anything else.
5. IF the Mute_State already is the one S would request, THEN S SHALL do nothing and SHALL NOT
   fill the Undo_Slot.
6. To return from a Solo, the performer SHALL use Undo (U), Revert (Shift+U) or Unmute all (A).
7. Solo SHALL be one Operation for the Undo_Slot, however many mute flags it changes.
8. All the mute flags of one Solo, Unmute all or Revert SHALL apply at the same Boundary, so
   the change is heard at once and never one pattern at a time.

### Requirement 4: Unmute all

**User Story:** As a performer, I want to bring everything back with one press, so that I can
recover from a thin arrangement.

#### Acceptance Criteria

1. WHEN the performer presses A on the Performance_Screen, THE system SHALL unmute every
   pattern and Instrument at the Quantize_Setting boundary.
2. Unmute all SHALL be an Operation and can be undone with U.
3. IF everything is already unmuted, THEN A SHALL do nothing and SHALL NOT fill the Undo_Slot.

### Requirement 5: Display of state

**User Story:** As a performer, I want to see at a glance whether my state differs from the
saved one, so that I know what Revert would do.

#### Acceptance Criteria

1. THE Performance_Screen SHALL show a marker pixel at (15,15), the last pixel of row 15, that
   is lit while the applied Mute_State differs from the Saved_State and dark otherwise. The
   pixel belongs to Instrument slot 15, so WHILE that slot is occupied THE marker SHALL NOT be
   drawn. The Instrument strip keeps priority.
2. THE marker pixel SHALL NOT overlap the load pixel (15,4) of the status row.
3. A confirmation overlay SHALL appear for 1.5 s after U, Shift+U, S and A, in the style of the
   Q overlay, with the short texts `und`, `rev`, `sol` and `all`.

### Requirement 6: Timing and safety

**User Story:** As a performer, I want the new gestures to be as safe as a mute, so that they
never cause stuck notes or timing faults.

#### Acceptance Criteria

1. Every new gesture SHALL use the existing pending-change path of core1. Core1 SHALL receive
   no new timing logic beyond the Manual policy and its release command (Requirement 8).
2. THE new state (Undo_Slot, Saved_State) SHALL use fixed-capacity storage on
   core0 and SHALL NOT allocate while playing.
3. A mute caused by any new gesture SHALL release held notes exactly as a manual mute does.
4. THE new keys SHALL NOT change the save format version.
5. THE keys SHALL be available in host control (`H:key` and a dump of the new state), so that
   the bench can drive them.
6. THE host tests SHALL cover each gesture, the one-slot Undo, Revert after a save, Solo
   followed by single hand edits, and the counters that tie a request to its application.

### Requirement 7: Documentation

**User Story:** As a user, I want the manual to describe the new keys, so that I can learn them.

#### Acceptance Criteria

1. THE user manual SHALL list the new keys in the Performance screen section and the key table,
   and SHALL explain Undo, Revert and Solo with an example.
2. THE Performance screen screenshot SHALL be regenerated from the view code.
3. THE roadmap status for milestone 4 SHALL be updated when the feature is complete.

### Requirement 8: Manual quantization

**User Story:** As a performer, I want to prepare the next mute state while the music plays and
make it happen with one press of my choosing, so that I decide the exact moment myself.

#### Acceptance Criteria

1. THE Quantize_Setting SHALL have the values Next beat, Next bar, Immediate and Manual. Q SHALL
   cycle through them in that order and then back to Next beat. The boot value stays Next beat.
   The Q overlay SHALL show `man` for Manual.
2. WHILE the Quantize_Setting is Manual, every Operation (M, Shift+M, S, Shift+S, A, U,
   Shift+U) SHALL create Staged_Changes and SHALL NOT change the sounding Mute_State.
3. THE Performance_Screen SHALL show a Staged_Change in the same way as any Pending_Change: the
   first pixel of the row, or the Instrument pixel, blinks green for an unmute and red for a
   mute. A staged Solo, Unmute all or Revert SHALL show every row it changes.
4. WHEN the performer presses Shift+Q, THE system SHALL apply all Staged_Changes together on the next
   serviced tick, as one boundary, so that the whole change is heard at once.
5. WHILE the transport is stopped, Shift+Q SHALL apply the Staged_Changes at once.
6. Cancelling SHALL work as for any Pending_Change: pressing M again on a staged target, or Esc
   on the selected row, SHALL remove that Staged_Change.
7. THE Undo_Slot SHALL treat the staged Operation as the last Operation, so that U removes the
   staged change and does not touch the sounding state.
8. IF the performer changes the Quantize_Setting away from Manual while Staged_Changes exist,
   THEN the Staged_Changes SHALL stay staged and wait for Shift+Q, and later Operations SHALL use the
   new setting.
9. WHEN the performer presses Shift+Q while no Staged_Change exists, THE system SHALL do nothing.
10. Staged_Changes SHALL NOT be saved and SHALL NOT count as a difference from the Saved_State.
    Ctrl+S SHALL save the sounding Mute_State, as it does for any Pending_Change.
11. Core1 SHALL treat a Staged_Change as a Pending_Change without a Boundary and SHALL release
    them with one new command. Core1 SHALL still use the same fixed-size pending table.
12. THE host tests SHALL cover staging under Manual, Shift+Q releasing a mixed set at one tick, Esc
    and U on a staged target, switching away from Manual with staged changes, and Shift+Q while
    stopped. THE bench SHALL check that a staged set is silent until Shift+Q and then audible within
    one tick.
13. THE user manual SHALL describe Manual and Shift+Q.
