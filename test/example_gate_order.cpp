// Gate playing order (rework-the-relations-between-sets task 3): GateSet::advance().
// Own main(), excluded from the glob.

#include "common/gate_set.h"

#include <cstdint>
#include <cstdio>
#include <vector>

using common::Flank;
using common::GateSet;
using common::PlayingOrder;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::printf("FAIL: %s\n", what); ++failures; }
}

// Block index of every onset (RISING) over `ticks` ticks, starting at position 0.
std::vector<int> onsets(GateSet& g, PlayingOrder o, uint8_t L, int ticks) {
    g.setOrder(o);
    g.setStepLength(L);
    g.reset();
    std::vector<int> r;
    for (int t = 0; t < ticks; ++t) {
        if (g.getFlank() == common::RISING) r.push_back(static_cast<int>(g.getPosition() / L));
        g.advance();
    }
    return r;
}

// n steps of L ticks; each step in `steps` is high for its first `gateTicks` ticks.
GateSet stepSet(const std::vector<int>& steps, uint8_t L, int n, uint8_t gateTicks = 1) {
    std::vector<bool> v(static_cast<size_t>(n) * L, false);
    for (int s : steps) for (uint8_t k = 0; k < gateTicks; ++k) v[static_cast<size_t>(s) * L + k] = true;
    return GateSet(v);
}

void test_euclidean_orders() {
    // 16 steps, 5 pulses requested (the set has 6 runs), gate 50 percent of the interval: runs of 6 to 9 ticks starting at steps
    // 0,3,6,9,12,15 (a run can spill into the next block, so a reversed sweep onsets mid-run).
    const uint8_t L = 6;
    GateSet e = GateSet::createEuclidean(16, 5, 0, L, 50);
    check((onsets(e, PlayingOrder::FORWARDS, L, 16 * L * 2) ==
           std::vector<int>{0, 3, 6, 9, 12, 15, 3, 6, 9, 12, 15}), "forwards onsets unchanged");
    // Backwards: block 0, then 15,14,...,1. A run that spills over its block end is cut when the
    // sweep jumps to the previous block, and re-onsets where the run is high again.
    check((onsets(e, PlayingOrder::BACKWARDS, L, 16 * L) ==
           std::vector<int>{0, 13, 12, 10, 9, 7, 6, 4, 3}), "backwards plays the blocks in reverse");
    // Pendulum: 0..15 up, then 14..1 down (end blocks once).
    check((onsets(e, PlayingOrder::PENDULUM, L, 30 * L) ==
           std::vector<int>{0, 3, 6, 9, 12, 15, 13, 12, 10, 9, 7, 6, 4, 3}), "pendulum goes up then down");
}

void test_end_blocks_visited_once() {
    const uint8_t L = 2;
    GateSet g = stepSet({0, 1, 2, 3}, L, 4);
    check((onsets(g, PlayingOrder::PENDULUM, L, 12 * L) ==
           std::vector<int>{0, 1, 2, 3, 2, 1, 0, 1, 2, 3, 2, 1}),
          "pendulum: end blocks once per sweep");
    check((onsets(g, PlayingOrder::BACKWARDS, L, 8 * L) ==
           std::vector<int>{0, 3, 2, 1, 0, 3, 2, 1}),
          "backwards wraps from 0 to the last block");
}

void test_full_gate_holds_across_jump() {
    const uint8_t L = 4;
    GateSet g = stepSet({0, 1, 2, 3}, L, 4, 4);  // gate length 100 percent: always high
    g.setOrder(PlayingOrder::BACKWARDS);
    g.setStepLength(L);
    g.reset();
    int rising = 0, held = 0, falling = 0;
    for (int t = 0; t < 8 * L; ++t) {
        const Flank f = g.getFlank();
        if (f == common::RISING) ++rising;
        if (f == common::HIGH) ++held;
        if (f == common::FALLING) ++falling;
        g.advance();
    }
    check(rising == 1 && falling == 0 && held == 8 * L - 1, "100 percent gate stays HIGH across block jumps");
}

void test_fallbacks_play_forwards() {
    GateSet a({true, false, false, true, false, false, true, false, false, true});  // 10 ticks
    a.setOrder(PlayingOrder::BACKWARDS);
    a.setStepLength(4);  // 10 % 4 != 0
    bool fwd = true;
    for (uint32_t i = 0; i < 12; ++i) { fwd = fwd && a.getPosition() == i % 10; a.advance(); }
    check(fwd, "size % L != 0 plays forwards");

    GateSet b = stepSet({0}, 4, 4);
    b.setOrder(PlayingOrder::PENDULUM);
    b.setStepLength(0);
    b.advance();
    check(b.getPosition() == 1, "L == 0 plays forwards");

    GateSet c = stepSet({0}, 8, 1);
    c.setOrder(PlayingOrder::BACKWARDS);
    c.setStepLength(8);
    for (int i = 0; i < 8; ++i) c.advance();
    check(c.getPosition() == 0, "a single step wraps in place");

    GateSet d = stepSet({0, 2}, 2, 4);
    d.setOrder(PlayingOrder::RANDOM);
    d.setStepLength(2);
    d.advance();
    check(d.getPosition() == 1, "RANDOM falls back to forwards");
}

void test_order_change_waits_for_block_end() {
    const uint8_t L = 4;
    GateSet g = stepSet({0, 1, 2, 3}, L, 4);
    g.setOrder(PlayingOrder::FORWARDS);
    g.setStepLength(L);
    g.reset();
    for (int i = 0; i < L + 1; ++i) g.advance();  // position 5: inside block 1
    check(g.getPosition() == 5, "setup: inside block 1");
    g.setOrder(PlayingOrder::BACKWARDS);
    g.advance();
    g.advance();  // 7: end of block 1
    check(g.getPosition() == 7, "current block finishes after the order change");
    g.advance();
    check(g.getPosition() == 0, "backwards jumps to block 0 at the boundary");
    for (int i = 0; i < L; ++i) g.advance();
    check(g.getPosition() == 12, "then wraps to the last block");
}

void test_reset_and_continue_from() {
    const uint8_t L = 2;
    GateSet g = stepSet({0, 1, 2, 3}, L, 4);
    g.setOrder(PlayingOrder::PENDULUM);
    g.setStepLength(L);
    g.reset();
    for (int i = 0; i < 5 * L; ++i) g.advance();  // turned around, now descending
    GateSet next = stepSet({0, 1, 2, 3}, L, 4);
    next.continueFrom(g);
    check(next.getOrder() == PlayingOrder::PENDULUM && next.getStepLength() == L, "continueFrom copies order");
    for (int i = 0; i < 2 * L; ++i) { g.advance(); next.advance(); }
    check(next.getPosition() == g.getPosition(), "continueFrom keeps the direction");
    g.reset();
    for (int i = 0; i < 2 * L; ++i) g.advance();
    check(g.getPosition() == 2 * L, "reset restores the upward direction");
}

}  // namespace

int main() {
    test_euclidean_orders();
    test_end_blocks_visited_once();
    test_full_gate_holds_across_jump();
    test_fallbacks_play_forwards();
    test_order_change_waits_for_block_end();
    test_reset_and_continue_from();
    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("gate order OK\n");
    return 0;
}
