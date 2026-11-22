#include "VelocitySetView.h"
#include "../state/Reducer.h"
#include "SetViewCommon.h"
#include "../state/UIState.h"
#include "../Types.h"
#include <cstdio>

namespace ui {

namespace {

} // namespace

VelocitySetView::VelocitySetView(hardware::LedMatrix& ledMatrix)
    : ledMatrix(ledMatrix) {}

void VelocitySetView::onEnter()
{
    printf("Entering Velocity Set View\n");
    ledMatrix.clear();
}

void VelocitySetView::handleEvent(state::UIState& state, const events::Event& event)
{
    if (event.type != events::EventType::KEY_PRESSED &&
        event.type != events::EventType::KEY_HELD) {
        return;
    }

    state::UIState& newState = state;  // in-place: no 1.4KB copy
    const bool isPressed = event.type == events::EventType::KEY_PRESSED;
    if (handleSetLibraryKey(newState, state::SetType::VELOCITY, event)) return;
    const bool coarse = (event.data.key.mods & mod::SHIFT) != 0;
    switch (combo(event.data.key.id, event.data.key.mods & ~mod::SHIFT)) {
        case combo(KeyId::LEFT):  state::moveVelocitySetField(newState, -1); break;
        case combo(KeyId::RIGHT): state::moveVelocitySetField(newState, 1); break;
        case combo(KeyId::UP):    state::adjustVelocitySetValue(newState, 1, coarse); break;
        case combo(KeyId::DOWN):  state::adjustVelocitySetValue(newState, -1, coarse); break;
        case combo(KeyId::ENTER):
            if (isPressed) state::commitVelocitySetEdit(newState);
            break;
        case combo(KeyId::ESCAPE):
            if (!isPressed) break;
            if (state.velocitySetDirty) {
                state::undoVelocitySetEdit(newState);
            } else {
                state::setCurrentView(newState, state::ViewId::PATTERNS);
            }
            break;
        default: break;
    }
    return;
}

void VelocitySetView::render(const state::UIState& state)
{
    ledMatrix.clear();
    const uint8_t field = state.selectedVelocitySetField;
    const auto& draft = state.velocitySetDraft;

    if (field == state::VELOCITY_SET_FIELD_COUNT) {
        ledMatrix.drawLabel("Cnt", 0xFFFFEE00);
        ledMatrix.drawNumber(draft.count, 0xFFFF0011);
    } else {
        const uint8_t velIndex = field - state::VELOCITY_SET_FIELD_VELOCITY_BASE;
        if (velIndex < draft.count) {
            ledMatrix.drawNumber(draft.velocities[velIndex], 0xFFFF0011);
            char posLabel[4] = {'v', '\0', '\0', '\0'};
            if (velIndex < 10) {
                posLabel[1] = static_cast<char>('0' + velIndex);
            } else {
                posLabel[1] = '1';
                posLabel[2] = static_cast<char>('0' + velIndex - 10);
            }
            ledMatrix.drawLabel(posLabel, 0xFFFFEE00);
        }
    }
    if (state.velocitySetDirty) ledMatrix.setPixel(15, 0, 0x0000FF00);
    drawSetOverlay(ledMatrix, state, state::SetType::VELOCITY);
}

} // namespace ui
