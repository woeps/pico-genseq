// PitchSet editor after the playback settings moved to the Pattern (host).
//
// The Note editor has COUNT and the pitches only; the scale a pitch is judged against comes from
// the Pattern it was opened from. Checked at the reducer / mapping seams.
//
// Compiles the real Reducer.cpp + PersistMapping.cpp with host-safe commands::
// seam stubs; links genseq_emission for common::scale + the enums. Own main(),
// excluded from the glob.

#include "ui/state/Reducer.h"
#include "ui/state/UIState.h"
#include "ui/state/PersistMapping.h"
#include "common/Scale.h"
#include "commands/command.h"

#include <cstdint>
#include <cstdio>
#include <vector>

// --- Host-safe commands:: seams (definitions Reducer.cpp links against) ------
namespace commands {
void sendCommand(Command, uint8_t, uint8_t) {}
void sendGateSet(uint8_t, const std::vector<bool>&) {}
void sendPitchSet(uint8_t, uint8_t, const std::vector<uint8_t>&) {}
void sendGateSetMulti(uint16_t, const std::vector<bool>&) {}
void sendInstrumentSet(uint8_t, uint8_t, uint16_t) {}
void sendPitchSetMulti(uint16_t, uint8_t, const std::vector<uint8_t>&) {}
void sendVelocitySetMulti(uint16_t, uint8_t, const std::vector<uint8_t>&) {}
void sendVelocitySet(uint8_t, uint8_t, const std::vector<uint8_t>&) {}
void sendGenParams(uint8_t, const common::GenerationParameters&) {}
}  // namespace commands

namespace {

using namespace ui::state;

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::printf("FAIL: %s\n", what); ++failures; }
}

UIState freshState() {
    UIState s;
    s.patternCount = 1;
    s.selectedPattern = 0;
    beginPitchSetEdit(s);
    return s;
}

// Navigation covers COUNT and the pitches only; COUNT is the left clamp.
void test_navigation_has_no_scale_fields() {
    UIState s = freshState();
    check(s.selectedPitchSetField == PITCH_SET_FIELD_COUNT, "edit begins on COUNT");
    movePitchSetField(s, -1);
    check(s.selectedPitchSetField == PITCH_SET_FIELD_COUNT, "COUNT is the left clamp");
    movePitchSetField(s, 1);
    check(s.selectedPitchSetField == PITCH_SET_FIELD_PITCH_BASE, "then the first pitch");
}

// A pitch-value edit and its commit never touch the Pattern's scale (R1).
void test_pitch_edit_leaves_pattern_scale() {
    UIState s = freshState();
    s.patternSettings[0].scale = common::ScaleId::MAJOR;
    s.selectedPitchSetField = PITCH_SET_FIELD_PITCH_BASE;
    adjustPitchSetValue(s, 1, false);
    commitPitchSetEdit(s);
    check(s.pitchSetOf(0).pitches[0] == 61, "commit stores the pitch");
    check(s.patternSettings[0].scale == common::ScaleId::MAJOR, "scale unchanged");
}

// The cue decision matches common::scale::inScale against the context Pattern's scale/root
// (R8.4: view and emission agree).
void test_cue_matches_scale_library() {
    UIState s = freshState();
    s.patternSettings[0].scale = common::ScaleId::MAJOR;  // C major
    const PatternSettings& ps = s.patternSettings[0];
    const uint16_t mask = common::scale::membershipMask(ps.scale, ps.scaleRoot);
    check(common::scale::inScale(mask, 60), "C in C major (cue shows in-scale)");
    check(!common::scale::inScale(mask, 61), "C# out of C major (cue shows out-of-scale)");
    check(common::scale::inScale(mask, 67), "G in C major");
}

// Until the save format carries the settings per Pattern, a Pattern's scale, root and quantize
// travel in the record of the Note Set it references and come back to the same Pattern.
void test_persist_roundtrip() {
    UIState s = freshState();
    s.patternSettings[0].scale = common::ScaleId::MINOR_NATURAL;
    s.patternSettings[0].scaleRoot = 9;
    s.patternSettings[0].quantize = common::QuantizeMode::SKIP;

    const persistence::PersistableConfig cfg = toPersistableConfig(s);
    check(cfg.noteSets[0].scale == static_cast<uint8_t>(common::ScaleId::MINOR_NATURAL),
          "mapping stores scale");
    check(cfg.noteSets[0].scaleRoot == 9, "mapping stores root");
    check(cfg.noteSets[0].quantize == static_cast<uint8_t>(common::QuantizeMode::SKIP),
          "mapping stores quantize");

    UIState loaded;
    applyPersistableConfig(loaded, cfg);
    check(loaded.patternSettings[0].scale == common::ScaleId::MINOR_NATURAL, "load restores scale");
    check(loaded.patternSettings[0].scaleRoot == 9, "load restores root");
    check(loaded.patternSettings[0].quantize == common::QuantizeMode::SKIP, "load restores quantize");

    // Default settings map to 0/0/0 (v1-compatible).
    UIState def = freshState();
    const persistence::PersistableConfig dcfg = toPersistableConfig(def);
    check(dcfg.noteSets[0].scale == 0 && dcfg.noteSets[0].scaleRoot == 0 &&
          dcfg.noteSets[0].quantize == 0,
          "default scale maps to 0/0/0 (v1-compatible)");
}

}  // namespace

int main() {
    test_navigation_has_no_scale_fields();
    test_pitch_edit_leaves_pattern_scale();
    test_cue_matches_scale_library();
    test_persist_roundtrip();

    if (failures == 0) {
        std::printf("example_pitchset_scale_view: all checks passed\n");
        return 0;
    }
    std::printf("example_pitchset_scale_view: %d check(s) failed\n", failures);
    return 1;
}
