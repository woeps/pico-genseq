#include "PitchSetView.h"
#include "../state/Reducer.h"
#include "SetViewCommon.h"
#include "../state/UIState.h"
#include "../Types.h"
#include "../../common/Scale.h"
#include <cstdio>

namespace ui {

namespace {

// MIDI note name tables (MIDI 60 = C4, sharps)
constexpr char NOTE_LETTERS[] = {'c', 'c', 'd', 'd', 'e', 'f', 'f', 'g', 'g', 'a', 'a', 'b'};
constexpr bool NOTE_SHARPS[]  = {false, true, false, true, false, false, true, false, true, false, true, false};

void midiToNoteName(uint8_t midi, char (&out)[4]) {
    const int octave = (midi / 12) - 1;  // MIDI 60 -> octave 4, range -1..9
    const uint8_t noteIndex = midi % 12;
    out[0] = NOTE_LETTERS[noteIndex];
    out[2] = NOTE_SHARPS[noteIndex] ? '#' : ' ';
    if (octave < 0) {
        out[1] = '1';
        out[3] = '-';
    } else {
        out[1] = static_cast<char>('0' + octave);
        out[3] = ' ';
    }
}

} // namespace

PitchSetView::PitchSetView(hardware::LedMatrix& ledMatrix)
    : ledMatrix(ledMatrix) {}

void PitchSetView::onEnter()
{
    printf("Entering Pitch Set View\n");
    ledMatrix.clear();
}

void PitchSetView::handleEvent(state::UIState& state, const events::Event& event)
{
    if (event.type != events::EventType::KEY_PRESSED &&
        event.type != events::EventType::KEY_HELD) {
        return;
    }

    state::UIState& newState = state;  // in-place: no 1.4KB copy
    const bool isPressed = event.type == events::EventType::KEY_PRESSED;
    if (handleSetLibraryKey(newState, state::SetType::NOTE, event)) return;
    const bool coarse = (event.data.key.mods & mod::SHIFT) != 0;
    switch (combo(event.data.key.id, event.data.key.mods & ~mod::SHIFT)) {
        case combo(KeyId::LEFT):  state::movePitchSetField(newState, -1); break;
        case combo(KeyId::RIGHT): state::movePitchSetField(newState, 1); break;
        case combo(KeyId::UP):    state::adjustPitchSetValue(newState, 1, coarse); break;
        case combo(KeyId::DOWN):  state::adjustPitchSetValue(newState, -1, coarse); break;
        case combo(KeyId::ENTER):
            if (isPressed) state::commitPitchSetEdit(newState);
            break;
        case combo(KeyId::ESCAPE):
            if (!isPressed) break;
            if (state.pitchSetDirty) {
                state::undoPitchSetEdit(newState);
            } else {
                state::setCurrentView(newState, state::ViewId::PATTERNS);
            }
            break;
        default: break;
    }
    return;
}

void PitchSetView::render(const state::UIState& state)
{
    ledMatrix.clear();
    const uint8_t field = state.selectedPitchSetField;
    const auto& draft = state.pitchSetDraft;

    if (field == state::PITCH_SET_FIELD_COUNT) {
        ledMatrix.drawLabel("Cnt", 0xFFFFEE00);
        ledMatrix.drawNumber(draft.count, 0xFFFF0011);
    } else {
        const uint8_t pitchIndex = field - state::PITCH_SET_FIELD_PITCH_BASE;
        if (pitchIndex < draft.count) {
            char noteName[4];
            midiToNoteName(draft.pitches[pitchIndex], noteName);
            ledMatrix.drawNote(noteName, 0xFFFF0011);
            char posLabel[4] = {'p', '\0', '\0', '\0'};
            if (pitchIndex < 10) {
                posLabel[1] = static_cast<char>('0' + pitchIndex);
            } else {
                posLabel[1] = '1';
                posLabel[2] = static_cast<char>('0' + pitchIndex - 10);
            }
            ledMatrix.drawLabel(posLabel, 0xFFFFEE00);

            // Read-only scale-membership cue (R8): the scale comes from the Pattern the editor
            // was opened from. Hidden without one (F4 to F6) or while the scale is CHROMATIC.
            // Computed with the same common::scale library the sequencer uses at emission, so
            // the cue and the audible result never disagree. Pixel (14,0) is distinct from the
            // dirty-draft pixel at (15,0).
            if (state.setContextPattern < state.patternCount) {
                const state::PatternSettings& ps = state.patternSettings[state.setContextPattern];
                if (ps.scale != common::ScaleId::CHROMATIC) {
                    const uint16_t mask = common::scale::membershipMask(ps.scale, ps.scaleRoot);
                    const bool inScale = common::scale::inScale(mask, draft.pitches[pitchIndex]);
                    // Green = in scale, red = out of scale (pixels are 0x00GGRRBB).
                    ledMatrix.setPixel(14, 0, inScale ? 0x00FF0000 : 0x0000FF00);
                }
            }
        }
    }
    if (state.pitchSetDirty) ledMatrix.setPixel(15, 0, 0x0000FF00);
    drawSetOverlay(ledMatrix, state, state::SetType::NOTE);
}

} // namespace ui
