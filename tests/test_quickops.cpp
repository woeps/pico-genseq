// -- Performance quick operations: mute snapshots, saved state upkeep, Undo, Revert, Solo,
// Unmute all, Manual staging.
#include "framework.h"
#include "helpers.h"
#include "stubs/command_stub.h"
#include "ui/state/Instruments.h"
#include "ui/state/Reducer.h"
#include "ui/state/UIState.h"

using namespace ui;
using commands::Command;

namespace {

state::UIState fourPatterns() {
    state::UIState s;
    s.patternCount = 4;
    s.activePatterns = 0b1111;
    s.instruments[0].members = 0b0011;
    return s;
}

}  // namespace

TEST(applied_snapshot_counts_missing_patterns_as_active_and_free_slots_as_unmuted) {
    state::UIState s = fourPatterns();
    s.activePatterns = 0b0101;
    s.instruments[0].muted = true;
    const state::MuteSnapshot m = state::appliedMuteState(s);
    CHECK_EQ(m.patternsActive, 0xFFF5);
    CHECK_EQ(m.instrumentsMuted, 0x0001);
    s.instrumentOccupied = 0;  // a muted flag in a free slot does not count
    CHECK_EQ(state::appliedMuteState(s).instrumentsMuted, 0);
}

TEST(displayed_state_is_the_applied_state_with_pending_requests_flipped) {
    state::UIState s = fourPatterns();
    s.pendingPatterns = 0b0010;
    s.pendingInstruments = 0b0001;
    const state::MuteSnapshot m = state::displayedMuteState(s);
    CHECK_EQ(m.patternsActive, 0xFFFD);
    CHECK_EQ(m.instrumentsMuted, 0x0001);
}

TEST(removing_a_pattern_shifts_the_saved_and_undo_snapshots_and_frees_a_one_bit) {
    commands::testing::reset();
    state::UIState s = fourPatterns();
    s.activePatterns = 0b1101;  // pattern 1 muted
    state::markMutesSaved(s);
    CHECK_EQ(s.saved.patternsActive, 0xFFFD);
    s.undoSlot.patternsActive = 0xFFFB;  // pattern 2 muted
    s.undoValid = true;
    state::removePattern(s, 0);
    CHECK_EQ(s.saved.patternsActive, 0xFFFE);  // old pattern 1 is now pattern 0
    CHECK_EQ(s.undoSlot.patternsActive, 0xFFFD);
}

TEST(deleting_an_instrument_clears_its_saved_and_undo_mute_bits) {
    state::UIState s = fourPatterns();
    uint8_t slot = 0;
    CHECK(state::createInstrumentSlot(s, slot));
    s.instruments[slot].muted = true;
    state::markMutesSaved(s);
    s.undoSlot.instrumentsMuted = static_cast<uint16_t>(1u << slot);
    CHECK(state::deleteInstrumentSlot(s, slot));
    CHECK_EQ(s.saved.instrumentsMuted, 0);
    CHECK_EQ(s.undoSlot.instrumentsMuted, 0);
}

namespace {

// A model of core1's mute handling, fed from the commands core0 sent: applied masks, pending
// and staged entries, and the request counter. `tick()` plays the role of "a Boundary passed".
struct FakeCore1 {
    uint16_t active = 0xFFFF;
    uint16_t muted = 0;
    uint16_t pendP = 0, pendWant = 0, stagedP = 0;
    uint16_t pendI = 0, pendMute = 0, stagedI = 0;
    uint32_t done = 0;
    size_t consumed = 0;
    int batchDepth = 0;
    int immediateApplies = 0;

    void consume() {
        const auto& v = commands::testing::sentCommands();
        for (; consumed < v.size(); ++consumed) {
            const commands::CommandMessage& m = v[consumed];
            switch (m.cmd) {
                case Command::BATCH_BEGIN: ++batchDepth; break;
                case Command::BATCH_END: --batchDepth; break;
                case Command::PATTERN_ACTIVE_AT: {
                    ++done;
                    const bool want = commands::activeAtWanted(m.param2);
                    const uint8_t policy = commands::activeAtPolicy(m.param2);
                    const uint16_t bit = static_cast<uint16_t>(1u << m.param1);
                    if (((active & bit) != 0) == want) {
                        pendP &= ~bit; stagedP &= ~bit;
                    } else if (policy == 0) {
                        active = want ? (active | bit) : (active & ~bit); pendP &= ~bit; stagedP &= ~bit;
                        ++immediateApplies;
                    } else {
                        pendP |= bit;
                        pendWant = want ? (pendWant | bit) : (pendWant & ~bit);
                        if (policy == commands::kPolicyManual) stagedP |= bit; else stagedP &= ~bit;
                    }
                    break;
                }
                case Command::INSTRUMENT_SET: {
                    const uint8_t mode = commands::instrumentMode(m.param2);
                    if (mode == 0) break;
                    ++done;
                    const bool want = commands::instrumentMuted(m.param2);
                    const uint8_t policy = static_cast<uint8_t>(mode - 1);
                    const uint16_t bit = static_cast<uint16_t>(1u << m.param1);
                    if (((muted & bit) != 0) == want) {
                        pendI &= ~bit; stagedI &= ~bit;
                    } else if (policy == 0) {
                        muted = want ? (muted | bit) : (muted & ~bit); pendI &= ~bit; stagedI &= ~bit;
                    } else {
                        pendI |= bit;
                        pendMute = want ? (pendMute | bit) : (pendMute & ~bit);
                        if (policy == commands::kPolicyManual) stagedI |= bit; else stagedI &= ~bit;
                    }
                    break;
                }
                case Command::PENDING_RELEASE:
                    // staged entries become due: they apply on the next tick()
                    releasedP |= stagedP; releasedI |= stagedI; stagedP = 0; stagedI = 0;
                    break;
                default: break;
            }
        }
    }
    uint16_t releasedP = 0, releasedI = 0;
    // A Boundary passed: apply every timed pending entry and every released one.
    void tick() {
        consume();
        for (uint8_t p = 0; p < 16; ++p) {
            const uint16_t bit = static_cast<uint16_t>(1u << p);
            if ((pendP & bit) && !(stagedP & bit)) {
                active = (pendWant & bit) ? (active | bit) : (active & ~bit);
                pendP &= ~bit;
            }
            if ((pendI & bit) && !(stagedI & bit)) {
                muted = (pendMute & bit) ? (muted | bit) : (muted & ~bit);
                pendI &= ~bit;
            }
        }
        releasedP = releasedI = 0;
    }
    state::MuteTelemetry telemetry() const {
        state::MuteTelemetry t;
        t.requestsDone = done;
        t.pendingPatternMask = pendP;
        t.pendingInstrumentMask = pendI;
        t.activePatternMask = active;
        t.instrumentMutedMask = muted;
        return t;
    }
    // Hand core1's answer to core0.
    void sync(state::UIState& s) {
        consume();
        state::mirrorMuteState(s, telemetry(), false);
    }
};

state::UIState rig() {
    state::UIState s;
    s.patternCount = 4;
    s.activePatterns = 0b1111;
    s.instruments[0].members = 0b0011;
    s.instrumentOccupied = 0b0001;
    s.instruments[1] = state::InstrumentConfig{2, false, 0b1100};
    s.instrumentOccupied = 0b0011;
    s.quantize = state::Quantize::IMMEDIATE;
    return s;
}

struct Lcg {
    uint32_t x = 4242;
    uint32_t next(uint32_t n) { x = x * 1664525u + 1013904223u; return (x >> 8) % n; }
};

}  // namespace

TEST(solo_pattern_is_one_batch_that_leaves_only_that_pattern_active) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    core.active = 0xFFFF;
    state::soloPattern(s, 2);
    CHECK_EQ(commands::testing::countOf(Command::BATCH_BEGIN), 1);
    CHECK_EQ(commands::testing::countOf(Command::BATCH_END), 1);
    CHECK_EQ(commands::testing::countOf(Command::PATTERN_ACTIVE_AT), 3);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b0100);
    CHECK(s.overlay == state::Overlay::SOLO);
    // pressing it again changes nothing and sends nothing
    commands::testing::reset();
    core.consumed = 0;
    state::soloPattern(s, 2);
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
}

TEST(solo_instrument_mutes_the_other_instruments_only) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    state::soloInstrument(s, 1);
    core.sync(s);
    CHECK(s.instruments[0].muted && !s.instruments[1].muted);
    CHECK_EQ(s.activePatterns, 0b1111);  // patterns untouched
}

TEST(a_hand_mute_after_solo_changes_only_its_own_target) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    state::soloPattern(s, 0);
    core.sync(s);
    commands::testing::reset();
    core.consumed = 0;
    state::requestPatternMuteToggle(s, 3);
    CHECK_EQ(commands::testing::sentCommands().size(), 1);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1001);
}

TEST(undo_returns_to_the_state_before_the_last_operation_and_a_second_undo_redoes) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    state::undoMute(s);  // empty slot
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
    state::soloPattern(s, 1);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b0010);
    state::undoMute(s);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1111);
    CHECK(s.overlay == state::Overlay::UNDO);
    state::undoMute(s);  // redo
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b0010);
}

TEST(undo_after_a_hand_mute_unmutes_it) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    state::requestPatternMuteToggle(s, 2);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1011);
    state::undoMute(s);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1111);
}

TEST(undo_of_a_pending_operation_cancels_it_before_it_applies) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    s.quantize = state::Quantize::NEXT_BAR;
    state::soloPattern(s, 0);
    core.sync(s);
    CHECK_EQ(s.pendingPatterns, 0b1110);  // three mutes wait for the bar
    CHECK_EQ(s.activePatterns, 0b1111);
    state::undoMute(s);
    core.sync(s);
    core.tick();
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1111);
    CHECK_EQ(s.pendingPatterns, 0);
    CHECK_EQ(core.pendP, 0);
}

TEST(unmute_all_is_a_no_op_when_nothing_is_muted_and_does_not_fill_the_undo_slot) {
    commands::testing::reset();
    state::UIState s = rig();
    state::unmuteAll(s);
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
    CHECK(!s.undoValid);
}

TEST(unmute_all_unmutes_patterns_and_instruments_and_can_be_undone) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    s.activePatterns = 0b0101;
    s.instruments[0].muted = true;
    core.active = 0b0101;
    core.muted = 0b01;
    state::unmuteAll(s);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1111);
    CHECK(!s.instruments[0].muted);
    CHECK(s.overlay == state::Overlay::ALL);
    state::undoMute(s);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b0101);
    CHECK(s.instruments[0].muted);
}

TEST(revert_returns_the_mute_flags_to_the_saved_state_and_leaves_new_patterns_active) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    s.activePatterns = 0b1011;  // pattern 2 muted when saved
    core.active = 0b1011;
    state::markMutesSaved(s);
    state::requestPatternMuteToggle(s, 0);
    core.sync(s);
    state::requestInstrumentMuteToggle(s, 1);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1010);
    CHECK(s.instruments[1].muted);
    state::revertMutes(s);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1011);
    CHECK(!s.instruments[1].muted);
    CHECK(s.overlay == state::Overlay::REVERT);
    CHECK_EQ(s.patternCount, 4);  // nothing created or deleted
    state::undoMute(s);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1010);
}

TEST(quantize_cycles_beat_bar_immediate_manual) {
    state::UIState s;
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::NEXT_BAR);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::IMMEDIATE);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::MANUAL);
    state::cycleQuantize(s);
    CHECK(s.quantize == state::Quantize::NEXT_BEAT);
}

TEST(manual_stages_every_operation_until_the_release) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    s.quantize = state::Quantize::MANUAL;
    state::soloPattern(s, 1);
    core.sync(s);
    core.tick();
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1111);  // nothing applied while staged
    CHECK_EQ(s.pendingPatterns, 0b1101);
    CHECK_EQ(core.stagedP, 0b1101);
    state::requestInstrumentMuteToggle(s, 1);
    core.sync(s);
    state::releaseStaged(s);
    core.sync(s);
    core.tick();
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b0010);
    CHECK(s.instruments[1].muted);
    CHECK_EQ(s.pendingPatterns, 0);
    CHECK_EQ(s.pendingInstruments, 0);
}

TEST(a_staged_change_is_removed_by_asking_for_the_applied_state_or_by_undo) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    s.quantize = state::Quantize::MANUAL;
    state::requestPatternMuteToggle(s, 2);
    core.sync(s);
    CHECK_EQ(core.stagedP, 0b0100);
    state::requestPatternMuteToggle(s, 2);  // second press cancels
    core.sync(s);
    CHECK_EQ(core.pendP, 0);
    CHECK_EQ(s.pendingPatterns, 0);
    state::requestPatternMuteToggle(s, 3);
    core.sync(s);
    state::undoMute(s);                     // Undo removes the staged change
    core.sync(s);
    CHECK_EQ(core.pendP, 0);
    CHECK_EQ(s.activePatterns, 0b1111);
}

TEST(release_with_nothing_pending_sends_nothing) {
    commands::testing::reset();
    state::UIState s = rig();
    state::releaseStaged(s);
    CHECK_EQ(commands::testing::sentCommands().size(), 0);
}

TEST(staged_changes_stay_staged_after_leaving_manual_and_later_requests_use_the_new_policy) {
    commands::testing::reset();
    FakeCore1 core;
    state::UIState s = rig();
    s.quantize = state::Quantize::MANUAL;
    state::requestPatternMuteToggle(s, 0);
    core.sync(s);
    s.quantize = state::Quantize::IMMEDIATE;
    state::requestPatternMuteToggle(s, 1);
    core.sync(s);
    CHECK_EQ(s.activePatterns, 0b1101);   // pattern 1 applied at once
    CHECK_EQ(core.stagedP, 0b0001);       // pattern 0 still waits for the release
}

TEST(random_operations_keep_core0_and_the_model_in_agreement) {
    Lcg rng;
    for (int round = 0; round < 60; ++round) {
        commands::testing::reset();
        FakeCore1 core;
        state::UIState s = rig();
        for (int step = 0; step < 80; ++step) {
            const uint32_t policyRoll = rng.next(4);
            s.quantize = policyRoll == 0 ? state::Quantize::IMMEDIATE
                       : policyRoll == 1 ? state::Quantize::NEXT_BEAT
                       : policyRoll == 2 ? state::Quantize::NEXT_BAR : state::Quantize::MANUAL;
            switch (rng.next(9)) {
                case 0: state::soloPattern(s, static_cast<uint8_t>(rng.next(4))); break;
                case 1: state::soloInstrument(s, static_cast<uint8_t>(rng.next(2))); break;
                case 2: state::unmuteAll(s); break;
                case 3: state::undoMute(s); break;
                case 4: state::revertMutes(s); break;
                case 5: state::requestPatternMuteToggle(s, static_cast<uint8_t>(rng.next(4))); break;
                case 6: state::requestInstrumentMuteToggle(s, static_cast<uint8_t>(rng.next(2))); break;
                case 7: state::releaseStaged(s); break;
                default: core.tick(); break;
            }
            core.sync(s);
            if (rng.next(5) == 0) {
                state::markMutesSaved(s);
            }
        }
        // Let every timed request apply and release every staged one: core0 must converge to
        // the model, with nothing pending.
        state::releaseStaged(s);
        core.consume();
        core.tick();
        core.tick();
        core.sync(s);
        CHECK_EQ(s.pendingPatterns, 0);
        CHECK_EQ(s.pendingInstruments, 0);
        CHECK_EQ(s.activePatterns & 0xF, core.active & 0xF);
        CHECK_EQ((s.instruments[0].muted ? 1 : 0) | (s.instruments[1].muted ? 2 : 0), core.muted & 3);
        // every flag of a gesture sits inside one frame
        CHECK_EQ(core.batchDepth, 0);
    }
}
