#pragma once

#include "IView.h"
#include "../hardware/LedMatrix.h"

namespace ui {

// Performance view (F2): one row per pattern with its gate steps and playhead, and the
// Instrument strip on the bottom row.
class PerformanceView : public IView {
public:
    explicit PerformanceView(hardware::LedMatrix& ledMatrix);

    void onEnter() override;
    void handleEvent(state::UIState& state, const events::Event& event) override;
    void render(const state::UIState& state) override;

private:
    hardware::LedMatrix& ledMatrix;
};

} // namespace ui
