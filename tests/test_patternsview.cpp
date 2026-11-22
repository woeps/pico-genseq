#include <cstring>
#include "framework.h"
#include "helpers.h"
#include "stubs/command_stub.h"
#include "stubs/hardware_stub.h"
#include "ui/views/PatternsView.h"
#include "ui/state/UIState.h"
#include "ui/Event.h"

using namespace ui;

namespace {

struct Fixture {
    hardware::LedMatrix matrix{0};
    PatternsView view{matrix};
};

events::Event press(KeyId id, uint8_t mods = mod::NONE) {
    return events::Event::keyPressed(id, mods, 0);
}

}

TEST(patternsview_plain_arrows_select_sets_spatially) {
    Fixture f;
    state::UIState s;

    auto pitch = test::handle(f.view, s, press(KeyId::RIGHT));
    CHECK(pitch.selectedPatternSet == state::PatternSet::PITCH);
    CHECK(test::handle(f.view, pitch, press(KeyId::DOWN)).selectedPatternSet == state::PatternSet::PITCH);

    auto gate = test::handle(f.view, pitch, press(KeyId::LEFT));
    CHECK(gate.selectedPatternSet == state::PatternSet::GATE);

    auto velocity = test::handle(f.view, gate, press(KeyId::DOWN));
    CHECK(velocity.selectedPatternSet == state::PatternSet::VELOCITY);
    CHECK(test::handle(f.view, velocity, press(KeyId::RIGHT)).selectedPatternSet == state::PatternSet::VELOCITY);
    CHECK(test::handle(f.view, velocity, press(KeyId::UP)).selectedPatternSet == state::PatternSet::GATE);
}

TEST(patternsview_ctrl_arrows_navigate_pattern_grid) {
    Fixture f;
    state::UIState s;
    s.patternCount = 8;
    s.selectedPattern = 6;

    CHECK_EQ(test::handle(f.view, s, press(KeyId::UP, mod::CTRL)).selectedPattern, 1);
    CHECK_EQ(test::handle(f.view, s, press(KeyId::DOWN, mod::CTRL)).selectedPattern, 8);
    CHECK_EQ(test::handle(f.view, s, press(KeyId::LEFT, mod::CTRL)).selectedPattern, 5);
    CHECK_EQ(test::handle(f.view, s, press(KeyId::RIGHT, mod::CTRL)).selectedPattern, 7);
}

TEST(patternsview_ctrl_navigation_obeys_bounds_and_full_capacity) {
    Fixture f;
    state::UIState s;
    s.patternCount = 15;
    s.selectedPattern = 14;

    CHECK_EQ(test::handle(f.view, s, press(KeyId::RIGHT, mod::CTRL)).selectedPattern, 14);
    CHECK_EQ(test::handle(f.view, s, press(KeyId::DOWN, mod::CTRL)).selectedPattern, 14);

    s.selectedPattern = 0;
    CHECK_EQ(test::handle(f.view, s, press(KeyId::LEFT, mod::CTRL)).selectedPattern, 0);
    CHECK_EQ(test::handle(f.view, s, press(KeyId::UP, mod::CTRL)).selectedPattern, 0);
}

TEST(patternsview_enter_routes_selected_set_to_its_detail_view) {
    Fixture f;
    state::UIState s;

    s.selectedPatternSet = state::PatternSet::GATE;
    s.gateSetOf(0).steps = 23;
    s.gateSetDraft.steps = 7;
    s.gateSetDirty = true;
    const auto gate = test::handle(f.view, s, press(KeyId::ENTER));
    CHECK(gate.currentView == state::ViewId::GATE_SET);
    CHECK_EQ(gate.gateSetDraft.steps, 23);
    CHECK(gate.selectedGateSetProperty == state::GateSetProperty::ALGORITHM);
    CHECK(!gate.gateSetDirty);
    s.selectedPatternSet = state::PatternSet::PITCH;
    s.pitchSetOf(0).pitches[0] = 77;
    s.pitchSetDraft.pitches[0] = 50;
    s.pitchSetDirty = true;
    const auto pitch = test::handle(f.view, s, press(KeyId::ENTER));
    CHECK(pitch.currentView == state::ViewId::PITCH_SET);
    CHECK_EQ(pitch.pitchSetDraft.pitches[0], 77);
    CHECK_EQ(pitch.selectedPitchSetField, state::PITCH_SET_FIELD_COUNT);
    CHECK(!pitch.pitchSetDirty);
    s.selectedPatternSet = state::PatternSet::VELOCITY;
    CHECK(test::handle(f.view, s, press(KeyId::ENTER)).currentView == state::ViewId::VELOCITY_SET);
}

TEST(patternsview_enter_adds_when_add_slot_is_selected) {
    Fixture f;
    state::UIState s;
    s.patternCount = 3;
    s.selectedPattern = 3;

    const auto next = test::handle(f.view, s, press(KeyId::ENTER));

    CHECK_EQ(next.patternCount, 4);
    CHECK_EQ(next.selectedPattern, 3);
    CHECK(next.currentView == state::ViewId::INSTRUMENTS);  // unchanged (default view)
}

TEST(patternsview_delete_removes_selected_real_pattern) {
    Fixture f;
    commands::testing::reset();
    state::UIState s;
    s.patternCount = 3;
    s.activePatterns = 0b111;
    s.selectedPattern = 1;

    const auto next = test::handle(f.view, s, press(KeyId::DELETE_KEY));

    CHECK_EQ(next.patternCount, 2);
    CHECK_EQ(next.selectedPattern, 1);
    CHECK_EQ(commands::testing::sentCommands().size(), 1);
}

TEST(patternsview_delete_ignores_add_slot_and_key_repeat) {
    Fixture f;
    commands::testing::reset();
    state::UIState s;
    s.patternCount = 3;
    s.selectedPattern = 3;

    CHECK_EQ(test::handle(f.view, s, press(KeyId::DELETE_KEY)).patternCount, 3);

    s.selectedPattern = 1;
    const auto held = events::Event::keyHeld(KeyId::DELETE_KEY, mod::NONE, 0);
    CHECK_EQ(test::handle(f.view, s, held).patternCount, 3);
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
}

TEST(patternsview_plain_arrows_do_not_select_sets_on_add_slot) {
    Fixture f;
    state::UIState s;
    s.patternCount = 2;
    s.selectedPattern = 2;

    CHECK(test::handle(f.view, s, press(KeyId::RIGHT)).selectedPatternSet == state::PatternSet::GATE);
    CHECK(test::handle(f.view, s, press(KeyId::DOWN)).selectedPatternSet == state::PatternSet::GATE);
}

TEST(patternsview_renders_all_four_pixels_but_highlights_only_selected_sets) {
    Fixture f;
    hardware::testing::resetMatrix();
    state::UIState s;
    s.patternCount = 1;
    s.activePatterns = 1;
    s.selectedPattern = 0;
    s.selectedPatternSet = state::PatternSet::VELOCITY;

    f.view.render(s);

    CHECK_EQ(hardware::testing::pixelAt(0, 5), 0x0000FF00);
    CHECK_EQ(hardware::testing::pixelAt(1, 5), 0x0000FF00);
    CHECK_EQ(hardware::testing::pixelAt(0, 6), 0x00FFFFFF);
    CHECK_EQ(hardware::testing::pixelAt(1, 6), 0x0000FF00);
}

// --- Pattern settings page (rework-the-relations-between-sets task 9.2) --------------------

TEST(patternsview_tab_toggles_between_grid_and_settings_page) {
    Fixture f;
    state::UIState s;
    auto page = test::handle(f.view, s, press(KeyId::TAB));
    CHECK(page.patternPage == state::PatternPage::SETTINGS);
    CHECK(test::handle(f.view, page, press(KeyId::TAB)).patternPage == state::PatternPage::GRID);

    s.selectedPattern = 1;  // the "new pattern" slot: Tab does nothing
    CHECK(test::handle(f.view, s, press(KeyId::TAB)).patternPage == state::PatternPage::GRID);
}

TEST(patternsview_settings_page_keys_move_adjust_commit_and_escape) {
    Fixture f;
    state::UIState s;
    auto p = test::handle(f.view, s, press(KeyId::TAB));
    p = test::handle(f.view, p, press(KeyId::RIGHT));
    p = test::handle(f.view, p, press(KeyId::RIGHT));
    CHECK(p.selectedPatternSettingField == state::PatternSettingField::VELOCITY_ORDER);
    p = test::handle(f.view, p, press(KeyId::LEFT));
    CHECK(p.selectedPatternSettingField == state::PatternSettingField::PITCH_ORDER);

    p = test::handle(f.view, p, press(KeyId::UP));
    CHECK(p.patternSettingsDraft.pitchOrder == common::PlayingOrder::BACKWARDS);
    CHECK(p.patternSettingsDirty);
    p = test::handle(f.view, p, press(KeyId::UP, mod::SHIFT));  // coarse has no effect on an order
    CHECK(p.patternSettingsDraft.pitchOrder == common::PlayingOrder::PENDULUM);

    auto esc = test::handle(f.view, p, press(KeyId::ESCAPE));  // discards, stays on the page
    CHECK(!esc.patternSettingsDirty);
    CHECK(esc.patternPage == state::PatternPage::SETTINGS);
    CHECK(esc.patternSettings[0].pitchOrder == common::PlayingOrder::FORWARDS);
    esc = test::handle(f.view, esc, press(KeyId::ESCAPE));     // nothing pending: back to the grid
    CHECK(esc.patternPage == state::PatternPage::GRID);

    auto ok = test::handle(f.view, p, press(KeyId::ENTER));
    CHECK(!ok.patternSettingsDirty);
    CHECK(ok.patternSettings[0].pitchOrder == common::PlayingOrder::PENDULUM);
    CHECK(ok.patternPage == state::PatternPage::SETTINGS);
}

TEST(patternsview_grid_keys_are_unchanged_on_the_grid_page_and_ctrl_arrows_work_on_the_settings_page) {
    Fixture f;
    state::UIState s;
    s.patternCount = 3;
    auto g = test::handle(f.view, s, press(KeyId::RIGHT));
    CHECK(g.selectedPatternSet == state::PatternSet::PITCH);

    auto p = test::handle(f.view, s, press(KeyId::TAB));
    p = test::handle(f.view, p, press(KeyId::RIGHT, mod::CTRL));
    CHECK_EQ(p.selectedPattern, 1);
    CHECK(p.selectedPatternSet == state::PatternSet::GATE);
}

// --- Pattern settings page rendering (task 9.3) ---------------------------------------------

TEST(patternsview_settings_page_renders_label_value_pattern_map_and_dirty_pixel) {
    Fixture f;
    state::UIState s;
    s.patternCount = 7;
    s.activePatterns = 0x7F & ~(1u << 6);
    s.selectedPattern = 6;
    s.patternSettings[6].gateOrder = common::PlayingOrder::PENDULUM;
    s.patternSettings[6].scale = common::ScaleId::MAJOR;
    s.patternSettings[6].scaleRoot = 6;  // F#
    s.patternSettings[6].humanizeRange = 12;
    s.patternSettings[6].seedSet = true;
    s.patternSettings[6].seed = 0x105;
    s.patternSettings[6].coupling = common::CouplingMode::LOCKED;
    auto p = test::handle(f.view, s, press(KeyId::TAB));

    struct Case { state::PatternSettingField field; const char* label; const char* text; int number; };
    const Case cases[] = {
        {state::PatternSettingField::GATE_ORDER, "GOrd", "Pnd", -1},
        {state::PatternSettingField::PITCH_ORDER, "POrd", "Fwd", -1},
        {state::PatternSettingField::VELOCITY_ORDER, "VOrd", "Fwd", -1},
        {state::PatternSettingField::SCALE, "Scl ", "maj", -1},
        {state::PatternSettingField::QUANTIZE, "Qnt ", "nea", -1},
        {state::PatternSettingField::PROBABILITY, "Prb ", "", 100},
        {state::PatternSettingField::HUMANIZE, "Hum ", "", 12},
        {state::PatternSettingField::SEED, "Seed", "", 5},
        {state::PatternSettingField::COUPLING, "Cpl ", "Lck", -1},
    };
    for (const auto& c : cases) {
        p.selectedPatternSettingField = c.field;
        hardware::testing::resetMatrix();
        f.view.render(p);
        CHECK(std::strncmp(hardware::testing::lastLabel(), c.label, 4) == 0);
        CHECK_STREQ(hardware::testing::lastValueText(), c.text);
        CHECK_EQ(hardware::testing::lastNumber(), c.number);
    }

    p.selectedPatternSettingField = state::PatternSettingField::ROOT;
    hardware::testing::resetMatrix();
    f.view.render(p);
    CHECK(std::strncmp(hardware::testing::lastLabel(), "Root", 4) == 0);
    CHECK(hardware::testing::lastNote()[0] == 'f');
    CHECK(hardware::testing::lastNote()[2] == '#');

    p.selectedPatternSettingField = state::PatternSettingField::SEED;
    p.patternSettingsDraft.seedSet = false;
    hardware::testing::resetMatrix();
    f.view.render(p);
    CHECK_STREQ(hardware::testing::lastValueText(), "off");

    // Pattern map: pattern 6 is column 1 of row 1 -> (3, 13), selected; pattern 0 -> (0, 11), active
    CHECK_EQ(hardware::testing::pixelAt(3, 13), 0x00FFFFFF);
    CHECK_EQ(hardware::testing::pixelAt(0, 11), 0x0000FF00);
    CHECK_EQ(hardware::testing::pixelAt(6, 13), 0);
    CHECK_EQ(hardware::testing::pixelAt(15, 0), 0);  // no pending draft

    p.patternSettingsDirty = true;
    hardware::testing::resetMatrix();
    f.view.render(p);
    CHECK_EQ(hardware::testing::pixelAt(15, 0), 0x0000FF00);
}

TEST(patternsview_grid_page_render_is_unchanged_by_the_settings_page_state) {
    Fixture f;
    state::UIState s;
    hardware::testing::resetMatrix();
    f.view.render(s);
    CHECK(std::strncmp(hardware::testing::lastLabel(), "PTN", 3) == 0);
}
