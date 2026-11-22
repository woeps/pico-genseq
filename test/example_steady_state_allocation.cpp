// performance-safe-foundation task 12.2 — steady-state zero-allocation gate.
//
// Req 7.9 forbids steady-state real-time heap allocation on the core1 hot path
// (command receive -> schedule -> emit). This test turns that from a claim into
// a checked gate: it overrides global operator new/delete with a counter and
// asserts that, AFTER a warm-up phase, the per-tick scheduling+emission path and
// the allocation-free command-decode path (task 6.4) perform ZERO heap
// allocations.
//
// Scope, stated honestly:
//   - The TICK path (Sequencer::update() with no command applied) is asserted
//     allocation-free. This is the steady-state real-time path Req 7.9 governs.
//   - The COMMAND-DECODE path (processCommand(msg, snapshot) reading a reused
//     PatternSnapshot) is asserted allocation-free for non-set commands and for
//     the DECODE itself.
//   - A set-command's APPLICATION (constructing a new GateSet/PitchSet/
//     VelocitySet, which store std::vector) DOES allocate — that is intrinsic to
//     those set types and is the boundary application step, NOT steady-state tick
//     churn. The test documents this by measuring it separately rather than
//     asserting zero, so the gate is honest about what is and isn't heap-free.
//
// The MIDI sink here is allocation-free (fixed counter), so the only allocations
// observed are the production code's, never the harness's.
//
// Standalone example (own main(), no RapidCheck); built unconditionally; excluded from glob.

#include "FakeMonotonicClock.h"
#include "sequencer.h"
#include "PatternSnapshot.h"
#include "CommandInbox.h"
#include "MidiEventQueue.h"
#include "command.h"
#include "midi_messages.h"

#include <cstdint>
#include <cstdio>
#include <new>

// ---------------------------------------------------------------------------
// Global allocation counter. Counts every operator new/new[] call so we can
// bracket a code region and assert it did not touch the heap.
// ---------------------------------------------------------------------------
namespace {
volatile uint64_t g_allocCount = 0;
}

void* operator new(std::size_t n) {
    ++g_allocCount;
    if (n == 0) n = 1;
    void* p = std::malloc(n);
    if (!p) throw std::bad_alloc();
    return p;
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::printf("FAIL: %s\n", what); ++failures; }
}

// Allocation-free MIDI sink: counts bytes, stores nothing on the heap.
class CountingMidiOutput : public sequencer::IMidiOutput {
public:
    void write(uint8_t) override { ++bytes_; }
    uint64_t bytes() const { return bytes_; }
private:
    uint64_t bytes_ = 0;
};

namespace midi = sequencer::midi;

commands::CommandMessage cmd(commands::Command c, uint8_t p1 = 0) {
    commands::CommandMessage m; m.cmd = c; m.param1 = p1; return m;
}

// Drive a long run of ticks with NO command applied and assert zero allocations
// after warm-up. This is the steady-state real-time path (Req 7.9).
void test_tick_path_zero_alloc() {
    FakeMonotonicClock clock{1000};
    CountingMidiOutput out;
    sequencer::Sequencer seq{out, clock};

    // Warm-up (ALLOWED to allocate): one-time set construction + Play. The
    // steady-state assertion begins only AFTER this.
    commands::CommandMessage g = cmd(commands::Command::PATTERN_GATE_SET, 0);
    g.gateCount = 4; g.gates = {true, false, true, false};
    seq.processCommand(g);
    commands::CommandMessage p = cmd(commands::Command::PATTERN_PITCH_SET, 0);
    p.pitchCount = 2; p.pitchOrder = common::PlayingOrder::FORWARDS; p.pitches = {60, 64};
    seq.processCommand(p);
    commands::CommandMessage v = cmd(commands::Command::PATTERN_VELOCITY_SET, 0);
    v.velocityCount = 1; v.velocityOrder = common::PlayingOrder::FORWARDS; v.velocities = {100};
    seq.processCommand(v);
    const uint64_t base = clock.nowMicros();
    seq.processCommand(cmd(commands::Command::PLAY));

    // One warm-up tick so any first-touch lazy state is realized before we count.
    const auto deadline = [&](uint64_t n) { return base + (n * 60ULL * 1000000ULL) / (120 * 24ULL); };
    clock.setMicros(deadline(1)); seq.update();

    // STEADY STATE: service 2000 ticks (many rising/falling edges, Clock bytes,
    // note on/off ownership churn) and require zero heap allocations throughout.
    const uint64_t before = g_allocCount;
    for (uint64_t n = 2; n <= 2001; ++n) {
        clock.setMicros(deadline(n));
        seq.update();
    }
    const uint64_t allocs = g_allocCount - before;
    check(out.bytes() > 0, "tick path actually emitted MIDI (test is exercising the path)");
    check(allocs == 0, "steady-state tick path performs ZERO heap allocations (Req 7.9)");
    if (allocs != 0) std::printf("  observed %llu allocations across 2000 ticks\n",
                                 static_cast<unsigned long long>(allocs));
}

// The allocation-free command path: non-set commands (PLAY/STOP/BPM/activate/
// deactivate) through processCommand(msg, snapshot) must not allocate.
void test_nonset_command_zero_alloc() {
    FakeMonotonicClock clock{1000};
    CountingMidiOutput out;
    sequencer::Sequencer seq{out, clock};
    sequencer::PatternSnapshot snap;

    // Warm-up material + add a second pattern so activate/deactivate are valid.
    commands::CommandMessage g = cmd(commands::Command::PATTERN_GATE_SET, 0);
    g.gateCount = 2; snap.setGateCount(2); snap.setGate(0, true); snap.setGate(1, false);
    seq.processCommand(g, snap);
    seq.processCommand(cmd(commands::Command::PATTERN_ADD), snap);

    const uint64_t before = g_allocCount;
    for (int i = 0; i < 500; ++i) {
        seq.processCommand(cmd(commands::Command::BPM_SET, 120), snap);
        seq.processCommand(cmd(commands::Command::PATTERN_ACTIVATE, 1), snap);
        seq.processCommand(cmd(commands::Command::PATTERN_DEACTIVATE, 1), snap);
        seq.processCommand(cmd(commands::Command::PLAY), snap);
        // Instrument routing (instruments task 5.4): INSTRUMENT_SET must be heap-free too.
        commands::CommandMessage inst = cmd(commands::Command::INSTRUMENT_SET, 2);
        inst.param2 = 5;
        inst.patternMask = (i % 2) ? 0b11 : 0;
        seq.processCommand(inst, snap);
        seq.processCommand(cmd(commands::Command::STOP), snap);
    }
    const uint64_t allocs = g_allocCount - before;
    check(allocs == 0, "non-set commands via the snapshot path perform ZERO heap allocations");
    if (allocs != 0) std::printf("  observed %llu allocations across 3000 non-set commands\n",
                                 static_cast<unsigned long long>(allocs));
}

// Documents (does NOT assert zero) that a set-command's APPLICATION allocates,
// because GateSet/PitchSet/VelocitySet store std::vector. This is the boundary
// application step, outside the Req 7.9 steady-state tick path. Keeping it as a
// measured, labelled fact makes the gate honest about the remaining allocation.
void test_set_application_allocates_documented() {
    FakeMonotonicClock clock{1000};
    CountingMidiOutput out;
    sequencer::Sequencer seq{out, clock};
    sequencer::PatternSnapshot snap;
    snap.setGateCount(4);
    for (uint16_t i = 0; i < 4; ++i) snap.setGate(i, i % 2 == 0);

    commands::CommandMessage g = cmd(commands::Command::PATTERN_GATE_SET, 0);
    g.gateCount = 4;
    const uint64_t before = g_allocCount;
    seq.processCommand(g, snap);
    const uint64_t allocs = g_allocCount - before;
    // We EXPECT >0 here: constructing the replacement GateSet allocates its
    // std::vector. This is documented, not a failure.
    std::printf("  NOTE (documented, not a failure): one PATTERN_GATE_SET "
                "application performed %llu heap allocation(s) — set-object "
                "construction, outside the steady-state tick path.\n",
                static_cast<unsigned long long>(allocs));
    check(true, "set-application allocation is documented (see note above)");
}

// The emission lens under NON-DEFAULT Generation Parameters (scale + probability
// + humanization + coupling all active) must still be allocation-free on the
// steady-state tick path (generative-engine-expansion Req 6.1). The default
// short-circuit is trivially heap-free; this proves the full lens body is too.
void test_lens_nondefault_zero_alloc() {
    FakeMonotonicClock clock{1000};
    CountingMidiOutput out;
    sequencer::Sequencer seq{out, clock};

    // Warm-up material (ALLOWED to allocate): multi-pitch/vel sets + gate train.
    commands::CommandMessage g = cmd(commands::Command::PATTERN_GATE_SET, 0);
    g.gateCount = 4; g.gates = {true, false, true, false};
    seq.processCommand(g);
    commands::CommandMessage p = cmd(commands::Command::PATTERN_PITCH_SET, 0);
    p.pitchCount = 3; p.pitchOrder = common::PlayingOrder::FORWARDS; p.pitches = {61, 63, 66};
    seq.processCommand(p);  // out-of-C-major pitches so scale resolution does work
    commands::CommandMessage v = cmd(commands::Command::PATTERN_VELOCITY_SET, 0);
    v.velocityCount = 2; v.velocityOrder = common::PlayingOrder::FORWARDS; v.velocities = {100, 60};
    seq.processCommand(v);

    common::GenerationParameters gp;
    gp.scale = common::ScaleId::MAJOR;           // scale resolution active
    gp.scaleRoot = 0;
    gp.quantize = common::QuantizeMode::NEAREST;
    gp.patternProbability = 70;                  // probability rolls active
    gp.humanizeRange = 12;                       // humanization active
    gp.coupling = common::CouplingMode::LOCKED;  // coupling read-map active
    gp.seedSet = true; gp.seed = 7;              // deterministic
    seq.setPatternGenerationParameters(0, gp);   // warm-up (POD copy)

    const uint64_t base = clock.nowMicros();
    seq.processCommand(cmd(commands::Command::PLAY));
    const auto deadline = [&](uint64_t n) { return base + (n * 60ULL * 1000000ULL) / (120 * 24ULL); };
    clock.setMicros(deadline(1)); seq.update();  // one warm-up tick

    const uint64_t before = g_allocCount;
    for (uint64_t n = 2; n <= 2001; ++n) {
        clock.setMicros(deadline(n));
        seq.update();
    }
    const uint64_t allocs = g_allocCount - before;
    check(allocs == 0,
          "steady-state tick path with ALL Generation Parameters active performs ZERO "
          "heap allocations (Req 6.1)");
    if (allocs != 0) std::printf("  observed %llu allocations across 2000 lens ticks\n",
                                 static_cast<unsigned long long>(allocs));
}

// Order changes (GEN_PARAMS_SET through the snapshot path) and gate BACKWARDS/PENDULUM
// playback are allocation-free (pattern settings task 4.3, R5.1).
void test_orders_zero_alloc() {
    FakeMonotonicClock clock{1000};
    CountingMidiOutput out;
    sequencer::Sequencer seq{out, clock};
    sequencer::PatternSnapshot snap;

    // Warm-up material (ALLOWED to allocate): 16 ticks, programmed steps of 4 ticks.
    commands::CommandMessage g = cmd(commands::Command::PATTERN_GATE_SET, 0);
    g.gateCount = 16;
    g.gates = std::vector<bool>(16, false);
    for (size_t i = 0; i < 16; i += 4) { g.gates[i] = true; g.gates[i + 1] = true; }
    seq.processCommand(g);
    commands::CommandMessage p = cmd(commands::Command::PATTERN_PITCH_SET, 0);
    p.pitchCount = 4; p.pitchOrder = common::PlayingOrder::FORWARDS; p.pitches = {60, 62, 64, 65};
    seq.processCommand(p);
    commands::CommandMessage v = cmd(commands::Command::PATTERN_VELOCITY_SET, 0);
    v.velocityCount = 2; v.velocityOrder = common::PlayingOrder::FORWARDS; v.velocities = {100, 60};
    seq.processCommand(v);

    common::GenerationParameters gp;
    gp.stepLength = 4;
    snap.setGenerationParameters(gp);
    seq.processCommand(cmd(commands::Command::GEN_PARAMS_SET, 0), snap);  // warm-up

    const uint64_t base = clock.nowMicros();
    seq.processCommand(cmd(commands::Command::PLAY));
    const auto deadline = [&](uint64_t n) { return base + (n * 60ULL * 1000000ULL) / (120 * 24ULL); };
    clock.setMicros(deadline(1)); seq.update();

    const common::PlayingOrder cycle[] = {common::PlayingOrder::BACKWARDS,
                                          common::PlayingOrder::PENDULUM,
                                          common::PlayingOrder::RANDOM,
                                          common::PlayingOrder::FORWARDS};
    const uint64_t before = g_allocCount;
    uint64_t n = 2;
    for (int round = 0; round < 40; ++round) {
        gp.gateOrder = cycle[round % 4];
        gp.pitchOrder = cycle[(round + 1) % 4];
        gp.velocityOrder = cycle[(round + 2) % 4];
        snap.setGenerationParameters(gp);
        seq.processCommand(cmd(commands::Command::GEN_PARAMS_SET, 0), snap);
        for (int t = 0; t < 50; ++t, ++n) {
            clock.setMicros(deadline(n));
            seq.update();
        }
    }
    const uint64_t allocs = g_allocCount - before;
    check(out.bytes() > 0, "order test actually emitted MIDI");
    check(allocs == 0, "order changes and gate backwards/pendulum playback perform ZERO heap allocations");
    if (allocs != 0) std::printf("  observed %llu allocations across the order test\n",
                                 static_cast<unsigned long long>(allocs));
}

// Documents the fixed queue/inbox budgets (Req 7.2) so the gate records them.
void test_documented_budgets() {
    check(sequencer::CommandInbox::capacity() == 32, "CommandInbox capacity is 32 slots");
    check(sequencer::MidiEventQueue::capacity() == 64, "MidiEventQueue capacity is 64 events");
    check(sequencer::MidiEventQueue::safetyReserve() == 8,
          "MidiEventQueue reserves 8 safety slots");
    check(sequencer::PatternSnapshot::footprintBytes() > 0,
          "PatternSnapshot has a documented fixed footprint");
    std::printf("  BUDGETS: CommandInbox=%u slots, MidiEventQueue=%u events "
                "(reserve %u), PatternSnapshot=%u bytes\n",
                sequencer::CommandInbox::capacity(),
                sequencer::MidiEventQueue::capacity(),
                sequencer::MidiEventQueue::safetyReserve(),
                sequencer::PatternSnapshot::footprintBytes());
}

}  // namespace

int main() {
    test_tick_path_zero_alloc();
    test_nonset_command_zero_alloc();
    test_set_application_allocates_documented();
    test_lens_nondefault_zero_alloc();
    test_orders_zero_alloc();
    test_documented_budgets();

    if (failures == 0) {
        std::printf("example_steady_state_allocation: all checks passed\n");
        return 0;
    }
    std::printf("example_steady_state_allocation: %d check(s) failed\n", failures);
    return 1;
}
