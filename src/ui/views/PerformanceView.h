#pragma once

#include "IView.h"
#include "../hardware/LedMatrix.h"

namespace ui {

// Performance view (F2). The first view after boot: every pattern as a live row of gate steps,
// and the Instrument strip on the bottom row.
//
// Matrix layout (16 x 16):
//   rows 0-14   pattern N on row N-1, one pixel per gate step (step 0 in column 0, at most 16
//               are shown); gate on = green, off = dark, the playhead = white. A muted pattern
//               is drawn in dim red.
//               The selected pattern's row is at full brightness, rows of patterns that play on
//               the selected Instrument at 60 %, all other rows faint.
//   row 15      Instrument strip, one pixel per slot (as in the INSTRUMENTS view)
// A mute or unmute that waits for its Boundary blinks the row's first pixel (the Instrument's
// strip pixel): green for an unmute, red for a mute.
//
// Keys: Up/Down select the pattern, Ctrl+Left/Right the Instrument, M mutes the selected
// pattern, Shift+M the selected Instrument, Q cycles when a mute takes effect, Esc cancels the
// pending changes of the selection, Enter opens the pattern in the PATTERNS view.
class PerformanceView : public IView {
public:
    explicit PerformanceView(hardware::LedMatrix& ledMatrix);

    void onEnter() override;
    void handleEvent(state::UIState& state, const events::Event& event) override;
    void render(const state::UIState& state) override;

    static constexpr uint8_t COLUMNS = 16;
    static constexpr uint8_t STRIP_ROW = 15;

    //                                                 0xXXGGRRBB
    static constexpr uint32_t COLOR_GATE_ON      = 0x00FF0000;  // green
    static constexpr uint32_t COLOR_MUTED_STEP   = 0x00001400;  // dim red
    static constexpr uint32_t COLOR_PLAYHEAD     = 0x00FFFFFF;  // white
    static constexpr uint32_t COLOR_PENDING_ON   = 0x00FF0000;  // pending unmute: green
    static constexpr uint32_t COLOR_PENDING_OFF  = 0x0000FF00;  // pending mute: red
    static constexpr uint32_t COLOR_OVERLAY      = 0xFFFFEE00;  // yellow, as the editor labels
    static constexpr uint32_t COLOR_UNSAVED      = 0x00280A00;  // dim amber: mutes differ from the saved state
    static constexpr uint8_t MARKER_X = 15;
    static constexpr uint8_t MARKER_Y = STRIP_ROW;

    // Brightness of a row in percent of full.
    static constexpr uint8_t LEVEL_SELECTED = 100;
    static constexpr uint8_t LEVEL_IN_INSTRUMENT = 60;
    static constexpr uint8_t LEVEL_OTHER = 15;

    // Every colour byte scaled by `percent` (0..100).
    static uint32_t scaled(uint32_t color, uint8_t percent);

private:
    hardware::LedMatrix& ledMatrix;
};

} // namespace ui
