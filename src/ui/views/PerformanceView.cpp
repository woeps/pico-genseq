#include "PerformanceView.h"
#include "InstrumentsView.h"
#include "../state/Instruments.h"
#include "../state/Reducer.h"
#include "../Types.h"

namespace ui {

namespace {

// A pattern is drawn as muted when its active flag is off, or when every Instrument that plays
// it is muted.
bool patternMuted(const state::UIState& s, uint8_t p) {
    if (!((s.activePatterns >> p) & 1u)) return true;
    const uint16_t slots = state::instrumentsOf(s, p);
    if (slots == 0) return false;
    for (uint8_t i = 0; i < state::MAX_INSTRUMENTS; ++i) {
        if (((slots >> i) & 1u) && !s.instruments[i].muted) return false;
    }
    return true;
}

}  // namespace

PerformanceView::PerformanceView(hardware::LedMatrix& ledMatrix) : ledMatrix(ledMatrix) {}

uint32_t PerformanceView::scaled(uint32_t color, uint8_t percent) {
    uint32_t out = 0;
    for (uint8_t shift = 0; shift < 32; shift += 8) {
        const uint32_t byte = (color >> shift) & 0xFFu;
        out |= ((byte * percent) / 100u) << shift;
    }
    return out;
}

void PerformanceView::onEnter()
{
    ledMatrix.clear();
}

void PerformanceView::handleEvent(state::UIState& state, const events::Event& event)
{
    const bool pressed = event.type == events::EventType::KEY_PRESSED;
    const bool repeat = pressed || event.type == events::EventType::KEY_HELD;
    if (!repeat) return;

    switch (combo(event.data.key.id, event.data.key.mods)) {
        case combo(KeyId::UP):
            if (state.selectedPattern > 0 && state.selectedPattern <= state.patternCount) {
                state::setSelectedPattern(state, static_cast<uint8_t>(state.selectedPattern - 1));
            }
            break;
        case combo(KeyId::DOWN):
            if (state.selectedPattern + 1 < state.patternCount) {
                state::setSelectedPattern(state, static_cast<uint8_t>(state.selectedPattern + 1));
            }
            break;
        case combo(KeyId::LEFT, mod::CTRL):  state::selectInstrumentStep(state, -1); break;
        case combo(KeyId::RIGHT, mod::CTRL): state::selectInstrumentStep(state, +1); break;
        case combo(KeyId::M):
            if (pressed) state::requestPatternMuteToggle(state, state.selectedPattern);
            break;
        case combo(KeyId::M, mod::SHIFT):
            if (pressed) state::requestInstrumentMuteToggle(state, state.selectedInstrument);
            break;
        case combo(KeyId::Q):
            if (pressed) state::cycleQuantize(state);
            break;
        case combo(KeyId::Q, mod::SHIFT):
            if (pressed) state::releaseStaged(state);
            break;
        case combo(KeyId::U):
            if (pressed) state::undoMute(state);
            break;
        case combo(KeyId::U, mod::SHIFT):
            if (pressed) state::revertMutes(state);
            break;
        case combo(KeyId::S):
            if (pressed) state::soloPattern(state, state.selectedPattern);
            break;
        case combo(KeyId::S, mod::SHIFT):
            if (pressed) state::soloInstrument(state, state.selectedInstrument);
            break;
        case combo(KeyId::A):
            if (pressed) state::unmuteAll(state);
            break;
        case combo(KeyId::ESCAPE):
            if (pressed) state::cancelPending(state);
            break;
        case combo(KeyId::ENTER):
            if (pressed && state.selectedPattern < state.patternCount) {
                state::setCurrentView(state, state::ViewId::PATTERNS);
            }
            break;
        default: break;
    }
}

void PerformanceView::render(const state::UIState& state)
{
    const state::InstrumentConfig& inst = state.instruments[state.selectedInstrument];

    // Pattern rows: all 16 columns of all 15 rows every time, so nothing stale is left behind.
    for (uint8_t p = 0; p < state::MAX_PATTERNS; ++p) {
        const bool exists = p < state.patternCount;
        const bool muted = exists && patternMuted(state, p);
        const state::GateSetConfig gates = exists ? state::playedGateSet(state.gateSetOf(p))
                                                  : state::GateSetConfig{};
        const uint8_t steps = !exists ? 0 : (gates.steps < COLUMNS ? gates.steps : COLUMNS);
        const uint8_t level = p == state.selectedPattern ? LEVEL_SELECTED
                            : ((inst.members >> p) & 1u) ? LEVEL_IN_INSTRUMENT : LEVEL_OTHER;
        for (uint8_t x = 0; x < COLUMNS; ++x) {
            uint32_t color = 0;
            if (x < steps) {
                if (x == state.playhead[p]) {
                    color = muted ? scaled(COLOR_PLAYHEAD, 50) : COLOR_PLAYHEAD;
                } else if (gates.gateStates[x]) {
                    color = muted ? COLOR_MUTED_STEP : COLOR_GATE_ON;
                }
            }
            ledMatrix.setPixel(x, p, scaled(color, level));
        }
        // A pending change blinks the first pixel, in the colour of what will happen.
        if (exists && state.blinkOn && ((state.pendingPatterns >> p) & 1u)) {
            const bool appliedActive = ((state.activePatterns >> p) & 1u) != 0;
            ledMatrix.setPixel(0, p, appliedActive ? COLOR_PENDING_OFF : COLOR_PENDING_ON);
        }
    }

    // Instrument strip.
    for (uint8_t s = 0; s < state::MAX_INSTRUMENTS; ++s) {
        uint32_t color = 0;
        if ((state.instrumentOccupied >> s) & 1u) {
            if (s == state.selectedInstrument) color = InstrumentsView::COLOR_STRIP_SELECTED;
            else color = state.instruments[s].muted ? InstrumentsView::COLOR_STRIP_MUTED
                                                    : InstrumentsView::COLOR_STRIP_OCCUPIED;
            if (state.blinkOn && ((state.pendingInstruments >> s) & 1u)) {
                color = state.instruments[s].muted ? COLOR_PENDING_ON : COLOR_PENDING_OFF;
            }
        }
        ledMatrix.setPixel(s, STRIP_ROW, color);
    }

    // The applied mute flags differ from the saved ones. Instrument slot 15 owns this pixel, so
    // the marker only shows while that slot is free.
    if (!((state.instrumentOccupied >> (state::MAX_INSTRUMENTS - 1)) & 1u) &&
        state::appliedMuteState(state) != state.saved) {
        ledMatrix.setPixel(MARKER_X, MARKER_Y, COLOR_UNSAVED);
    }

    // A confirmation or the quantize setting, shown over the top rows for a moment.
    if (state.overlay != state::Overlay::NONE) {
        for (uint8_t y = 0; y < 5; ++y) {
            for (uint8_t x = 0; x < COLUMNS; ++x) ledMatrix.setPixel(x, y, 0);
        }
        const char* text = "bea";
        switch (state.overlay) {
            case state::Overlay::UNDO:   text = "und"; break;
            case state::Overlay::REVERT: text = "rev"; break;
            case state::Overlay::SOLO:   text = "sol"; break;
            case state::Overlay::ALL:    text = "all"; break;
            default:
                text = state.quantize == state::Quantize::NEXT_BAR ? "bar"
                     : state.quantize == state::Quantize::IMMEDIATE ? "imm"
                     : state.quantize == state::Quantize::MANUAL ? "man" : "bea";
                break;
        }
        const char label[4] = {text[0], text[1], text[2], '\0'};
        ledMatrix.drawLabel(label, COLOR_OVERLAY);
    }
}

} // namespace ui
