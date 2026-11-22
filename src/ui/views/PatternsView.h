#pragma once

#include "IView.h"
#include "../hardware/LedMatrix.h"

namespace ui {

class PatternsView : public IView {
public:
    PatternsView(hardware::LedMatrix& ledMatrix);

    void onEnter() override;
    void handleEvent(state::UIState& state, const events::Event& event) override;
    void render(const state::UIState& state) override;

private:
    void renderSettings(const state::UIState& state);
    hardware::LedMatrix& ledMatrix;

    static constexpr uint8_t GRID_COLS = 5;
    static constexpr uint8_t GRID_ROWS = 3;
    static constexpr uint8_t SQUARE_SIZE = 2;
    static constexpr uint8_t GRID_GAP = 1;
    static constexpr uint8_t GRID_START_X = 0;
    static constexpr uint8_t GRID_START_Y = 5;
//                                             0xXXGGRRBB
    static constexpr uint32_t COLOR_ACTIVE   = 0x0000FF00;
    static constexpr uint32_t COLOR_INACTIVE = 0x000000FF;
    static constexpr uint32_t COLOR_SELECTED = 0x00FFFFFF;
    static constexpr uint32_t COLOR_NEW_SLOT = 0x00FFFF00;
    static constexpr uint32_t COLOR_UNASSIGNED = 0x0000FFFF;  // magenta: pattern in no Instrument
    static constexpr uint32_t COLOR_SLOT_OCCUPIED = 0x00200000;
    static constexpr uint8_t MAP_ROW_BASE = 11;  // settings page: Pattern map rows 11, 13, 15
    static constexpr uint8_t REF_ROW_BASE = 13;  // rows 13..15: gate, note, velocity maps
};

} // namespace ui
