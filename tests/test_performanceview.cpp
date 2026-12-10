// -- Performance view: rows, playhead, muted look, brightness, pending blink, strip, overlay and keys.
#include "framework.h"
#include "helpers.h"
#include "stubs/command_stub.h"
#include "stubs/hardware_stub.h"
#include "ui/views/PerformanceView.h"
#include "ui/views/InstrumentsView.h"
#include "ui/state/Instruments.h"
#include "ui/state/Reducer.h"
#include "ui/state/UIState.h"
#include "ui/Event.h"

#include <cstring>
#include <vector>

using namespace ui;
using hardware::testing::pixelAt;

namespace {

struct Fixture {
    hardware::LedMatrix matrix{0};
    PerformanceView view{matrix};
};

events::Event press(KeyId id, uint8_t mods = mod::NONE) {
    return events::Event::keyPressed(id, mods, 0);
}

constexpr uint32_t GREEN = PerformanceView::COLOR_GATE_ON;
constexpr uint32_t WHITE = PerformanceView::COLOR_PLAYHEAD;

// Three patterns: 0 has 8 steps (on at 0, 2, 5), 1 has 4 steps, 2 has 16 steps. Instrument 0
// plays patterns 0 and 1; pattern 2 is outside it.
state::UIState sample() {
    state::UIState s;
    s.patternCount = 3;
    s.activePatterns = 0b111;
    s.instruments[0].members = 0b011;
    s.patternRefs[0] = {0, 0, 0};
    s.patternRefs[1] = {1, 0, 0};
    s.patternRefs[2] = {2, 0, 0};
    s.gateLib.occupied = 0b111;
    s.gateLib.slots[0].steps = 8;
    for (uint8_t i : {0, 2, 5}) s.gateLib.slots[0].gateStates[i] = 1;
    s.gateLib.slots[1].steps = 4;
    s.gateLib.slots[1].gateStates[1] = 1;
    s.gateLib.slots[2].steps = 16;
    for (uint8_t i = 0; i < 16; ++i) s.gateLib.slots[2].gateStates[i] = 1;
    s.selectedPattern = 0;
    s.playhead = {};
    s.playhead[0] = 2;
    return s;
}

void draw(Fixture& f, const state::UIState& s) {
    hardware::testing::resetMatrix();
    f.view.render(s);
}

}  // namespace

TEST(performance_rows_show_gate_steps_up_to_the_step_count) {
    Fixture f;
    draw(f, sample());
    // pattern 0 is the selected row: full brightness; steps 0, 5 on; 2 is the playhead; the
    // playhead on step 2 (an on step) is white
    CHECK_EQ(pixelAt(0, 0), GREEN);
    CHECK_EQ(pixelAt(1, 0), 0u);
    CHECK_EQ(pixelAt(2, 0), WHITE);
    CHECK_EQ(pixelAt(5, 0), GREEN);
    // columns beyond the 8 steps are dark
    for (uint8_t x = 8; x < 16; ++x) CHECK_EQ(pixelAt(x, 0), 0u);
    // rows of patterns that do not exist are dark
    for (uint8_t y = 3; y < 15; ++y)
        for (uint8_t x = 0; x < 16; ++x) CHECK_EQ(pixelAt(x, y), 0u);
}

TEST(performance_playhead_is_white_on_an_off_step_too) {
    Fixture f;
    state::UIState s = sample();
    s.playhead[0] = 1;  // step 1 is off
    draw(f, s);
    CHECK_EQ(pixelAt(1, 0), WHITE);
    CHECK_EQ(pixelAt(2, 0), GREEN);
}

TEST(performance_a_stopped_pattern_shows_its_playhead_at_step_zero) {
    Fixture f;
    state::UIState s = sample();
    s.playhead = {};
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), WHITE);
    CHECK_EQ(pixelAt(0, 1), PerformanceView::scaled(WHITE, PerformanceView::LEVEL_IN_INSTRUMENT));
}

TEST(performance_brightness_follows_selection_and_the_selected_instrument) {
    Fixture f;
    draw(f, sample());
    // pattern 0: selected (100 %); pattern 1: in Instrument 0 (60 %); pattern 2: other (15 %)
    CHECK_EQ(pixelAt(5, 0), GREEN);
    CHECK_EQ(pixelAt(1, 1), PerformanceView::scaled(GREEN, PerformanceView::LEVEL_IN_INSTRUMENT));
    CHECK_EQ(pixelAt(5, 2), PerformanceView::scaled(GREEN, PerformanceView::LEVEL_OTHER));
    // selecting pattern 2 lifts its row to full brightness
    state::UIState s = sample();
    s.selectedPattern = 2;
    draw(f, s);
    CHECK_EQ(pixelAt(5, 2), GREEN);
}

TEST(performance_selecting_another_instrument_changes_which_rows_are_bright) {
    Fixture f;
    state::UIState s = sample();
    uint8_t slot = 0;
    CHECK(state::createInstrumentSlot(s, slot));  // Instrument 1, empty
    s.instruments[slot].members = 0b100;          // plays pattern 2 only
    s.selectedInstrument = slot;
    draw(f, s);
    CHECK_EQ(pixelAt(5, 2), PerformanceView::scaled(GREEN, PerformanceView::LEVEL_IN_INSTRUMENT));
    CHECK_EQ(pixelAt(1, 1), PerformanceView::scaled(GREEN, PerformanceView::LEVEL_OTHER));
}

TEST(performance_a_muted_pattern_is_dim_red_with_a_half_white_playhead) {
    Fixture f;
    state::UIState s = sample();
    s.activePatterns = 0b110;   // pattern 0 muted
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), PerformanceView::COLOR_MUTED_STEP);
    CHECK_EQ(pixelAt(5, 0), PerformanceView::COLOR_MUTED_STEP);
    CHECK_EQ(pixelAt(2, 0), PerformanceView::scaled(WHITE, 50));
    CHECK_EQ(pixelAt(1, 0), 0u);
}

TEST(performance_a_pattern_is_muted_when_every_instrument_that_plays_it_is_muted) {
    Fixture f;
    state::UIState s = sample();
    s.instruments[0].muted = true;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), PerformanceView::COLOR_MUTED_STEP);   // pattern 0: only in Instrument 0
    CHECK_EQ(pixelAt(5, 2), PerformanceView::scaled(GREEN, PerformanceView::LEVEL_OTHER));  // pattern 2: in none
    // a second, sounding Instrument that also plays pattern 0 keeps it unmuted
    uint8_t slot = 0;
    CHECK(state::createInstrumentSlot(s, slot));
    s.instruments[slot].members = 0b001;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), GREEN);   // pattern 0 sounds on the second Instrument
    CHECK_EQ(pixelAt(5, 0), GREEN);
}

TEST(performance_instrument_strip_colours) {
    Fixture f;
    state::UIState s = sample();
    uint8_t second = 0, third = 0;
    CHECK(state::createInstrumentSlot(s, second));
    CHECK(state::createInstrumentSlot(s, third));
    s.instruments[third].muted = true;
    s.selectedInstrument = second;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 15), InstrumentsView::COLOR_STRIP_OCCUPIED);
    CHECK_EQ(pixelAt(second, 15), InstrumentsView::COLOR_STRIP_SELECTED);
    CHECK_EQ(pixelAt(third, 15), InstrumentsView::COLOR_STRIP_MUTED);
    CHECK_EQ(pixelAt(5, 15), 0u);   // free slot
}

TEST(performance_pending_changes_blink_the_first_pixel_in_the_colour_of_the_outcome) {
    Fixture f;
    state::UIState s = sample();
    s.activePatterns = 0b101;       // pattern 1 muted: an unmute is pending
    s.pendingPatterns = 0b011;      // pattern 0 mute pending, pattern 1 unmute pending
    s.blinkOn = false;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), GREEN);                 // normal step 0 while the blink is off
    s.blinkOn = true;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), PerformanceView::COLOR_PENDING_OFF);   // pending mute: red
    CHECK_EQ(pixelAt(0, 1), PerformanceView::COLOR_PENDING_ON);    // pending unmute: green
    CHECK_EQ(pixelAt(1, 0), 0u);                    // other pixels untouched

    // Instruments blink on the strip
    s.pendingInstruments = 0b1;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 15), PerformanceView::COLOR_PENDING_OFF);   // pending mute
    s.instruments[0].muted = true;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 15), PerformanceView::COLOR_PENDING_ON);    // pending unmute
}

TEST(performance_only_the_blink_pixels_change_with_the_blink_phase) {
    Fixture f;
    state::UIState s = sample();
    s.pendingPatterns = 0b101;
    s.pendingInstruments = 0b1;
    s.blinkOn = false;
    draw(f, s);
    uint32_t off[16][16];
    for (uint8_t y = 0; y < 16; ++y) for (uint8_t x = 0; x < 16; ++x) off[y][x] = pixelAt(x, y);
    s.blinkOn = true;
    draw(f, s);
    for (uint8_t y = 0; y < 16; ++y) {
        for (uint8_t x = 0; x < 16; ++x) {
            const bool allowed = (x == 0 && (y == 0 || y == 2)) || (x == 0 && y == 15);
            if (!allowed) CHECK_EQ(pixelAt(x, y), off[y][x]);
        }
    }
}

TEST(performance_quantize_overlay_shows_the_setting_and_clears_the_top_rows) {
    Fixture f;
    state::UIState s = sample();
    s.overlay = state::Overlay::QUANTIZE;
    s.quantize = state::Quantize::NEXT_BAR;
    draw(f, s);
    CHECK(std::strcmp(hardware::testing::lastLabel(), "bar") == 0);
    CHECK_EQ(pixelAt(0, 0), 0u);   // the row pixels under the label are cleared
    s.quantize = state::Quantize::IMMEDIATE;
    draw(f, s);
    CHECK(std::strcmp(hardware::testing::lastLabel(), "imm") == 0);
    s.quantize = state::Quantize::NEXT_BEAT;
    draw(f, s);
    CHECK(std::strcmp(hardware::testing::lastLabel(), "bea") == 0);
    // without the overlay the rows come back
    s.overlay = state::Overlay::NONE;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 0), GREEN);
}

// Rows, columns beyond the steps and non-existing patterns stay dark for any state.
TEST(performance_pixels_outside_the_pattern_rows_stay_dark_for_random_states) {
    Fixture f;
    uint32_t x = 99;
    auto next = [&](uint32_t n) { x = x * 1664525u + 1013904223u; return (x >> 8) % n; };
    for (int round = 0; round < 200; ++round) {
        state::UIState s = sample();
        s.patternCount = static_cast<uint8_t>(1 + next(3));
        s.activePatterns = static_cast<uint16_t>(next(8));
        s.selectedPattern = static_cast<uint8_t>(next(s.patternCount));
        for (uint8_t p = 0; p < 15; ++p) s.playhead[p] = static_cast<uint8_t>(next(20));
        s.blinkOn = next(2) != 0;
        s.pendingPatterns = static_cast<uint16_t>(next(8));
        draw(f, s);
        for (uint8_t p = 0; p < 15; ++p) {
            const uint8_t steps = p < s.patternCount ? std::min<uint8_t>(s.gateSetOf(p).steps, 16) : 0;
            for (uint8_t col = 0; col < 16; ++col) {
                if (p >= s.patternCount || col >= steps) CHECK_EQ(pixelAt(col, p), 0u);
            }
        }
    }
}

TEST(performance_up_and_down_select_patterns_and_stop_at_the_ends) {
    Fixture f;
    state::UIState s = sample();
    s = test::handle(f.view, s, press(KeyId::UP));
    CHECK_EQ(s.selectedPattern, 0);
    s = test::handle(f.view, s, press(KeyId::DOWN));
    s = test::handle(f.view, s, press(KeyId::DOWN));
    CHECK_EQ(s.selectedPattern, 2);
    s = test::handle(f.view, s, press(KeyId::DOWN));
    CHECK_EQ(s.selectedPattern, 2);   // no add slot here
}

TEST(performance_ctrl_arrows_select_the_instrument_without_wrapping) {
    Fixture f;
    state::UIState s = sample();
    uint8_t second = 0;
    CHECK(state::createInstrumentSlot(s, second));
    s.selectedInstrument = 0;
    s = test::handle(f.view, s, press(KeyId::RIGHT, mod::CTRL));
    CHECK_EQ(s.selectedInstrument, second);
    s = test::handle(f.view, s, press(KeyId::RIGHT, mod::CTRL));
    CHECK_EQ(s.selectedInstrument, second);
    s = test::handle(f.view, s, press(KeyId::LEFT, mod::CTRL));
    CHECK_EQ(s.selectedInstrument, 0);
}

TEST(performance_m_and_shift_m_send_quantized_requests) {
    Fixture f;
    commands::testing::reset();
    state::UIState s = sample();
    s.selectedPattern = 1;
    s = test::handle(f.view, s, press(KeyId::M));
    auto& v = commands::testing::sentCommands();
    CHECK_EQ(v.size(), 1);
    CHECK(v[0].cmd == commands::Command::PATTERN_ACTIVE_AT && v[0].param1 == 1);
    CHECK(!commands::activeAtWanted(v[0].param2));
    CHECK_EQ(commands::activeAtPolicy(v[0].param2), 1);   // Next beat by default
    s = test::handle(f.view, s, press(KeyId::M, mod::SHIFT));
    CHECK_EQ(v.size(), 2);
    CHECK(v[1].cmd == commands::Command::INSTRUMENT_SET);
    CHECK(commands::instrumentMuted(v[1].param2));
    CHECK_EQ(commands::instrumentMode(v[1].param2), 2);
    CHECK_EQ(s.activePatterns, 0b111);                    // nothing applied until core1 answers
}

TEST(performance_q_cycles_the_quantize_setting_and_esc_cancels_pending_changes) {
    Fixture f;
    commands::testing::reset();
    state::UIState s = sample();
    s = test::handle(f.view, s, press(KeyId::Q));
    CHECK(s.quantize == state::Quantize::NEXT_BAR);
    CHECK(s.overlay == state::Overlay::QUANTIZE);
    s = test::handle(f.view, s, press(KeyId::M));
    CHECK_EQ(commands::activeAtPolicy(commands::testing::sentCommands().back().param2), 2);
    const size_t before = commands::testing::sentCommands().size();
    s = test::handle(f.view, s, press(KeyId::ESCAPE));
    CHECK_EQ(commands::testing::sentCommands().size(), before + 1);
    CHECK(commands::activeAtWanted(commands::testing::sentCommands().back().param2));
}

TEST(performance_enter_opens_the_selected_pattern_in_the_patterns_view) {
    Fixture f;
    state::UIState s = sample();
    s.currentView = state::ViewId::PERFORMANCE;
    s.selectedPattern = 2;
    s = test::handle(f.view, s, press(KeyId::ENTER));
    CHECK(s.currentView == state::ViewId::PATTERNS);
    CHECK_EQ(s.selectedPattern, 2);
}

TEST(performance_a_fresh_gate_set_shows_its_euclidean_steps) {
    Fixture f;
    state::UIState s;          // first boot: one pattern, default 4-of-16, gateStates never written
    s.playhead[0] = 1;
    draw(f, s);
    int on = 0;
    for (uint8_t x = 0; x < 16; ++x) on += pixelAt(x, 0) == GREEN ? 1 : 0;
    CHECK_EQ(on, 4);
    CHECK_EQ(pixelAt(1, 0), WHITE);
}

TEST(performance_quick_keys_call_the_reducer_and_raise_the_matching_overlay) {
    Fixture f;
    commands::testing::reset();
    state::UIState s = sample();
    s.quantize = state::Quantize::IMMEDIATE;
    s = test::handle(f.view, s, press(KeyId::S));
    CHECK(s.overlay == state::Overlay::SOLO);
    CHECK_EQ(commands::testing::countOf(commands::Command::PATTERN_ACTIVE_AT), 2);  // patterns 1 and 2
    CHECK(s.undoValid);

    state::UIState u = sample();                  // Undo
    u.undoValid = true;
    u.undoSlot.patternsActive = 0xFFFE;           // pattern 0 was muted before
    u = test::handle(f.view, u, press(KeyId::U));
    CHECK(u.overlay == state::Overlay::UNDO);

    state::UIState a = sample();                  // Unmute all
    a.activePatterns = 0b101;
    a = test::handle(f.view, a, press(KeyId::A));
    CHECK(a.overlay == state::Overlay::ALL);

    state::UIState r = sample();                  // Revert
    r.activePatterns = 0b101;
    r = test::handle(f.view, r, press(KeyId::U, mod::SHIFT));
    CHECK(r.overlay == state::Overlay::REVERT);

    commands::testing::reset();                   // Shift+S: only one Instrument, nothing changes
    state::UIState i = sample();
    i = test::handle(f.view, i, press(KeyId::S, mod::SHIFT));
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
}

TEST(performance_shift_q_releases_and_plain_q_still_cycles) {
    Fixture f;
    commands::testing::reset();
    state::UIState s = sample();
    s.pendingPatterns = 0b010;
    s = test::handle(f.view, s, press(KeyId::Q, mod::SHIFT));
    CHECK_EQ(commands::testing::countOf(commands::Command::PENDING_RELEASE), 1);
    CHECK(s.quantize == state::Quantize::NEXT_BEAT);   // Shift+Q did not cycle
    s = test::handle(f.view, s, press(KeyId::Q));
    CHECK(s.quantize == state::Quantize::NEXT_BAR);
    CHECK_EQ(commands::testing::countOf(commands::Command::PENDING_RELEASE), 1);
}

TEST(performance_overlay_texts_for_every_kind_and_for_manual) {
    Fixture f;
    state::UIState s = sample();
    s.overlay = state::Overlay::QUANTIZE;
    s.quantize = state::Quantize::MANUAL;
    draw(f, s);
    CHECK(std::strcmp(hardware::testing::lastLabel(), "man") == 0);
    const std::pair<state::Overlay, const char*> kinds[] = {
        {state::Overlay::UNDO, "und"}, {state::Overlay::REVERT, "rev"},
        {state::Overlay::SOLO, "sol"}, {state::Overlay::ALL, "all"}};
    for (const auto& k : kinds) {
        s.overlay = k.first;
        draw(f, s);
        CHECK(std::strcmp(hardware::testing::lastLabel(), k.second) == 0);
    }
}

TEST(performance_marker_pixel_lights_when_mutes_differ_from_the_saved_state) {
    Fixture f;
    state::UIState s = sample();
    draw(f, s);
    CHECK_EQ(pixelAt(15, 15), 0u);
    s.activePatterns = 0b101;
    draw(f, s);
    CHECK_EQ(pixelAt(15, 15), PerformanceView::COLOR_UNSAVED);
    state::markMutesSaved(s);
    draw(f, s);
    CHECK_EQ(pixelAt(15, 15), 0u);
    s.instruments[0].muted = true;     // an Instrument mute counts too
    draw(f, s);
    CHECK_EQ(pixelAt(15, 15), PerformanceView::COLOR_UNSAVED);
}

TEST(performance_marker_ignores_pending_and_staged_changes_and_yields_to_instrument_slot_15) {
    Fixture f;
    state::UIState s = sample();
    s.pendingPatterns = 0b010;         // requested, not applied
    s.blinkOn = true;
    draw(f, s);
    CHECK_EQ(pixelAt(15, 15), 0u);
    s.activePatterns = 0b101;
    s.instrumentOccupied = static_cast<uint16_t>(s.instrumentOccupied | 0x8000);
    s.instruments[15].channel = 16;
    draw(f, s);
    CHECK(pixelAt(15, 15) != PerformanceView::COLOR_UNSAVED);   // slot 15 owns the pixel
}

TEST(performance_a_staged_solo_blinks_every_row_it_changes) {
    Fixture f;
    state::UIState s = sample();
    s.pendingPatterns = 0b110;
    s.blinkOn = true;
    draw(f, s);
    CHECK_EQ(pixelAt(0, 1), PerformanceView::COLOR_PENDING_OFF);
    CHECK_EQ(pixelAt(0, 2), PerformanceView::COLOR_PENDING_OFF);
    CHECK(pixelAt(0, 0) != PerformanceView::COLOR_PENDING_OFF);
}
