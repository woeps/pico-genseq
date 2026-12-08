#include "framework.h"
#include "helpers.h"
#include "stubs/command_stub.h"
#include "ui/state/Reducer.h"
#include "ui/state/SetLibrary.h"
#include "ui/state/UIState.h"
#include "ui/views/IView.h"
#include "ui/Event.h"

using namespace ui;

namespace {

// Records what reached the view and marks the state so delegation is visible.
class FakeView : public IView {
public:
    int eventsSeen = 0;
    KeyId lastKey = KeyId::NONE;

    void handleEvent(state::UIState& state, const events::Event& event) override {
        ++eventsSeen;
        lastKey = event.data.key.id;
        state.bpm = 77;            // sentinel: the view ran
    }

    void render(const state::UIState&) override {}
};

events::Event press(KeyId id, uint8_t mods = mod::NONE) {
    return events::Event::keyPressed(id, mods, 0);
}

} // namespace

TEST(reduce_f1_switches_to_settings_view) {
    FakeView view;
    const auto next = test::reduced(state::UIState{}, press(KeyId::F1), &view);
    CHECK(next.currentView == state::ViewId::SETTINGS);
    CHECK_EQ(view.eventsSeen, 0);
}

TEST(reduce_f2_switches_to_performance_view) {
    FakeView view;
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    const auto next = test::reduced(s, press(KeyId::F2), &view);
    CHECK(next.currentView == state::ViewId::PERFORMANCE);
    CHECK_EQ(view.eventsSeen, 0);
}

TEST(reduce_f3_switches_to_instruments_view) {
    FakeView view;
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    const auto next = test::reduced(s, press(KeyId::F3), &view);
    CHECK(next.currentView == state::ViewId::INSTRUMENTS);
    CHECK_EQ(view.eventsSeen, 0);
}

TEST(boot_view_is_performance) {
    state::UIState s;
    CHECK(s.currentView == state::ViewId::PERFORMANCE);
}

TEST(function_keys_f1_to_f7_open_the_seven_views_from_every_view) {
    const state::ViewId expected[] = {
        state::ViewId::SETTINGS, state::ViewId::PERFORMANCE, state::ViewId::INSTRUMENTS,
        state::ViewId::PATTERNS, state::ViewId::GATE_SET, state::ViewId::PITCH_SET,
        state::ViewId::VELOCITY_SET};
    for (uint8_t from = 0; from < static_cast<uint8_t>(state::ViewId::COUNT); ++from) {
        for (uint8_t k = 0; k < 7; ++k) {
            state::UIState s;
            s.patternCount = 2;
            s.selectedPattern = 0;
            s.currentView = static_cast<state::ViewId>(from);
            // F4 inside the Patterns view toggles its page instead of opening it
            if (s.currentView == state::ViewId::PATTERNS && k == 3) continue;
            const auto next = test::reduced(
                s, press(static_cast<KeyId>(static_cast<uint8_t>(KeyId::F1) + k)), nullptr);
            CHECK(next.currentView == expected[k]);
        }
    }
}

TEST(view_ids_match_their_function_key_numbers) {
    CHECK_EQ(static_cast<int>(state::ViewId::SETTINGS), 0);
    CHECK_EQ(static_cast<int>(state::ViewId::PERFORMANCE), 1);
    CHECK_EQ(static_cast<int>(state::ViewId::INSTRUMENTS), 2);
    CHECK_EQ(static_cast<int>(state::ViewId::PATTERNS), 3);
    CHECK_EQ(static_cast<int>(state::ViewId::VELOCITY_SET), 6);
    CHECK_EQ(static_cast<int>(state::ViewId::COUNT), 7);
}

TEST(reduce_f5_f6_f7_open_the_set_views_of_the_selected_pattern) {
    state::UIState s;
    s.patternCount = 2;
    s.selectedPattern = 1;
    s.patternRefs[1] = state::PatternRefs{0, 0, 0};
    const struct { KeyId key; state::ViewId view; } cases[] = {
        {KeyId::F5, state::ViewId::GATE_SET},
        {KeyId::F6, state::ViewId::PITCH_SET},
        {KeyId::F7, state::ViewId::VELOCITY_SET},
    };
    for (const auto& c : cases) {
        state::UIState t = s;
        t.currentView = state::ViewId::PATTERNS;
        const auto next = test::reduced(t, press(c.key), nullptr);
        CHECK(next.currentView == c.view);
    }
}

TEST(set_view_function_keys_do_nothing_without_a_selected_pattern) {
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    s.patternCount = 1;
    s.selectedPattern = 1;  // the "add" slot
    const auto next = test::reduced(s, press(KeyId::F5), nullptr);
    CHECK(next.currentView == state::ViewId::PATTERNS);
}

TEST(set_view_function_key_matches_enter_in_the_patterns_view_and_does_not_restart_the_draft) {
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    s.patternCount = 2;
    s.selectedPattern = 1;
    state::createSetInView(s, state::SetType::GATE);   // slot 1
    s.patternRefs[1].gate = 1;
    const auto opened = test::reduced(s, press(KeyId::F5), nullptr);
    CHECK(opened.currentView == state::ViewId::GATE_SET);
    CHECK_EQ(opened.selectedGateSlot, 1);
    state::UIState edited = opened;
    edited.gateSetDraft.steps = 9;
    edited.gateSetDirty = true;
    const auto again = test::reduced(edited, press(KeyId::F5), nullptr);   // already open: no-op
    CHECK_EQ(again.gateSetDraft.steps, 9);
    CHECK(again.gateSetDirty);
}

TEST(reduce_f4_switches_to_patterns_view) {
    FakeView view;
    const auto next = test::reduced(state::UIState{}, press(KeyId::F4), &view);
    CHECK(next.currentView == state::ViewId::PATTERNS);
    CHECK_EQ(view.eventsSeen, 0);
}

TEST(reduce_consumes_unbound_function_keys_without_effect) {
    FakeView view;
    state::UIState s;
    s.currentView = state::ViewId::SETTINGS;
    for (uint8_t usage = static_cast<uint8_t>(KeyId::F8);
         usage <= static_cast<uint8_t>(KeyId::F12); ++usage) {
        const auto next = test::reduced(s, press(static_cast<KeyId>(usage)), &view);
        CHECK(next.currentView == state::ViewId::SETTINGS);
    }
    CHECK_EQ(view.eventsSeen, 0);
}

TEST(reduce_reserves_function_keys_regardless_of_modifiers) {
    FakeView view;
    state::UIState s;
    s.currentView = state::ViewId::SETTINGS;
    const auto next = test::reduced(s, press(KeyId::F1, mod::SHIFT), &view);
    CHECK(next.currentView == state::ViewId::SETTINGS);   // modified: consumed, no effect
    CHECK_EQ(view.eventsSeen, 0);                          // and never reaches the view
}

TEST(reduce_space_toggles_playing_and_sends_commands) {
    FakeView view;
    commands::testing::reset();

    state::UIState stopped;
    stopped.playing = false;
    const auto started = test::reduced(stopped, press(KeyId::SPACE), &view);
    CHECK(started.playing);

    const auto stoppedAgain = test::reduced(started, press(KeyId::SPACE), &view);
    CHECK(!stoppedAgain.playing);

    auto& cmds = commands::testing::sentCommands();
    CHECK_EQ(cmds.size(), 2);
    if (cmds.size() >= 2) {
        CHECK(cmds[0].cmd == commands::Command::PLAY);
        CHECK(cmds[1].cmd == commands::Command::STOP);
    }
    CHECK_EQ(view.eventsSeen, 0);
}

TEST(reduce_absorbs_release_and_repeat_of_reserved_keys) {
    FakeView view;
    state::UIState s;
    s.playing = false;

    const auto afterRelease = test::reduced(s, events::Event::keyReleased(KeyId::SPACE, mod::NONE, 0), &view);
    CHECK(!afterRelease.playing);

    const auto afterHeld = test::reduced(s, events::Event::keyHeld(KeyId::SPACE, mod::NONE, 0), &view);
    CHECK(!afterHeld.playing);

    CHECK_EQ(view.eventsSeen, 0);
}

TEST(reduce_delegates_unreserved_keys_to_the_active_view) {
    FakeView view;
    const auto next = test::reduced(state::UIState{}, press(KeyId::UP), &view);
    CHECK_EQ(next.bpm, 77);
    CHECK_EQ(view.eventsSeen, 1);
    CHECK(view.lastKey == KeyId::UP);
}

TEST(reduce_returns_state_unchanged_without_an_active_view) {
    state::UIState s;
    s.bpm = 7;
    const auto next = test::reduced(s, press(KeyId::UP), nullptr);
    CHECK_EQ(next.bpm, 7);
}

TEST(remove_pattern_compacts_active_bits_and_sends_index) {
    commands::testing::reset();
    state::UIState s;
    s.patternCount = 4;
    s.activePatterns = 0b1101;
    s.selectedPattern = 1;

    state::removePattern(s, 1);

    CHECK_EQ(s.patternCount, 3);
    CHECK_EQ(s.activePatterns, 0b111);
    CHECK_EQ(s.selectedPattern, 1);
    auto& cmds = commands::testing::sentCommands();
    CHECK_EQ(cmds.size(), 1);
    if (!cmds.empty()) {
        CHECK(cmds[0].cmd == commands::Command::PATTERN_REMOVE);
        CHECK_EQ(cmds[0].param1, 1);
    }
}

TEST(remove_pattern_clamps_selection_after_removing_last_pattern) {
    state::UIState s;
    s.patternCount = 4;
    s.activePatterns = 0b1111;
    s.selectedPattern = 3;

    state::removePattern(s, 3);

    CHECK_EQ(s.patternCount, 3);
    CHECK_EQ(s.selectedPattern, 2);
}

TEST(remove_pattern_keeps_at_least_one_pattern) {
    commands::testing::reset();
    state::UIState s;

    state::removePattern(s, 0);

    CHECK_EQ(s.patternCount, 1);
    CHECK_EQ(s.activePatterns, 1);
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
}

TEST(remove_pattern_shifts_a_later_selection_with_compacted_indices) {
    state::UIState s;
    s.patternCount = 5;
    s.selectedPattern = 4;

    state::removePattern(s, 1);

    CHECK_EQ(s.patternCount, 4);
    CHECK_EQ(s.selectedPattern, 3);
}

TEST(add_pattern_references_lowest_occupied_sets_and_sends_them) {
    commands::testing::reset();
    state::UIState s;
    s.patternCount = 2;
    s.gateSetOf(0).steps = 7;  // pattern 0 and the new pattern share gate slot 0

    state::addPattern(s);

    CHECK_EQ(s.patternCount, 3);
    CHECK_EQ(s.patternRefs[2].gate, 0);
    CHECK_EQ(s.gateSetOf(2).steps, 7);  // a new pattern shares the lowest occupied set
    CHECK_EQ(commands::testing::countOf(commands::Command::PATTERN_ADD), 1);
    auto& cmds = commands::testing::sentCommands();
    CHECK(!cmds.empty() && cmds[0].cmd == commands::Command::PATTERN_ADD);
    bool sawGate = false;
    for (const auto& c : cmds) {
        if (c.cmd == commands::Command::PATTERN_GATE_SET) {
            sawGate = true;
            CHECK_EQ(c.param1, 2);
        }
    }
    CHECK(sawGate);
}

TEST(remove_pattern_compacts_references_and_keeps_sets) {
    state::UIState s;
    s.patternCount = 3;
    uint8_t slot = 0;
    state::createSet(s, state::SetType::GATE, slot);
    state::createSet(s, state::SetType::GATE, slot);
    s.patternRefs[0].gate = 0;
    s.patternRefs[1].gate = 1;
    s.patternRefs[2].gate = 2;
    s.gateLib.slots[1].steps = 12;
    s.gateLib.slots[2].steps = 24;

    state::removePattern(s, 1);

    CHECK_EQ(s.patternRefs[0].gate, 0);
    CHECK_EQ(s.patternRefs[1].gate, 2);
    CHECK_EQ(s.gateSetOf(1).steps, 24);
    CHECK_EQ(s.gateLib.slots[1].steps, 12);  // orphaned set kept
    CHECK_EQ(s.gateLib.occupied, 0x0007);
}

TEST(sync_gate_set_supports_long_musical_cycles) {
    commands::testing::reset();
    state::UIState s;
    s.gateSetOf(0).steps = 64;
    s.gateSetOf(0).noteLength = state::NoteLength::WHOLE;

    state::syncGateSet(s, 0);

    CHECK_EQ(commands::testing::sentCommands().size(), 1);
    if (!commands::testing::sentCommands().empty()) {
        CHECK_EQ(commands::testing::sentCommands()[0].gateCount, 6144);
        CHECK_EQ(commands::testing::sentCommands()[0].gates.size(), 6144);
    }
}

TEST(leaving_dirty_gate_set_view_restores_committed_preview) {
    commands::testing::reset();
    state::UIState s;
    s.currentView = state::ViewId::GATE_SET;
    s.gateSetDraft.steps = 20;
    s.gateSetDirty = true;

    const auto next = test::reduced(s, press(KeyId::F1), nullptr);

    CHECK(next.currentView == state::ViewId::SETTINGS);
    CHECK(!next.gateSetDirty);
    CHECK_EQ(next.gateSetDraft.steps, 16);
    CHECK_EQ(commands::testing::countOf(commands::Command::PATTERN_GATE_SET), 1);
}

TEST(leaving_dirty_pitch_set_view_restores_committed_preview) {
    commands::testing::reset();
    state::UIState s;
    s.currentView = state::ViewId::PITCH_SET;
    s.pitchSetDraft.pitches[0] = 99;
    s.pitchSetDirty = true;

    const auto next = test::reduced(s, press(KeyId::F1), nullptr);

    CHECK(next.currentView == state::ViewId::SETTINGS);
    CHECK(!next.pitchSetDirty);
    CHECK_EQ(next.pitchSetDraft.pitches[0], 60);
    CHECK_EQ(commands::testing::countOf(commands::Command::PATTERN_PITCH_SET), 1);
}

TEST(add_pattern_sends_referenced_pitch_set) {
    commands::testing::reset();
    state::UIState s;
    s.patternCount = 2;

    state::addPattern(s);

    CHECK_EQ(s.pitchSetOf(2).count, 4);
    CHECK_EQ(s.pitchSetOf(2).pitches[0], 60);
    bool hasPitchSet = false;
    for (const auto& c : commands::testing::sentCommands()) {
        if (c.cmd == commands::Command::PATTERN_PITCH_SET) {
            hasPitchSet = true;
            CHECK_EQ(c.param1, 2);
            CHECK_EQ(c.pitchCount, 4);
            CHECK_EQ(c.pitches[0], 60);
        }
    }
    CHECK(hasPitchSet);
}

TEST(sync_pitch_set_sends_configured_pitches) {
    commands::testing::reset();
    state::UIState s;
    s.pitchSetOf(0).count = 3;
    s.pitchSetOf(0).pitches[0] = 55;
    s.pitchSetOf(0).pitches[1] = 57;
    s.pitchSetOf(0).pitches[2] = 59;

    state::syncPitchSet(s, 0);

    CHECK_EQ(commands::testing::sentCommands().size(), 1);
    if (!commands::testing::sentCommands().empty()) {
        const auto& cmd = commands::testing::sentCommands()[0];
        CHECK(cmd.cmd == commands::Command::PATTERN_PITCH_SET);
        CHECK_EQ(cmd.pitchCount, 3);
        CHECK_EQ(cmd.pitches[0], 55);
    }
}

// --- Pattern settings ---------------

TEST(new_pattern_gets_default_pattern_settings_and_sends_them) {
    state::UIState s;
    s.patternSettings[1].scale = common::ScaleId::MAJOR;  // stale value in the unused entry
    commands::testing::reset();
    state::addPattern(s);
    CHECK(s.patternSettings[1] == state::PatternSettings{});
    const auto& sent = commands::testing::sentGenParams();
    CHECK_EQ(sent.size(), 1);
    if (!sent.empty()) {
        CHECK_EQ(sent[0].pattern, 1);
        CHECK(sent[0].params.scale == common::ScaleId::CHROMATIC);
        CHECK_EQ(sent[0].params.patternProbability, 100);
    }
}

TEST(remove_pattern_shifts_pattern_settings_down) {
    state::UIState s;
    s.patternCount = 3;
    s.patternSettings[0].scaleRoot = 1;
    s.patternSettings[1].scaleRoot = 2;
    s.patternSettings[2].scaleRoot = 3;
    state::removePattern(s, 1);
    CHECK_EQ(s.patternSettings[0].scaleRoot, 1);
    CHECK_EQ(s.patternSettings[1].scaleRoot, 3);
    CHECK(s.patternSettings[2] == state::PatternSettings{});
}

TEST(gen_params_are_built_from_pattern_settings_and_the_gate_sets_step_values) {
    state::UIState s;
    s.patternSettings[0].gateOrder = common::PlayingOrder::PENDULUM;
    s.patternSettings[0].pitchOrder = common::PlayingOrder::BACKWARDS;
    s.patternSettings[0].velocityOrder = common::PlayingOrder::RANDOM;
    s.patternSettings[0].scale = common::ScaleId::MAJOR;
    s.patternSettings[0].scaleRoot = 7;
    s.patternSettings[0].quantize = common::QuantizeMode::UP;
    s.patternSettings[0].patternProbability = 40;
    s.patternSettings[0].humanizeRange = 9;
    s.patternSettings[0].seedSet = true;
    s.patternSettings[0].seed = 1234;
    s.patternSettings[0].coupling = common::CouplingMode::LOCKED;
    s.gateLib.slots[0].noteLength = state::NoteLength::EIGHTH;
    s.gateLib.slots[0].stepProbability[2] = 30;
    commands::testing::reset();

    state::restoreSequencerFromState(s);

    const auto& sent = commands::testing::sentGenParams();
    CHECK_EQ(sent.size(), 1);
    if (sent.empty()) return;
    const common::GenerationParameters& gp = sent[0].params;
    CHECK(gp.gateOrder == common::PlayingOrder::PENDULUM);
    CHECK(gp.pitchOrder == common::PlayingOrder::BACKWARDS);
    CHECK(gp.velocityOrder == common::PlayingOrder::RANDOM);
    CHECK(gp.scale == common::ScaleId::MAJOR);
    CHECK_EQ(gp.scaleRoot, 7);
    CHECK(gp.quantize == common::QuantizeMode::UP);
    CHECK_EQ(gp.patternProbability, 40);
    CHECK_EQ(gp.humanizeRange, 9);
    CHECK(gp.seedSet);
    CHECK_EQ(gp.seed, 1234u);
    CHECK(gp.coupling == common::CouplingMode::LOCKED);
    CHECK_EQ(gp.stepLength, 12);
    CHECK_EQ(gp.stepProbability[2], 30);
}

// --- Set editor context pattern ---------------------------------------

TEST(set_context_pattern_is_set_by_enter_in_patterns_and_cleared_by_f_keys_and_closing) {
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    s.patternCount = 2;
    s.selectedPattern = 1;
    CHECK_EQ(s.setContextPattern, state::UIState::NO_CONTEXT_PATTERN);

    state::openSetView(s, state::SetType::NOTE, true);  // Enter in the Patterns view
    CHECK(s.currentView == state::ViewId::PITCH_SET);
    CHECK_EQ(s.setContextPattern, 1);

    // another F-key opens the next set editor without a context
    const auto viaF6 = test::reduced(s, press(KeyId::F7), nullptr);
    CHECK(viaF6.currentView == state::ViewId::VELOCITY_SET);
    CHECK_EQ(viaF6.setContextPattern, state::UIState::NO_CONTEXT_PATTERN);

    // closing the editor clears it
    const auto closed = test::reduced(s, press(KeyId::F4), nullptr);
    CHECK(closed.currentView == state::ViewId::PATTERNS);
    CHECK_EQ(closed.setContextPattern, state::UIState::NO_CONTEXT_PATTERN);

    // F6 from the Patterns view has no context
    state::UIState t;
    t.currentView = state::ViewId::PATTERNS;
    const auto viaF5 = test::reduced(t, press(KeyId::F6), nullptr);
    CHECK(viaF5.currentView == state::ViewId::PITCH_SET);
    CHECK_EQ(viaF5.setContextPattern, state::UIState::NO_CONTEXT_PATTERN);
}

// --- Pattern settings page ---------------------

namespace {
state::UIState settingsPageState() {
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    state::togglePatternPage(s);
    commands::testing::reset();
    return s;
}
}

TEST(pattern_page_toggle_copies_committed_settings_into_the_draft) {
    state::UIState s;
    s.patternSettings[0].scaleRoot = 5;
    state::togglePatternPage(s);
    CHECK(s.patternPage == state::PatternPage::SETTINGS);
    CHECK_EQ(s.patternSettingsDraft.scaleRoot, 5);
    state::togglePatternPage(s);
    CHECK(s.patternPage == state::PatternPage::GRID);

    state::UIState t;
    t.selectedPattern = 1;  // the "new pattern" slot
    state::togglePatternPage(t);
    CHECK(t.patternPage == state::PatternPage::GRID);
}

TEST(pattern_setting_ranges_and_coarse_steps) {
    using F = state::PatternSettingField;
    auto s = settingsPageState();
    auto field = [&](F f) { s.selectedPatternSettingField = f; };
    auto& d = s.patternSettingsDraft;

    field(F::GATE_ORDER);
    for (int i = 0; i < 6; ++i) state::adjustPatternSetting(s, +1);
    CHECK(d.gateOrder == common::PlayingOrder::PENDULUM);  // gate order stops at Pnd
    field(F::PITCH_ORDER);
    for (int i = 0; i < 6; ++i) state::adjustPatternSetting(s, +1);
    CHECK(d.pitchOrder == common::PlayingOrder::RANDOM);
    field(F::VELOCITY_ORDER);
    state::adjustPatternSetting(s, -1);
    CHECK(d.velocityOrder == common::PlayingOrder::FORWARDS);
    field(F::SCALE);
    for (int i = 0; i < 5; ++i) state::adjustPatternSetting(s, +1);
    CHECK(d.scale == common::ScaleId::MINOR_NATURAL);
    field(F::ROOT);
    state::adjustPatternSetting(s, -1);
    CHECK_EQ(d.scaleRoot, 11);
    state::adjustPatternSetting(s, +1);
    CHECK_EQ(d.scaleRoot, 0);
    field(F::QUANTIZE);
    for (int i = 0; i < 6; ++i) state::adjustPatternSetting(s, +1);
    CHECK(d.quantize == common::QuantizeMode::SKIP);
    field(F::PROBABILITY);
    state::adjustPatternSetting(s, -1, true);
    CHECK_EQ(d.patternProbability, 90);
    for (int i = 0; i < 12; ++i) state::adjustPatternSetting(s, +1, true);
    CHECK_EQ(d.patternProbability, 100);
    field(F::HUMANIZE);
    state::adjustPatternSetting(s, +1, true);
    CHECK_EQ(d.humanizeRange, 10);
    for (int i = 0; i < 12; ++i) state::adjustPatternSetting(s, +1, true);
    CHECK_EQ(d.humanizeRange, 64);
    field(F::SEED);
    state::adjustPatternSetting(s, -1);
    CHECK(!d.seedSet);
    state::adjustPatternSetting(s, +1);
    CHECK(d.seedSet);
    CHECK_EQ(d.seed, 0);
    state::adjustPatternSetting(s, +1, true);
    CHECK_EQ(d.seed, 16);
    state::adjustPatternSetting(s, -1, true);
    state::adjustPatternSetting(s, -1);
    CHECK(!d.seedSet);
    field(F::COUPLING);
    state::adjustPatternSetting(s, +1);
    state::adjustPatternSetting(s, +1);
    CHECK(d.coupling == common::CouplingMode::LOCKED);
}

TEST(pattern_setting_draft_is_sent_then_commit_and_undo) {
    auto s = settingsPageState();
    s.selectedPatternSettingField = state::PatternSettingField::GATE_ORDER;
    state::adjustPatternSetting(s, +1);
    CHECK(s.patternSettingsDirty);
    CHECK(s.patternSettings[0].gateOrder == common::PlayingOrder::FORWARDS);  // not committed
    const auto& sent = commands::testing::sentGenParams();
    CHECK_EQ(sent.size(), 1);
    if (!sent.empty()) CHECK(sent[0].params.gateOrder == common::PlayingOrder::BACKWARDS);

    state::undoPatternSettings(s);
    CHECK(!s.patternSettingsDirty);
    CHECK(s.patternSettingsDraft.gateOrder == common::PlayingOrder::FORWARDS);
    CHECK_EQ(sent.size(), 2);
    if (sent.size() == 2) CHECK(sent[1].params.gateOrder == common::PlayingOrder::FORWARDS);

    state::adjustPatternSetting(s, +1);
    state::commitPatternSettings(s);
    CHECK(!s.patternSettingsDirty);
    CHECK(s.patternSettings[0].gateOrder == common::PlayingOrder::BACKWARDS);
}

TEST(leaving_the_patterns_view_restores_committed_settings_and_ctrl_s_saves_committed_only) {
    auto s = settingsPageState();
    s.selectedPatternSettingField = state::PatternSettingField::PITCH_ORDER;
    state::adjustPatternSetting(s, +1);
    const auto saved = test::reduced(s, press(KeyId::S, mod::CTRL), nullptr);
    CHECK(saved.saveRequested);
    CHECK(saved.patternSettings[0].pitchOrder == common::PlayingOrder::FORWARDS);

    commands::testing::reset();
    state::setCurrentView(s, state::ViewId::SETTINGS);
    CHECK(!s.patternSettingsDirty);
    const auto& sent = commands::testing::sentGenParams();
    CHECK_EQ(sent.size(), 1);
    if (!sent.empty()) CHECK(sent[0].params.pitchOrder == common::PlayingOrder::FORWARDS);

    // F4 inside the Patterns view toggles the page; the other F-keys are unchanged
    auto t = settingsPageState();
    t.selectedPatternSettingField = state::PatternSettingField::PITCH_ORDER;
    state::adjustPatternSetting(t, +1);
    const auto closed = test::reduced(t, press(KeyId::F4), nullptr);
    CHECK(closed.currentView == state::ViewId::PATTERNS);
    CHECK(closed.patternPage == state::PatternPage::GRID);
    CHECK(!closed.patternSettingsDirty);
    const auto f2 = test::reduced(t, press(KeyId::F3), nullptr);
    CHECK(f2.currentView == state::ViewId::INSTRUMENTS);
    CHECK(!f2.patternSettingsDirty);
}

TEST(changing_the_selected_pattern_drops_a_pending_settings_draft) {
    state::UIState s;
    s.currentView = state::ViewId::PATTERNS;
    state::addPattern(s);
    state::setSelectedPattern(s, 0);
    state::togglePatternPage(s);
    s.selectedPatternSettingField = state::PatternSettingField::PROBABILITY;
    state::adjustPatternSetting(s, -1, true);
    commands::testing::reset();
    state::setSelectedPattern(s, 1);
    CHECK(!s.patternSettingsDirty);
    CHECK_EQ(s.patternSettings[0].patternProbability, 100);
    const auto& sent = commands::testing::sentGenParams();
    CHECK_EQ(sent.size(), 1);
    if (!sent.empty()) {
        CHECK_EQ(sent[0].pattern, 0);
        CHECK_EQ(sent[0].params.patternProbability, 100);
    }
}
