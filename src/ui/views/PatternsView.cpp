#include "PatternsView.h"
#include "../state/Reducer.h"
#include "../state/SetLibrary.h"
#include "../state/Instruments.h"
#include "../Types.h"
#include <cstdio>

namespace ui {

namespace {

// Field labels fill the whole 4-glyph label row, so they carry no terminator.
constexpr char FIELD_LABELS[static_cast<uint8_t>(state::PatternSettingField::COUNT)][4] = {
    {'G', 'O', 'r', 'd'}, {'P', 'O', 'r', 'd'}, {'V', 'O', 'r', 'd'}, {'S', 'c', 'l', ' '},
    {'R', 'o', 'o', 't'}, {'Q', 'n', 't', ' '}, {'P', 'r', 'b', ' '}, {'H', 'u', 'm', ' '},
    {'S', 'e', 'e', 'd'}, {'C', 'p', 'l', ' '},
};
constexpr char ORDER_LABELS[4][4] = {"Fwd", "Bwd", "Pnd", "Rnd"};
constexpr char SCALE_LABELS[3][4] = {"cro", "maj", "min"};
constexpr char QUANTIZE_LABELS[4][4] = {"nea", "dwn", "up ", "skp"};
constexpr char ROOT_LETTERS[] = {'c', 'c', 'd', 'd', 'e', 'f', 'f', 'g', 'g', 'a', 'a', 'b'};
constexpr bool ROOT_SHARPS[] = {false, true, false, true, false, false, true, false, true, false, true, false};

constexpr uint32_t LABEL_COLOR = 0xFFFFEE00;
constexpr uint32_t VALUE_COLOR = 0xFFFF0011;

}  // namespace

PatternsView::PatternsView(hardware::LedMatrix& ledMatrix)
    : ledMatrix(ledMatrix) {}

void PatternsView::onEnter()
{
    printf("Entering Patterns View\n");
    ledMatrix.clear();
}

void PatternsView::handleEvent(state::UIState& state, const events::Event& event)
{
    if (event.type != events::EventType::KEY_PRESSED &&
        event.type != events::EventType::KEY_HELD) {
        return;
    }

    state::UIState& newState = state;  // in-place: no 1.4KB copy
    const bool isPressed = event.type == events::EventType::KEY_PRESSED;
    const bool isPattern = state.selectedPattern < state.patternCount;
    const uint8_t maxPattern = state.patternCount < state::MAX_PATTERNS
        ? state.patternCount
        : state::MAX_PATTERNS - 1;

    if (state.patternPage == state::PatternPage::SETTINGS) {
        // Settings page: the vocabulary of the Set editors. Ctrl+arrows and Delete fall through
        // to the grid handling below (they change the selected Pattern, which drops the draft).
        const bool coarse = (event.data.key.mods & mod::SHIFT) != 0;
        bool handled = true;
        switch (combo(event.data.key.id, event.data.key.mods & ~mod::SHIFT)) {
            case combo(KeyId::LEFT):  state::movePatternSettingField(newState, -1); break;
            case combo(KeyId::RIGHT): state::movePatternSettingField(newState, 1); break;
            case combo(KeyId::UP):    state::adjustPatternSetting(newState, 1, coarse); break;
            case combo(KeyId::DOWN):  state::adjustPatternSetting(newState, -1, coarse); break;
            case combo(KeyId::ENTER):
                if (isPressed) state::commitPatternSettings(newState);
                break;
            case combo(KeyId::ESCAPE):
                if (!isPressed) break;
                if (state.patternSettingsDirty) state::undoPatternSettings(newState);
                else state::togglePatternPage(newState);
                break;
            case combo(KeyId::TAB):
                if (isPressed) state::togglePatternPage(newState);
                break;
            default: handled = false; break;
        }
        if (handled) return;
    } else if (isPressed && combo(event.data.key.id, event.data.key.mods) == combo(KeyId::TAB)) {
        state::togglePatternPage(newState);
        return;
    }

    switch (combo(event.data.key.id, event.data.key.mods)) {
        case combo(KeyId::UP):
            if (isPattern && state.selectedPatternSet == state::PatternSet::VELOCITY) {
                state::setSelectedPatternSet(newState, state::PatternSet::GATE);
            }
            break;
        case combo(KeyId::DOWN):
            if (isPattern && state.selectedPatternSet == state::PatternSet::GATE) {
                state::setSelectedPatternSet(newState, state::PatternSet::VELOCITY);
            }
            break;
        case combo(KeyId::LEFT):
            if (isPattern && state.selectedPatternSet == state::PatternSet::PITCH) {
                state::setSelectedPatternSet(newState, state::PatternSet::GATE);
            }
            break;
        case combo(KeyId::RIGHT):
            if (isPattern && state.selectedPatternSet == state::PatternSet::GATE) {
                state::setSelectedPatternSet(newState, state::PatternSet::PITCH);
            }
            break;
        case combo(KeyId::UP, mod::CTRL): {
            int index = state.selectedPattern - GRID_COLS;
            if (index < 0) index = 0;
            state::setSelectedPattern(newState, static_cast<uint8_t>(index));
            break;
        }
        case combo(KeyId::DOWN, mod::CTRL): {
            int index = state.selectedPattern + GRID_COLS;
            if (index > maxPattern) index = maxPattern;
            state::setSelectedPattern(newState, static_cast<uint8_t>(index));
            break;
        }
        case combo(KeyId::LEFT, mod::CTRL): {
            int index = state.selectedPattern - 1;
            if (index < 0) index = 0;
            state::setSelectedPattern(newState, static_cast<uint8_t>(index));
            break;
        }
        case combo(KeyId::RIGHT, mod::CTRL): {
            int index = state.selectedPattern + 1;
            if (index > maxPattern) index = maxPattern;
            state::setSelectedPattern(newState, static_cast<uint8_t>(index));
            break;
        }
        case combo(KeyId::LEFT, mod::SHIFT):
        case combo(KeyId::RIGHT, mod::SHIFT): {
            // Step the selected pattern's reference of the highlighted set type (R5.2).
            if (!isPattern) break;
            const state::SetType type =
                state.selectedPatternSet == state::PatternSet::GATE ? state::SetType::GATE
                : state.selectedPatternSet == state::PatternSet::PITCH ? state::SetType::NOTE
                                                                       : state::SetType::VELOCITY;
            state::stepSetRef(newState, state.selectedPattern, type,
                              event.data.key.id == KeyId::LEFT ? -1 : +1);
            break;
        }
        case combo(KeyId::ENTER):
            if (!isPressed) break;
            if (!isPattern) {
                state::addPattern(newState);
                break;
            }
            // Open the set the selected pattern references (R4.2).
            if (state.selectedPatternSet == state::PatternSet::GATE) {
                state::openSetView(newState, state::SetType::GATE, true);
            } else if (state.selectedPatternSet == state::PatternSet::PITCH) {
                state::openSetView(newState, state::SetType::NOTE, true);
            } else {
                state::openSetView(newState, state::SetType::VELOCITY, true);
            }
            break;
        case combo(KeyId::DELETE_KEY):
            if (isPressed && isPattern) state::removePattern(newState, state.selectedPattern);
            break;
        default: break;
    }

    return;
}

void PatternsView::renderSettings(const state::UIState& state)
{
    const state::PatternSettings& d = state.patternSettingsDraft;
    const auto field = state.selectedPatternSettingField;
    ledMatrix.drawLabel(FIELD_LABELS[static_cast<uint8_t>(field)], LABEL_COLOR);
    using F = state::PatternSettingField;
    switch (field) {
        case F::GATE_ORDER:     ledMatrix.drawValueText(ORDER_LABELS[static_cast<uint8_t>(d.gateOrder)], VALUE_COLOR); break;
        case F::PITCH_ORDER:    ledMatrix.drawValueText(ORDER_LABELS[static_cast<uint8_t>(d.pitchOrder)], VALUE_COLOR); break;
        case F::VELOCITY_ORDER: ledMatrix.drawValueText(ORDER_LABELS[static_cast<uint8_t>(d.velocityOrder)], VALUE_COLOR); break;
        case F::SCALE:          ledMatrix.drawValueText(SCALE_LABELS[static_cast<uint8_t>(d.scale)], VALUE_COLOR); break;
        case F::ROOT: {
            // drawNote layout: [0] letter, [2] sharp marker.
            const char name[4] = {ROOT_LETTERS[d.scaleRoot % 12], ' ', ROOT_SHARPS[d.scaleRoot % 12] ? '#' : ' ', ' '};
            ledMatrix.drawNote(name, VALUE_COLOR);
            break;
        }
        case F::QUANTIZE:       ledMatrix.drawValueText(QUANTIZE_LABELS[static_cast<uint8_t>(d.quantize)], VALUE_COLOR); break;
        case F::PROBABILITY:    ledMatrix.drawNumber(d.patternProbability, VALUE_COLOR); break;
        case F::HUMANIZE:       ledMatrix.drawNumber(d.humanizeRange, VALUE_COLOR); break;
        case F::SEED:
            if (d.seedSet) ledMatrix.drawNumber(static_cast<uint8_t>(d.seed & 0xFF), VALUE_COLOR);
            else ledMatrix.drawValueText("off", VALUE_COLOR);  // "no seed" differs from seed 0
            break;
        case F::COUPLING:
            ledMatrix.drawValueText(d.coupling == common::CouplingMode::LOCKED ? "Lck" : "Ind", VALUE_COLOR);
            break;
        default: break;
    }
    // Which Pattern is edited: the grid's 5-column layout as one pixel per Pattern (every third
    // column, every second row from row 11); the selected Pattern is bright.
    for (uint8_t i = 0; i < state.patternCount; i++) {
        const uint8_t x = (i % GRID_COLS) * (SQUARE_SIZE + GRID_GAP);
        const uint8_t y = MAP_ROW_BASE + (i / GRID_COLS) * 2;
        const uint32_t color = i == state.selectedPattern ? COLOR_SELECTED
                             : (state.activePatterns & (1 << i)) ? COLOR_ACTIVE : COLOR_INACTIVE;
        ledMatrix.setPixel(x, y, color);
    }
    if (state.patternSettingsDirty) ledMatrix.setPixel(15, 0, 0x0000FF00);  // as in the Set editors
}

void PatternsView::render(const state::UIState& state)
{
    ledMatrix.clear();
    if (state.patternPage == state::PatternPage::SETTINGS) {
        renderSettings(state);
        return;
    }
    ledMatrix.drawLabel("PTN", 0xFFFFEE00);

    const uint8_t slotsToShow = state.patternCount < state::MAX_PATTERNS
        ? state.patternCount + 1
        : state::MAX_PATTERNS;

    for (uint8_t i = 0; i < slotsToShow; i++) {
        const uint8_t col = i % GRID_COLS;
        const uint8_t row = i / GRID_COLS;
        const uint8_t x = GRID_START_X + col * (SQUARE_SIZE + GRID_GAP);
        const uint8_t y = GRID_START_Y + row * (SQUARE_SIZE + GRID_GAP);
        const bool isNewSlot = i == state.patternCount;

        if (isNewSlot) {
            for (uint8_t dx = 0; dx < SQUARE_SIZE; dx++) {
                ledMatrix.setPixel(x + dx, y + SQUARE_SIZE - 1, COLOR_NEW_SLOT);
            }
            if (i == state.selectedPattern) {
                ledMatrix.setPixel(x + SQUARE_SIZE - 1, y + SQUARE_SIZE - 1, COLOR_SELECTED);
            }
            continue;
        }

        const uint32_t color = state.activePatterns & (1 << i)
            ? COLOR_ACTIVE
            : COLOR_INACTIVE;
        // A pattern in the selected Instrument is a full cell. A pattern that is not keeps only
        // its top-left pixel, and a pattern in no Instrument at all adds a magenta top-right
        // pixel (it is silent).
        const bool member = (state.instruments[state.selectedInstrument].members >> i) & 1u;
        const bool unassigned = state::instrumentsOf(state, i) == 0;
        for (uint8_t dy = 0; dy < SQUARE_SIZE; dy++) {
            for (uint8_t dx = 0; dx < SQUARE_SIZE; dx++) {
                const bool lit = member || (dx == 0 && dy == 0);
                ledMatrix.setPixel(x + dx, y + dy, lit ? color : 0);
            }
        }
        if (!member && unassigned) ledMatrix.setPixel(x + SQUARE_SIZE - 1, y, COLOR_UNASSIGNED);
        if (i != state.selectedPattern) continue;

        uint8_t selectedX = x;
        uint8_t selectedY = y;
        if (state.selectedPatternSet == state::PatternSet::PITCH) {
            selectedX++;
        } else if (state.selectedPatternSet == state::PatternSet::VELOCITY) {
            selectedY++;
        }
        ledMatrix.setPixel(selectedX, selectedY, COLOR_SELECTED);
    }

    // Set references of the selected pattern (R5.1): rows 13/14/15 are the gate / note /
    // velocity maps, one pixel per slot. Occupied slots are dim; the slot the pattern
    // references is bright.
    if (state.selectedPattern < state.patternCount) {
        const state::PatternRefs& refs = state.patternRefs[state.selectedPattern];
        const state::SetType types[3] = {state::SetType::GATE, state::SetType::NOTE,
                                         state::SetType::VELOCITY};
        const uint8_t refSlot[3] = {refs.gate, refs.note, refs.velocity};
        for (uint8_t t = 0; t < 3; ++t) {
            const uint16_t occupied = state::occupiedMask(state, types[t]);
            for (uint8_t slot = 0; slot < state::SET_LIBRARY_SIZE; ++slot) {
                if (!((occupied >> slot) & 1u)) continue;
                ledMatrix.setPixel(slot, REF_ROW_BASE + t,
                                   slot == refSlot[t] ? COLOR_SELECTED : COLOR_SLOT_OCCUPIED);
            }
        }
    }
}

} // namespace ui
