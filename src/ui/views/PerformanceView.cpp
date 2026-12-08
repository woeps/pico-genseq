#include "PerformanceView.h"

namespace ui {

PerformanceView::PerformanceView(hardware::LedMatrix& ledMatrix) : ledMatrix(ledMatrix) {}

void PerformanceView::onEnter()
{
    ledMatrix.clear();
}

void PerformanceView::handleEvent(state::UIState& state, const events::Event& event)
{
    (void)state;
    (void)event;
}

void PerformanceView::render(const state::UIState& state)
{
    (void)state;
}

} // namespace ui
