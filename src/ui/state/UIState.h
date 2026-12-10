#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include "../../common/pitch_set.h"
#include "../../common/GenerationParameters.h"
#include "../../common/InstrumentRouting.h"

namespace ui::state {

// Order matches the function keys: F1 Settings, F2 Performance, F3 Instruments, F4 Patterns,
// F5-F7 the three sets.
enum class ViewId : uint8_t {
    SETTINGS,
    PERFORMANCE,
    INSTRUMENTS,
    PATTERNS,
    GATE_SET,
    PITCH_SET,
    VELOCITY_SET,
    COUNT       // sentinel - keep last
};

enum class PatternSet : uint8_t {
    GATE,
    PITCH,
    VELOCITY,
};

// Transient save-feedback banner state.
// Drives the LCD feedback presented by the core0 UI loop; NONE means no
// banner is pending. NOT_LOADED is the boot-time fallback shown when the
// saved config could not be loaded.
enum class SaveBanner : uint8_t {
    NONE,
    SUCCESS,
    FAILURE,
    NOT_LOADED,
};

enum class GateAlgorithm : uint8_t {
    EUCLIDEAN,
};

enum class GateSetProperty : uint8_t {
    ALGORITHM,
    STEPS,
    PULSES,
    ROTATION,
    NOTE_LENGTH,
    LENGTH,
    STEP_GRID,  // per-step gate + probability grid
};

enum class NoteLength : uint8_t {
    THIRTY_SECOND,
    SIXTEENTH,
    EIGHTH,
    QUARTER,
    HALF,
    WHOLE,
};

// per-step grid limits. The grid addresses PROGRAMMED steps (0..steps-1),
// capped at the per-step probability array size the engine carries
// (common::GenerationParameters::kMaxSteps == 16). Manual gate editing toggles a
// whole programmed step on/off.
constexpr uint8_t MAX_GRID_STEPS = 16;
// Per-step probability sentinel mirrors common::STEP_PROB_INHERIT.
constexpr uint8_t STEP_PROB_INHERIT = 0xFF;

struct GateSetConfig {
    GateAlgorithm algorithm = GateAlgorithm::EUCLIDEAN;
    uint8_t steps = 16;
    uint8_t pulses = 4;
    uint8_t rotation = 0;
    NoteLength noteLength = NoteLength::SIXTEENTH;
    uint8_t gateLength = 50;

    //: explicit per-programmed-step gate states and per-step probability. The
    // generator writes gateStates (the "optional seed"); manual edits layer on
    // top. probability is INHERIT by default (falls back to per-Pattern), so an
    // untouched config is behavior-preserving. Only [0, steps) are meaningful.
    uint8_t gateStates[MAX_GRID_STEPS] = {0};
    uint8_t stepProbability[MAX_GRID_STEPS] = {
        STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT,
        STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT,
        STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT,
        STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT, STEP_PROB_INHERIT};
};

inline bool operator==(const GateSetConfig& lhs, const GateSetConfig& rhs) {
    if (!(lhs.algorithm == rhs.algorithm && lhs.steps == rhs.steps &&
          lhs.pulses == rhs.pulses && lhs.rotation == rhs.rotation &&
          lhs.noteLength == rhs.noteLength && lhs.gateLength == rhs.gateLength)) {
        return false;
    }
    const uint8_t n = lhs.steps < MAX_GRID_STEPS ? lhs.steps : MAX_GRID_STEPS;
    for (uint8_t i = 0; i < n; ++i) {
        if (lhs.gateStates[i] != rhs.gateStates[i]) return false;
        if (lhs.stepProbability[i] != rhs.stepProbability[i]) return false;
    }
    return true;
}

inline bool operator!=(const GateSetConfig& lhs, const GateSetConfig& rhs) {
    return !(lhs == rhs);
}

constexpr uint8_t MAX_PITCHES = 16;

// PitchSetConfig field indices: 0 = COUNT, 1.. = pitches[0..count-1].
constexpr uint8_t PITCH_SET_FIELD_COUNT = 0;
constexpr uint8_t PITCH_SET_FIELD_PITCH_BASE = 1;

struct PitchSetConfig {
    uint8_t count = 4;
    std::array<uint8_t, MAX_PITCHES> pitches{60, 67, 69, 72, 0, 0, 0, 0,
                                              0, 0, 0, 0, 0, 0, 0, 0};
};

inline bool operator==(const PitchSetConfig& lhs, const PitchSetConfig& rhs) {
    if (lhs.count != rhs.count) return false;
    for (uint8_t i = 0; i < lhs.count; i++) {
        if (lhs.pitches[i] != rhs.pitches[i]) return false;
    }
    return true;
}

inline bool operator!=(const PitchSetConfig& lhs, const PitchSetConfig& rhs) {
    return !(lhs == rhs);
}

constexpr uint8_t MAX_VELOCITIES = 16;

// VelocitySetConfig field indices: 0 = COUNT, 1.. = velocities[0..count-1].
constexpr uint8_t VELOCITY_SET_FIELD_COUNT = 0;
constexpr uint8_t VELOCITY_SET_FIELD_VELOCITY_BASE = 1;

struct VelocitySetConfig {
    uint8_t count = 4;
    std::array<uint8_t, MAX_VELOCITIES> velocities{100, 80, 60, 80, 0, 0, 0, 0,
                                                     0,   0,  0,  0, 0, 0, 0, 0};
};

inline bool operator==(const VelocitySetConfig& lhs, const VelocitySetConfig& rhs) {
    if (lhs.count != rhs.count) return false;
    for (uint8_t i = 0; i < lhs.count; i++) {
        if (lhs.velocities[i] != rhs.velocities[i]) return false;
    }
    return true;
}

inline bool operator!=(const VelocitySetConfig& lhs, const VelocitySetConfig& rhs) {
    return !(lhs == rhs);
}

constexpr size_t VIEW_COUNT = static_cast<size_t>(ViewId::COUNT);
constexpr uint8_t MAX_PATTERNS = 15;
static_assert(MAX_PATTERNS <= 16);

// --- Set libraries -----------
// Each set type lives in its own fixed library of SET_LIBRARY_SIZE slots; a
// pattern holds one slot reference per type. Library capacity must cover one set
// per pattern so a legacy (per-pattern) save migrates without loss.
constexpr uint8_t SET_LIBRARY_SIZE = 16;
static_assert(SET_LIBRARY_SIZE >= MAX_PATTERNS);
static_assert(SET_LIBRARY_SIZE <= 16, "occupancy is a uint16_t bitmask");

enum class SetType : uint8_t {
    GATE,
    NOTE,      // user-facing name of PitchSet
    VELOCITY,
};

// Transient refusal/feedback for set-library actions; NONE means no notice.
enum class SetNotice : uint8_t {
    NONE,
    LIBRARY_FULL,
    IN_USE,
    LAST_SET,
    UNUSED,
};

// --- Instruments --------------------------------------
// An Instrument owns one MIDI channel and decides which patterns sound on it. A pattern may be
// assigned to several Instruments. A note sounds on an Instrument's channel when the pattern is
// active, assigned to the Instrument, and the Instrument is not muted.
constexpr uint8_t MAX_INSTRUMENTS = 16;
static_assert(MAX_INSTRUMENTS == common::MAX_INSTRUMENTS);
static_assert(MAX_PATTERNS == common::MAX_ROUTE_PATTERNS);

struct InstrumentConfig {
    uint8_t channel = 1;     // user channel 1..16, unique among occupied Instruments
    bool muted = false;
    uint16_t members = 0;    // bit p: pattern p is assigned to this Instrument
};

// Transient refusal feedback for Instrument actions; NONE means no notice.
enum class InstrumentNotice : uint8_t {
    NONE,
    FULL,             // all 16 slots occupied
    LAST_INSTRUMENT,  // cannot delete the only Instrument
    NO_FREE_CHANNEL,  // no free channel in the stepping direction
};

constexpr std::array<InstrumentConfig, MAX_INSTRUMENTS> defaultInstruments() {
    std::array<InstrumentConfig, MAX_INSTRUMENTS> a{};
    a[0] = InstrumentConfig{1, false, 0x0001};  // channel 1 plays pattern 0
    return a;
}

struct PatternRefs {
    uint8_t gate = 0;
    uint8_t note = 0;
    uint8_t velocity = 0;
};

// Playback settings of one Pattern. The defaults equal the values the Set configs carried
// before, so a default Pattern plays as it always did. gateOrder uses FORWARDS..PENDULUM only.
struct PatternSettings {
    common::PlayingOrder gateOrder = common::PlayingOrder::FORWARDS;
    common::PlayingOrder pitchOrder = common::PlayingOrder::FORWARDS;
    common::PlayingOrder velocityOrder = common::PlayingOrder::FORWARDS;
    common::ScaleId scale = common::ScaleId::CHROMATIC;
    uint8_t scaleRoot = 0;  // 0..11 (0 == C)
    common::QuantizeMode quantize = common::QuantizeMode::NEAREST;
    uint8_t patternProbability = 100;  // 0..100
    uint8_t humanizeRange = 0;
    bool seedSet = false;
    uint32_t seed = 0;
    common::CouplingMode coupling = common::CouplingMode::INDEPENDENT;
};

inline bool operator==(const PatternSettings& a, const PatternSettings& b) {
    return a.gateOrder == b.gateOrder && a.pitchOrder == b.pitchOrder &&
           a.velocityOrder == b.velocityOrder && a.scale == b.scale &&
           a.scaleRoot == b.scaleRoot && a.quantize == b.quantize &&
           a.patternProbability == b.patternProbability && a.humanizeRange == b.humanizeRange &&
           a.seedSet == b.seedSet && a.seed == b.seed && a.coupling == b.coupling;
}
inline bool operator!=(const PatternSettings& a, const PatternSettings& b) { return !(a == b); }

// The Patterns view has a grid page and a settings page for the selected Pattern.
enum class PatternPage : uint8_t { GRID, SETTINGS };

// Fields of the settings page, in the order Left/Right walk them.
enum class PatternSettingField : uint8_t {
    GATE_ORDER, PITCH_ORDER, VELOCITY_ORDER, SCALE, ROOT, QUANTIZE,
    PROBABILITY, HUMANIZE, SEED, COUPLING,
    COUNT  // sentinel - keep last
};

template <class Cfg>
struct SetLibrary {
    std::array<Cfg, SET_LIBRARY_SIZE> slots{};
    uint16_t occupied = 0x0001;  // bit s set == slot s holds a set
};

// State of the "go to pattern" picker opened from a set view.
struct GotoPicker {
    bool active = false;
    SetType type = SetType::GATE;
    uint16_t candidates = 0;  // bitmask of patterns that reference the set
    uint8_t cursor = 0;       // currently highlighted pattern
};

// When a mute or unmute from the Performance screen takes effect. The numbers are the
// sequencer::TimingPolicy values (checked in Reducer.cpp), so one byte goes over the wire.
enum class Quantize : uint8_t {
    IMMEDIATE = 0,
    NEXT_BEAT = 1,
    NEXT_BAR = 2,
    MANUAL = 3,  // no Boundary: requests are staged until the trigger (Shift+Q)
};

// Mute flags of every pattern and Instrument. Bits of patterns that do not exist are 1 (active),
// bits of Instrument slots that are not occupied are 0 (not muted), so a pattern or Instrument
// created later starts unmuted in every snapshot.
struct MuteSnapshot {
    uint16_t patternsActive = 0xFFFF;  // bit p: pattern p active
    uint16_t instrumentsMuted = 0;     // bit s: Instrument slot s muted
    friend bool operator==(const MuteSnapshot& a, const MuteSnapshot& b) {
        return a.patternsActive == b.patternsActive && a.instrumentsMuted == b.instrumentsMuted;
    }
    friend bool operator!=(const MuteSnapshot& a, const MuteSnapshot& b) { return !(a == b); }
};

// What the confirmation overlay of the Performance screen shows (1.5 s).
enum class Overlay : uint8_t { NONE = 0, QUANTIZE, UNDO, REVERT, SOLO, ALL };

struct UIState {
    ViewId currentView = ViewId::PERFORMANCE;
    uint8_t bpm = 120;
    bool playing = false;
    uint8_t patternCount = 1;
    uint16_t activePatterns = 0x0001;
    uint8_t selectedPattern = 0;
    PatternSet selectedPatternSet = PatternSet::GATE;
    // Per-pattern set references (one slot per library) and the slot each set
    // view is editing.
    std::array<PatternRefs, MAX_PATTERNS> patternRefs{};
    // Per-pattern playback settings, parallel to patternRefs.
    std::array<PatternSettings, MAX_PATTERNS> patternSettings{};
    uint8_t selectedGateSlot = 0;
    uint8_t selectedNoteSlot = 0;
    uint8_t selectedVelocitySlot = 0;
    SetNotice setNotice = SetNotice::NONE;
    GotoPicker gotoPicker{};
    // The Pattern a set editor was opened from (Enter in the Patterns view); NO_CONTEXT_PATTERN
    // when it was opened with F5 to F7. The Note editor reads the scale cue from it.
    static constexpr uint8_t NO_CONTEXT_PATTERN = 0xFF;
    uint8_t setContextPattern = NO_CONTEXT_PATTERN;

    // Settings page of the Patterns view. The draft belongs to selectedPattern; every edit is
    // sent to core1 at once and becomes part of patternSettings only on commit.
    PatternPage patternPage = PatternPage::GRID;
    PatternSettings patternSettingsDraft{};
    bool patternSettingsDirty = false;
    PatternSettingField selectedPatternSettingField = PatternSettingField::GATE_ORDER;

    // Instruments. instrumentOccupied bit s: slot s holds an Instrument (always non-zero).
    // selectedInstrument is always an occupied slot; instrumentCursor is the pattern cursor of
    // the Instruments view (0..MAX_PATTERNS-1).
    std::array<InstrumentConfig, MAX_INSTRUMENTS> instruments = defaultInstruments();
    uint16_t instrumentOccupied = 0x0001;
    uint8_t selectedInstrument = 0;
    uint8_t instrumentCursor = 0;
    InstrumentNotice instrumentNotice = InstrumentNotice::NONE;

    // The set a pattern currently references (patternRefs always points at an
    // occupied slot).
    GateSetConfig& gateSetOf(uint8_t pattern) { return gateLib.slots[patternRefs[pattern].gate]; }
    const GateSetConfig& gateSetOf(uint8_t pattern) const { return gateLib.slots[patternRefs[pattern].gate]; }
    PitchSetConfig& pitchSetOf(uint8_t pattern) { return noteLib.slots[patternRefs[pattern].note]; }
    const PitchSetConfig& pitchSetOf(uint8_t pattern) const { return noteLib.slots[patternRefs[pattern].note]; }
    VelocitySetConfig& velocitySetOf(uint8_t pattern) { return velocityLib.slots[patternRefs[pattern].velocity]; }
    const VelocitySetConfig& velocitySetOf(uint8_t pattern) const { return velocityLib.slots[patternRefs[pattern].velocity]; }

    SetLibrary<GateSetConfig> gateLib{};
    GateSetConfig gateSetDraft{};
    GateSetProperty selectedGateSetProperty = GateSetProperty::ALGORITHM;
    // grid: which programmed step (0..steps-1) is selected while the
    // STEP_GRID property is active.
    uint8_t selectedGateStep = 0;
    bool gateSetDirty = false;
    SetLibrary<PitchSetConfig> noteLib{};
    PitchSetConfig pitchSetDraft{};
    uint8_t selectedPitchSetField = PITCH_SET_FIELD_COUNT;
    bool pitchSetDirty = false;
    SetLibrary<VelocitySetConfig> velocityLib{};
    VelocitySetConfig velocitySetDraft{};
    uint8_t selectedVelocitySetField = VELOCITY_SET_FIELD_COUNT;
    bool velocitySetDirty = false;

    // --- Persist-settings save status (transient, plain state) ---
    // Set by the pure reducer when Ctrl+S is recognized, drained by
    // the core0 UI loop which performs the actual flash save. The reducer never
    // touches flash.
    bool saveRequested = false;
    // Transient banner driving the LCD feedback. NOT_LOADED is
    // set on boot when the saved config could not be loaded, so a separate
    // boot flag is not required.
    SaveBanner saveBanner = SaveBanner::NONE;

    // --- Timing Fault indication ---
    // Latched fail-closed indicator. DISTINCT from the
    // SaveBanner states (success/failure/not-loaded) so the matrix can present
    // it unambiguously. It latches when core1 publishes a Timing
    // Fault and is cleared only by an explicit Play acknowledgement;
    // it NEVER auto-dismisses. Working State (patterns + their
    // configuration above) is PRESERVED while this is latched — the
    // fault flag is independent plain state and does not clear any config.
    bool timingFaultLatched = false;
    // Machine-readable fault cause for diagnostics; mirrors
    // sequencer::PerformanceFaultCause as a plain byte so UIState stays free of
    // a sequencer include. 0 == NONE.
    uint8_t timingFaultCause = 0;

    // --- Performance screen (runtime only, never saved) ---
    // The Quantize_Setting for mute and unmute; always Next beat after boot.
    Quantize quantize = Quantize::NEXT_BEAT;
    // Raised by Q and the quick operations, cleared by the UI loop after 1.5 s.
    Overlay overlay = Overlay::NONE;
    // The state before the last Operation (one level), and the state of the last save or load.
    // Neither is saved.
    MuteSnapshot undoSlot{};
    bool undoValid = false;
    MuteSnapshot saved{};
    // Targets with a mute or unmute that core1 has not applied yet (bit p / bit s). A request
    // sets the bit; the mirror clears it once core1 has acknowledged the request and no longer
    // holds it pending. activePatterns and instruments[].muted only change at that point.
    uint16_t pendingPatterns = 0;
    uint16_t pendingInstruments = 0;
    // Request counter at the time of each request (16 bit, compared modulo 2^16 with core1's).
    uint16_t muteRequestsSent = 0;
    std::array<uint16_t, MAX_PATTERNS> patternRequestSeq{};
    std::array<uint16_t, MAX_INSTRUMENTS> instrumentRequestSeq{};
    // The gate step each pattern serviced at its latest tick, copied from core1.
    std::array<uint8_t, MAX_PATTERNS> playhead{};
    // Blink phase for pending changes, toggled by the UI loop.
    bool blinkOn = false;
};

// The applied mute flags of `state` as a snapshot (pending and staged requests not included).
inline MuteSnapshot appliedMuteState(const UIState& state) {
    MuteSnapshot m;
    const uint16_t existing = state.patternCount >= 16
        ? uint16_t{0xFFFF} : static_cast<uint16_t>((1u << state.patternCount) - 1u);
    m.patternsActive = static_cast<uint16_t>((state.activePatterns & existing) | ~existing);
    for (uint8_t s = 0; s < MAX_INSTRUMENTS; ++s) {
        if (((state.instrumentOccupied >> s) & 1u) && state.instruments[s].muted) {
            m.instrumentsMuted = static_cast<uint16_t>(m.instrumentsMuted | (1u << s));
        }
    }
    return m;
}

// What the screen shows: the applied state with every pending or staged request applied. A
// request always differs from the applied state (an equal one cancels), so this is XOR.
inline MuteSnapshot displayedMuteState(const UIState& state) {
    MuteSnapshot m = appliedMuteState(state);
    m.patternsActive = static_cast<uint16_t>(m.patternsActive ^ state.pendingPatterns);
    m.instrumentsMuted = static_cast<uint16_t>(m.instrumentsMuted ^ state.pendingInstruments);
    return m;
}

// Remember the applied mute flags as the saved state (after a save and after a load).
inline void markMutesSaved(UIState& state) { state.saved = appliedMuteState(state); }

// A pattern was removed: the higher patterns' bits move down, the freed top bit is 1.
inline void shiftOutPattern(MuteSnapshot& m, uint8_t index) {
    const uint16_t lower = index == 0 ? uint16_t{0} : static_cast<uint16_t>((1u << index) - 1u);
    m.patternsActive = static_cast<uint16_t>((m.patternsActive & lower) |
                                             ((m.patternsActive >> (index + 1)) << index) |
                                             0x8000u);
}

} // namespace ui::state
