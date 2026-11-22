// Pattern settings task 4 -- the playing orders travel in GEN_PARAMS_SET.
//
// Runs the REAL command.cpp encoder/decoder over a std::queue FIFO double and the real Sequencer:
//   - gateOrder, pitchOrder and velocityOrder round-trip through word 8 and the FIFO drains;
//   - two patterns on ONE Note Set (multicast) with different pitchOrder each follow their own
//     order, and changing one pattern's order leaves the other's stream unchanged;
// Own main(), excluded from the glob.

#include <cstdint>
#include <cstdio>
#include <queue>
#include <vector>

static std::queue<uint32_t> g_fifo;

void multicore_fifo_push_blocking(uint32_t v) { g_fifo.push(v); }
uint32_t multicore_fifo_pop_blocking(void) {
    if (g_fifo.empty()) return 0;
    const uint32_t v = g_fifo.front();
    g_fifo.pop();
    return v;
}
bool multicore_fifo_rvalid(void) { return !g_fifo.empty(); }

#include "FakeMonotonicClock.h"
#include "RecordingMidiOutput.h"
#include "command.h"
#include "PatternSnapshot.h"
#include "sequencer.h"
#include "midi_messages.h"

namespace sequencer {
// Befriended by Sequencer: reads a pattern's current orders.
struct GateOrderTestAccess {
    static common::PlayingOrder gate(Sequencer& s, size_t p) { return s.patterns[p].getGateSet().getOrder(); }
    static common::PlayingOrder pitch(Sequencer& s, size_t p) { return s.patterns[p].getPitchSet().getOrder(); }
    static common::PlayingOrder velocity(Sequencer& s, size_t p) { return s.patterns[p].getVelocitySet().getOrder(); }
};
}  // namespace sequencer

namespace midi = sequencer::midi;
using common::PlayingOrder;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::printf("FAIL: %s\n", what); ++failures; }
}

constexpr uint8_t ON = midi::ChannelVoiceMessage::NOTE_ON;

using Notes = std::vector<uint8_t>;

struct Core1 {
    FakeMonotonicClock clock{1000};
    RecordingMidiOutput out;
    sequencer::Sequencer seq{out, clock};
    sequencer::PatternSnapshot snap;
    uint64_t base = 0;
    uint64_t nextTick = 1;

    void drain() {
        while (!g_fifo.empty()) {
            const commands::CommandMessage m = commands::receiveCommandInto(snap);
            seq.processCommand(m, snap);
        }
    }
    // Two patterns, gate {on, off} (onset on odd ticks), four pitches shared by both through
    // ONE multicast Note Set, pattern 0 on MIDI channel 1 and pattern 1 on channel 2.
    Core1() {
        commands::sendCommand(commands::Command::PATTERN_ADD);
        drain();
        commands::sendGateSet(0, {true, false});
        commands::sendGateSet(1, {true, false});
        commands::sendPitchSetMulti(0b11, 4, {60, 62, 64, 65});
        commands::sendVelocitySetMulti(0b11, 1, {100});
        commands::sendInstrumentSet(0, 0, 0b01);
        commands::sendInstrumentSet(1, 1, 0b10);
        drain();
    }
    void orders(uint8_t p, PlayingOrder gate, PlayingOrder pitch, PlayingOrder vel) {
        common::GenerationParameters gp;
        gp.gateOrder = gate;
        gp.pitchOrder = pitch;
        gp.velocityOrder = vel;
        commands::sendGenParams(p, gp);
        drain();
    }
    void play() {
        base = clock.nowMicros();
        commands::sendCommand(commands::Command::PLAY);
        drain();
    }
    void tick(uint64_t n) {
        clock.setMicros(base + (n * 60ULL * 1000000ULL) / (120ULL * 24ULL));
        seq.update();
    }
    // Run `count` onsets; returns the notes of channel `ch` (0-based) among them.
    void run(int count, Notes& ch0, Notes& ch1) {
        for (int i = 0; i < count; ++i) {
            out.clear();
            tick(nextTick);
            nextTick += 2;  // skip the falling tick
            tick(nextTick - 1);
            const auto& r = out.record();
            for (size_t k = 0; k + 2 < r.size(); ++k) {
                if ((r[k] & 0xF0) == ON) (r[k] & 0x0F ? ch1 : ch0).push_back(r[k + 1]);
            }
        }
    }
};

void test_wire_round_trip() {
    sequencer::PatternSnapshot snap;
    common::GenerationParameters in;
    in.gateOrder = PlayingOrder::PENDULUM;
    in.pitchOrder = PlayingOrder::RANDOM;
    in.velocityOrder = PlayingOrder::BACKWARDS;
    in.stepLength = 4;
    commands::sendGenParams(2, in);
    check(g_fifo.size() == 1 + 8, "GEN_PARAMS_SET is a header word and eight payload words");
    commands::receiveCommandInto(snap);
    const common::GenerationParameters& o = snap.generationParameters();
    check(o.gateOrder == in.gateOrder && o.pitchOrder == in.pitchOrder &&
              o.velocityOrder == in.velocityOrder,
          "three orders round-trip (snapshot path)");
    check(g_fifo.empty(), "FIFO drained after the snapshot decode");
    commands::sendGenParams(2, in);
    commands::receiveCommand();
    check(g_fifo.empty(), "FIFO drained after the heap decode");
    check(in.isDefault(), "orders do not take part in isDefault()");
}

void test_two_patterns_one_set_different_orders() {
    // Pattern 1 backwards, pattern 0 forwards.
    Core1 c;
    c.orders(0, PlayingOrder::FORWARDS, PlayingOrder::FORWARDS, PlayingOrder::FORWARDS);
    c.orders(1, PlayingOrder::FORWARDS, PlayingOrder::BACKWARDS, PlayingOrder::FORWARDS);
    c.play();
    Notes a0, a1;
    c.run(8, a0, a1);
    check(a0 == Notes({60, 62, 64, 65, 60, 62, 64, 65}), "pattern 0 plays its Note Set forwards");
    check(a1.size() == 8 && a1[1] == 65 && a1[2] == 64 && a1[3] == 62,
          "pattern 1 plays the same Note Set backwards");

    // Pattern 1 pendulum, pattern 0 still forwards: pattern 0's stream is unchanged.
    Core1 d;
    d.orders(1, PlayingOrder::FORWARDS, PlayingOrder::PENDULUM, PlayingOrder::FORWARDS);
    d.play();
    Notes b0, b1;
    d.run(8, b0, b1);
    check(b0 == a0, "changing pattern 1's order leaves pattern 0 unchanged");
    check(b1 != a1 && b1 != a0, "pattern 1 follows its own (pendulum) order");

    // Changing pattern 1's order while playing leaves pattern 0's stream unchanged too.
    Core1 e;
    e.play();
    Notes f0, f1;
    e.run(4, f0, f1);
    e.orders(1, PlayingOrder::FORWARDS, PlayingOrder::BACKWARDS, PlayingOrder::FORWARDS);
    e.run(4, f0, f1);
    check(f0 == a0, "a mid-play order change on pattern 1 does not touch pattern 0");
}

// Task 5.2: a Set swap never resets a Pattern's order.
void test_set_swap_keeps_order() {
    Core1 c;
    c.orders(1, PlayingOrder::BACKWARDS, PlayingOrder::BACKWARDS, PlayingOrder::PENDULUM);
    c.play();
    Notes a0, a1;
    c.run(2, a0, a1);
    // Replace pattern 1's Note Set (single command), then the shared Note Set (multicast).
    commands::sendPitchSet(1, 4, {70, 72, 74, 75});
    c.drain();
    c.run(4, a0, a1);
    check(a1.size() == 6 && a1[2] == 70 && a1[3] == 75 && a1[4] == 74 && a1[5] == 72,
          "new Note Set starts at its first pitch and then descends (backwards kept)");
    commands::sendPitchSetMulti(0b10, 4, {60, 62, 64, 65});
    c.drain();
    c.run(4, a0, a1);
    check(a1.size() == 10 && a1[6] == 60 && a1[7] == 65 && a1[8] == 64 && a1[9] == 62,
          "pitches still descend after a multicast replacement");

    // Velocity set: PENDULUM survives replacement (observed through the engine, not the wire).
    commands::sendVelocitySet(1, 3, {10, 20, 30});
    c.drain();
    check(sequencer::GateOrderTestAccess::velocity(c.seq, 1) == PlayingOrder::PENDULUM &&
              sequencer::GateOrderTestAccess::pitch(c.seq, 1) == PlayingOrder::BACKWARDS &&
              sequencer::GateOrderTestAccess::gate(c.seq, 1) == PlayingOrder::BACKWARDS,
          "the three orders of the pattern are unchanged by Set replacement");

    // Not playing: a replaced gate set takes over the order too.
    Core1 d;
    d.orders(1, PlayingOrder::PENDULUM, PlayingOrder::FORWARDS, PlayingOrder::FORWARDS);
    commands::sendGateSet(1, {true, false, true, false});
    d.drain();
    check(sequencer::GateOrderTestAccess::gate(d.seq, 1) == PlayingOrder::PENDULUM,
          "a gate set replaced while stopped keeps the gate order");
}

}  // namespace

int main() {
    test_wire_round_trip();
    test_two_patterns_one_set_different_orders();
    test_set_swap_keeps_order();
    if (failures == 0) std::printf("example_pattern_orders: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
