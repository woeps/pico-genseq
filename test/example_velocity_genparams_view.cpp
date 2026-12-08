// Generation Parameters after the playback settings moved to the Pattern (host).
//
//   - the boot restore sends every pattern's settings (from patternSettings) to core1;
//   - a Gate Set's per-step probability previews immediately without resending the gate array,
//     and ESC sends the committed values back;
//   - the humanize / seed / coupling / probability settings of a Pattern survive the save
//     mapping (stored with the Sets the Pattern references until the format carries them).
//
// Compiles the real Reducer.cpp + PersistMapping.cpp with host-safe commands::
// seam stubs; links genseq_emission. Own main(), excluded from the glob.

#include "ui/state/Reducer.h"
#include "ui/state/UIState.h"
#include "ui/state/PersistMapping.h"
#include "commands/command.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace commands {
// Records every GEN_PARAMS_SET the reducer would send to core1, so the boot
// restore test can assert the loaded Generation Parameters reach the engine.
struct SentGenParams { uint8_t pattern; common::GenerationParameters params; };
std::vector<SentGenParams> g_sentGenParams;
int g_gateSetSends = 0;  // PATTERN_GATE_SET count: each one restarts the gate at step 0 on core1

void sendCommand(Command, uint8_t, uint8_t) {}
void sendGateSet(uint8_t, const std::vector<bool>&) { ++g_gateSetSends; }
void sendPitchSet(uint8_t, uint8_t, const std::vector<uint8_t>&) {}
void sendGateSetMulti(uint16_t, const std::vector<bool>&) {}
void sendInstrumentSet(uint8_t, uint8_t, uint16_t, bool, uint8_t) {}
void sendPatternActiveAt(uint8_t, bool, uint8_t) {}
void sendPitchSetMulti(uint16_t, uint8_t, const std::vector<uint8_t>&) {}
void sendVelocitySetMulti(uint16_t, uint8_t, const std::vector<uint8_t>&) {}
void sendVelocitySet(uint8_t, uint8_t, const std::vector<uint8_t>&) {}
void sendGenParams(uint8_t p, const common::GenerationParameters& gp) {
    g_sentGenParams.push_back({p, gp});
}
}  // namespace commands

namespace {

using namespace ui::state;

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::printf("FAIL: %s\n", what); ++failures; }
}

// silicon finding: after a boot load, core1 ran default gen-params. Assert the restore
// pushes every pattern's settings.
void test_restore_sends_genparams() {
    UIState s;
    s.patternCount = 2;
    s.patternSettings[0].patternProbability = 50;
    s.patternSettings[0].scale = common::ScaleId::MAJOR;
    s.patternSettings[0].humanizeRange = 20;
    s.patternSettings[0].seedSet = true;
    s.patternSettings[0].seed = 7;
    s.patternSettings[1].coupling = common::CouplingMode::LOCKED;

    commands::g_sentGenParams.clear();
    restoreSequencerFromState(s);

    bool saw0 = false, saw1 = false;
    for (const auto& e : commands::g_sentGenParams) {
        if (e.pattern == 0) {
            saw0 = e.params.patternProbability == 50 &&
                   e.params.scale == common::ScaleId::MAJOR &&
                   e.params.humanizeRange == 20 && e.params.seedSet && e.params.seed == 7;
        }
        if (e.pattern == 1) saw1 = e.params.coupling == common::CouplingMode::LOCKED;
    }
    check(saw0, "restore sends pattern 0's settings (prob/scale/humanize/seed) to core1");
    check(saw1, "restore sends pattern 1's settings (coupling) to core1");
}

// Scrubbing a per-step probability must not resend the gate array (it restarts the gate at step 0
// on core1), must preview the draft gen-params at once, and ESC must send the committed ones back.
void test_gate_probability_preview() {
    UIState s;
    s.patternCount = 1;
    s.selectedPattern = 0;
    beginGateSetEdit(s);

    s.selectedGateSetProperty = GateSetProperty::STEP_GRID;
    s.selectedGateStep = 1;
    commands::g_gateSetSends = 0;
    commands::g_sentGenParams.clear();
    adjustGateSetValue(s, 1, false);  // INHERIT -> 0 %
    check(commands::g_gateSetSends == 0, "per-step probability change does not resend gates");
    check(!commands::g_sentGenParams.empty() &&
              commands::g_sentGenParams.back().params.stepProbability[1] == 0,
          "per-step probability change previews immediately");

    s.selectedGateSetProperty = GateSetProperty::PULSES;
    commands::g_gateSetSends = 0;
    adjustGateSetValue(s, 1, false);
    check(commands::g_gateSetSends == 1, "a gate-structure change still sends the gate array");

    commands::g_sentGenParams.clear();
    undoGateSetEdit(s);
    check(!commands::g_sentGenParams.empty() &&
              commands::g_sentGenParams.back().params.stepProbability[1] == common::STEP_PROB_INHERIT,
          "ESC sends the committed gen-params back (step INHERIT)");
}

// A Pattern's probability, humanize, seed, coupling and orders survive the save mapping.
void test_persist_roundtrip() {
    UIState s;
    s.patternCount = 1;
    PatternSettings& ps = s.patternSettings[0];
    ps.patternProbability = 60;
    ps.humanizeRange = 12;
    ps.seedSet = true;
    ps.seed = 7;
    ps.coupling = common::CouplingMode::LOCKED;
    ps.pitchOrder = common::PlayingOrder::PENDULUM;
    ps.velocityOrder = common::PlayingOrder::BACKWARDS;

    UIState loaded;
    applyPersistableConfig(loaded, toPersistableConfig(s));
    const PatternSettings& l = loaded.patternSettings[0];
    check(l.patternProbability == 60, "probability survives save/load");
    check(l.humanizeRange == 12, "humanize survives save/load");
    check(l.seedSet && l.seed == 7, "seed survives save/load");
    check(l.coupling == common::CouplingMode::LOCKED, "coupling survives save/load");
    check(l.pitchOrder == common::PlayingOrder::PENDULUM, "pitch order survives save/load");
    check(l.velocityOrder == common::PlayingOrder::BACKWARDS, "velocity order survives save/load");
}

}  // namespace

int main() {
    test_restore_sends_genparams();
    test_gate_probability_preview();
    test_persist_roundtrip();

    if (failures == 0) {
        std::printf("example_velocity_genparams_view: all checks passed\n");
        return 0;
    }
    std::printf("example_velocity_genparams_view: %d check(s) failed\n", failures);
    return 1;
}
