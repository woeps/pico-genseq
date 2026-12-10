# GenSeq User Manual

GenSeq is a standalone generative MIDI sequencer. You play it with a USB keyboard, it shows
everything on a 16×16 LED matrix, and it sends notes and MIDI Clock to your synths through one
MIDI OUT socket.

This manual covers the generative engine with shared sets, Pattern settings, Instruments and
the Performance screen. It follows the order in which you meet things when you start the device:
connect it, hear the first pattern, learn to read the display, then work through the views from
the Performance screen and the top of the structure (Instruments) down to the editors.

## 1. How GenSeq is organised

GenSeq has three levels. Each level has its own view and function key. Above them, the
PERFORMANCE screen (F2) shows all patterns at once and is where you mute and unmute while
playing.

```
 Performance  (F2)   every pattern live; mute, solo, undo; on the beat, the bar or on your cue
 Instruments  (F3)   which MIDI channel plays what
   └─ Patterns (F4)  up to 15 patterns: three sets plus the settings for playing them
        └─ Sets      the material: GATE (F5, rhythm), PITCH (F6, notes), VELOCITY (F7)
```

- An **Instrument** has one MIDI channel and a selection of patterns that play on it, for
  example "bass on channel 2" and "drums on channel 10". A pattern can belong to several
  Instruments and then plays the same notes on each of their channels.
- A **pattern** combines one **gate set** (the rhythm), one **pitch set** (the notes) and one
  **velocity set**, and it carries the **Pattern settings** that say how those sets are played.
- A **set** holds only material: the gate steps, the pitches or the velocities. The sets live in
  three libraries of 16 sets each, and a pattern only points at one set of each kind. Several
  patterns can use the same set, for example three patterns playing one melody in three different
  rhythms. Editing the material of a set changes it for every pattern that uses it.
- The **Pattern settings** belong to the single pattern, so patterns that share a set can still
  play it differently: the playing order of each of the three sets (forwards, backwards and
  pendulum for the gate set; also random for the pitch and velocity sets), a scale constraint (scale, root, quantize), the step probability, velocity
  humanization, a deterministic seed and the coupling of pitch and velocity. They are edited on
  the settings page of the PATTERNS view (section 8).

| Key | View | Section |
|---|---|---|
| F1 | SETTINGS: tempo | 9 |
| F2 | PERFORMANCE: every pattern live, quantized mute and unmute | 6 |
| F3 | INSTRUMENTS: MIDI channels, mute, which patterns play where | 7 |
| F4 | PATTERNS: the 15 patterns, the sets they use, and (Tab) their settings | 8 |
| F5 / F6 / F7 | GATE / PITCH / VELOCITY editor of the selected pattern's set | 11 / 12 / 13 |

## 2. Connecting and starting up

| Connection | Purpose |
|---|---|
| USB keyboard | The control surface. Every action is a key press. Holding a key repeats it. |
| MIDI OUT (5-pin DIN) | Notes plus MIDI Clock, Start and Stop for your synth or drum machine. Each Instrument sends on its own MIDI channel (1-16). |
| Power (USB) | Powers the device. Your setup is kept across power cycles once you save it. |

At power-up GenSeq loads your last saved setup and shows the PERFORMANCE screen (section 6). On the very first boot, with nothing saved yet, it starts with one Instrument on
channel 1 that plays one default pattern at 120 BPM.

If the whole matrix lights yellow for a moment at power-up, a save was found but could not be
read, and GenSeq started with the defaults (section 15).

## 3. Quick start

1. Connect MIDI OUT to a synth listening on channel 1 and switch GenSeq on. The display shows
   the PERFORMANCE screen: the top row is pattern 1, four green steps with a white playhead, and
   the white pixel at the bottom left is Instrument 1 on channel 1.
2. Press **Space**. You hear the default pattern: four notes (C4 G4 A4 C5) on a 4-of-16 Euclidean
   rhythm, and the playhead runs along the row. Press **F1** and Up/Down to change the tempo,
   then **F2** to come back. Press **M**: at the next beat the row turns dim red and the pattern
   is silent; **M** again brings it back on the next beat.
3. Press **F5** to open the gate editor of pattern 1: Right twice to `PLS`, Up to add hits.
   Press **Enter** to keep it.
4. Press **F4**, then **Tab** for the settings page of pattern 1 (section 8). Right three times
   to `Scl`, Up to `maj`, and press **Enter**. Now press **F6** and edit the pitches freely
   (Right to `p0` ...): they always land in C major. Press **Enter** in the pitch editor.
5. Press **F4**; the PATTERNS view opens on the page you left. Right three times to `Prb` and Shift+Down three times to 70: the
   rhythm starts to breathe. Right to `Hum`, Shift+Up and Up five times for 15 (a looser feel), then Right to `Seed`
   and set a number once you like what you hear. Press **Enter** to keep the settings.
6. Send the pattern to a second synth: press **F3**, then **Ctrl+N**. A new Instrument appears
   on channel 2 (label `c02`). With the cursor on pattern 1 press **Enter**: pattern 1 now
   plays on channel 1 and channel 2.
7. Press **Ctrl+S** to save everything.
8. To hear the melody in a second rhythm: press **F4**, Ctrl+Right to the add slot and
   **Enter**. The new pattern joins the selected Instrument (channel 2 from step 6) and starts
   on the same sets, so it plays in unison. Press **F5**, then
   **Ctrl+D** to copy the gate set, go Right twice to `PLS`, change it and press **Enter**. Then
   Esc and **Shift+Right** switch the pattern to the copy (section 14). Both patterns still share
   the pitch set, so every note you change is heard in both rhythms. On the settings page (F4,
   Tab) you can also give the new pattern its own pitch order without touching the shared set.

## 4. Reading the display

The matrix shows one view at a time. All screenshots in this manual are rendered from the
firmware's own display code.

**Editor layout.** The GATE, PITCH and VELOCITY editors, the SETTINGS view and the Pattern
settings page (section 8) use the same layout:

```
 rows 0-4   LABEL  (yellow)   which field you are editing, e.g. PLS, Cnt, p0
            status pixels in the top-right corner (see below)
 rows 6-10  VALUE  (green)    the field's current value: a number, a note or text
```

Numbers always show three digits (`050` = 50). Notes show the letter on the left, the octave on
the right, and a single dot at the right edge for a sharp (`C#4` = letter C, dot, digit 4).

![Editor layout on the LED matrix](img/layout.svg)

The picture shows the pitch editor on field `p0` (note C4), opened from PATTERNS on a pattern
that has a scale (green pixel: in scale). The two bottom
rows are the set rows, explained in section 10.

**Status pixels** (top row, right side):

| Pixel | Meaning |
|---|---|
| (15,0) red | You have an uncommitted change in this editor. Enter keeps it, Esc undoes it. |
| (14,0) green / red | Pitch editor only, when a scale is active: the shown pitch is in / out of the scale. |
| (13,0) green / dim red | Gate grid only: the selected step's gate is on / off. |

![Status pixels](img/status-pixels.svg)

**Load pixel** (15,4), the right end of row 4, in every view: off when the MIDI output keeps
up, amber when notes had to wait 10 ms or more in the last 2 seconds, red when GenSeq stopped
because of an overload. Section 16 explains when this happens and what to do.

![Load pixel amber in PATTERNS and red in INSTRUMENTS](img/load-pixel.svg)

Left: the PATTERNS view while a burst of notes is still being sent (amber). Right: the
INSTRUMENTS view after an overload stopped playback (red); Space plays again.

**Save banners** fill the whole matrix for 1.5 seconds:

| Colour | Meaning | Onboard LED |
|---|---|---|
| Green | Save succeeded | on |
| Red | Save failed. Your setup is still active, just not stored. | fast blink |
| Yellow | At boot: a saved setup was found but could not be loaded. GenSeq started with defaults. | slow blink |

![Save banners](img/banners.svg)

The onboard LED blinks while GenSeq is playing.

## 5. Keys that work everywhere

| Key | Action |
|---|---|
| Space | Play / Stop. Play always starts every pattern from its first step. Stop releases every sounding note. |
| Ctrl+S | Save the whole setup (Instruments, patterns, sets, BPM, all parameters). Playback keeps running. |
| F1 | SETTINGS view (tempo) |
| F2 | PERFORMANCE screen (all patterns, mute and unmute) |
| F3 | INSTRUMENTS view (channels, mute, which patterns each Instrument plays) |
| F4 | PATTERNS view |
| F5 | GATE editor of the selected pattern's gate set |
| F6 | PITCH editor of the selected pattern's note set |
| F7 | VELOCITY editor of the selected pattern's velocity set |

The function keys follow the structure in section 1. F5 to F7 do nothing when no pattern is
selected (the add slot in PATTERNS) or when that editor is already open. F8 to F12 are not used
yet. Leaving an editor with a function key undoes its uncommitted change.

## 6. PERFORMANCE screen (F2)

This is the view GenSeq starts in. It shows every pattern at once and is the place to bring
parts in and out while playing.

- **Rows 1 to 15** are the patterns, pattern 1 at the top. Each row shows the gate steps of the
  pattern's gate set, one pixel per step, step 1 on the left (up to 16 steps; a shorter pattern
  leaves the rest of its row dark). A green pixel is a step that plays, a dark one a rest. The
  white pixel is the playhead: the step the pattern is playing now (step 1 while stopped).
- A **muted** pattern is drawn in dim red, with a dimmed playhead. A muted pattern keeps running
  silently, so when you unmute it, it comes back in step with the others. A pattern also shows
  as muted when every Instrument that plays it is muted.
- **Brightness** shows what you have selected: the selected pattern's row is at full
  brightness, the rows of the patterns the selected Instrument plays are a little dimmer, and all
  other rows are faint.
- **Row 16** is the Instrument strip, as in the INSTRUMENTS view: one pixel per Instrument
  (dim blue, dim red when muted, white for the selected one).
- A **pending change** is a mute or unmute that waits for the next beat or bar. While it waits,
  the first pixel of the pattern's row (or the Instrument's pixel in the strip) blinks: red for a
  mute that is coming, green for an unmute.

![PERFORMANCE screen: Instrument 1, Instrument 2 with a pending unmute, Instrument 2 muted, the Q setting](img/performance.svg)

Five patterns and two Instruments. Instrument 1 (channel 1) plays patterns 1 to 3, Instrument 2
(channel 2) patterns 4 and 5. Pattern 3 is muted (dim red) and pattern 4 has an unmute waiting
(its first pixel blinks green). First picture: Instrument 1 and pattern 1 selected. Second:
Instrument 2 and pattern 4 selected. Third: Instrument 2 muted, so patterns 4 and 5 show as
muted. Fourth: right after Q, the setting `bar` is shown over the top rows.

**When a mute takes effect.** M and Shift+M wait for a musical boundary, so parts come in and
go out in time. Q chooses the boundary: the next beat (`bea`, the setting after power-up), the
next bar (`bar`), at once (`imm`) or only when you say so (`man`, see below). The choice is shown for 1.5 seconds and is not saved. While
playback is stopped, a mute or unmute happens at once. A change that is waiting when you press
Space to stop stays waiting and happens when playback starts again, before the first note.
Space itself always acts at once.

| Key | Action |
|---|---|
| Up / Down | Select the previous / next pattern |
| Ctrl+Left / Ctrl+Right | Select the previous / next Instrument (the same selection as in the INSTRUMENTS view) |
| M | Mute or unmute the selected pattern at the next boundary. Pressing M again before it happens cancels it. |
| Shift+M | Mute or unmute the selected Instrument at the next boundary. Pressing it again cancels it. |
| Q | Choose the boundary: next beat, next bar, at once, manual |
| Shift+Q | Manual only: make every staged change happen now (see below) |
| S | Solo the selected pattern: it is unmuted and every other pattern is muted |
| Shift+S | Solo the selected Instrument: it is unmuted and every other Instrument is muted |
| A | Unmute everything: all patterns and all Instruments |
| U | Undo the last operation. Press it again to redo it. |
| Shift+U | Revert: return every mute to the state of the last save or load |
| Esc | Cancel the waiting changes of the selected pattern and the selected Instrument |
| Enter | Open the selected pattern in the PATTERNS view |

A mute releases the notes that are sounding, so nothing is left hanging. Ctrl+S saves which
patterns and Instruments are muted at that moment; a change that is still waiting is not saved.

**Solo, Unmute all, Revert and Undo.** S, Shift+S, A and Shift+U are shortcuts to a mute state,
not modes. S asks for "only this pattern sounds"; afterwards M and Shift+M change one pattern or
Instrument at a time, as always, and nothing else changes with them. To leave a solo, press U (back to
what you had), Shift+U (back to the last save) or A (everything on). All the changes of one
press happen at the same boundary, so a solo is heard at once and never one pattern after the
other. A key that would change nothing does nothing. The confirmation `sol`, `all`, `rev` or `und`
is shown for 1.5 seconds.

U remembers one step: the last operation, whether it was M, Shift+M, S, A or Shift+U. Pressing U
twice takes it back and then does it again. U also works on a change that is still waiting,
and then simply cancels it. The step is forgotten at power-up and after a load.

The dim amber pixel in the bottom right corner is lit while the mutes differ from the last save
or load, which is what Shift+U would undo. It is not shown when all 16 Instrument slots are in
use, because the corner pixel then belongs to Instrument 16.

**Manual.** With Q on `man`, nothing happens at a boundary. M, Shift+M, S, A, U and Shift+U
only prepare the change: the first pixels blink as for any waiting change, but the sound stays
as it is. You can build the next state ahead of time, and cancel parts of it with M again, Esc or
U. **Shift+Q** then applies everything together on the next tick (or at once while stopped).
Changes you prepared stay prepared when you switch Q to another setting or stop and start
playback, until you press Shift+Q. Prepared changes are not saved.

![PERFORMANCE screen under Manual: a solo prepared, applied after Shift+Q, and the Q setting](img/performance-manual.svg)

Pattern 1 is soloed under Manual. First picture: the other four rows blink red, because their
mutes are prepared, and the sound is unchanged. Second picture: after Shift+Q only pattern 1 is
heard, and the amber pixel in the corner shows that the mutes differ from the last save. Third:
Q shows the setting `man`.

## 7. INSTRUMENTS view (F3), label `cNN`

The label shows the MIDI channel of the selected Instrument,
for example `c01` for channel 1 (red while the Instrument is muted). Below it is the same 5-by-3
grid of patterns as in the PATTERNS view (pattern 1 top-left, reading order), and the bottom row
is the **Instrument strip**: one pixel per Instrument slot (dark = free, dim blue = Instrument,
dim red = muted Instrument, white = the selected one).

A pattern square says how that pattern relates to the selected Instrument:

| Square | Meaning |
|---|---|
| Green | Assigned and active: it sounds on this channel. |
| Blue | Assigned, but the pattern itself is stopped. |
| Faint grey | Not in this Instrument. |
| (dark) | No such pattern. |

The cursor is the white top-left pixel of a square, like the selection pixel in the PATTERNS
view; the other three pixels keep showing the pattern's state. A muted Instrument is drawn at
half brightness.

![INSTRUMENTS view: Instrument 1, Instrument 2, Instrument 2 muted, a refused action](img/instruments.svg)

Five patterns and two Instruments. Instrument 1 (channel 1) plays patterns 1 to 3, of which
pattern 3 is stopped (blue); pattern 4 is not assigned (grey, with the cursor on it). Instrument 2
(channel 2) plays patterns 1 and 5, so pattern 1 sounds on both channels. Third picture:
Instrument 2 muted. Fourth picture: the strip turns red when an action is refused (for example
Ctrl+N when all 16 Instruments are in use); it clears at your next key.

| Key | Action |
|---|---|
| Arrow keys | Move the cursor over the existing patterns. Up/Down only move to a row that has patterns; below a short last row the cursor lands on its last pattern. |
| Ctrl+Left / Ctrl+Right | Select the previous / next Instrument |
| Enter | Add the pattern under the cursor to the Instrument, or remove it |
| M | Mute or unmute the Instrument |
| Shift+Left / Shift+Right | Change the Instrument's MIDI channel (channels used by another Instrument are skipped; no wrap-around) |
| Ctrl+N | New Instrument on the lowest free channel (16 at most) |
| Delete | Delete the selected Instrument (not the last one). Its patterns stay and are silent if no other Instrument plays them. |

**When a note sounds.** A pattern sounds on an Instrument's channel when it is assigned to the
Instrument (Enter) and the Instrument is not muted (M). The pattern must also be active, which it
is from the moment it is created; M on the PERFORMANCE screen mutes and unmutes it (section 6).
To take one pattern out of only one part for a while, press Enter to unassign it and Enter again
to bring it back. To silence
the whole part, mute the Instrument: unmuting brings back exactly the patterns that are assigned.

**What a shared pattern does.** A pattern plays one note per step, and every Instrument that
plays it sends that same note, with the same velocity and length, on its own channel. The pattern
has one position, not one per Instrument, and a pattern with random elements draws the same
random numbers whether it plays on one channel, several or none, so a seeded pattern repeats
exactly in all cases. Assigning a pattern again resumes it where it is, in step with the rest.

**Changing things while playing.** Muting, removing a pattern from an Instrument, changing a channel and deleting an Instrument all release the sounding notes of the
affected channel at once (the Note Off goes to the channel the note was started on), so nothing
is left hanging.

Many Instruments sharing busy patterns can need more than the MIDI cable carries; section 16
explains the load pixel and the limits.

## 8. PATTERNS view (F4), label `PTN`

The overview of all patterns. Each pattern is a small square in a grid of 5 columns by 3 rows
(pattern 1 top-left, reading order).

- **Red square:** a pattern that belongs to the Instrument selected in the INSTRUMENTS view. A
  pattern that does not belong to it shows only its top-left pixel. A **magenta pixel** in the
  top-right corner marks a pattern that belongs to no Instrument at all: it is silent.
- **Yellow line:** the empty "add" slot after the last pattern.
- **White pixel:** the selection. Its corner inside the selected square says which stream you
  will open: top-left = GATE, top-right = PITCH, bottom-left = VELOCITY.
- **Bottom three rows:** which sets the selected pattern uses. Row 13 is the gate library, row 14
  the pitch library and row 15 the velocity library, set 0 at the left. Dim green = the set
  exists, white = the set this pattern uses.

![PATTERNS view with three patterns, pattern 2 selected](img/patterns.svg)

Here pattern 2 is selected. The white pixel moves inside its square to show the stream: top-left
GATE, top-right PITCH, bottom-left VELOCITY. In row 13 (gate library) set 1 exists but pattern 2
uses set 0 (white); the pitch and velocity libraries each hold only set 0.

![Add slot selected](img/patterns-add.svg)

With the add slot selected, the white pixel sits in the slot's lower-right corner and Enter adds
a pattern.

![The same setup with Instrument 1 and Instrument 2 selected](img/patterns-instruments.svg)

Six patterns: with Instrument 1 selected (left), patterns 1 to 4 are full squares and pattern 5
shows only its top-left pixel. With Instrument 2 selected (right) only patterns 1 and 5 are full
squares. Pattern 6 belongs to no Instrument, so it has the magenta pixel in both pictures.

| Key | Action |
|---|---|
| Ctrl+Left / Ctrl+Right | Select the previous / next pattern |
| Ctrl+Up / Ctrl+Down | Select the pattern one row up / down |
| Up / Down / Left / Right | Choose the stream: from GATE, Right = PITCH and Down = VELOCITY; Left (from PITCH) or Up (from VELOCITY) returns to GATE |
| Shift+Left / Shift+Right | Switch the selected stream of this pattern to the previous / next existing set (wraps around). You hear the change at once; the pattern keeps its place in the bar. |
| Enter | Open the editor on the set this pattern uses for the selected stream. On the add slot: add a new pattern. |
| Tab (or F4) | Switch between this grid page and the settings page of the selected pattern |
| Delete | Delete the selected pattern. Its sets stay in the libraries. |

A **new pattern** joins the Instrument selected in the INSTRUMENTS view and starts on the
lowest-numbered existing set of each kind, so at first it shares those sets with other patterns.
To give it its own material, see "Giving a pattern its own set" in section 14. It starts with
neutral Pattern settings (forwards, no scale, probability 100, no humanization, no seed).

### Pattern settings page (Tab)

Tab, or F4 while the PATTERNS view is shown, switches between the grid page and the settings
page of the selected pattern. Pressing F4 from another view opens the PATTERNS view on the page
you saw last. Tab on the add slot does nothing. The settings page shows one field at a time, in
the same layout as the editors (section 4): the label in yellow, the value in green. Rows 11, 13
and 15 hold one pixel per pattern, laid out like the grid (5 per row, every third column, every
second row); the pattern being edited is white, the others red (active) or blue (stopped). The settings page never changes which pattern is selected; use
Ctrl+Left / Ctrl+Right (which drop an uncommitted change) to go to another pattern.

![Pattern settings: GOrd, POrd, VOrd, Scl](img/pattern-settings-1.svg)

![Pattern settings: Root, Qnt, Prb, Hum](img/pattern-settings-2.svg)

![Pattern settings: Seed, Cpl, uncommitted change](img/pattern-settings-3.svg)

The examples show pattern 2 with gate order pendulum, pitch order random, velocity order
backwards, a C# major scale, probability 70, humanize 15, seed 7 (and off) and locked coupling.
The last picture shows the red pixel at the top right that marks an uncommitted change.

| Key | Action |
|---|---|
| Left / Right | Previous / next field |
| Up / Down | Change the value by one. Shift: by 10 for `Prb` and `Hum`, by 16 for `Seed`. |
| Enter | Commit: the draft becomes the pattern's settings (and is saved by the next Ctrl+S) |
| Esc | Undo an uncommitted change and restore the committed settings at once. With nothing to undo, return to the grid page. |
| Tab / F4 | Back to the grid page. An uncommitted change is undone. |

| Label | Values | Meaning |
|---|---|---|
| `GOrd` | `Fwd`, `Bwd`, `Pnd` | Playing order of the gate set: forwards, backwards, pendulum (forwards, then back) |
| `POrd` | `Fwd`, `Bwd`, `Pnd`, `Rnd` | Playing order of the pitch set; `Rnd` can pick the same pitch twice in a row |
| `VOrd` | `Fwd`, `Bwd`, `Pnd`, `Rnd` | Playing order of the velocity set |
| `Scl` | `cro`, `maj`, `min` | **Scale constraint**: chromatic (off), major, natural minor |
| `Root` | C ... B | Root of the scale (sharp dot for C#, D#, F#, G#, A#); wraps around |
| `Qnt` | `nea`, `dwn`, `up`, `skp` | What happens to a pitch outside the scale: snap to the nearest scale note, snap down, snap up, or skip the step (silent) |
| `Prb` | 0-100 | **Step probability** for the whole pattern, in percent. 100 = every hit plays; 50 = each hit has an even chance; 0 = silent. A step's own probability in the gate editor overrides it for that step. |
| `Hum` | 0-64 | **Humanization**: each note's velocity varies randomly by up to this amount either way. Results stay between 1 and 127. 0 = off. |
| `Seed` | `off`, 0, 1, 2 ... | **Deterministic seed** (see below). Up from `off` gives 0; below 0 goes back to `off`. Numbers above 255 are shown modulo 256. |
| `Cpl` | `Ind`, `Lck` | **Coupling**: `Ind` = velocities run on their own; `Lck` = each pitch position always gets the same velocity |

**Draft and commit.** Like in the set editors, a change is **heard immediately** but is only a
draft until you press Enter. Esc puts the committed settings back at once, and leaving the page
undoes the draft. Ctrl+S saves the committed settings only. This makes the page usable as a
performance control: switch a pattern to `Bwd` or `Pnd`, listen, then press Esc to go back or
Enter to keep it. A change of the gate order never cuts a sounding note.

**Playing orders.** The order only changes which entry of a set is used next. The set itself is
not changed, so two patterns can play the same pitch set in different orders at the same time.
Each pattern keeps its own position in each set.

**Seed.** Everything random in a pattern (step probability, humanization and `Rnd` playing order)
comes from that pattern's random generator.

- With `Seed off`, the pattern is different every time you press Play.
- With a seed number, the pattern plays **the same "random" performance every time**: after Stop
  and Play, after saving, and after a power cycle. Different numbers give different performances.
  Changing the seed while playing restarts the sequence from that seed.
- Each pattern has its own seed, also when patterns share sets.

**Scale constraint.** It changes what is **played**, never what is **stored**: the pitch set stays
as you entered it, and turning the scale back to `cro` restores the sound exactly. Patterns that
share a pitch set can use different scales.

**Coupling** matters when the pitch and velocity sets have different lengths. With 4 pitches and
3 velocities, `Ind` lets the accents drift across the melody (a 12-step cycle), while `Lck` ties
velocity to the pitch position so the first pitch is always accented the same way.

## 9. SETTINGS view (F1), label `bPM`

Up/Down changes the tempo by 1 BPM, Shift+Up/Down by 10. Range 40–255. The change applies
immediately and is included in the next save.

![SETTINGS view at 120 BPM](img/settings.svg)

## 10. How the editors work

The GATE, PITCH and VELOCITY editors always edit **a set**, not a pattern. You open an editor
from PATTERNS with Enter on the selected stream, or from any view with **F5** (gate), **F6**
(pitch) or **F7** (velocity); it opens on the set the selected pattern uses.

Every editor works the same way:

- **Left / Right** moves between fields. The label tells you where you are.
- **Up / Down** changes the value. Hold **Shift** for big steps (×10 for numbers, an octave for
  pitches).
- Changes are **heard immediately** while you edit, so you can tune by ear.
- **Enter** commits: the change becomes part of the set, for every pattern that uses it (and is
  included in the next save).
- **Esc** undoes everything since the last Enter. Press Esc again (with nothing to undo) to go
  back to PATTERNS. Leaving an editor any other way (for example a function key) also undoes
  uncommitted changes.

**Set rows** (the two bottom rows of every editor):

| Row | Meaning |
|---|---|
| 15 | **Set map**: one pixel per set of this kind, set 0 at the left, set 15 at the right. Dim green = the set exists, white = the set you are editing, dark = free. |
| 14 | **Users**: one red pixel per pattern that uses the set you are editing, pattern 1 at the left. Two or more red pixels mean the set is shared, and your edit changes all of those patterns. No red pixel means no pattern uses it. |

![Set rows with a shared set](img/set-rows.svg)

In this example gate set 0 is used by patterns 1 and 2 (two red pixels), and three gate sets
exist (set 0 is white). How to create, copy and switch sets is described in section 14.

Each Pattern setting has a "neutral" value that switches the feature off (orders `Fwd`,
probability 100, scale `cro`, humanize 0, seed `off`, coupling `Ind`). A pattern with every
setting neutral plays exactly like a plain step sequence. The sets do not carry any of these
settings; they are on the pattern's settings page (section 8).

## 11. GATE editor (F5, the rhythm)

Opens on `Alg`. Fields from left to right:

| Label | Value | Meaning |
|---|---|---|
| `Alg` | `euc` | Rhythm generator. Euclidean is the only one in this version. |
| `StP` | 1–64 | Steps in the pattern |
| `PLS` | 0–steps | Pulses: how many steps are hits. They are spread as evenly as possible (Euclidean). |
| `rot` | 0–steps-1 | Rotation: shifts the hits around the pattern |
| `nLn` | 32, 16, 8, 4, 2, 1 | Step length as a note value: 16 = sixteenth notes, 4 = quarter notes |
| `LEn` | 0–100 | Gate length, percent of a step that the note is held |
| `s0`, `s1`, ... | grid | **Per-step grid**, one field per step (up to 16) |

![GATE fields Alg, StP, PLS, rot](img/gate-fields-1.svg)

![GATE fields nLn, LEn](img/gate-fields-2.svg)

**The per-step grid.** Moving right from `LEn` enters the grid at step `s0`. Left/Right walks the
steps; Left from `s0` goes back to `LEn`.

- **Enter** toggles the selected step's gate on or off (pixel (13,0) green = on). Because Enter
  toggles on the grid, move Left onto `LEn` (or any other field) and press Enter there to commit.
- **Up / Down** sets this step's own probability: `inh`, 0, 10, 20 ... 100. `inh` (inherit) means
  "use the pattern's probability" (`Prb` on the pattern's settings page). Any number overrides it
  for this step only. Example: pattern probability 50
  with step 0 at 100 gives a solid downbeat and a sparse rest of the bar.

Changing `StP`, `PLS` or `rot` regenerates the gate pattern, but keeps every per-step probability
you set.

The per-step grid for three steps (the green pixel at top right is the gate indicator, dark red =
gate off):

![GATE per-step grid](img/gate-grid.svg)

## 12. PITCH editor (F6)

Opens on `Cnt`, the number of pitches. The pitches are to the right of it.

| Label | Value | Meaning |
|---|---|---|
| `Cnt` | 1–16 | How many pitches are in the set |
| `p0`, `p1`, ... | note | The pitches. Up/Down = semitone, Shift = octave. |

![PITCH fields Cnt, p0, p1](img/pitch-fields.svg)

The examples show the count, then plain pitches C4 and F#4 (sharp dot at the top right).

The playing order, the scale and the quantize mode are Pattern settings (section 8), not part of
the set. When you open the editor with **Enter** from the PATTERNS view and that pattern has a
scale, the pixel at (14,0) shows whether the pitch you are looking at is in the scale (green) or
will be changed (red). The cue is hidden when the editor was opened with a function key, because
then no pattern is the context, and it is hidden with the chromatic scale.

## 13. VELOCITY editor (F7)

Opens on `Cnt`, the number of velocities. The velocities are to the right of it.

| Label | Value | Meaning |
|---|---|---|
| `Cnt` | 1–16 | How many velocities are in the set |
| `v0`, `v1`, ... | 0–127 | The velocities |

![VELOCITY fields Cnt, v0](img/velocity-fields.svg)

The playing order, humanization, seed and coupling are Pattern settings (section 8).

## 14. Sets and sharing

There are three libraries: 16 gate sets, 16 pitch sets and 16 velocity sets, numbered 0 to 15.
The set rows at the bottom of each editor (section 10) show which set you are editing and which
patterns use it.

These keys work in all three editors:

| Key | Action |
|---|---|
| Ctrl+Left / Ctrl+Right | Edit the previous / next existing set of this kind (wraps around) |
| Ctrl+N | Create a new set with default content and edit it |
| Ctrl+D | Copy the set you are editing into a new set and edit the copy |
| Ctrl+Delete | Delete the set you are editing |
| Ctrl+G | Go to a pattern that uses this set |

Switching sets, Ctrl+N and Ctrl+D undo an uncommitted change first, just like leaving the editor.
Ctrl+D copies the last committed version. Creating, copying and deleting a set never changes
which sets the patterns use.

**Refused actions.** The value area shows a short word instead. It disappears at your next key
press.

| Word | Meaning |
|---|---|
| `ful` | The library already holds 16 sets. Delete an unused one first. |
| `use` | The set cannot be deleted because a pattern uses it. Switch those patterns to another set first. Every library keeps at least one set, because there is always at least one pattern using it. |
| `unu` | Ctrl+G: no pattern uses this set. |

![Refusal words and the go-to picker](img/notices.svg)

The last picture is the Ctrl+G picker (`gto`) with patterns 1 and 2 as candidates (pattern 1 dim
purple, the highlighted pattern 2 white); the number shows the highlighted pattern.

**Editing a shared set.** Two or more red pixels in row 14 mean the set is shared, so every change
you make is heard on all of those patterns at once. The patterns still run independently: each
one keeps its own position in the set and, in `Rnd` order, its own random sequence. The playing
order, the scale and the other Pattern settings are not shared: each pattern plays the shared
set with its own settings, for example one pattern forwards and another one backwards.

**Go to a pattern (Ctrl+G).** If exactly one pattern uses the set, GenSeq jumps straight to it in
the PATTERNS view. If several do, a picker opens: the label reads `gto`, the number is the
pattern (pattern 1 = `001`), and row 14 shows every pattern that uses the set, the highlighted
one in white. Left/Right (or Up/Down) moves between them, Enter goes to the highlighted pattern,
Esc closes the picker and leaves your editing untouched. Going to a pattern undoes an uncommitted
change, like leaving the editor.

**Giving a pattern its own set.**

1. In PATTERNS, select the pattern and the stream, then press Enter (or F5/F6/F7) to open its
   set.
2. Press **Ctrl+D**. The editor now shows a copy (a new white pixel in row 15) that no pattern
   uses yet.
3. Edit the copy and press Enter to commit it.
4. Press Esc to return to PATTERNS and use **Shift+Right** (or Shift+Left) until row 13, 14 or 15
   shows the copy in white for this pattern.

**Example: one melody, three rhythms.** Add three patterns. They start on the same sets. Give
patterns 2 and 3 their own gate sets as above and make the three rhythms different. Leave all
three on the same pitch set: every melody edit is now heard in all three rhythms.

## 15. Saving and loading

- **Ctrl+S** stores the complete setup: the Instruments (channel, mute, which patterns), the
  patterns, all sets (also the ones no pattern uses), which sets each pattern
  uses, the Pattern settings and the tempo. Patterns that shared a set before saving still
  share it after loading. Only committed values are saved, so press Enter in an open editor
  first.
- Saving does not interrupt playback.
- At power-up GenSeq loads the last save automatically. If nothing was saved it starts with
  defaults silently. If a save exists but cannot be read, the yellow banner appears and defaults
  are used.
- A saved setup that is inconsistent (for example two Instruments on one channel) is treated like
  an unreadable save: the yellow banner appears and defaults are used.

**Saves from earlier firmware** load normally and sound exactly as before:

- From before the Pattern settings (format v4 and older): the orders, scale, root, quantize,
  probability, humanization, seed and coupling were stored in the sets. Each pattern takes the
  values of the sets it uses: the orders, scale, root and quantize come from its pitch and
  velocity sets, the probability from its gate set, and the humanization, seed and coupling from
  its velocity set. The gate order is `Fwd`. Patterns that shared a set before now have their own
  copy of those settings, so you can change them separately.
- From before shared sets: every pattern gets its own gate, pitch and velocity set, numbered like
  the pattern (pattern 1 uses set 0 of each kind, pattern 2 set 1, and so on).
- From before Instruments: these saves stored a MIDI channel per pattern, so GenSeq creates one
  Instrument per channel in use (lowest channel first) and puts the patterns that used it into it,
  with nothing muted.
- Saves from the first Instruments firmware could switch a pattern off inside one Instrument
  (key E, since removed). Such a pattern loads as not assigned to that Instrument, so it stays
  silent there as before.

The next Ctrl+S writes the current format, which older firmware cannot read (it starts with
defaults). Keep the old firmware file if you might go back.

## 16. MIDI output load

The DIN MIDI cable carries about 3,100 bytes a second, about 1,000 three-byte messages. Every
note on N channels sends N Note On and N Note Off messages, so a pattern shared by many
Instruments uses N times the bandwidth, and those notes are all due at the same moment. GenSeq
buffers them and sends them one after the other, so a burst comes out as a short smear (a few
milliseconds per note) instead of breaking the rhythm. MIDI Clock bytes are sent ahead of the
buffered notes, so a synced device stays in time.

The load pixel at the right end of row 4 (section 4) shows the load in every view:

| Pixel | Meaning |
|---|---|
| off | Normal. |
| amber | In the last 2 seconds a note waited 10 ms or more on the cable: big chords or many shared patterns are smearing. |
| red | Overload: a note would have left the cable 250 ms or more late. GenSeq stopped, released every note and sent MIDI Stop. |

Shorter surges only smear the timing and show amber. After a red pixel, reduce the load (mute an
Instrument, unassign patterns) and press **Space** to play again; the pixel goes off.

Measured with 6 patterns that each play every sixteenth note at 140 BPM, all in every Instrument:
10 Instruments play for 30 seconds without stopping (amber from 2 Instruments on, notes at most
about 90 ms late), 12 Instruments stop after about half a minute, 16 within a few seconds.
Lighter or less uniform patterns leave room for more.

## 17. Not in this version

- Names for Instruments. Instruments are known by their MIDI channel.
- Two Instruments on one MIDI channel. To play two parts on one channel, put both patterns into
  one Instrument.
- Rhythm generators other than Euclidean.
- Names for sets. Sets are known by their number (0–15) in the set rows.

## Regenerating the screenshots

The pictures in `docs/user/img/` are generated from the firmware's view code by
`tools/manual_screens/build.sh`. Re-run it after changing a view.
