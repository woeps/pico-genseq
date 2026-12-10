// -- Performance screen: quantized mute requests, cancel, mirror of core1's answers.
#include "framework.h"
#include "helpers.h"
#include "stubs/command_stub.h"
#include "ui/state/Instruments.h"
#include "ui/state/Reducer.h"
#include "ui/state/UIState.h"

using namespace ui;
using commands::Command;

namespace {

state::UIState threePatterns() {
    state::UIState s;
    s.patternCount = 3;
    s.activePatterns = 0b111;
    s.instruments[0].members = 0b011;
    return s;
}

const commands::CommandMessage& lastCommand() {
    return commands::testing::sentCommands().back();
}

struct Lcg {
    uint32_t x = 777;
    uint32_t next(uint32_t n) { x = x * 1664525u + 1013904223u; return (x >> 8) % n; }
};

}  // namespace

TEST(pattern_toggle_sends_the_opposite_of_the_applied_state_with_the_policy) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    s.quantize = state::Quantize::NEXT_BAR;
    state::requestPatternMuteToggle(s, 1);
    CHECK_EQ(commands::testing::sentCommands().size(), 1);
    const auto& m = lastCommand();
    CHECK(m.cmd == Command::PATTERN_ACTIVE_AT);
    CHECK_EQ(m.param1, 1);
    CHECK(!commands::activeAtWanted(m.param2));
    CHECK_EQ(commands::activeAtPolicy(m.param2), 2);
    CHECK_EQ(s.pendingPatterns, 0b010);
    CHECK_EQ(s.activePatterns, 0b111);  // applied state is untouched until core1 answers
}

TEST(second_toggle_asks_for_the_applied_state_which_cancels) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    state::requestPatternMuteToggle(s, 0);
    state::requestPatternMuteToggle(s, 0);
    const auto& v = commands::testing::sentCommands();
    CHECK_EQ(v.size(), 2);
    CHECK(!commands::activeAtWanted(v[0].param2));
    CHECK(commands::activeAtWanted(v[1].param2));  // equals the applied state: cancel
    CHECK_EQ(s.pendingPatterns, 0b001);            // stays marked until core1 acknowledges
}

TEST(unknown_targets_send_nothing) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    state::requestPatternMuteToggle(s, 3);
    state::requestInstrumentMuteToggle(s, 5);
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
    CHECK_EQ(s.pendingPatterns, 0);
    CHECK_EQ(s.pendingInstruments, 0);
}

TEST(instrument_toggle_sends_flags_mask_and_request_mode) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    s.quantize = state::Quantize::NEXT_BEAT;
    state::requestInstrumentMuteToggle(s, 0);
    auto m = lastCommand();
    CHECK(m.cmd == Command::INSTRUMENT_SET);
    CHECK(commands::instrumentMuted(m.param2));
    CHECK_EQ(commands::instrumentMode(m.param2), 2);  // NextBeat + 1
    CHECK_EQ(m.patternMask, 0);                       // muted: nothing sounds
    CHECK(!s.instruments[0].muted);                   // applied state untouched
    CHECK_EQ(s.pendingInstruments, 1);

    state::requestInstrumentMuteToggle(s, 0);         // cancel: asks for the applied (unmuted) state
    m = lastCommand();
    CHECK(!commands::instrumentMuted(m.param2));
    CHECK_EQ(m.patternMask, 0b011);                   // members come back
}

TEST(cancel_pending_cancels_the_selected_pattern_and_instrument) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    s.selectedPattern = 2;
    state::requestPatternMuteToggle(s, 2);
    state::requestPatternMuteToggle(s, 1);   // not selected: stays
    state::requestInstrumentMuteToggle(s, 0);
    const size_t before = commands::testing::sentCommands().size();
    state::cancelPending(s);
    CHECK_EQ(commands::testing::sentCommands().size(), before + 2);
    const auto& v = commands::testing::sentCommands();
    CHECK(v[before].cmd == Command::PATTERN_ACTIVE_AT && v[before].param1 == 2);
    CHECK(commands::activeAtWanted(v[before].param2));
    CHECK(v[before + 1].cmd == Command::INSTRUMENT_SET);
    CHECK(!commands::instrumentMuted(v[before + 1].param2));

    commands::testing::reset();
    state::UIState t = threePatterns();
    state::cancelPending(t);                  // nothing pending: nothing sent
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
}

TEST(quantize_cycles_beat_bar_immediate_manual_and_raises_the_overlay) {
    state::UIState s;
    CHECK(s.quantize == state::Quantize::NEXT_BEAT);
    CHECK(s.overlay == state::Overlay::NONE);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::NEXT_BAR);
    CHECK(s.overlay == state::Overlay::QUANTIZE);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::IMMEDIATE);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::MANUAL);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::NEXT_BEAT);
}

TEST(immediate_edits_cancel_a_pending_request_of_their_target) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    state::requestPatternMuteToggle(s, 1);
    state::togglePatternActive(s, 1);
    CHECK_EQ(s.pendingPatterns, 0);
    state::requestInstrumentMuteToggle(s, 0);
    state::toggleInstrumentMute(s, 0);
    CHECK_EQ(s.pendingInstruments, 0);
    state::requestInstrumentMuteToggle(s, 0);
    state::toggleInstrumentPattern(s, 0, 2);
    CHECK_EQ(s.pendingInstruments, 0);
}

TEST(removing_a_pattern_moves_pending_requests_and_playheads_down) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    s.playhead[1] = 4;
    s.playhead[2] = 9;
    state::requestPatternMuteToggle(s, 2);
    state::removePattern(s, 0);
    CHECK_EQ(s.pendingPatterns, 0b010);
    CHECK_EQ(s.playhead[0], 4);
    CHECK_EQ(s.playhead[1], 9);
}

TEST(mirror_waits_for_the_acknowledgement_and_for_the_boundary) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    state::requestPatternMuteToggle(s, 1);   // sequence 1
    state::MuteTelemetry t;
    t.activePatternMask = 0b101;             // core1 already shows it muted ...
    t.requestsDone = 0;                      // ... but has not acknowledged the request yet
    CHECK(!state::mirrorMuteState(s, t));
    CHECK_EQ(s.activePatterns, 0b111);
    t.requestsDone = 1;
    t.pendingPatternMask = 0b010;            // acknowledged, still waiting for its Boundary
    CHECK(!state::mirrorMuteState(s, t));
    CHECK_EQ(s.activePatterns, 0b111);
    CHECK_EQ(s.pendingPatterns, 0b010);
    t.pendingPatternMask = 0;                // applied
    CHECK(state::mirrorMuteState(s, t));
    CHECK_EQ(s.activePatterns, 0b101);
    CHECK_EQ(s.pendingPatterns, 0);
}

TEST(mirror_resolves_a_cancel_without_changing_the_applied_state) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    state::requestPatternMuteToggle(s, 1);
    state::requestPatternMuteToggle(s, 1);   // cancel, sequence 2
    state::MuteTelemetry t;
    t.activePatternMask = 0b111;
    t.requestsDone = 2;
    CHECK(state::mirrorMuteState(s, t));
    CHECK_EQ(s.activePatterns, 0b111);
    CHECK_EQ(s.pendingPatterns, 0);
}

TEST(mirror_applies_instrument_mutes_and_copies_the_playhead) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    state::requestInstrumentMuteToggle(s, 0);
    state::MuteTelemetry t;
    t.requestsDone = 1;
    t.instrumentMutedMask = 1;
    t.step[2] = 7;
    CHECK(state::mirrorMuteState(s, t));
    CHECK(s.instruments[0].muted);
    CHECK_EQ(s.pendingInstruments, 0);
    CHECK_EQ(s.playhead[2], 7);
    CHECK(!state::mirrorMuteState(s, t));    // nothing new: no change to report
}

TEST(mirror_survives_the_request_counter_wrapping) {
    commands::testing::reset();
    state::UIState s = threePatterns();
    s.muteRequestsSent = 0xFFFE;
    state::requestPatternMuteToggle(s, 0);   // sequence 0xFFFF
    state::requestPatternMuteToggle(s, 1);   // sequence 0x0000 (wrapped)
    state::MuteTelemetry t;
    t.requestsDone = 0x10000;                // 32-bit counter past the wrap
    t.activePatternMask = 0b100;
    CHECK(state::mirrorMuteState(s, t));
    CHECK_EQ(s.pendingPatterns, 0);
    CHECK_EQ(s.activePatterns, 0b100);
}

// Against a model of core1, in any interleaving of presses, deliveries, boundaries and
// mirror steps, the state never differs from core1's applied mask unless that target is pending,
// and once everything is delivered and applied the two agree.
TEST(mirror_follows_a_model_of_core1_in_any_interleaving) {
    for (uint32_t seed = 1; seed <= 60; ++seed) {
        Lcg rng;
        rng.x = seed * 2654435761u;
        commands::testing::reset();
        state::UIState s = threePatterns();
        // model of core1
        uint16_t applied = s.activePatterns;
        uint16_t pending = 0, pendingWant = 0;
        uint32_t done = 0;
        size_t delivered = 0;
        auto deliverOne = [&] {
            const auto& v = commands::testing::sentCommands();
            if (delivered >= v.size()) return;
            const auto m = v[delivered++];
            ++done;
            const uint8_t p = m.param1;
            const bool want = commands::activeAtWanted(m.param2);
            const bool now = ((applied >> p) & 1u) != 0;
            if (want == now) {
                pending = static_cast<uint16_t>(pending & ~(1u << p));
            } else if (commands::activeAtPolicy(m.param2) == 0 || rng.next(3) == 0) {
                applied = static_cast<uint16_t>(want ? (applied | (1u << p)) : (applied & ~(1u << p)));
                pending = static_cast<uint16_t>(pending & ~(1u << p));
            } else {
                pending = static_cast<uint16_t>(pending | (1u << p));
                pendingWant = want ? static_cast<uint16_t>(pendingWant | (1u << p))
                                   : static_cast<uint16_t>(pendingWant & ~(1u << p));
            }
        };
        auto boundary = [&] {
            for (uint8_t p = 0; p < 3; ++p) {
                if (!((pending >> p) & 1u) || rng.next(2) == 0) continue;
                applied = ((pendingWant >> p) & 1u) ? static_cast<uint16_t>(applied | (1u << p))
                                                    : static_cast<uint16_t>(applied & ~(1u << p));
                pending = static_cast<uint16_t>(pending & ~(1u << p));
            }
        };
        auto mirror = [&] {
            state::MuteTelemetry t;
            t.requestsDone = done;
            t.pendingPatternMask = pending;
            t.activePatternMask = applied;
            state::mirrorMuteState(s, t);
        };
        for (int step = 0; step < 300; ++step) {
            switch (rng.next(4)) {
                case 0: state::requestPatternMuteToggle(s, static_cast<uint8_t>(rng.next(3))); break;
                case 1: deliverOne(); break;
                case 2: boundary(); break;
                default: mirror(); break;
            }
            // never ahead of core1: a differing bit must be one the user has pending
            for (uint8_t p = 0; p < 3; ++p) {
                const bool a = ((applied >> p) & 1u) != 0;
                const bool m = ((s.activePatterns >> p) & 1u) != 0;
                CHECK(a == m || ((s.pendingPatterns >> p) & 1u));
            }
        }
        while (delivered < commands::testing::sentCommands().size()) deliverOne();
        for (uint8_t p = 0; p < 3; ++p) {   // every Boundary still ahead is reached
            if (!((pending >> p) & 1u)) continue;
            applied = ((pendingWant >> p) & 1u) ? static_cast<uint16_t>(applied | (1u << p))
                                                : static_cast<uint16_t>(applied & ~(1u << p));
        }
        pending = 0;
        mirror();
        CHECK_EQ(s.activePatterns, applied);
        CHECK_EQ(s.pendingPatterns, 0);
    }
}

TEST(playhead_moves_are_reported_only_when_asked) {
    state::UIState s = threePatterns();
    state::MuteTelemetry t;
    t.step[0] = 3;
    CHECK(!state::mirrorMuteState(s, t, false));
    CHECK_EQ(s.playhead[0], 3);          // still copied, so a later view switch is current
    t.step[0] = 4;
    CHECK(state::mirrorMuteState(s, t, true));
}
