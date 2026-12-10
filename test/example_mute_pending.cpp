// Quantized mute and unmute on the real Sequencer.
//
// Covers the core1 side of the Performance screen: requests wait for a Boundary (beat, bar), a
// request equal to the applied state cancels, notes are released when a mute applies, a muted
// pattern keeps its gate phase, one pattern's mute never changes another pattern's bytes, and
// Stop keeps pending changes that then apply at the start of the next playback.
//
// Own main(), excluded from the glob.

#include "FakeMonotonicClock.h"
#include "IMidiOutput.h"
#include "TimingPolicy.h"
#include "command.h"
#include "sequencer.h"
#include "sequencer_telemetry.h"

#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

using sequencer::TimingPolicy;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::printf("FAIL: %s\n", what); ++failures; }
}

constexpr uint32_t kTicksPerBeat = 24;
constexpr uint32_t kTicksPerBar = 96;

// Parses the channel-voice stream like a receiver and records protocol violations and the
// serviced tick of every Note On (the harness sets `now`).
struct CheckingOut : sequencer::IMidiOutput {
    std::vector<uint8_t> msg;
    bool keyOn[16][128] = {{false}};
    long ons = 0, offs = 0, doubleOns = 0, strayOffs = 0;
    uint64_t now = 0;
    std::vector<std::pair<uint64_t, uint8_t>> onsAt;       // (tick, channel)
    std::vector<uint8_t> channelBytes[16];                  // voice messages per channel
    void write(uint8_t b) override {
        if (b >= 0xF8) return;
        if (b & 0x80) msg.clear();
        msg.push_back(b);
        if (msg.size() != 3) return;
        const uint8_t status = msg[0] & 0xF0, ch = msg[0] & 0x0F, note = msg[1] & 0x7F;
        channelBytes[ch].insert(channelBytes[ch].end(), msg.begin(), msg.end());
        if (status == 0x90 && msg[2] > 0) {
            ++ons;
            if (keyOn[ch][note]) ++doubleOns;
            keyOn[ch][note] = true;
            onsAt.emplace_back(now, ch);
        } else if (status == 0x80 || status == 0x90) {
            ++offs;
            if (!keyOn[ch][note]) ++strayOffs;
            keyOn[ch][note] = false;
        }
        msg.clear();
    }
    int keysOn() const {
        int c = 0;
        for (auto& row : keyOn) for (bool on : row) c += on ? 1 : 0;
        return c;
    }
    int keysOnChannel(int ch) const {
        int c = 0;
        for (bool on : keyOn[ch]) c += on ? 1 : 0;
        return c;
    }
};

commands::CommandMessage cmd(commands::Command c, uint8_t p1 = 0) {
    commands::CommandMessage m;
    m.cmd = c;
    m.param1 = p1;
    return m;
}

struct Harness {
    FakeMonotonicClock clock{1000};
    CheckingOut out;
    sequencer::Sequencer seq{out, clock};
    uint16_t bpm = 120;
    uint64_t base = 0;
    uint64_t lastTick = 0;
    bool started = false;

    void setGate(uint8_t p, const std::vector<bool>& g) {
        commands::CommandMessage m = cmd(commands::Command::PATTERN_GATE_SET, p);
        m.gateCount = static_cast<uint16_t>(g.size());
        m.gates = g;
        seq.processCommand(m);
    }
    void setPitch(uint8_t p, const std::vector<uint8_t>& v) {
        commands::CommandMessage m = cmd(commands::Command::PATTERN_PITCH_SET, p);
        m.pitchCount = static_cast<uint8_t>(v.size());
        m.pitches = v;
        seq.processCommand(m);
    }
    // n patterns, pattern i on its own slot i and channel i
    void setupPatterns(uint8_t n) {
        for (uint8_t i = 1; i < n; ++i) seq.processCommand(cmd(commands::Command::PATTERN_ADD));
        for (uint8_t i = 0; i < n; ++i) seq.applyInstrument(i, i, static_cast<uint16_t>(1u << i), false);
    }
    uint64_t deadline(uint64_t n) const { return base + (n * 60ULL * 1000000ULL) / (bpm * 24ULL); }
    // Start playing and service tick 0, so the timeline has served one tick.
    void play() {
        base = clock.nowMicros();
        seq.processCommand(cmd(commands::Command::PLAY));
        started = true;
        lastTick = 0;
        out.now = 0;
        clock.setMicros(deadline(0));
        seq.update();
    }
    // Service logical tick n (n > the last serviced one, one at a time).
    void step(uint64_t n) {
        out.now = n;
        clock.setMicros(deadline(n));
        seq.update();
        lastTick = n;
    }
    void stepTo(uint64_t n) { for (uint64_t k = lastTick + 1; k <= n; ++k) step(k); }
    bool pattern(uint8_t p) const { return ((seq.activePatternMask() >> p) & 1u) != 0; }
};

uint32_t period(TimingPolicy p) { return p == TimingPolicy::NextBeat ? kTicksPerBeat : kTicksPerBar; }

// A request made after step n (n ticks served) applies at the tick of index
// (n / period + 1) * period, the first tick of the next beat or bar, and not one tick earlier.
void test_boundary_pattern() {
    for (TimingPolicy pol : {TimingPolicy::NextBeat, TimingPolicy::NextBar}) {
        for (uint64_t start : {0u, 1u, 5u, 23u, 24u, 47u, 95u, 96u, 130u}) {
            Harness h;
            h.setupPatterns(2);
            h.setGate(0, {true, false});
            h.play();
            h.stepTo(start);
            const uint64_t c = start;  // ticks served so far (step n has served ticks 0..n-1)
            h.seq.requestPatternActive(0, false, pol);
            check(h.seq.pendingPatternMask() == 1u, "mute request is pending while playing");
            check(h.pattern(0), "still active before the boundary");
            // the tick of index T is serviced by step T + 1
            const uint64_t expected = (c / period(pol) + 1) * period(pol) + 1;
            uint64_t applied = 0;
            for (uint64_t k = start + 1; k <= expected + 2; ++k) {
                h.step(k);
                if (!h.pattern(0)) { applied = k; break; }
            }
            if (applied != expected) std::printf("  start=%llu pol=%d applied=%llu expected=%llu\n",(unsigned long long)start,(int)pol,(unsigned long long)applied,(unsigned long long)expected);
            check(applied == expected, "mute applies at the boundary tick");
            check(h.seq.pendingPatternMask() == 0u, "pending cleared after it applied");
        }
    }
}

void test_boundary_instrument() {
    for (TimingPolicy pol : {TimingPolicy::NextBeat, TimingPolicy::NextBar}) {
        Harness h;
        h.setupPatterns(2);
        h.setGate(0, {true, true, false});
        h.play();
        h.stepTo(10);
        h.seq.requestInstrument(0, 0, true, 0, pol);
        check(h.seq.pendingInstrumentMask() == 1u, "instrument mute pending");
        check(h.seq.instrumentMutedMask() == 0u, "not muted before the boundary");
        const uint64_t expected = (10 / period(pol) + 1) * period(pol) + 1;
        uint64_t applied = 0;
        for (uint64_t k = 11; k <= expected + 2; ++k) {
            h.step(k);
            if (h.seq.instrumentMutedMask() & 1u) { applied = k; break; }
        }
        check(applied == expected, "instrument mute applies at the boundary tick");
        check(h.out.keysOnChannel(0) == 0, "the muted Instrument's notes are released");
    }
}

// Immediate and stopped requests apply at once.
void test_immediate_and_stopped() {
    Harness h;
    h.setupPatterns(2);
    h.seq.requestPatternActive(1, false, TimingPolicy::NextBar);  // stopped: at once
    check(!h.pattern(1) && h.seq.pendingPatternMask() == 0u, "stopped: mute applies at once");
    h.seq.requestPatternActive(1, true, TimingPolicy::NextBar);
    h.play();
    h.stepTo(3);
    h.seq.requestPatternActive(0, false, TimingPolicy::Immediate);
    check(!h.pattern(0) && h.seq.pendingPatternMask() == 0u, "Immediate applies at once");
}

// A request equal to the applied state cancels; a second request replaces.
void test_cancel_and_replace() {
    Harness h;
    h.setupPatterns(2);
    h.setGate(0, {true, false});
    h.play();
    h.stepTo(2);
    h.seq.requestPatternActive(0, false, TimingPolicy::NextBar);
    h.seq.requestPatternActive(0, false, TimingPolicy::NextBeat);  // replaces: now earlier
    check(h.seq.pendingPatternMask() == 1u, "one entry per target");
    h.seq.requestPatternActive(0, true, TimingPolicy::NextBeat);   // equals applied: cancel
    check(h.seq.pendingPatternMask() == 0u, "cancel clears the pending entry");
    h.stepTo(200);
    check(h.pattern(0), "a cancelled mute never applies");

    h.seq.requestInstrument(1, 1, true, 0, TimingPolicy::NextBar);
    check(h.seq.pendingInstrumentMask() == 2u, "instrument pending");
    h.seq.requestInstrument(1, 1, false, 2, TimingPolicy::NextBar);
    check(h.seq.pendingInstrumentMask() == 0u, "instrument cancel clears it");
    h.stepTo(400);
    check(h.seq.instrumentMutedMask() == 0u, "a cancelled Instrument mute never applies");

    // an immediate edit of the same target also cancels
    h.seq.requestPatternActive(0, false, TimingPolicy::NextBar);
    h.seq.processCommand(cmd(commands::Command::PATTERN_ACTIVATE, 0));
    check(h.seq.pendingPatternMask() == 0u, "an immediate activate clears the pending mute");
}

// Random requests, Stop and Play keep the stream balanced and release notes.
void test_note_safety_random() {
    for (unsigned seed = 1; seed <= 40; ++seed) {
        std::mt19937 rng(seed);
        auto R = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
        Harness h;
        h.setupPatterns(3);
        for (uint8_t p = 0; p < 3; ++p) {
            std::vector<bool> g(static_cast<size_t>(R(2, 12)));
            for (size_t i = 0; i < g.size(); ++i) g[i] = R(0, 99) < 60;
            h.setGate(p, g);
            h.setPitch(p, {static_cast<uint8_t>(55 + p), static_cast<uint8_t>(60 + p)});
        }
        h.play();
        uint64_t t = 0;
        for (int i = 0; i < 400; ++i) {
            const int op = R(0, 9);
            const TimingPolicy pol = static_cast<TimingPolicy>(R(0, 2));
            if (op <= 2) h.seq.requestPatternActive(static_cast<size_t>(R(0, 2)), R(0, 1) != 0, pol);
            else if (op <= 4) {
                const uint8_t s = static_cast<uint8_t>(R(0, 2));
                const bool muted = R(0, 1) != 0;
                h.seq.requestInstrument(s, s, muted, muted ? 0 : static_cast<uint16_t>(1u << s), pol);
            } else if (op == 5 && R(0, 3) == 0) {
                h.seq.processCommand(cmd(commands::Command::STOP));
                check(h.out.keysOn() == 0, "no key on after Stop");
                h.play();
                t = 0;
            }
            const uint64_t steps = static_cast<uint64_t>(R(1, 30));
            for (uint64_t k = 0; k < steps; ++k) {
                h.step(++t);
                if (h.seq.activePatternMask() == 0 || h.seq.instrumentMutedMask() == 7u) {
                    // every pattern silenced: nothing may be left sounding
                    if (h.seq.activePatternMask() == 0) check(h.out.keysOn() == 0, "all patterns muted: no key on");
                }
            }
        }
        h.seq.processCommand(cmd(commands::Command::STOP));
        check(h.out.doubleOns == 0, "no Note On for a key that is already on");
        check(h.out.strayOffs == 0, "no Note Off for a key that is off");
        check(h.out.keysOn() == 0, "every key is off after Stop");
    }
}

// A muted pattern keeps its gate phase. Onsets after the unmute fall on the same
// ticks as in a run that was never muted.
void test_phase_kept() {
    const std::vector<bool> gate = {true, false, false, true, false, true, false, false, false, true};
    auto run = [&](bool mute) {
        Harness h;
        h.setupPatterns(1);
        h.setGate(0, gate);
        h.play();
        h.stepTo(30);
        if (mute) h.seq.requestPatternActive(0, false, TimingPolicy::Immediate);
        h.stepTo(77);
        if (mute) h.seq.requestPatternActive(0, true, TimingPolicy::Immediate);
        h.stepTo(200);
        std::vector<uint64_t> ticks;
        for (const auto& on : h.out.onsAt) if (on.first > 78) ticks.push_back(on.first);
        return ticks;
    };
    const auto a = run(false);
    const auto b = run(true);
    check(!a.empty(), "reference run has onsets");
    check(a == b, "onset ticks after an unmute match a never-muted pattern");
}

// Muting one pattern does not change another pattern's bytes.
void test_independence() {
    auto run = [&](bool mute) {
        Harness h;
        h.setupPatterns(2);
        h.setGate(0, {true, false, true, true, false});
        h.setGate(1, {true, true, false, false});
        h.setPitch(0, {60, 62, 64});
        h.setPitch(1, {48, 50});
        h.play();
        h.stepTo(20);
        if (mute) h.seq.requestPatternActive(1, false, TimingPolicy::NextBeat);
        h.stepTo(70);
        if (mute) h.seq.requestPatternActive(1, true, TimingPolicy::NextBeat);
        h.stepTo(300);
        h.seq.processCommand(cmd(commands::Command::STOP));
        return h.out.channelBytes[0];
    };
    check(run(false) == run(true), "pattern 0's bytes are the same with and without pattern 1 muted");
}

// Stop keeps pending changes; Play applies them before the first note.
void test_stop_keeps_pending() {
    Harness h;
    h.setupPatterns(2);
    h.setGate(0, {true, true, false});
    h.setGate(1, {true, false});
    h.play();
    h.stepTo(5);
    h.seq.requestPatternActive(0, false, TimingPolicy::NextBar);
    h.seq.requestInstrument(1, 1, true, 0, TimingPolicy::NextBar);
    h.seq.processCommand(cmd(commands::Command::STOP));
    check(h.seq.pendingPatternMask() == 1u, "pattern pending survives Stop");
    check(h.seq.pendingInstrumentMask() == 2u, "Instrument pending survives Stop");
    check(h.pattern(0) && h.seq.instrumentMutedMask() == 0u, "applied state unchanged by Stop");
    h.out.ons = 0;
    h.out.onsAt.clear();
    h.play();
    check(!h.pattern(0), "pending mute applied at the start of playback");
    check((h.seq.instrumentMutedMask() & 2u) != 0u, "pending Instrument mute applied at the start");
    check(h.seq.pendingPatternMask() == 0u && h.seq.pendingInstrumentMask() == 0u, "nothing pending after Play");
    h.stepTo(40);
    bool pattern0Sounded = false, pattern1Sounded = false;
    for (const auto& on : h.out.onsAt) { if (on.second == 0) pattern0Sounded = true; if (on.second == 1) pattern1Sounded = true; }
    check(!pattern0Sounded && !pattern1Sounded, "the muted targets never sound after Play");
}

// Removing a pattern shifts the pending entries of the patterns above it.
void test_remove_shifts_pending() {
    Harness h;
    h.setupPatterns(3);
    h.play();
    h.stepTo(3);
    h.seq.requestPatternActive(2, false, TimingPolicy::NextBar);
    h.seq.processCommand(cmd(commands::Command::PATTERN_REMOVE, 0));
    check(h.seq.pendingPatternMask() == 2u, "pending entry of pattern 2 moves to index 1");
    h.stepTo(200);
    check(!h.pattern(1) && h.pattern(0), "the shifted entry applies to the same pattern");
}

// Commands through processCommand: flags decode, requests are counted (valid or not), and the
// telemetry follows the applied and pending state.
void test_commands_and_telemetry() {
    namespace tel = sequencer;
    Harness h;
    h.setupPatterns(3);
    h.setGate(0, {true, false, true});
    check(tel::g_activePatternMask == 0x7u, "all three patterns active after setup");
    check(tel::g_instrumentMutedMask == 0u, "no Instrument muted");
    const uint32_t done0 = tel::g_muteRequestsDone;

    // plain set with the muted flag: applied at once, not counted as a request
    commands::CommandMessage m = cmd(commands::Command::INSTRUMENT_SET, 1);
    m.param2 = commands::packInstrumentFlags(1, true, 0);
    m.patternMask = 0;
    h.seq.processCommand(m);
    check(tel::g_instrumentMutedMask == 2u, "muted flag of a plain set is published");
    check(tel::g_muteRequestsDone == done0, "a plain set is not a mute request");
    m.param2 = commands::packInstrumentFlags(1, false, 0);
    m.patternMask = 2;
    h.seq.processCommand(m);
    check(tel::g_instrumentMutedMask == 0u, "unmuting by a plain set is published");

    h.play();
    h.stepTo(3);
    // a quantized request: pending is published, the counter moves
    commands::CommandMessage r = cmd(commands::Command::PATTERN_ACTIVE_AT, 2);
    r.param2 = commands::packActiveAt(false, 2);
    h.seq.processCommand(r);
    check(tel::g_pendingPatternMask == 4u && tel::g_activePatternMask == 7u, "pending mute published, not yet applied");
    check(tel::g_muteRequestsDone == done0 + 1, "the request is counted");
    // an invalid request is counted too, and changes nothing
    commands::CommandMessage bad = cmd(commands::Command::PATTERN_ACTIVE_AT, 9);
    bad.param2 = commands::packActiveAt(false, 1);
    h.seq.processCommand(bad);
    check(tel::g_muteRequestsDone == done0 + 2 && tel::g_pendingPatternMask == 4u,
          "an invalid request is counted and ignored");
    // an Instrument request
    m.param2 = commands::packInstrumentFlags(0, true, 3);
    m.param1 = 0;
    m.patternMask = 0;
    h.seq.processCommand(m);
    check(tel::g_pendingInstrumentMask == 1u && tel::g_instrumentMutedMask == 0u, "Instrument request pending");
    check(tel::g_muteRequestsDone == done0 + 3, "the Instrument request is counted");
    // applied at the boundary: the applied mask changes in the same step as the pending bit
    for (uint64_t k = 4; k <= 98; ++k) {
        h.step(k);
        const uint32_t pend = tel::g_pendingPatternMask;
        const uint32_t act = tel::g_activePatternMask;
        check(!(pend == 0 && (act & 4u) != 0 && k > 97), "mute applied by the bar boundary");
    }
    check(tel::g_pendingPatternMask == 0u && (tel::g_activePatternMask & 4u) == 0u, "pending mute applied and published");
    check(tel::g_pendingInstrumentMask == 0u && tel::g_instrumentMutedMask == 1u, "Instrument mute applied and published");

    // playhead: previous gate position while playing, 0 once stopped
    h.seq.processCommand(cmd(commands::Command::STOP));
    for (int p = 0; p < 16; ++p) check(tel::g_patternStep[p] == 0, "steps are 0 when stopped");
    Harness g;
    g.setupPatterns(1);
    g.setGate(0, {true, false, true, false, true});
    g.play();
    g.stepTo(7);
    // after step n the gate has served n ticks: serviced step is (n - 1) % 5
    check(tel::g_patternStep[0] == (7 - 1) % 5, "playhead is the step serviced at the latest tick");

    // removing a pattern shifts the published masks
    Harness r2;
    r2.setupPatterns(3);
    r2.seq.processCommand(cmd(commands::Command::PATTERN_DEACTIVATE, 2));
    check(tel::g_activePatternMask == 3u, "pattern 2 muted");
    r2.seq.processCommand(cmd(commands::Command::PATTERN_REMOVE, 0));
    check(tel::g_activePatternMask == 1u, "masks shift down with the removed pattern");
}

// Requests inside one batch frame resolve to one tick, even when the clock crosses a beat
// boundary between them: the tick path is held while the frame is open.
void test_batch_resolves_one_tick() {
    for (TimingPolicy pol : {TimingPolicy::NextBeat, TimingPolicy::NextBar}) {
        Harness h;
        h.setupPatterns(3);
        h.setGate(0, {true, false});
        h.play();
        h.stepTo(period(pol) - 1);  // one tick before the boundary has been served
        h.clock.setMicros(h.deadline(period(pol)) - 100);
        h.seq.processCommand(cmd(commands::Command::BATCH_BEGIN, 2));
        h.seq.requestPatternActive(0, false, pol);
        // The clock moves past the next tick while the frame is open: nothing may be serviced.
        h.clock.setMicros(h.deadline(period(pol)) + 100);
        h.seq.update();
        h.seq.requestPatternActive(1, false, pol);
        h.seq.processCommand(cmd(commands::Command::BATCH_END));
        uint64_t first = 0, second = 0;
        for (uint64_t k = h.lastTick + 1; k <= period(pol) + 6; ++k) {
            h.step(k);
            if (!first && !h.pattern(0)) first = k;
            if (!second && !h.pattern(1)) second = k;
        }
        check(first != 0 && first == second, "both flags of one batch apply on the same tick");
    }
}

// --- Manual policy: staged requests and PENDING_RELEASE ---

commands::CommandMessage wirePattern(uint8_t p, bool want, uint8_t policy) {
    commands::CommandMessage m = cmd(commands::Command::PATTERN_ACTIVE_AT, p);
    m.param2 = commands::packActiveAt(want, policy);
    return m;
}

// Nothing changes while requests are staged, however long it plays; a release applies all of
// them on one serviced tick.
void test_manual_silent_then_release() {
    Harness h;
    h.setupPatterns(3);
    h.setGate(0, {true, false});
    h.setGate(1, {true, true});
    h.play();
    h.stepTo(10);
    h.seq.processCommand(wirePattern(0, false, commands::kPolicyManual));
    h.seq.processCommand(wirePattern(1, false, commands::kPolicyManual));
    commands::CommandMessage inst = cmd(commands::Command::INSTRUMENT_SET, 2);
    inst.param2 = commands::packInstrumentFlags(2, true, commands::kPolicyManual + 1);
    inst.patternMask = 0;
    h.seq.processCommand(inst);
    check(h.seq.pendingPatternMask() == 3u && h.seq.stagedPatternMask() == 3u,
          "staged pattern requests are pending and staged");
    check(h.seq.pendingInstrumentMask() == 4u && h.seq.stagedInstrumentMask() == 4u,
          "staged Instrument request is pending and staged");
    check(sequencer::g_stagedPatternMask == 3u && sequencer::g_stagedInstrumentMask == 4u,
          "staged masks are published");
    h.stepTo(300);  // several bars
    check(h.pattern(0) && h.pattern(1) && (h.seq.instrumentMutedMask() & 4u) == 0,
          "nothing applies without a release");
    h.seq.processCommand(cmd(commands::Command::PENDING_RELEASE));
    check(h.seq.stagedPatternMask() == 0u && h.seq.pendingPatternMask() == 3u,
          "released entries are still pending until the next tick");
    check(h.pattern(0) && h.pattern(1), "release itself does not change the applied state");
    h.step(301);
    check(!h.pattern(0) && !h.pattern(1) && (h.seq.instrumentMutedMask() & 4u) != 0,
          "all released entries apply on the next serviced tick");
    check(h.seq.pendingPatternMask() == 0u && h.seq.pendingInstrumentMask() == 0u,
          "table empty after the release");
}

// A release while stopped applies at once and leaves timed pending entries alone.
void test_release_while_stopped() {
    Harness h;
    h.setupPatterns(3);
    h.seq.requestPatternActive(0, false, TimingPolicy::Immediate, true);
    h.seq.requestPatternActive(1, false, TimingPolicy::NextBar, false);  // stopped: at once
    check(h.pattern(0) && !h.pattern(1), "stopped: staged waits, timed applies at once");
    h.seq.releaseStaged();
    check(!h.pattern(0) && h.seq.pendingPatternMask() == 0u, "stopped: release applies at once");
    h.seq.releaseStaged();  // nothing staged: no change
    check(!h.pattern(0), "release without staged entries does nothing");
}

// Play does not apply staged entries; Stop does not drop them.
void test_staged_survive_stop_play() {
    Harness h;
    h.setupPatterns(2);
    h.setGate(0, {true});
    h.seq.requestPatternActive(0, false, TimingPolicy::Immediate, true);
    h.play();
    h.stepTo(5);
    check(h.pattern(0) && h.seq.stagedPatternMask() == 1u, "Play leaves staged entries alone");
    h.seq.processCommand(cmd(commands::Command::STOP));
    check(h.seq.stagedPatternMask() == 1u && h.pattern(0), "Stop keeps staged entries");
    h.play();
    h.stepTo(3);
    check(h.pattern(0) && h.seq.stagedPatternMask() == 1u, "still staged after the next Play");
    h.seq.releaseStaged();
    h.step(4);
    check(!h.pattern(0), "release after Play applies");
}

// A request equal to the applied state cancels a staged entry; a later timed request on the
// same target replaces the staged one.
void test_staged_cancel_and_replace() {
    Harness h;
    h.setupPatterns(2);
    h.play();
    h.stepTo(2);
    h.seq.requestPatternActive(0, false, TimingPolicy::Immediate, true);
    h.seq.requestPatternActive(0, true, TimingPolicy::Immediate, true);
    check(h.seq.pendingPatternMask() == 0u && h.seq.stagedPatternMask() == 0u,
          "asking for the applied state removes the staged entry");
    h.seq.requestPatternActive(1, false, TimingPolicy::Immediate, true);
    h.seq.requestPatternActive(1, false, TimingPolicy::NextBeat, false);
    check(h.seq.stagedPatternMask() == 0u && h.seq.pendingPatternMask() == 2u,
          "a timed request replaces a staged one");
    h.seq.requestInstrument(0, 0, true, 0, TimingPolicy::Immediate, true);
    check(h.seq.stagedInstrumentMask() == 1u, "Instrument staged");
    h.seq.applyInstrument(0, 0, 1, false);
    check(h.seq.pendingInstrumentMask() == 0u && h.seq.stagedInstrumentMask() == 0u,
          "an immediate edit drops the staged Instrument entry");
}

// Removing a pattern shifts staged bits down with the pending bits.
void test_staged_remove_shifts() {
    Harness h;
    h.setupPatterns(3);
    h.seq.requestPatternActive(2, false, TimingPolicy::Immediate, true);
    h.seq.processCommand(cmd(commands::Command::PATTERN_REMOVE, 0));
    check(h.seq.stagedPatternMask() == 2u && h.seq.pendingPatternMask() == 2u,
          "staged mask shifts with the removed pattern");
}

// Random mix: staged entries never change the applied state, a release applies exactly the
// staged set on one tick, and the stream stays balanced.
void test_manual_random() {
    std::mt19937 rng(7);
    for (int round = 0; round < 40; ++round) {
        Harness h;
        h.setupPatterns(4);
        for (uint8_t p = 0; p < 4; ++p) h.setGate(p, {true, false, true});
        h.play();
        uint64_t k = 0;
        for (int op = 0; op < 60; ++op) {
            const uint16_t before = h.seq.activePatternMask();
            const int what = static_cast<int>(rng() % 6);
            if (what == 0) {
                h.seq.processCommand(wirePattern(rng() % 4, rng() % 2, commands::kPolicyManual));
                check(h.seq.activePatternMask() == before, "a staged request changes nothing");
            } else if (what == 1) {
                const uint16_t staged = h.seq.stagedPatternMask();
                const bool onlyStaged = h.seq.pendingPatternMask() == staged;
                uint16_t want = before;
                for (uint8_t p = 0; p < 4; ++p) {
                    if (staged & (1u << p)) want ^= static_cast<uint16_t>(1u << p);
                }
                h.seq.processCommand(cmd(commands::Command::PENDING_RELEASE));
                h.step(h.lastTick + 1);
                if (onlyStaged) check(h.seq.activePatternMask() == want, "release applies exactly the staged set");
            } else if (what == 2) {
                h.seq.processCommand(wirePattern(rng() % 4, rng() % 2, 1 + rng() % 2));
            } else if (what == 3) {
                h.seq.processCommand(cmd(commands::Command::STOP));
                h.play();
                k = 0;
            } else {
                h.stepTo(h.lastTick + 1 + rng() % 30);
            }
        }
        h.seq.processCommand(cmd(commands::Command::STOP));
        check(h.out.strayOffs == 0 && h.out.doubleOns == 0 && h.out.keysOn() == 0,
              "Manual and release keep the note stream balanced");
    }
}

}  // namespace

int main() {
    test_batch_resolves_one_tick();
    test_manual_silent_then_release();
    test_release_while_stopped();
    test_staged_survive_stop_play();
    test_staged_cancel_and_replace();
    test_staged_remove_shifts();
    test_manual_random();
    test_boundary_pattern();
    test_boundary_instrument();
    test_immediate_and_stopped();
    test_cancel_and_replace();
    test_note_safety_random();
    test_phase_kept();
    test_independence();
    test_stop_keeps_pending();
    test_remove_shifts_pending();
    test_commands_and_telemetry();
    if (failures == 0) std::printf("OK: mute pending\n");
    return failures == 0 ? 0 : 1;
}
