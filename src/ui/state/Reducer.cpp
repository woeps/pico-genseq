#include "Reducer.h"
#include "SetLibrary.h"
#include "Instruments.h"
#include "../../commands/command.h"
#include "../../common/gate_set.h"
#include "../../common/pitch_set.h"
#include <algorithm>
#include <cstdio>

namespace ui::state {

namespace {

// Gen-params senders (defined further down, used by the restore helpers).
void sendPatternGenParams(const UIState& state, uint8_t patternIndex);
void previewGateGenParams(const UIState& s);
void sendPitchSetConfig(uint8_t patternIndex, const PitchSetConfig& config);
void sendVelocitySetConfig(uint8_t patternIndex, const VelocitySetConfig& config);
void sendGenParamsFrom(uint8_t patternIndex, const PatternSettings& settings,
                       const GateSetConfig& gate);

constexpr GateSetProperty EUCLIDEAN_PROPERTIES[] = {
    GateSetProperty::ALGORITHM,
    GateSetProperty::STEPS,
    GateSetProperty::PULSES,
    GateSetProperty::ROTATION,
    GateSetProperty::NOTE_LENGTH,
    GateSetProperty::LENGTH,
    GateSetProperty::STEP_GRID,  // per-step grid, last so it sits after the generator
};

uint8_t noteLengthTicks(NoteLength noteLength) {
    switch (noteLength) {
        case NoteLength::THIRTY_SECOND: return 3;
        case NoteLength::SIXTEENTH: return 6;
        case NoteLength::EIGHTH: return 12;
        case NoteLength::QUARTER: return 24;
        case NoteLength::HALF: return 48;
        case NoteLength::WHOLE: return 96;
    }
    return 6;
}

//: regenerate the per-step GATE states from the Euclidean generator (the
// "optional seed"), PRESERVING per-step probability values. Called when a
// generator property (STEPS/PULSES/ROTATION) changes. Probability is indexed by
// step position, so it is left untouched across a regenerate; steps newly in
// range keep whatever probability they held (INHERIT by default).
void regenerateGateStates(GateSetConfig& config) {
    // Build the programmed-step pulse pattern (same Bjorklund distribution
    // createEuclidean uses), then store it as per-step gate states.
    const uint8_t steps = config.steps > MAX_GRID_STEPS ? MAX_GRID_STEPS : config.steps;
    for (uint8_t i = 0; i < MAX_GRID_STEPS; ++i) config.gateStates[i] = 0;
    if (steps == 0) return;
    if (config.pulses >= config.steps) {
        for (uint8_t i = 0; i < steps; ++i) config.gateStates[i] = 1;
        return;
    }
    if (config.pulses == 0) return;
    int bucket = 0;
    for (uint8_t i = 0; i < config.steps; ++i) {
        bucket += config.pulses;
        if (bucket >= config.steps) {
            bucket -= config.steps;
            const uint8_t pos = (i + config.rotation) % config.steps;
            if (pos < MAX_GRID_STEPS) config.gateStates[pos] = 1;
        }
    }
}

// A gate config whose per-step states were never set (all zero although the generator would
// produce pulses: a fresh default, a new library set, or a record saved before the grid existed)
// plays and edits as its Euclidean seed. Used by BOTH the wire expansion and the editor, so what
// is heard always matches what the gate editor shows. (Before, only the editor draft was seeded,
// so an unopened new set or new pattern was silent while its editor showed hits.)
bool gateStatesUnset(const GateSetConfig& config) {
    if (config.pulses == 0) return false;
    for (uint8_t i = 0; i < MAX_GRID_STEPS; ++i) {
        if (config.gateStates[i]) return false;
    }
    return true;
}

// Expand the explicit per-step gate states (config.gateStates) into the
// tick-level boolean gate array the sequencer consumes. This is the manual-edit-
// aware replacement for calling createEuclidean directly: the generator seeds
// gateStates (regenerateGateStates), manual toggles edit them, and THIS builds
// the wire gate array from whatever gateStates now holds. The high-tick gate-
// length shaping matches createEuclidean so a generator-only config is
// byte-identical to the old output.
std::vector<bool> expandGateStates(const GateSetConfig& input) {
    GateSetConfig seeded = input;
    if (gateStatesUnset(seeded)) regenerateGateStates(seeded);
    const GateSetConfig& config = seeded;
    const uint8_t steps = config.steps;
    const uint8_t stepLen = noteLengthTicks(config.noteLength);
    if (steps == 0 || stepLen == 0) return {};
    const uint32_t patternLength = static_cast<uint32_t>(steps) * stepLen;
    std::vector<bool> expanded(patternLength, false);

    // Collect the tick positions of the active programmed steps.
    std::vector<uint32_t> pulsePositions;
    for (uint8_t s = 0; s < steps && s < MAX_GRID_STEPS; ++s) {
        if (config.gateStates[s]) pulsePositions.push_back(static_cast<uint32_t>(s) * stepLen);
    }
    const uint8_t gateLength = std::min<uint8_t>(config.gateLength, 100);
    for (size_t i = 0; i < pulsePositions.size(); ++i) {
        const uint32_t start = pulsePositions[i];
        const uint32_t next = pulsePositions[(i + 1) % pulsePositions.size()];
        const uint32_t interval = next > start ? next - start : patternLength - start + next;
        const uint32_t scaled = (interval * gateLength + 99) / 100;
        const uint32_t highTicks = std::max<uint32_t>(1, std::min<uint32_t>(interval - 1, scaled));
        for (uint32_t tick = 0; tick < highTicks; ++tick) {
            expanded[(start + tick) % patternLength] = true;
        }
    }
    return expanded;
}

void sendGateSet(uint8_t patternIndex, const GateSetConfig& config) {
    switch (config.algorithm) {
        case GateAlgorithm::EUCLIDEAN: {
            commands::sendGateSet(patternIndex, expandGateStates(config));
            break;
        }
    }
    // NOTE: the gate ARRAY is sent here so manual gate edits take
    // effect immediately. The per-step/per-Pattern probability and stepLength are
    // transmitted separately via sendPatternGenParams() on commit (GEN_PARAMS_SET
    // FIFO transport) — not on every scrub of a draft value.
}

void clampEuclidean(GateSetConfig& config) {
    config.gateLength = std::min<uint8_t>(config.gateLength, 100);
    config.steps = std::clamp<uint8_t>(config.steps, 1, 64);
    config.pulses = std::min(config.pulses, config.steps);
    config.rotation = std::min(config.rotation, static_cast<uint8_t>(config.steps - 1));
}

// --- Set-library fan-out ----------------------------------------------------
// core1 keeps one material copy per pattern, so an edit to a set is sent to every
// pattern that references it. When more than one command is sent they are framed
// in one BATCH_BEGIN/BATCH_END so core1 never ticks with some users updated and
// others not.
class BatchScope {
public:
    explicit BatchScope(uint16_t commandCount) {
        if (commandCount > 1 && commandCount <= commands::MAX_BATCH_COMMANDS) {
            commands::sendCommand(commands::Command::BATCH_BEGIN,
                                  static_cast<uint8_t>(commandCount));
            open_ = true;
        }
    }
    ~BatchScope() {
        if (open_) commands::sendCommand(commands::Command::BATCH_END);
    }
    BatchScope(const BatchScope&) = delete;
    BatchScope& operator=(const BatchScope&) = delete;

private:
    bool open_ = false;
};

bool slotOccupied(const UIState& s, SetType type, uint8_t slot) {
    return slot < SET_LIBRARY_SIZE && ((occupiedMask(s, type) >> slot) & 1u);
}

// Generation Parameters for every user pattern of a Gate Set slot (stepLength and per-step
// probability are Gate Set values). A non-null draft replaces the committed Gate Set (live
// preview); null uses the committed one.
void sendGenParamsToUsers(const UIState& s, uint8_t slot, const GateSetConfig* gateDraft) {
    const uint16_t users = usersOf(s, SetType::GATE, slot);
    for (uint8_t p = 0; p < s.patternCount; ++p) {
        if (!((users >> p) & 1u)) continue;
        sendGenParamsFrom(p, s.patternSettings[p], gateDraft ? *gateDraft : s.gateSetOf(p));
    }
}

// A set with one user goes out as the single-pattern command (byte-identical to the
// pre-library firmware); a shared set goes out ONCE as a multicast command with the user mask,
// so the payload is expanded, transferred and decoded once however many patterns share it.
uint8_t lowestUser(uint16_t users) {
    uint8_t p = 0;
    while (!((users >> p) & 1u)) ++p;
    return p;
}

void sendGateToUsers(const UIState& s, uint8_t slot, const GateSetConfig& config) {
    const uint16_t users = usersOf(s, SetType::GATE, slot);
    if (users == 0) return;
    if (popcount16(users) == 1) {
        sendGateSet(lowestUser(users), config);
        return;
    }
    switch (config.algorithm) {
        case GateAlgorithm::EUCLIDEAN:
            commands::sendGateSetMulti(users, expandGateStates(config));
            break;
    }
}

void sendPitchToUsers(const UIState& s, uint8_t slot, const PitchSetConfig& config) {
    const uint16_t users = usersOf(s, SetType::NOTE, slot);
    if (users == 0) return;
    if (popcount16(users) == 1) {
        sendPitchSetConfig(lowestUser(users), config);
        return;
    }
    std::vector<uint8_t> pitches(config.pitches.begin(), config.pitches.begin() + config.count);
    commands::sendPitchSetMulti(users, config.count, pitches);
}

void sendVelocityToUsers(const UIState& s, uint8_t slot, const VelocitySetConfig& config) {
    const uint16_t users = usersOf(s, SetType::VELOCITY, slot);
    if (users == 0) return;
    if (popcount16(users) == 1) {
        sendVelocitySetConfig(lowestUser(users), config);
        return;
    }
    std::vector<uint8_t> velocities(config.velocities.begin(),
                                    config.velocities.begin() + config.count);
    commands::sendVelocitySetMulti(users, config.count, velocities);
}

uint16_t userCount(const UIState& s, SetType type, uint8_t slot) {
    return popcount16(usersOf(s, type, slot));
}

// Commands a set send produces: one (single or multicast) if the set has any user.
uint16_t setCommandCount(const UIState& s, SetType type, uint8_t slot) {
    return usersOf(s, type, slot) != 0 ? 1 : 0;
}

void restoreGateSetDraft(UIState& state) {
    const uint8_t slot = state.selectedGateSlot;
    if (!state.gateSetDirty || !slotOccupied(state, SetType::GATE, slot)) return;
    state.gateSetDraft = state.gateLib.slots[slot];
    state.gateSetDirty = false;
    BatchScope batch(setCommandCount(state, SetType::GATE, slot) + userCount(state, SetType::GATE, slot));
    sendGateToUsers(state, slot, state.gateSetDraft);
    // drop the previewed draft gen-params
    sendGenParamsToUsers(state, slot, nullptr);
}

void sendPitchSetConfig(uint8_t patternIndex, const PitchSetConfig& config) {
    std::vector<uint8_t> pitches(config.pitches.begin(),
                                 config.pitches.begin() + config.count);
    commands::sendPitchSet(patternIndex, config.count, pitches);
}


void sendVelocitySetConfig(uint8_t patternIndex, const VelocitySetConfig& config) {
    std::vector<uint8_t> velocities(config.velocities.begin(),
                                    config.velocities.begin() + config.count);
    commands::sendVelocitySet(patternIndex, config.count, velocities);
}

// Assemble the GenerationParameters of a pattern from its settings plus the Gate Set's
// stepLength and per-step probability, and transmit them to core1 as one GEN_PARAMS_SET command.
void sendGenParamsFrom(uint8_t patternIndex, const PatternSettings& settings,
                       const GateSetConfig& gate) {
    common::GenerationParameters gp;
    gp.scale = settings.scale;
    gp.scaleRoot = settings.scaleRoot;
    gp.quantize = settings.quantize;
    gp.patternProbability = settings.patternProbability;
    gp.stepLength = noteLengthTicks(gate.noteLength);
    const uint8_t n = gate.steps < common::GenerationParameters::kMaxSteps
                          ? gate.steps : common::GenerationParameters::kMaxSteps;
    for (uint8_t i = 0; i < common::GenerationParameters::kMaxSteps; ++i) {
        gp.stepProbability[i] =
            (i < n) ? gate.stepProbability[i] : common::STEP_PROB_INHERIT;
    }
    gp.humanizeRange = settings.humanizeRange;
    gp.seedSet = settings.seedSet;
    gp.seed = settings.seed;
    gp.coupling = settings.coupling;
    gp.gateOrder = settings.gateOrder;
    gp.pitchOrder = settings.pitchOrder;
    gp.velocityOrder = settings.velocityOrder;

    commands::sendGenParams(patternIndex, gp);
}

// Committed gen-params (commit, ESC/undo, leaving an editor, boot restore).
void sendPatternGenParams(const UIState& state, uint8_t patternIndex) {
    if (patternIndex >= state.patternCount) return;
    sendGenParamsFrom(patternIndex, state.patternSettings[patternIndex],
                      state.gateSetOf(patternIndex));
}

// Live preview while editing a Gate Set: its draft contributes stepLength and the per-step
// probabilities. ENTER keeps them, ESC sends the committed values back.
void previewGateGenParams(const UIState& s) {
    const uint8_t slot = s.selectedGateSlot;
    BatchScope batch(userCount(s, SetType::GATE, slot));
    sendGenParamsToUsers(s, slot, &s.gateSetDraft);
}

void restorePitchSetDraft(UIState& state) {
    const uint8_t slot = state.selectedNoteSlot;
    if (!state.pitchSetDirty || !slotOccupied(state, SetType::NOTE, slot)) return;
    state.pitchSetDraft = state.noteLib.slots[slot];
    state.pitchSetDirty = false;
    sendPitchToUsers(state, slot, state.pitchSetDraft);
}

void restoreVelocitySetDraft(UIState& state) {
    const uint8_t slot = state.selectedVelocitySlot;
    if (!state.velocitySetDirty || !slotOccupied(state, SetType::VELOCITY, slot)) return;
    state.velocitySetDraft = state.velocityLib.slots[slot];
    state.velocitySetDirty = false;
    sendVelocityToUsers(state, slot, state.velocitySetDraft);
}

}

// Draft := committed settings of the selected Pattern, or back to the grid page when none is
// selected. Does not send anything.
static void reloadPatternSettingsDraft(UIState& state) {
    state.patternSettingsDirty = false;
    if (state.selectedPattern >= state.patternCount) {
        state.patternPage = PatternPage::GRID;
        return;
    }
    state.patternSettingsDraft = state.patternSettings[state.selectedPattern];
}

void setBpm(UIState& state, int bpm) {
    state.bpm = std::max(40, std::min(255, bpm));
    commands::sendCommand(commands::Command::BPM_SET, state.bpm);
}

void setPlaying(UIState& state, bool playing) {
    state.playing = playing;
    if (playing) {
        commands::sendCommand(commands::Command::PLAY);
    } else {
        commands::sendCommand(commands::Command::STOP);
    }
}

void setCurrentView(UIState& state, ViewId viewId) {
    state.gotoPicker.active = false;  // a view change always closes the go-to picker
    if (state.currentView == ViewId::PATTERNS && viewId != ViewId::PATTERNS) {
        undoPatternSettings(state);  // leaving the Patterns view drops a pending settings draft
    }
    if (viewId == ViewId::PATTERNS && state.currentView != ViewId::PATTERNS) {
        reloadPatternSettingsDraft(state);  // re-entering on the settings page shows the committed values
    }
    const bool leavingSetView = state.currentView == ViewId::GATE_SET ||
                                state.currentView == ViewId::PITCH_SET ||
                                state.currentView == ViewId::VELOCITY_SET;
    if (leavingSetView && viewId != state.currentView) state.setContextPattern = UIState::NO_CONTEXT_PATTERN;
    if (state.currentView == ViewId::GATE_SET && viewId != ViewId::GATE_SET) {
        restoreGateSetDraft(state);
    }
    if (state.currentView == ViewId::PITCH_SET && viewId != ViewId::PITCH_SET) {
        restorePitchSetDraft(state);
    }
    if (state.currentView == ViewId::VELOCITY_SET && viewId != ViewId::VELOCITY_SET) {
        restoreVelocitySetDraft(state);
    }
    state.currentView = viewId;
}

void beginGateSetEdit(UIState& state) {
    if (!slotOccupied(state, SetType::GATE, state.selectedGateSlot)) return;
    // Seed the per-step gate states from the generator if they were never set (see
    // gateStatesUnset). Seed the COMMITTED set itself, not only the draft: it already sounds
    // seeded (expandGateStates), and seeding only the draft left the editor permanently
    // "dirty" because the draft could never equal the all-zero committed config again.
    GateSetConfig& committed = state.gateLib.slots[state.selectedGateSlot];
    if (gateStatesUnset(committed)) regenerateGateStates(committed);
    state.gateSetDraft = committed;
    state.selectedGateSetProperty = GateSetProperty::ALGORITHM;
    state.selectedGateStep = 0;
    state.gateSetDirty = false;
}

void moveGateSetProperty(UIState& state, int direction) {
    const GateSetProperty* properties = nullptr;
    size_t propertyCount = 0;
    switch (state.gateSetDraft.algorithm) {
        case GateAlgorithm::EUCLIDEAN:
            properties = EUCLIDEAN_PROPERTIES;
            propertyCount = sizeof(EUCLIDEAN_PROPERTIES) / sizeof(EUCLIDEAN_PROPERTIES[0]);
            break;
    }

    // Within the STEP_GRID, LEFT/RIGHT walks the step cursor across the
    // programmed steps. Moving right past the last step clamps; moving left
    // past step 0 LEAVES the grid back to the previous generator property.
    if (state.selectedGateSetProperty == GateSetProperty::STEP_GRID) {
        const uint8_t gridSteps =
            state.gateSetDraft.steps < MAX_GRID_STEPS ? state.gateSetDraft.steps : MAX_GRID_STEPS;
        const int nextStep = static_cast<int>(state.selectedGateStep) + direction;
        if (nextStep < 0) {
            // Exit the grid to the property just before STEP_GRID.
            if (propertyCount >= 2) state.selectedGateSetProperty = properties[propertyCount - 2];
            return;
        }
        state.selectedGateStep = static_cast<uint8_t>(
            std::clamp(nextStep, 0, static_cast<int>(gridSteps) - 1));
        return;
    }

    size_t index = 0;
    while (index < propertyCount && properties[index] != state.selectedGateSetProperty) index++;
    if (index == propertyCount) index = 0;
    const int next = std::clamp(static_cast<int>(index) + direction, 0,
                                static_cast<int>(propertyCount) - 1);
    state.selectedGateSetProperty = properties[next];
    // Entering the grid lands on step 0.
    if (state.selectedGateSetProperty == GateSetProperty::STEP_GRID) {
        state.selectedGateStep = 0;
    }
}

void adjustGateSetValue(UIState& state, int delta, bool coarse) {
    if (!slotOccupied(state, SetType::GATE, state.selectedGateSlot) || delta == 0) return;
    // Coarse step multiplies the step by 10 for numeric fields. NOTE_LENGTH is
    // an enum stepped one position at a time, so it ignores the coarse flag.
    const int step = coarse && state.selectedGateSetProperty != GateSetProperty::NOTE_LENGTH
                         ? delta * 10
                         : delta;
    GateSetConfig next = state.gateSetDraft;

    switch (next.algorithm) {
        case GateAlgorithm::EUCLIDEAN:
            switch (state.selectedGateSetProperty) {
                case GateSetProperty::ALGORITHM: return;
                case GateSetProperty::STEPS:
                    next.steps = std::clamp(static_cast<int>(next.steps) + step, 1, 64);
                    break;
                case GateSetProperty::PULSES:
                    next.pulses = std::clamp(static_cast<int>(next.pulses) + step, 0,
                                             static_cast<int>(next.steps));
                    break;
                case GateSetProperty::ROTATION:
                    next.rotation = std::clamp(static_cast<int>(next.rotation) + step, 0,
                                               static_cast<int>(next.steps) - 1);
                    break;
                case GateSetProperty::NOTE_LENGTH:
                    next.noteLength = static_cast<NoteLength>(std::clamp(
                        static_cast<int>(next.noteLength) + delta,
                        static_cast<int>(NoteLength::THIRTY_SECOND),
                        static_cast<int>(NoteLength::WHOLE)));
                    break;
                case GateSetProperty::LENGTH:
                    next.gateLength = std::clamp(static_cast<int>(next.gateLength) + step, 0, 100);
                    break;
                case GateSetProperty::STEP_GRID: {
                    // UP/DOWN cycles the SELECTED step's probability through the
                    // ladder INHERIT -> 0 -> 10 -> ... -> 100. INHERIT is a
                    // distinct state below 0. Coarse has no effect (discrete
                    // ladder). Gate TOGGLE is a separate action (toggleGateStep).
                    const uint8_t s = state.selectedGateStep;
                    if (s >= MAX_GRID_STEPS) return;
                    const uint8_t cur = next.stepProbability[s];
                    // Represent the ladder as an index: -1 == INHERIT, 0..10 == 0..100%.
                    int idx;
                    if (cur == STEP_PROB_INHERIT) idx = -1;
                    else idx = std::clamp(static_cast<int>(cur) / 10, 0, 10);
                    idx = std::clamp(idx + delta, -1, 10);
                    next.stepProbability[s] =
                        (idx < 0) ? STEP_PROB_INHERIT : static_cast<uint8_t>(idx * 10);
                    break;
                }
            }
            // Generator properties reseed the per-step GATE states, but
            // PRESERVE per-step probability (handled by regenerateGateStates,
            // which touches only gateStates). NOTE_LENGTH/LENGTH/STEP_GRID do not
            // change which steps pulse, so they do not regenerate.
            if (state.selectedGateSetProperty == GateSetProperty::STEPS ||
                state.selectedGateSetProperty == GateSetProperty::PULSES ||
                state.selectedGateSetProperty == GateSetProperty::ROTATION) {
                clampEuclidean(next);
                regenerateGateStates(next);
            } else {
                clampEuclidean(next);
            }
            break;
    }

    if (next == state.gateSetDraft) return;
    state.gateSetDraft = next;
    state.gateSetDirty = next != state.gateLib.slots[state.selectedGateSlot];
    const GateSetProperty prop = state.selectedGateSetProperty;
    // Probability edits (per-step grid probability) do not change
    // the gate array. Resending it would rebuild core1's GateSet at step 0 and
    // fire that step's note on every scrub (bench report 2026-11-20), so only a
    // gate-structure change sends the array.
    if (prop != GateSetProperty::STEP_GRID) {
        sendGateToUsers(state, state.selectedGateSlot, next);  // one command, no frame needed
    }
    // Fields that feed the gen-params (probabilities; STEPS bounds the per-step
    // array; NOTE_LENGTH sets stepLength) preview live instead of on ENTER only.
    if (prop == GateSetProperty::STEP_GRID || prop == GateSetProperty::STEPS ||
        prop == GateSetProperty::NOTE_LENGTH) {
        previewGateGenParams(state);
    }
}

//: toggle the SELECTED programmed step's gate on/off (manual editing),
// layered on top of the generator seed. Routed through the same draft/dirty/send
// path as every other GateSet edit.
void toggleGateStep(UIState& state) {
    if (!slotOccupied(state, SetType::GATE, state.selectedGateSlot)) return;
    if (state.selectedGateSetProperty != GateSetProperty::STEP_GRID) return;
    const uint8_t s = state.selectedGateStep;
    if (s >= MAX_GRID_STEPS) return;
    GateSetConfig next = state.gateSetDraft;
    next.gateStates[s] = next.gateStates[s] ? 0 : 1;
    state.gateSetDraft = next;
    state.gateSetDirty = next != state.gateLib.slots[state.selectedGateSlot];
    sendGateToUsers(state, state.selectedGateSlot, next);  // one command, no frame needed
}

void commitGateSetEdit(UIState& state) {
    const uint8_t slot = state.selectedGateSlot;
    if (!slotOccupied(state, SetType::GATE, slot)) return;
    state.gateLib.slots[slot] = state.gateSetDraft;
    state.gateSetDirty = false;
    // Transmit the gen-params of every pattern using this set (stepLength, per-step probability).
    BatchScope batch(userCount(state, SetType::GATE, slot));
    sendGenParamsToUsers(state, slot, nullptr);
}

void undoGateSetEdit(UIState& state) {
    restoreGateSetDraft(state);
}

void syncGateSet(const UIState& state, uint8_t index) {
    if (index < state.patternCount) sendGateSet(index, state.gateSetOf(index));
}

void beginPitchSetEdit(UIState& state) {
    if (!slotOccupied(state, SetType::NOTE, state.selectedNoteSlot)) return;
    state.pitchSetDraft = state.noteLib.slots[state.selectedNoteSlot];
    state.selectedPitchSetField = PITCH_SET_FIELD_COUNT;
    state.pitchSetDirty = false;
}

void movePitchSetField(UIState& state, int direction) {
    const uint8_t lastField = PITCH_SET_FIELD_PITCH_BASE + state.pitchSetDraft.count - 1;
    int next = static_cast<int>(state.selectedPitchSetField) + direction;
    next = std::clamp(next, static_cast<int>(PITCH_SET_FIELD_COUNT),
                      static_cast<int>(lastField));
    state.selectedPitchSetField = static_cast<uint8_t>(next);
}

void adjustPitchSetValue(UIState& state, int delta, bool coarse) {
    if (!slotOccupied(state, SetType::NOTE, state.selectedNoteSlot) || delta == 0) return;
    PitchSetConfig next = state.pitchSetDraft;

    if (state.selectedPitchSetField == PITCH_SET_FIELD_COUNT) {
        const int step = coarse ? delta * 10 : delta;
        next.count = std::clamp(static_cast<int>(next.count) + step, 1,
                                static_cast<int>(MAX_PITCHES));
        if (next.count > state.pitchSetDraft.count) {
            const uint8_t fillPitch = state.pitchSetDraft.pitches[state.pitchSetDraft.count - 1];
            for (uint8_t i = state.pitchSetDraft.count; i < next.count; i++) {
                next.pitches[i] = fillPitch;
            }
        }
    } else {
        // Coarse shifts by a full octave (12 semitones).
        const int step = coarse ? delta * 12 : delta;
        const uint8_t pitchIndex = state.selectedPitchSetField - PITCH_SET_FIELD_PITCH_BASE;
        if (pitchIndex >= next.count) return;
        next.pitches[pitchIndex] = static_cast<uint8_t>(
            std::clamp(static_cast<int>(next.pitches[pitchIndex]) + step, 0, 127));
    }

    if (next == state.pitchSetDraft) return;
    state.pitchSetDraft = next;
    state.pitchSetDirty = next != state.noteLib.slots[state.selectedNoteSlot];
    sendPitchToUsers(state, state.selectedNoteSlot, next);  // one command, no frame needed
}

void commitPitchSetEdit(UIState& state) {
    const uint8_t slot = state.selectedNoteSlot;
    if (!slotOccupied(state, SetType::NOTE, slot)) return;
    state.noteLib.slots[slot] = state.pitchSetDraft;
    state.pitchSetDirty = false;
}

void undoPitchSetEdit(UIState& state) {
    restorePitchSetDraft(state);
}

void syncPitchSet(const UIState& state, uint8_t index) {
    if (index < state.patternCount) sendPitchSetConfig(index, state.pitchSetOf(index));
}

void beginVelocitySetEdit(UIState& state) {
    if (!slotOccupied(state, SetType::VELOCITY, state.selectedVelocitySlot)) return;
    state.velocitySetDraft = state.velocityLib.slots[state.selectedVelocitySlot];
    state.selectedVelocitySetField = VELOCITY_SET_FIELD_COUNT;
    state.velocitySetDirty = false;
}

void moveVelocitySetField(UIState& state, int direction) {
    const uint8_t lastField = VELOCITY_SET_FIELD_VELOCITY_BASE + state.velocitySetDraft.count - 1;
    int next = static_cast<int>(state.selectedVelocitySetField) + direction;
    next = std::clamp(next, static_cast<int>(VELOCITY_SET_FIELD_COUNT),
                      static_cast<int>(lastField));
    state.selectedVelocitySetField = static_cast<uint8_t>(next);
}

void adjustVelocitySetValue(UIState& state, int delta, bool coarse) {
    if (!slotOccupied(state, SetType::VELOCITY, state.selectedVelocitySlot) || delta == 0) return;
    VelocitySetConfig next = state.velocitySetDraft;

    if (state.selectedVelocitySetField == VELOCITY_SET_FIELD_COUNT) {
        const int step = coarse ? delta * 10 : delta;
        next.count = static_cast<uint8_t>(std::clamp(
            static_cast<int>(next.count) + step, 1, static_cast<int>(MAX_VELOCITIES)));
        if (next.count > state.velocitySetDraft.count) {
            const uint8_t fillVel = state.velocitySetDraft.velocities[state.velocitySetDraft.count - 1];
            for (uint8_t i = state.velocitySetDraft.count; i < next.count; i++) {
                next.velocities[i] = fillVel;
            }
        }
    } else {
        const int step = coarse ? delta * 10 : delta;
        const uint8_t velIndex = state.selectedVelocitySetField - VELOCITY_SET_FIELD_VELOCITY_BASE;
        if (velIndex >= next.count) return;
        next.velocities[velIndex] = static_cast<uint8_t>(
            std::clamp(static_cast<int>(next.velocities[velIndex]) + step, 0, 127));
    }

    if (next == state.velocitySetDraft) return;
    state.velocitySetDraft = next;
    state.velocitySetDirty = next != state.velocityLib.slots[state.selectedVelocitySlot];
    sendVelocityToUsers(state, state.selectedVelocitySlot, next);  // one command, no frame needed
}

void commitVelocitySetEdit(UIState& state) {
    const uint8_t slot = state.selectedVelocitySlot;
    if (!slotOccupied(state, SetType::VELOCITY, slot)) return;
    state.velocityLib.slots[slot] = state.velocitySetDraft;
    state.velocitySetDirty = false;
}

void undoVelocitySetEdit(UIState& state) {
    restoreVelocitySetDraft(state);
}

void syncVelocitySet(const UIState& state, uint8_t index) {
    if (index < state.patternCount) sendVelocitySetConfig(index, state.velocitySetOf(index));
}

void setSelectedPattern(UIState& state, uint8_t index) {
    const uint8_t next = std::min(index, static_cast<uint8_t>(state.patternCount));
    if (next != state.selectedPattern) undoPatternSettings(state);  // the draft belongs to the old Pattern
    state.selectedPattern = next;
    reloadPatternSettingsDraft(state);
}

void togglePatternPage(UIState& state) {
    if (state.patternPage == PatternPage::SETTINGS) {
        undoPatternSettings(state);
        state.patternPage = PatternPage::GRID;
        return;
    }
    if (state.selectedPattern >= state.patternCount) return;
    state.patternPage = PatternPage::SETTINGS;
    reloadPatternSettingsDraft(state);
}

void movePatternSettingField(UIState& state, int direction) {
    const int last = static_cast<int>(PatternSettingField::COUNT) - 1;
    const int next = std::clamp(static_cast<int>(state.selectedPatternSettingField) + direction, 0, last);
    state.selectedPatternSettingField = static_cast<PatternSettingField>(next);
}

void adjustPatternSetting(UIState& state, int delta, bool coarse) {
    if (state.patternPage != PatternPage::SETTINGS || delta == 0 ||
        state.selectedPattern >= state.patternCount) return;
    PatternSettings next = state.patternSettingsDraft;
    const int step = coarse ? delta * 10 : delta;
    auto order = [&](common::PlayingOrder o, common::PlayingOrder max) {
        return static_cast<common::PlayingOrder>(
            std::clamp(static_cast<int>(o) + delta, 0, static_cast<int>(max)));
    };
    switch (state.selectedPatternSettingField) {
        case PatternSettingField::GATE_ORDER:
            next.gateOrder = order(next.gateOrder, common::PlayingOrder::PENDULUM);
            break;
        case PatternSettingField::PITCH_ORDER:
            next.pitchOrder = order(next.pitchOrder, common::PlayingOrder::RANDOM);
            break;
        case PatternSettingField::VELOCITY_ORDER:
            next.velocityOrder = order(next.velocityOrder, common::PlayingOrder::RANDOM);
            break;
        case PatternSettingField::SCALE:
            next.scale = static_cast<common::ScaleId>(std::clamp(
                static_cast<int>(next.scale) + delta, 0,
                static_cast<int>(common::ScaleId::MINOR_NATURAL)));
            break;
        case PatternSettingField::ROOT:  // wraps 0..11; coarse has no effect
            next.scaleRoot = static_cast<uint8_t>((next.scaleRoot + delta % 12 + 12) % 12);
            break;
        case PatternSettingField::QUANTIZE:
            next.quantize = static_cast<common::QuantizeMode>(std::clamp(
                static_cast<int>(next.quantize) + delta, 0,
                static_cast<int>(common::QuantizeMode::SKIP)));
            break;
        case PatternSettingField::PROBABILITY:
            next.patternProbability = static_cast<uint8_t>(
                std::clamp(static_cast<int>(next.patternProbability) + step, 0, 100));
            break;
        case PatternSettingField::HUMANIZE:  // 0 == off
            next.humanizeRange = static_cast<uint8_t>(
                std::clamp(static_cast<int>(next.humanizeRange) + step, 0, 64));
            break;
        case PatternSettingField::SEED:  // off, then 0, 1, 2, ...; below 0 clears to off
            if (!next.seedSet) {
                if (delta > 0) { next.seedSet = true; next.seed = 0; }
            } else {
                const long v = static_cast<long>(next.seed) + (coarse ? delta * 16 : delta);
                if (v < 0) { next.seedSet = false; next.seed = 0; }
                else next.seed = static_cast<uint32_t>(v);
            }
            break;
        case PatternSettingField::COUPLING:
            next.coupling = static_cast<common::CouplingMode>(std::clamp(
                static_cast<int>(next.coupling) + delta, 0,
                static_cast<int>(common::CouplingMode::LOCKED)));
            break;
        default: return;
    }
    if (next == state.patternSettingsDraft) return;
    state.patternSettingsDraft = next;
    state.patternSettingsDirty = next != state.patternSettings[state.selectedPattern];
    sendGenParamsFrom(state.selectedPattern, next, state.gateSetOf(state.selectedPattern));
}

void commitPatternSettings(UIState& state) {
    if (state.patternPage != PatternPage::SETTINGS || state.selectedPattern >= state.patternCount) return;
    state.patternSettings[state.selectedPattern] = state.patternSettingsDraft;
    state.patternSettingsDirty = false;
}

void undoPatternSettings(UIState& state) {
    if (!state.patternSettingsDirty) return;
    if (state.selectedPattern < state.patternCount) {
        state.patternSettingsDraft = state.patternSettings[state.selectedPattern];
        sendPatternGenParams(state, state.selectedPattern);
    }
    state.patternSettingsDirty = false;
}

void setSelectedPatternSet(UIState& state, PatternSet patternSet) {
    state.selectedPatternSet = patternSet;
}

void addPattern(UIState& state) {
    if (state.patternCount >= MAX_PATTERNS) return;
    const uint8_t newPattern = state.patternCount;
    // A new pattern references the lowest occupied slot of each library.
    state.patternRefs[newPattern] = PatternRefs{lowestOccupied(state, SetType::GATE),
                                                lowestOccupied(state, SetType::NOTE),
                                                lowestOccupied(state, SetType::VELOCITY)};
    state.patternSettings[newPattern] = PatternSettings{};
    state.patternCount++;
    state.activePatterns |= (1 << newPattern);
    state.selectedPattern = newPattern;
    commands::sendCommand(commands::Command::PATTERN_ADD);
    syncGateSet(state, newPattern);
    syncPitchSet(state, newPattern);
    syncVelocitySet(state, newPattern);
    // core1 starts the pattern on default gen-params; send its settings and its Gate Set's
    // step values.
    sendPatternGenParams(state, newPattern);
    // The new pattern joins the selected Instrument. core1 holds it without a route until
    // this command arrives, so it is silent until its material is in place.
    assignPatternToInstrument(state, state.selectedInstrument, newPattern);
    syncInstrument(state, state.selectedInstrument);
}

void removePattern(UIState& state, uint8_t index) {
    if (state.patternCount <= 1 || index >= state.patternCount) return;
    undoPatternSettings(state);  // a pending draft is dropped while its Pattern still exists

    const uint16_t lowerMask = index == 0 ? 0 : static_cast<uint16_t>((1u << index) - 1);
    const uint16_t lower = state.activePatterns & lowerMask;
    const uint16_t upper = state.activePatterns >> (index + 1);
    state.activePatterns = lower | static_cast<uint16_t>(upper << index);
    // Pending requests and playheads of the higher patterns move down with them; core1 does the same.
    {
        const uint16_t pLower = state.pendingPatterns & lowerMask;
        const uint16_t pUpper = state.pendingPatterns >> (index + 1);
        state.pendingPatterns = static_cast<uint16_t>(pLower | static_cast<uint16_t>(pUpper << index));
        for (uint8_t p = index; p + 1 < MAX_PATTERNS; ++p) {
            state.patternRequestSeq[p] = state.patternRequestSeq[p + 1];
            state.playhead[p] = state.playhead[p + 1];
        }
        state.playhead[MAX_PATTERNS - 1] = 0;
    }
    // Removing a pattern drops only its references; the libraries are untouched.
    for (uint8_t i = index; i + 1 < state.patternCount; i++) {
        state.patternRefs[i] = state.patternRefs[i + 1];
    }
    state.patternRefs[state.patternCount - 1] = PatternRefs{};
    for (uint8_t i = index; i + 1 < state.patternCount; i++) {
        state.patternSettings[i] = state.patternSettings[i + 1];
    }
    state.patternSettings[state.patternCount - 1] = PatternSettings{};
    // Instrument masks shift the same way; core1 does the same inside PATTERN_REMOVE.
    removePatternFromInstruments(state, index);
    state.patternCount--;
    shiftOutPattern(state.saved, index);
    shiftOutPattern(state.undoSlot, index);
    clampInstrumentCursor(state);
    if (state.selectedPattern > index) state.selectedPattern--;
    state.selectedPattern = std::min(state.selectedPattern,
                                     static_cast<uint8_t>(state.patternCount - 1));
    commands::sendCommand(commands::Command::PATTERN_REMOVE, index);
    reloadPatternSettingsDraft(state);
}

void togglePatternActive(UIState& state, uint8_t index) {
    if (index >= state.patternCount) return;
    state.pendingPatterns = static_cast<uint16_t>(state.pendingPatterns & ~(1u << index));  // an immediate edit cancels a pending one
    state.activePatterns ^= (1 << index);
    if (state.activePatterns & (1 << index)) {
        commands::sendCommand(commands::Command::PATTERN_ACTIVATE, index);
    } else {
        commands::sendCommand(commands::Command::PATTERN_DEACTIVATE, index);
    }
}

namespace {

uint8_t& selectedSlotRef(UIState& s, SetType type) {
    switch (type) {
        case SetType::GATE: return s.selectedGateSlot;
        case SetType::NOTE: return s.selectedNoteSlot;
        default:            return s.selectedVelocitySlot;
    }
}

bool draftDirty(const UIState& s, SetType type) {
    switch (type) {
        case SetType::GATE: return s.gateSetDirty;
        case SetType::NOTE: return s.pitchSetDirty;
        default:            return s.velocitySetDirty;
    }
}

void discardDraft(UIState& s, SetType type) {
    switch (type) {
        case SetType::GATE:     restoreGateSetDraft(s); break;
        case SetType::NOTE:     restorePitchSetDraft(s); break;
        default:                restoreVelocitySetDraft(s); break;
    }
}

void beginEdit(UIState& s, SetType type) {
    switch (type) {
        case SetType::GATE:     beginGateSetEdit(s); break;
        case SetType::NOTE:     beginPitchSetEdit(s); break;
        default:                beginVelocitySetEdit(s); break;
    }
}

}  // namespace

void selectSlotsOfSelectedPattern(UIState& state) {
    if (state.selectedPattern >= state.patternCount) return;
    const PatternRefs& refs = state.patternRefs[state.selectedPattern];
    state.selectedGateSlot = refs.gate;
    state.selectedNoteSlot = refs.note;
    state.selectedVelocitySlot = refs.velocity;
}

void openSetView(UIState& state, SetType type, bool fromPattern) {
    if (state.selectedPattern >= state.patternCount) return;
    ViewId target = ViewId::VELOCITY_SET;
    PatternSet kind = PatternSet::VELOCITY;
    if (type == SetType::GATE) { target = ViewId::GATE_SET; kind = PatternSet::GATE; }
    if (type == SetType::NOTE) { target = ViewId::PITCH_SET; kind = PatternSet::PITCH; }
    if (state.currentView == target) return;
    setCurrentView(state, target);  // leave the old view first: drops its uncommitted draft
    state.setContextPattern = fromPattern ? state.selectedPattern : UIState::NO_CONTEXT_PATTERN;
    state.selectedPatternSet = kind;
    selectSlotsOfSelectedPattern(state);
    beginEdit(state, type);
}

void selectSetSlot(UIState& state, SetType type, uint8_t slot) {
    if (!slotOccupied(state, type, slot)) return;
    discardDraft(state, type);  //: leaving a slot drops its uncommitted draft
    selectedSlotRef(state, type) = slot;
    beginEdit(state, type);
    state.setNotice = SetNotice::NONE;
}

void stepSetSlot(UIState& state, SetType type, int direction) {
    selectSetSlot(state, type, nextOccupied(state, type, selectedSlotRef(state, type), direction));
}

void createSetInView(UIState& state, SetType type) {
    uint8_t slot = 0;
    // Check before discarding so a refused create keeps the draft.
    if (occupiedMask(state, type) == 0xFFFF) {
        state.setNotice = SetNotice::LIBRARY_FULL;
        return;
    }
    discardDraft(state, type);
    if (!createSet(state, type, slot)) return;
    selectedSlotRef(state, type) = slot;
    beginEdit(state, type);
    state.setNotice = SetNotice::NONE;
}

void copySetInView(UIState& state, SetType type) {
    uint8_t slot = 0;
    const uint8_t src = selectedSlotRef(state, type);
    if (occupiedMask(state, type) == 0xFFFF) {
        state.setNotice = SetNotice::LIBRARY_FULL;
        return;
    }
    // Copy the committed set; an uncommitted draft is discarded first.
    discardDraft(state, type);
    if (!copySet(state, type, src, slot)) return;
    selectedSlotRef(state, type) = slot;
    beginEdit(state, type);
    state.setNotice = SetNotice::NONE;
}

void deleteSetInView(UIState& state, SetType type) {
    const uint8_t slot = selectedSlotRef(state, type);
    if (!slotOccupied(state, type, slot)) return;
    if (usersOf(state, type, slot) != 0) {
        state.setNotice = SetNotice::IN_USE;
        return;
    }
    if (popcount16(occupiedMask(state, type)) <= 1) {
        state.setNotice = SetNotice::LAST_SET;
        return;
    }
    const uint8_t target = nextOccupied(state, type, slot, +1);
    discardDraft(state, type);  // no users, so nothing is sent
    if (!deleteSet(state, type, slot)) return;
    selectedSlotRef(state, type) = target;
    beginEdit(state, type);
    state.setNotice = SetNotice::NONE;
}

void assignSetRef(UIState& state, uint8_t pattern, SetType type, uint8_t slot) {
    if (pattern >= state.patternCount) return;
    if (!assignRef(state, pattern, type, slot)) {
        return;  // free or out-of-range slot: the previous reference is kept
    }
    // One atomic update for this pattern: the new set's material plus its gen-params, which
    // combine all three of its sets.
    BatchScope batch(2);
    switch (type) {
        case SetType::GATE:     sendGateSet(pattern, state.gateSetOf(pattern)); break;
        case SetType::NOTE:     sendPitchSetConfig(pattern, state.pitchSetOf(pattern)); break;
        default:                sendVelocitySetConfig(pattern, state.velocitySetOf(pattern)); break;
    }
    sendPatternGenParams(state, pattern);
}

void stepSetRef(UIState& state, uint8_t pattern, SetType type, int direction) {
    if (pattern >= state.patternCount) return;
    const PatternRefs& r = state.patternRefs[pattern];
    const uint8_t cur = type == SetType::GATE ? r.gate : type == SetType::NOTE ? r.note : r.velocity;
    assignSetRef(state, pattern, type, nextOccupied(state, type, cur, direction));
}

namespace {

void jumpToPattern(UIState& state, uint8_t pattern) {
    state.gotoPicker.active = false;
    state.selectedPattern = pattern;
    // Leaving a set view discards its uncommitted draft (setCurrentView restores it).
    setCurrentView(state, ViewId::PATTERNS);
}

}  // namespace

void openGotoPattern(UIState& state, SetType type) {
    uint8_t slot = state.selectedGateSlot;
    if (type == SetType::NOTE) slot = state.selectedNoteSlot;
    else if (type == SetType::VELOCITY) slot = state.selectedVelocitySlot;

    const uint16_t users = usersOf(state, type, slot);
    state.setNotice = SetNotice::NONE;
    if (users == 0) {
        state.setNotice = SetNotice::UNUSED;  // 
        return;
    }
    if (popcount16(users) == 1) {
        for (uint8_t p = 0; p < MAX_PATTERNS; ++p) {
            if ((users >> p) & 1u) { jumpToPattern(state, p); return; }  // 
        }
    }
    uint8_t cursor = state.selectedPattern;
    if (!((users >> cursor) & 1u)) {
        cursor = 0;
        while (!((users >> cursor) & 1u)) ++cursor;  // lowest candidate (users != 0)
    }
    state.gotoPicker.active = true;
    state.gotoPicker.type = type;
    state.gotoPicker.candidates = users;
    state.gotoPicker.cursor = cursor;
}

void gotoPickerMove(UIState& state, int direction) {
    GotoPicker& g = state.gotoPicker;
    if (!g.active || g.candidates == 0) return;
    const int step = direction < 0 ? -1 : 1;
    int p = g.cursor;
    for (uint8_t i = 0; i < MAX_PATTERNS; ++i) {
        p = (p + step + MAX_PATTERNS) % MAX_PATTERNS;
        if ((g.candidates >> p) & 1u) { g.cursor = static_cast<uint8_t>(p); return; }
    }
}

void gotoPickerConfirm(UIState& state) {
    if (!state.gotoPicker.active) return;
    jumpToPattern(state, state.gotoPicker.cursor);
}

void gotoPickerCancel(UIState& state) {
    state.gotoPicker.active = false;
}

void restoreSequencerFromState(const UIState& state) {
    // core1 launches with a single default pattern (index 0). Grow its pattern
    // vector to match the restored count using the same command the UI uses
    // when the user adds a pattern.
    for (uint8_t i = 1; i < state.patternCount; i++) {
        commands::sendCommand(commands::Command::PATTERN_ADD);
    }

    // Push each pattern's durable config down the existing sync path. This
    // regenerates the euclidean gate vector and sets pitch/velocity sets on
    // core1, exactly as UIController::initialize seeds pattern 0 today.
    for (uint8_t i = 0; i < state.patternCount; i++) {
        syncGateSet(state, i);
        syncPitchSet(state, i);
        syncVelocitySet(state, i);
        // Generation Parameters ride their own GEN_PARAMS_SET command, not the per-stream sync above. Without this, a boot load left
        // core1 running DEFAULT gen-params while Working State (and the UI)
        // showed the saved ones -- a saved seed/probability/humanize/scale never
        // took effect after reboot (silicon finding).
        sendPatternGenParams(state, i);
    }

    // Align core1's active mask with the restored activePatterns bitmask. Every
    // pattern defaults to active on core1 after PATTERN_ADD, so explicitly
    // activate/deactivate each index to match the saved state.
    for (uint8_t i = 0; i < state.patternCount; i++) {
        if ((state.activePatterns >> i) & 0x1) {
            commands::sendCommand(commands::Command::PATTERN_ACTIVATE, i);
        } else {
            commands::sendCommand(commands::Command::PATTERN_DEACTIVATE, i);
        }
    }

    // Overwrite core1's boot route table with the restored Instruments (free slots are emptied).
    for (uint8_t s = 0; s < MAX_INSTRUMENTS; s++) {
        syncInstrument(state, s);
    }

    commands::sendCommand(commands::Command::BPM_SET, state.bpm);
}

void syncInstrument(const UIState& state, uint8_t slot) {
    if (slot >= MAX_INSTRUMENTS) return;
    commands::sendInstrumentSet(slot, protocolChannelOf(state, slot), effectiveMask(state, slot),
                                state.instruments[slot].muted);
}

namespace {
// An immediate edit of an Instrument also cancels core1's pending change for the slot.
void dropPendingInstrument(UIState& state, uint8_t slot) {
    if (slot < MAX_INSTRUMENTS) {
        state.pendingInstruments = static_cast<uint16_t>(state.pendingInstruments & ~(1u << slot));
    }
}
}  // namespace

void createInstrument(UIState& state) {
    uint8_t slot = 0;
    if (createInstrumentSlot(state, slot)) syncInstrument(state, slot);
}

void deleteInstrument(UIState& state, uint8_t slot) {
    if (deleteInstrumentSlot(state, slot)) syncInstrument(state, slot);
}

void changeInstrumentChannel(UIState& state, uint8_t slot, int direction) {
    if (stepInstrumentChannel(state, slot, direction)) {
        dropPendingInstrument(state, slot);
        syncInstrument(state, slot);
    }
}

void toggleInstrumentMute(UIState& state, uint8_t slot) {
    if (toggleInstrumentMuteFlag(state, slot)) {
        dropPendingInstrument(state, slot);
        syncInstrument(state, slot);
    }
}

void toggleInstrumentPattern(UIState& state, uint8_t slot, uint8_t pattern) {
    if (toggleInstrumentMember(state, slot, pattern)) {
        dropPendingInstrument(state, slot);
        syncInstrument(state, slot);
    }
}

// --- Performance screen: quantized mute and unmute ---

namespace {

static_assert(static_cast<uint8_t>(Quantize::IMMEDIATE) == 0 &&
              static_cast<uint8_t>(Quantize::NEXT_BEAT) == 1 &&
              static_cast<uint8_t>(Quantize::NEXT_BAR) == 2 &&
              static_cast<uint8_t>(Quantize::MANUAL) == commands::kPolicyManual,
              "Quantize values are the sequencer::TimingPolicy values sent over the wire");

// The sequence number a new request gets; 0 is skipped so a fresh state never looks acknowledged.
uint16_t nextRequestSeq(UIState& state) {
    ++state.muteRequestsSent;
    return state.muteRequestsSent;
}

void requestPattern(UIState& state, uint8_t pattern, bool wantActive) {
    state.pendingPatterns = static_cast<uint16_t>(state.pendingPatterns | (1u << pattern));
    state.patternRequestSeq[pattern] = nextRequestSeq(state);
    commands::sendPatternActiveAt(pattern, wantActive, static_cast<uint8_t>(state.quantize));
}

void requestInstrument(UIState& state, uint8_t slot, bool wantMuted) {
    state.pendingInstruments = static_cast<uint16_t>(state.pendingInstruments | (1u << slot));
    state.instrumentRequestSeq[slot] = nextRequestSeq(state);
    const uint16_t mask = wantMuted ? 0 : static_cast<uint16_t>(state.instruments[slot].members &
                                                                ((1u << state.patternCount) - 1u));
    commands::sendInstrumentSet(slot, protocolChannelOf(state, slot), mask, wantMuted,
                                static_cast<uint8_t>(static_cast<uint8_t>(state.quantize) + 1));
}

}  // namespace

void requestPatternMuteToggle(UIState& state, uint8_t pattern) {
    if (pattern >= state.patternCount) return;
    const bool applied = ((state.activePatterns >> pattern) & 1u) != 0;
    const bool pending = ((state.pendingPatterns >> pattern) & 1u) != 0;
    // The state the screen shows is the pending target when there is one. Toggling it asks for
    // the opposite, which for a pending change is the applied state: a cancel.
    state.undoSlot = displayedMuteState(state);
    state.undoValid = true;
    requestPattern(state, pattern, pending ? applied : !applied);
}

void requestInstrumentMuteToggle(UIState& state, uint8_t slot) {
    if (slot >= MAX_INSTRUMENTS || !((state.instrumentOccupied >> slot) & 1u)) return;
    const bool applied = state.instruments[slot].muted;
    const bool pending = ((state.pendingInstruments >> slot) & 1u) != 0;
    state.undoSlot = displayedMuteState(state);
    state.undoValid = true;
    requestInstrument(state, slot, pending ? applied : !applied);
}

void cancelPending(UIState& state) {
    const uint8_t p = state.selectedPattern;
    if (p < state.patternCount && ((state.pendingPatterns >> p) & 1u)) {
        requestPattern(state, p, ((state.activePatterns >> p) & 1u) != 0);
    }
    const uint8_t s = state.selectedInstrument;
    if (s < MAX_INSTRUMENTS && ((state.pendingInstruments >> s) & 1u)) {
        requestInstrument(state, s, state.instruments[s].muted);
    }
}

void cycleQuantize(UIState& state) {
    switch (state.quantize) {
        case Quantize::NEXT_BEAT: state.quantize = Quantize::NEXT_BAR; break;
        case Quantize::NEXT_BAR:  state.quantize = Quantize::IMMEDIATE; break;
        case Quantize::IMMEDIATE: state.quantize = Quantize::MANUAL; break;
        default:                  state.quantize = Quantize::NEXT_BEAT; break;
    }
    state.overlay = Overlay::QUANTIZE;
}

namespace {

uint16_t existingPatternMask(const UIState& s) {
    return s.patternCount >= 16 ? uint16_t{0xFFFF}
                                : static_cast<uint16_t>((1u << s.patternCount) - 1u);
}

}  // namespace

bool applyMuteTarget(UIState& state, const MuteSnapshot& target, bool remember) {
    const MuteSnapshot before = displayedMuteState(state);
    const uint16_t diffPatterns = static_cast<uint16_t>(
        (before.patternsActive ^ target.patternsActive) & existingPatternMask(state));
    const uint16_t diffInstruments = static_cast<uint16_t>(
        (before.instrumentsMuted ^ target.instrumentsMuted) & state.instrumentOccupied);
    if (diffPatterns == 0 && diffInstruments == 0) return false;

    uint8_t count = 0;
    for (uint16_t m = diffPatterns; m != 0; m &= static_cast<uint16_t>(m - 1)) ++count;
    for (uint16_t m = diffInstruments; m != 0; m &= static_cast<uint16_t>(m - 1)) ++count;
    // One batch frame holds core1's tick path, so every request resolves its Boundary from the
    // same timeline position.
    const bool framed = count > 1;
    if (framed) commands::sendCommand(commands::Command::BATCH_BEGIN, count);
    for (uint8_t p = 0; p < MAX_PATTERNS; ++p) {
        if ((diffPatterns >> p) & 1u) requestPattern(state, p, ((target.patternsActive >> p) & 1u) != 0);
    }
    for (uint8_t s = 0; s < MAX_INSTRUMENTS; ++s) {
        if ((diffInstruments >> s) & 1u) requestInstrument(state, s, ((target.instrumentsMuted >> s) & 1u) != 0);
    }
    if (framed) commands::sendCommand(commands::Command::BATCH_END);
    if (remember) {
        state.undoSlot = before;
        state.undoValid = true;
    }
    return true;
}

void undoMute(UIState& state) {
    if (!state.undoValid) return;
    const MuteSnapshot before = displayedMuteState(state);
    const MuteSnapshot target = state.undoSlot;
    if (applyMuteTarget(state, target, false)) {
        state.undoSlot = before;  // a second Undo redoes
        state.overlay = Overlay::UNDO;
    }
}

void revertMutes(UIState& state) {
    MuteSnapshot target = state.saved;
    target.instrumentsMuted = static_cast<uint16_t>(target.instrumentsMuted & state.instrumentOccupied);
    if (applyMuteTarget(state, target, true)) state.overlay = Overlay::REVERT;
}

void soloPattern(UIState& state, uint8_t pattern) {
    if (pattern >= state.patternCount) return;
    MuteSnapshot target = displayedMuteState(state);
    target.patternsActive = static_cast<uint16_t>((1u << pattern) | ~existingPatternMask(state));
    if (applyMuteTarget(state, target, true)) state.overlay = Overlay::SOLO;
}

void soloInstrument(UIState& state, uint8_t slot) {
    if (slot >= MAX_INSTRUMENTS || !((state.instrumentOccupied >> slot) & 1u)) return;
    MuteSnapshot target = displayedMuteState(state);
    target.instrumentsMuted = static_cast<uint16_t>(state.instrumentOccupied & ~(1u << slot));
    if (applyMuteTarget(state, target, true)) state.overlay = Overlay::SOLO;
}

void unmuteAll(UIState& state) {
    MuteSnapshot target;  // every pattern active, no Instrument muted
    if (applyMuteTarget(state, target, true)) state.overlay = Overlay::ALL;
}

void releaseStaged(UIState& state) {
    // Core0 cannot tell staged from timed requests; core1 ignores a release with nothing staged.
    if (state.pendingPatterns == 0 && state.pendingInstruments == 0) return;
    commands::sendCommand(commands::Command::PENDING_RELEASE);
}

bool mirrorMuteState(UIState& state, const MuteTelemetry& t, bool reportPlayhead) {
    bool changed = false;
    // A request counts as acknowledged once core1's counter has reached its sequence number.
    const uint16_t done = static_cast<uint16_t>(t.requestsDone);
    for (uint8_t p = 0; p < MAX_PATTERNS; ++p) {
        const uint16_t bit = static_cast<uint16_t>(1u << p);
        if (!(state.pendingPatterns & bit)) continue;
        if (static_cast<int16_t>(done - state.patternRequestSeq[p]) < 0) continue;  // not seen yet
        if (t.pendingPatternMask & bit) continue;                                   // waiting for its Boundary
        const bool applied = (t.activePatternMask & bit) != 0;
        const bool before = (state.activePatterns & bit) != 0;
        state.pendingPatterns = static_cast<uint16_t>(state.pendingPatterns & ~bit);
        if (applied != before) {
            state.activePatterns = applied ? static_cast<uint16_t>(state.activePatterns | bit)
                                           : static_cast<uint16_t>(state.activePatterns & ~bit);
        }
        changed = true;
    }
    for (uint8_t s = 0; s < MAX_INSTRUMENTS; ++s) {
        const uint16_t bit = static_cast<uint16_t>(1u << s);
        if (!(state.pendingInstruments & bit)) continue;
        if (static_cast<int16_t>(done - state.instrumentRequestSeq[s]) < 0) continue;
        if (t.pendingInstrumentMask & bit) continue;
        state.pendingInstruments = static_cast<uint16_t>(state.pendingInstruments & ~bit);
        state.instruments[s].muted = (t.instrumentMutedMask & bit) != 0;
        changed = true;
    }
    for (uint8_t p = 0; p < MAX_PATTERNS; ++p) {
        if (state.playhead[p] != t.step[p]) {
            state.playhead[p] = t.step[p];
            if (reportPlayhead) changed = true;
        }
    }
    return changed;
}


namespace {

constexpr uint8_t F1_USAGE  = static_cast<uint8_t>(KeyId::F1);
constexpr uint8_t F12_USAGE = static_cast<uint8_t>(KeyId::F12);

// F1 Settings, F2 Performance, F3 Instruments, F4 Patterns, F5 Gate Set, F6 Note Set, F7 Velocity Set: the
// hierarchy of the instrument. Keys past the end of this table are reserved for future views:
// consumed, traced, but without effect.
constexpr ViewId FUNCTION_KEY_VIEWS[] = { ViewId::SETTINGS, ViewId::PERFORMANCE, ViewId::INSTRUMENTS,
                                          ViewId::PATTERNS, ViewId::GATE_SET, ViewId::PITCH_SET,
                                          ViewId::VELOCITY_SET };

bool isFunctionKey(KeyId id) {
    const uint8_t usage = static_cast<uint8_t>(id);
    return usage >= F1_USAGE && usage <= F12_USAGE;
}

// Reserved by key, independent of modifiers, so shift+F1 is swallowed too
// and modified function keys stay available for future global bindings.
bool isReserved(KeyId id) {
    return id == KeyId::SPACE || isFunctionKey(id);
}

// Recognize the global Save_Combo (Ctrl+S) explicitly. Matched on a key press
// with the CTRL modifier bit set (other modifiers are ignored). .
bool isSaveCombo(const events::Event& e) {
    return e.type == events::EventType::KEY_PRESSED &&
           e.data.key.id == KeyId::S &&
           (e.data.key.mods & mod::CTRL) != 0;
}

// Pure intent recorder: flags a save request for the core0 UI loop to drain.
// No flash access, no blocking - the reducer never performs the save itself.
void requestSave(UIState& state) {
    state.saveRequested = true;
}

void applyGlobal(UIState& state, KeyId id) {
    if (id == KeyId::SPACE) {
        setPlaying(state, !state.playing);
        return;
    }
    // F4 is the Patterns view's own key: inside it, it switches between its two pages.
    if (id == KeyId::F4 && state.currentView == ViewId::PATTERNS) {
        togglePatternPage(state);
        return;
    }

    const size_t index = static_cast<size_t>(static_cast<uint8_t>(id) - F1_USAGE);
    if (index < (sizeof(FUNCTION_KEY_VIEWS) / sizeof(FUNCTION_KEY_VIEWS[0]))) {
        switch (FUNCTION_KEY_VIEWS[index]) {
            // A set view needs its draft begun, so it goes through openSetView.
            case ViewId::GATE_SET:     openSetView(state, SetType::GATE); break;
            case ViewId::PITCH_SET:    openSetView(state, SetType::NOTE); break;
            case ViewId::VELOCITY_SET: openSetView(state, SetType::VELOCITY); break;
            default:                   setCurrentView(state, FUNCTION_KEY_VIEWS[index]); break;
        }
    } else {
        printf("F%u pressed - no view bound\n", static_cast<unsigned>(index + 1));
    }
}

} // namespace

void reduce(UIState& state, const events::Event& event, ui::IView* activeView) {
    if (isSaveCombo(event)) {
        requestSave(state);         // record intent; UI loop performs the save
        return;                     // consumed globally; never routed to a view
    }

    if (isReserved(event.data.key.id)) {
        if (event.type == events::EventType::KEY_PRESSED &&
            event.data.key.mods == mod::NONE) {
            applyGlobal(state, event.data.key.id);
        }
        return;    // consumed either way - never reaches a view
    }

    // While the go-to picker is open it owns the keyboard: move, confirm, cancel; every other
    // key is consumed so the set underneath cannot change (design section 4).
    if (state.gotoPicker.active) {
        const bool pressed = event.type == events::EventType::KEY_PRESSED;
        const bool movable = pressed || event.type == events::EventType::KEY_HELD;
        switch (combo(event.data.key.id, event.data.key.mods)) {
            case combo(KeyId::LEFT):
            case combo(KeyId::UP):    if (movable) gotoPickerMove(state, -1); break;
            case combo(KeyId::RIGHT):
            case combo(KeyId::DOWN):  if (movable) gotoPickerMove(state, +1); break;
            case combo(KeyId::ENTER): if (pressed) gotoPickerConfirm(state); break;
            case combo(KeyId::ESCAPE): if (pressed) gotoPickerCancel(state); break;
            default: break;
        }
        return;
    }

    // Ctrl+G in a set view: go to a pattern that uses the selected set.
    if (event.type == events::EventType::KEY_PRESSED &&
        combo(event.data.key.id, event.data.key.mods) == combo(KeyId::G, mod::CTRL)) {
        switch (state.currentView) {
            case ViewId::GATE_SET:     openGotoPattern(state, SetType::GATE); return;
            case ViewId::PITCH_SET:    openGotoPattern(state, SetType::NOTE); return;
            case ViewId::VELOCITY_SET: openGotoPattern(state, SetType::VELOCITY); return;
            default: break;
        }
    }

    if (activeView) {
        activeView->handleEvent(state, event);
    }
}

// The per-step gates a gate set plays: its own gateStates, or the Euclidean seed when they were
// never written (a fresh set is generated when it is sent, see expandGateStates).
GateSetConfig playedGateSet(const GateSetConfig& config) {
    GateSetConfig shown = config;
    if (gateStatesUnset(shown)) regenerateGateStates(shown);
    return shown;
}

} // namespace ui::state
