#pragma once

#include <cstdint>

#include "../common/InstrumentRouting.h"

namespace sequencer {

// Fixed-capacity table of mute and unmute requests that wait for their musical Boundary.
//
// One entry per target: a pattern's active flag, or an Instrument's route (channel, effective
// mask, muted flag). Setting a target again replaces its entry, which is what makes "press M
// twice" a cancel. The table holds absolute logical tick indexes; it never allocates and is
// SDK-free, so it builds on the host.
//
// It is a plain aggregate with no constructor so it can live at file scope in the core1 task
// (zero-initialised in BSS), the way g_commandSnapshot does.
struct PendingOps {
    static constexpr uint8_t kPatterns = common::MAX_ROUTE_PATTERNS;
    static constexpr uint8_t kInstruments = common::MAX_INSTRUMENTS;

    struct InstrumentEntry {
        uint16_t mask;
        uint8_t channel;  // protocol channel 0..15
        bool muted;
    };

    uint16_t patternMask;     // bit p: pattern p has a pending change
    uint16_t patternWant;     // bit p: the wanted active state
    uint16_t instrumentMask;  // bit s: slot s has a pending change
    // Staged entries (Manual policy): subsets of the two masks above. They carry tick
    // UINT64_MAX and wait for releaseStaged() instead of a Boundary.
    uint16_t stagedPatternMask;
    uint16_t stagedInstrumentMask;
    uint64_t patternTick[kPatterns];
    uint64_t instrumentTick[kInstruments];
    InstrumentEntry instrument[kInstruments];

    void clear() {
        patternMask = 0;
        patternWant = 0;
        instrumentMask = 0;
        stagedPatternMask = 0;
        stagedInstrumentMask = 0;
    }

    bool hasPattern(uint8_t p) const { return p < kPatterns && ((patternMask >> p) & 1u); }
    bool hasInstrument(uint8_t s) const { return s < kInstruments && ((instrumentMask >> s) & 1u); }

    bool stagedPattern(uint8_t p) const { return p < kPatterns && ((stagedPatternMask >> p) & 1u); }
    bool stagedInstrument(uint8_t s) const { return s < kInstruments && ((stagedInstrumentMask >> s) & 1u); }

    // A staged entry (Manual policy) waits for releaseStaged(); its tick is UINT64_MAX.
    void setPattern(uint8_t p, bool wantActive, uint64_t tick, bool staged = false) {
        if (p >= kPatterns) return;
        stagedPatternMask = staged ? static_cast<uint16_t>(stagedPatternMask | (1u << p))
                                   : static_cast<uint16_t>(stagedPatternMask & ~(1u << p));
        if (staged) tick = UINT64_MAX;
        patternMask = static_cast<uint16_t>(patternMask | (1u << p));
        patternWant = wantActive ? static_cast<uint16_t>(patternWant | (1u << p))
                                 : static_cast<uint16_t>(patternWant & ~(1u << p));
        patternTick[p] = tick;
    }

    void clearPattern(uint8_t p) {
        if (p >= kPatterns) return;
        patternMask = static_cast<uint16_t>(patternMask & ~(1u << p));
        patternWant = static_cast<uint16_t>(patternWant & ~(1u << p));
        stagedPatternMask = static_cast<uint16_t>(stagedPatternMask & ~(1u << p));
    }

    void setInstrument(uint8_t s, uint8_t channel, uint16_t mask, bool muted, uint64_t tick,
                       bool staged = false) {
        if (s >= kInstruments) return;
        stagedInstrumentMask = staged ? static_cast<uint16_t>(stagedInstrumentMask | (1u << s))
                                      : static_cast<uint16_t>(stagedInstrumentMask & ~(1u << s));
        if (staged) tick = UINT64_MAX;
        instrumentMask = static_cast<uint16_t>(instrumentMask | (1u << s));
        instrument[s].mask = mask;
        instrument[s].channel = channel;
        instrument[s].muted = muted;
        instrumentTick[s] = tick;
    }

    void clearInstrument(uint8_t s) {
        if (s >= kInstruments) return;
        instrumentMask = static_cast<uint16_t>(instrumentMask & ~(1u << s));
        stagedInstrumentMask = static_cast<uint16_t>(stagedInstrumentMask & ~(1u << s));
    }

    // Turn every staged entry into a timed one that is due at `tick`.
    void releaseStaged(uint64_t tick) {
        for (uint8_t p = 0; p < kPatterns; ++p) {
            if ((stagedPatternMask >> p) & 1u) patternTick[p] = tick;
        }
        for (uint8_t s = 0; s < kInstruments; ++s) {
            if ((stagedInstrumentMask >> s) & 1u) instrumentTick[s] = tick;
        }
        stagedPatternMask = 0;
        stagedInstrumentMask = 0;
    }

    // A pattern was removed: entries of higher patterns move down one index, the entry of the
    // removed pattern is dropped. Mirrors what the pattern vector and the route table do.
    void removePattern(uint8_t index) {
        if (index >= kPatterns) return;
        for (uint8_t p = index; p + 1 < kPatterns; ++p) {
            patternTick[p] = patternTick[p + 1];
        }
        const uint16_t below = static_cast<uint16_t>((1u << index) - 1u);
        const uint16_t above = static_cast<uint16_t>(~below & ~(1u << index));
        patternMask = static_cast<uint16_t>((patternMask & below) | ((patternMask & above) >> 1));
        patternWant = static_cast<uint16_t>((patternWant & below) | ((patternWant & above) >> 1));
        stagedPatternMask = static_cast<uint16_t>((stagedPatternMask & below) |
                                                  ((stagedPatternMask & above) >> 1));
        stagedPatternMask &= common::ROUTE_PATTERN_MASK;
        patternMask &= common::ROUTE_PATTERN_MASK;
        patternWant &= common::ROUTE_PATTERN_MASK;
        // The effective masks waiting for their Boundary lose the removed pattern's bit too.
        for (uint8_t s = 0; s < kInstruments; ++s) {
            const uint16_t m = instrument[s].mask;
            instrument[s].mask = static_cast<uint16_t>((m & below) | ((m & above) >> 1));
        }
    }
};

}  // namespace sequencer
