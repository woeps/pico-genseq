# Requirements Document

## Introduction

This feature adds persistent storage of the sequencer's musical configuration to the
pico-genseq firmware. Today all state lives only in RAM: the `sequencer::Sequencer` on core1
owns the collection of `common::Pattern` objects (each holding a `PitchSet`, `VelocitySet`,
`GateSet`, a MIDI channel, and an active flag) along with sequencer-level settings (BPM,
playing state, MIDI clock enable). The `ui::UIController` on core0 owns UI state. When the
RP2040 loses power or is reset, all of this is lost and the device returns to hardcoded
defaults.

This feature introduces a global `Ctrl + S` key combination that, from any active view,
triggers a save of the current musical configuration to a reserved region of the RP2040
on-chip flash. On boot, the firmware loads any previously saved configuration and restores it;
if no valid saved configuration exists (first boot, or corrupted data), the firmware falls
back to its existing defaults. Because the authoritative pattern and sequencer state lives on
core1 while the save trigger arrives on core0, the feature defines a cross-core snapshot
protocol so that a consistent, non-torn view of state is captured for serialization. The
feature also provides user feedback on save success or failure and protects program flash from
corruption during writes.

This feature covers the trigger, serialization format, flash storage, boot-time load,
error/corruption/first-boot handling, user feedback, and cross-core coordination. It does not
change the musical behavior of the sequencer, add new editable settings, or introduce any
external (off-chip) storage.

## Glossary

- **Sequencer**: The existing `sequencer::Sequencer` class running on core1 that owns the
  authoritative `std::vector<common::Pattern>`, BPM, playing state, and MIDI clock enable flag.
- **UIController**: The existing `ui::UIController` class running on core0 that receives
  keyboard input as `ui::events::Event` values and dispatches them to the active view.
- **Pattern**: A `common::Pattern`, comprising a PitchSet, a VelocitySet, a GateSet, a MIDI
  channel, and an active flag.
- **PitchSet**: A `common::PitchSet` — an ordered list of pitch bytes plus a PlayingOrder.
- **VelocitySet**: A `common::VelocitySet` — an ordered list of velocity bytes plus a PlayingOrder.
- **GateSet**: A `common::GateSet` — an ordered list of boolean gate values.
- **PlayingOrder**: The `common::PlayingOrder` enum (FORWARDS, BACKWARDS, PENDULUM, RANDOM)
  applied to pitch and velocity traversal.
- **Persistable_State**: The complete set of data that is serialized and persisted, consisting
  of every Pattern (each Pattern's PitchSet pitches and order, VelocitySet velocities and
  order, GateSet gates, MIDI channel, and active flag) together with the sequencer-level BPM
  and MIDI clock enable flag.
- **Save_Combo**: The `Ctrl + S` key combination, expressed in this firmware as
  `combo(KeyId::S, mod::CTRL)`, that triggers a save.
- **Persistence_Manager**: The new component responsible for serializing Persistable_State,
  writing it to the Storage_Region, reading it back on boot, validating it, and reporting
  success or failure.
- **Storage_Region**: A fixed, reserved region of RP2040 on-chip flash, located after the
  program image, used exclusively to hold the serialized Persistable_State.
- **Flash_Sector**: The RP2040 flash erase unit of 4096 bytes; flash must be erased a full
  sector at a time before new data is programmed.
- **Save_Record**: The complete serialized byte layout written to the Storage_Region,
  comprising a header (magic identifier, format version, payload length, and integrity check
  value) followed by the serialized Persistable_State payload.
- **Integrity_Check_Value**: A checksum or CRC computed over the Save_Record payload and stored
  in the Save_Record header, used on boot to detect corruption.
- **Snapshot**: A single, internally consistent copy of the Persistable_State captured at one
  instant such that no field reflects a partial mid-update value (a non-torn read).
- **Save_Operation**: The end-to-end sequence triggered by the Save_Combo: capture Snapshot,
  serialize into a Save_Record, erase the target Flash_Sector(s), program the Save_Record, and
  report the outcome.
- **Default_Configuration**: The firmware's built-in initial configuration used when no valid
  Save_Record is available.

## Requirements

### Requirement 1: Global save trigger

**User Story:** As a musician, I want to press Ctrl+S from anywhere in the interface, so that I
can save my current configuration without navigating to a specific screen.

#### Acceptance Criteria

1. WHEN the UIController receives a KEY_PRESSED event whose key identifier is `S` and whose folded modifier bitmask has the CTRL bit set, THE UIController SHALL initiate a Save_Operation that persists the current configuration and completes within 2000 milliseconds.
2. WHILE any view is the active view, THE UIController SHALL treat the Save_Combo as a global action and SHALL initiate the Save_Operation without routing the Save_Combo to the active view for view-specific handling.
3. WHEN the UIController receives a KEY_PRESSED event whose key identifier is `S` and whose folded modifier bitmask does not have the CTRL bit set, THE UIController SHALL NOT initiate a Save_Operation and SHALL route the event to the active view.
4. WHILE a Save_Operation initiated by a prior Save_Combo is still in progress, THE UIController SHALL ignore any additional Save_Combo events until the in-progress Save_Operation reports an outcome or the 2000 millisecond completion limit is reached, whichever occurs first.
5. WHEN a Save_Operation completes successfully within the 2000 millisecond limit, THE UIController SHALL present a user-visible success indication and SHALL retain the persisted configuration.
6. IF a Save_Operation fails to persist the configuration or does not complete within the 2000 millisecond limit, THEN THE UIController SHALL present a user-visible error indication identifying the save failure, SHALL leave the previously stored configuration unchanged, and SHALL return to a state that accepts a subsequent Save_Combo.

### Requirement 2: Capture a consistent cross-core snapshot

**User Story:** As a musician, I want the saved data to reflect a coherent moment of my
configuration, so that a save never records a half-updated pattern.

#### Acceptance Criteria

1. WHEN a Save_Operation is initiated, THE Persistence_Manager SHALL obtain a Snapshot of the Persistable_State that is owned by the Sequencer on core1.
2. WHEN the Snapshot is captured, THE Persistence_Manager SHALL ensure the Snapshot contains a single internally consistent value for every field of the Persistable_State captured as of one instant, such that no field reflects a partial mid-update value.
3. WHEN the Snapshot is captured, THE Persistence_Manager SHALL include in the Snapshot every Pattern's PitchSet pitches and PlayingOrder, VelocitySet velocities and PlayingOrder, GateSet gates, MIDI channel, and active flag, together with the sequencer-level BPM and MIDI clock enable flag.
4. WHILE the Snapshot of Sequencer-owned state is being captured, THE Sequencer SHALL continue producing MIDI clock and note output such that no MIDI tick interval deviates by more than 1 millisecond from its nominal period.
5. IF the Snapshot cannot be captured within 500 milliseconds after a Save_Operation is initiated, THEN THE Persistence_Manager SHALL abort the Save_Operation, SHALL leave the Storage_Region unchanged, and SHALL report a save failure outcome.

### Requirement 3: Serialize the persistable state into a save record

**User Story:** As a firmware developer, I want the configuration encoded in a versioned,
self-describing record, so that it can be validated and evolved safely.

#### Acceptance Criteria

1. WHEN the Persistence_Manager serializes a Snapshot, THE Persistence_Manager SHALL produce a Save_Record beginning with a fixed-size header, followed by the serialized Persistable_State payload, where the header contains, in order: a fixed magic identifier of at least 2 bytes, a format version number occupying a fixed unsigned integer field of at least 1 byte, the payload length in bytes stored in a fixed unsigned integer field wide enough to represent the maximum Storage_Region capacity, and an Integrity_Check_Value of fixed byte width.
2. WHEN the Persistence_Manager serializes a Snapshot, THE Persistence_Manager SHALL encode the count of Patterns as an unsigned integer in the range 0 to the maximum supported Pattern count, and for each Pattern SHALL encode the element count and contents of the PitchSet, VelocitySet, and GateSet, each count stored as an unsigned integer in the range 0 to the maximum supported set length, such that the exact number of elements in each set is recoverable on load.
3. WHEN the Persistence_Manager serializes a Snapshot, THE Persistence_Manager SHALL compute the Integrity_Check_Value over the serialized payload and store that value in the Save_Record header.
4. FOR ALL valid Snapshots, serializing a Snapshot into a Save_Record and then deserializing that Save_Record SHALL produce a Persistable_State in which the Pattern count and, for every Pattern, the PitchSet contents, VelocitySet contents, GateSet contents, MIDI channel value, and active state are each bitwise identical to the corresponding values in the original Snapshot (round-trip property).
5. IF the serialized Save_Record would exceed the byte capacity of the Storage_Region, THEN THE Persistence_Manager SHALL abort the Save_Operation, SHALL leave the Storage_Region unchanged, and SHALL report a save failure outcome.
6. IF, during deserialization of a Save_Record, the recomputed Integrity_Check_Value over the payload does not match the Integrity_Check_Value stored in the header, THEN THE Persistence_Manager SHALL reject the Save_Record, SHALL NOT modify the in-memory Persistable_State, and SHALL report a load failure outcome indicating an integrity check failure.
7. IF, during deserialization of a Save_Record, the header magic identifier does not match the fixed expected value or the format version number is not a supported version, THEN THE Persistence_Manager SHALL reject the Save_Record, SHALL NOT modify the in-memory Persistable_State, and SHALL report a load failure outcome indicating an unrecognized or unsupported record.

### Requirement 4: Write the save record to flash

**User Story:** As a musician, I want my saved configuration written to on-chip flash, so that
it survives power loss and reboots.

#### Acceptance Criteria

1. WHEN the Persistence_Manager writes a Save_Record, THE Persistence_Manager SHALL write it only within the reserved Storage_Region and SHALL NOT write to any flash address outside the Storage_Region, including any address occupied by the program image.
2. IF a Save_Record's byte size exceeds the capacity of the reserved Storage_Region, THEN THE Persistence_Manager SHALL abort the write without erasing or programming any Flash_Sector and SHALL report a save failure outcome indicating insufficient storage capacity.
3. WHEN the Persistence_Manager writes a Save_Record, THE Persistence_Manager SHALL erase the target Flash_Sector or Flash_Sectors before programming the Save_Record bytes.
4. WHILE a Flash_Sector erase or program operation is in progress, THE Persistence_Manager SHALL prevent both cores from executing code from flash for the full duration of the operation, so that the erase or program does not fault a core fetching instructions from flash.
5. WHEN a Flash_Sector erase or program operation completes, THE Persistence_Manager SHALL restore both cores to normal execution from flash.
6. WHEN the Save_Record bytes have been programmed, THE Persistence_Manager SHALL read back the programmed region and verify it matches the intended Save_Record bytes exactly before reporting the outcome.
7. WHEN a Save_Record has been programmed and read-back verification confirms an exact match, THE Persistence_Manager SHALL report a save success outcome observable to the caller.
8. IF a flash erase or program operation reports a failure, or IF read-back verification does not match the intended Save_Record bytes, THEN THE Persistence_Manager SHALL report a save failure outcome observable to the caller.

### Requirement 5: Load persisted state on boot

**User Story:** As a musician, I want my saved configuration restored automatically when I turn
the device on, so that I resume exactly where I left off.

#### Acceptance Criteria

1. WHEN the firmware boots, THE Persistence_Manager SHALL read the Save_Record from the Storage_Region before the Sequencer begins producing MIDI output.
2. WHEN a Save_Record is read on boot, THE Persistence_Manager SHALL validate the header magic identifier, the format version, and the Integrity_Check_Value computed over the payload.
3. WHEN a read Save_Record passes validation, THE Persistence_Manager SHALL deserialize the Persistable_State and SHALL restore every Pattern (including each PitchSet's pitches and PlayingOrder, each VelocitySet's velocities and PlayingOrder, each GateSet's gates, MIDI channel, and active flag) together with the sequencer-level BPM and MIDI clock enable flag into the Sequencer's state.
4. WHEN the Persistence_Manager restores a validated Persistable_State on boot, THE restored configuration SHALL equal in every field the Persistable_State that produced the most recently saved Save_Record.
5. WHEN the firmware saves a configuration and the device is subsequently power-cycled without any further save, THE Persistence_Manager SHALL restore on the next boot a configuration equal in every field to the configuration that was saved.
6. IF, on boot, the Storage_Region contains no Save_Record because it has never been written, THEN THE Persistence_Manager SHALL initialize the Sequencer with the firmware's existing default configuration.
7. IF, on boot, the read Save_Record fails validation of its magic identifier, format version, or Integrity_Check_Value, THEN THE Persistence_Manager SHALL discard the read Save_Record and SHALL initialize the Sequencer with the firmware's existing default configuration.

### Requirement 6: First-boot and corruption fallback

**User Story:** As a musician, I want the device to start with sensible defaults when there is
no valid saved configuration, so that a fresh device or a corrupted save never leaves the
device unusable.

#### Acceptance Criteria

1. IF the Storage_Region contains no valid Save_Record on boot because the header magic identifier does not match, THEN THE Persistence_Manager SHALL initialize the Sequencer such that its active parameters equal the firmware's default configuration set.
2. IF the Integrity_Check_Value computed over the read payload does not match the value stored in the Save_Record header, THEN THE Persistence_Manager SHALL discard the read Save_Record and SHALL initialize the Sequencer such that its active parameters equal the firmware's default configuration set.
3. IF the Save_Record header reports a format version that the running firmware does not support, THEN THE Persistence_Manager SHALL discard the read Save_Record and SHALL initialize the Sequencer such that its active parameters equal the firmware's default configuration set.
4. IF the Save_Record read from the Storage_Region is shorter than the fixed header size or shorter than the payload length declared in its header, THEN THE Persistence_Manager SHALL discard the read Save_Record and SHALL initialize the Sequencer such that its active parameters equal the firmware's default configuration set.
5. WHEN the Persistence_Manager initializes the Sequencer with the default configuration because no valid Save_Record was found, THE Persistence_Manager SHALL leave the existing Storage_Region contents unchanged until the next successful Save_Operation.
6. WHEN the firmware boots on a device whose Storage_Region has never been written, THE Persistence_Manager SHALL complete boot with the default configuration within the firmware's normal boot time and SHALL NOT write to the Storage_Region as a result of the absent Save_Record.
7. WHEN the Persistence_Manager falls back to the default configuration on boot for any reason, THE UIController SHALL present to the user an indication that the saved configuration was not loaded.

### Requirement 7: User feedback on save outcome

**User Story:** As a musician, I want clear feedback when I save, so that I know whether my
configuration was stored.

#### Acceptance Criteria

1. WHEN a Save_Operation reports a save success outcome, THE UIController SHALL present a save-success indication to the user within 200 milliseconds of receiving the outcome.
2. IF a Save_Operation reports a save failure outcome, THEN THE UIController SHALL present a save-failure indication to the user within 200 milliseconds of receiving the outcome, and the save-failure indication SHALL differ in displayed content from the save-success indication.
3. WHEN the UIController presents a save-success or save-failure indication, THE UIController SHALL keep that indication visible for at least 1 second and SHALL remove it and return the display to its prior content within 2 seconds after the indication is first presented.
4. WHILE a Save_Operation is in progress, THE UIController SHALL process each keyboard input within 50 milliseconds and SHALL refresh the display at least once every 100 milliseconds.
5. IF a Save_Operation reports neither a success nor a failure outcome within 5 seconds of being initiated, THEN THE UIController SHALL present the save-failure indication and SHALL return to a state that accepts a subsequent Save_Combo.
