# Requirements Document

## Introduction

This feature is the first part of roadmap milestone 4 (Musician Workflow). It adds a
**Performance screen** on the LED matrix. The screen shows every pattern as a live row of gate
steps, shows which Instruments exist and which are muted, and lets the performer mute and unmute
patterns and Instruments at a musical boundary. It also moves the existing views one function key
to the right to make room.

It covers three parts of the charter's Build, Layer, Mute, Transition loop: mute and unmute as a
first-class gesture, quantized application of changes, and one main screen where the live state is
visible. Keep, Undo and Revert across patterns, scenes, and the removal of obsolete LCD and
encoder code are not part of this feature.

## Glossary

- **Performance_Screen**: The new full-matrix view described below. It is the first view after
  boot.
- **Pattern_Row**: One row of the matrix (rows 0 to 14) showing one pattern, in pattern order.
- **Instrument_Strip**: Row 15 of the Performance_Screen, one pixel per Instrument slot.
- **Selected_Pattern**: The pattern whose row the cursor is on.
- **Selected_Instrument**: The Instrument chosen with Ctrl+Left and Ctrl+Right. It is the same
  selection the INSTRUMENTS view uses.
- **Pattern_Mute**: The pattern's active flag is cleared, so the pattern sends no notes.
- **Instrument_Mute**: The Instrument's mute flag is set, so none of its routes send notes.
- **Boundary**: The point in musical time at which a requested change takes effect: Immediate (the
  next serviced tick), Next_Beat or Next_Bar, as resolved by the transport timeline.
- **Quantize_Setting**: The global choice among Immediate, Next_Beat and Next_Bar that applies to
  mute and unmute.
- **Pending_Change**: A requested mute or unmute that has been accepted and has not yet reached its
  Boundary.

## Requirements

### Requirement 1: Function key layout

**User Story:** As a performer, I want the new screen on F2 with the other views one key further
right, so that the overview sits next to the tempo view and the hierarchy stays ordered.

#### Acceptance Criteria

1. THE Keyboard SHALL map F1 to SETTINGS, F2 to the Performance_Screen, F3 to INSTRUMENTS, F4 to
   PATTERNS, F5 to the GATE editor, F6 to the PITCH editor and F7 to the VELOCITY editor.
2. THE Key_Decoder and the host-control channel SHALL recognise F7 in addition to F1 to F6.
3. WHEN the device boots, THE UI SHALL show the Performance_Screen first.
4. THE UI SHALL reach the Performance_Screen from every view with F2 and SHALL NOT change what Esc
   does in any existing view.
5. THE user manual, the bench scripts and any on-screen documentation SHALL use the new key
   assignments.

### Requirement 2: Pattern rows

**User Story:** As a performer, I want to see every pattern's rhythm and playhead at once, so that
I know what is sounding without opening an editor.

#### Acceptance Criteria

1. THE Performance_Screen SHALL draw pattern N (1 to 15) on matrix row N-1, with one pixel per gate
   step, step 0 in column 0.
2. THE Performance_Screen SHALL draw a gate step that is on in the gate colour, a step that is off
   dark, and every column beyond the pattern's step count dark.
3. THE Performance_Screen SHALL draw the playhead of each pattern as a white pixel on its current
   step, whether that step is on or off.
4. WHILE the sequencer is stopped, THE Performance_Screen SHALL draw the playheads at the position
   at which playback would start.
5. THE Performance_Screen SHALL leave rows of patterns that do not exist dark.
6. THE Performance_Screen SHALL draw the Selected_Pattern's row at full brightness and the other
   rows at reduced brightness.
7. THE Performance_Screen SHALL keep the load pixel at (15,4) as in every other view.

### Requirement 3: Instrument strip and filter

**User Story:** As a performer, I want to see my Instruments and what each one plays, so that I
can layer and mute by Instrument.

#### Acceptance Criteria

1. THE Instrument_Strip SHALL show one pixel per Instrument slot in columns 0 to 15: dark for a
   free slot, blue for an Instrument, red for a muted Instrument and white for the
   Selected_Instrument.
2. WHEN Ctrl+Left or Ctrl+Right is pressed, THE UI SHALL select the previous or next Instrument and
   SHALL NOT wrap around.
3. THE Performance_Screen SHALL draw the rows of the patterns that play on the Selected_Instrument
   at normal brightness and the rows of all other patterns at a faint level.
4. THE Performance_Screen SHALL use the same Instrument selection as the INSTRUMENTS view, so a
   selection made in one view is kept in the other.

### Requirement 4: Muting patterns and Instruments

**User Story:** As a performer, I want one-key mute and unmute for the selected pattern and
Instrument, so that I can bring parts in and out as a gesture.

#### Acceptance Criteria

1. WHEN Up or Down is pressed, THE UI SHALL move the Selected_Pattern to the previous or next
   existing pattern and SHALL NOT wrap around.
2. WHEN M is pressed, THE UI SHALL request a mute of the Selected_Pattern if it is sounding and an
   unmute if it is muted.
3. WHEN Shift+M is pressed, THE UI SHALL request a mute of the Selected_Instrument if it is
   sounding and an unmute if it is muted.
4. A muted pattern SHALL keep its playhead advancing in time with the transport, so that an unmute
   returns in phase with the other patterns.
5. THE Performance_Screen SHALL draw a muted pattern's gate steps in dim red and its playhead in
   white at reduced brightness.
6. WHEN every Instrument a pattern plays on is muted, THE Performance_Screen SHALL draw that
   pattern as muted.
7. THE existing M key behaviour in the INSTRUMENTS view SHALL stay unchanged.
8. IF a mute or unmute is requested for a pattern or Instrument that does not exist, THEN THE UI
   SHALL ignore the request and leave the state unchanged.

### Requirement 5: Quantized application

**User Story:** As a performer, I want mutes to land on the beat by default and to choose the bar
or immediate when I need it, so that parts enter and leave musically.

#### Acceptance Criteria

1. THE Quantize_Setting SHALL default to Next_Beat after boot, which is the default the timing
   policy already has for mute and unmute.
2. WHEN Q is pressed, THE UI SHALL cycle the Quantize_Setting through Next_Beat, Next_Bar and
   Immediate and SHALL show the new setting as an overlay for 1.5 seconds.
3. THE Quantize_Setting SHALL apply to pattern mute, pattern unmute, Instrument mute and Instrument
   unmute, and SHALL NOT apply to Play, Stop, panic or any other safety operation.
4. WHEN a mute or unmute is requested, THE Sequencer SHALL apply it at the Boundary given by the
   Quantize_Setting, resolved against the transport timeline.
5. WHEN a mute or unmute is requested while the sequencer is stopped, THE Sequencer SHALL apply it
   at once.
6. WHEN a mute takes effect, THE Sequencer SHALL release the notes the muted pattern or Instrument
   still holds, so that no note stays on.
7. THE Quantize_Setting SHALL NOT be saved; it SHALL be Next_Beat after every boot.

### Requirement 6: Pending changes

**User Story:** As a performer, I want to see what is about to change, so that I am not surprised
at the bar line.

#### Acceptance Criteria

1. WHILE a pattern has a Pending_Change, THE Performance_Screen SHALL blink the first pixel of its
   row: green for an unmute, red for a mute.
2. WHILE an Instrument has a Pending_Change, THE Performance_Screen SHALL blink its pixel in the
   Instrument_Strip in the same colours.
3. WHEN M or Shift+M is pressed again on a target that has a Pending_Change, THE UI SHALL replace
   the Pending_Change by the opposite request, so that two presses cancel each other.
4. WHEN Esc is pressed on the Performance_Screen and the Selected_Pattern or Selected_Instrument
   has a Pending_Change, THE UI SHALL cancel that Pending_Change.
5. WHEN a Pending_Change reaches its Boundary, THE Performance_Screen SHALL stop blinking and show
   the new state from that tick.
6. THE UI SHALL keep at most one Pending_Change per pattern and per Instrument.
7. WHEN the Quantize_Setting is changed while Pending_Changes exist, THE UI SHALL keep them with
   the Boundary they were requested with.
8. WHILE the sequencer is stopped, THE Performance_Screen SHALL keep blinking the Pending_Changes
   that were requested before the Stop.

### Requirement 7: Navigation to detail views

**User Story:** As a performer, I want to drop into the detail views from the overview and come
back, so that building and performing share one flow.

#### Acceptance Criteria

1. WHEN Enter is pressed, THE UI SHALL open the PATTERNS view with the Selected_Pattern selected.
2. THE function keys F1 and F3 to F7 SHALL open their views from the Performance_Screen as they do
   from every other view.
3. WHEN Space is pressed, THE UI SHALL start or stop playback at once, whatever the
   Quantize_Setting is.
4. WHEN Ctrl+S is pressed, THE UI SHALL save as it does in every other view.

### Requirement 8: Mute state and saving

**User Story:** As a performer, I want to know what a save keeps, so that a mute I made live does
not surprise me at the next boot.

#### Acceptance Criteria

1. THE Save_Record SHALL store the mute state exactly as it does today: the pattern active flags
   and the Instrument mute flags in force when the save is requested.
2. THE Pending_Changes and the Quantize_Setting SHALL NOT be part of the Save_Record.
3. THE firmware SHALL keep the save format version unchanged if no new field is stored.

### Requirement 9: Safety and performance

**User Story:** As a performer, I want the new screen to cost nothing in timing, so that nothing I
see or press disturbs the music.

#### Acceptance Criteria

1. THE Performance_Screen SHALL render within the existing UI loop and SHALL NOT make the core0 UI
   gap exceed its present limit.
2. THE firmware SHALL keep the Pending_Changes in fixed-capacity storage, with room for 15
   patterns and 16 Instruments, and SHALL NOT allocate memory while playing.
3. THE Sequencer SHALL keep the note lifecycle correct for every mute and unmute, so that no stuck
   note and no unmatched Note Off occurs, including when a Pending_Change applies in the same tick
   as a Stop.
4. WHEN Stop is pressed, THE Sequencer SHALL keep the Pending_Changes that have not applied and
   SHALL leave the mute state as it was.
5. WHEN playback starts and Pending_Changes exist, THE Sequencer SHALL apply them at the start of
   playback, before the first note of that tick.
6. THE host test build SHALL cover the screen rendering, the key handling and the application
   boundaries, and the sequencer tests SHALL cover mute at each Boundary.
