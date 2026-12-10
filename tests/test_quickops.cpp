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
