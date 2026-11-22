#pragma once

// Shared helpers for the persistence tests (separate-velocity-set-gate-set-and-note-set).
//   - makeSentinel(): a recognisable, VALID v5 config used to prove a failed load leaves `out` alone.
//   - LegacyConfig / serializeLegacy(): encoder for the v1 and v2 record layouts, so migration
//     tests can build the exact bytes an older firmware wrote.
//   - expectedMigration(): the v3 config a legacy record must migrate to (pattern i owns set i).

#include "persistence/PersistableConfig.h"
#include "persistence/SaveRecord.h"

#include <cstdint>
#include <vector>

namespace persist_test {

inline persistence::PersistableConfig makeSentinel() {
    persistence::PersistableConfig s{};
    s.patternCount = 7;
    s.bpm = 4242;
    s.midiClockEnabled = 1;
    s.gateOccupied = s.noteOccupied = s.velocityOccupied = 0x0003;
    for (uint8_t i = 0; i < 2; ++i) {
        persistence::GateSetRecord& g = s.gateSets[i];
        g.steps = 33;
        g.pulses = 11;
        g.rotation = 5;
        g.noteLength = 2;
        g.gateLength = 77;
        persistence::NoteSetRecord& n = s.noteSets[i];
        n.count = 3;
        n.pitches[0] = 60;
        n.pitches[1] = 62;
        n.pitches[2] = 64;
        persistence::VelocitySetRecord& v = s.velocitySets[i];
        v.count = 2;
        v.velocities[0] = 100;
        v.velocities[1] = 110;
    }
    for (uint8_t idx = 0; idx < s.patternCount; ++idx) {
        persistence::PatternConfig& pat = s.patterns[idx];
        pat.active = 1;
        pat.gateRef = idx % 2;
        pat.noteRef = (idx + 1) % 2;
        pat.velocityRef = idx % 2;
        pat.pitchOrder = 1;
        pat.velocityOrder = 2;
    }
    // One Instrument on channel 9 plays every pattern.
    const uint16_t all = static_cast<uint16_t>((1u << s.patternCount) - 1u);
    s.instrumentOccupied = 0x0001;
    s.instruments[0].channel = 9;
    s.instruments[0].members = s.instruments[0].enabled = all;
    return s;
}

// A v1/v2-shaped config: bpm, clock flag and per-pattern inline material.
struct LegacyConfig {
    uint8_t patternCount = 0;
    uint16_t bpm = 120;
    uint8_t midiClockEnabled = 1;
    persistence::LegacyPatternConfig patterns[persistence::MAX_PATTERNS];
};

inline void appendLE(std::vector<uint8_t>& out, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

// Encode `cfg` as a format `version` (1 or 2) record: header + CRC + per-pattern payload.
inline std::vector<uint8_t> serializeLegacy(const LegacyConfig& cfg, uint8_t version) {
    using namespace persistence;
    std::vector<uint8_t> payload;
    payload.push_back(cfg.patternCount);
    appendLE(payload, cfg.bpm, 2);
    payload.push_back(cfg.midiClockEnabled);
    for (uint8_t p = 0; p < cfg.patternCount && p < MAX_PATTERNS; ++p) {
        const LegacyPatternConfig& pat = cfg.patterns[p];
        payload.push_back(pat.gateAlgorithm);
        payload.push_back(pat.gateSteps);
        payload.push_back(pat.gatePulses);
        payload.push_back(pat.gateRotation);
        payload.push_back(pat.gateNoteLength);
        payload.push_back(pat.gateLength);
        payload.push_back(pat.pitchCount);
        payload.push_back(pat.pitchOrder);
        for (uint8_t i = 0; i < pat.pitchCount && i < MAX_SET_LEN; ++i) payload.push_back(pat.pitches[i]);
        payload.push_back(pat.velocityCount);
        payload.push_back(pat.velocityOrder);
        for (uint8_t i = 0; i < pat.velocityCount && i < MAX_SET_LEN; ++i) {
            payload.push_back(pat.velocities[i]);
        }
        payload.push_back(pat.midiChannel);
        payload.push_back(pat.active);
        if (version == FORMAT_VERSION_V2_LEGACY) {
            payload.push_back(pat.genScale);
            payload.push_back(pat.genScaleRoot);
            payload.push_back(pat.genQuantize);
            payload.push_back(pat.genPatternProbability);
            payload.push_back(pat.genHumanizeRange);
            payload.push_back(pat.genSeedSet);
            appendLE(payload, pat.genSeed, 4);
            payload.push_back(pat.genCoupling);
            payload.push_back(pat.genStepProbCount);
            for (uint8_t i = 0; i < pat.genStepProbCount && i < MAX_SET_LEN; ++i) {
                payload.push_back(pat.genStepProbability[i]);
            }
            payload.push_back(pat.gateStepCount);
            for (uint8_t i = 0; i < pat.gateStepCount && i < LegacyPatternConfig::kMaxGateEditSteps; ++i) {
                payload.push_back(pat.gateStates[i]);
            }
        }
    }
    std::vector<uint8_t> rec;
    rec.push_back(MAGIC[0]);
    rec.push_back(MAGIC[1]);
    rec.push_back(version);
    rec.push_back(0);
    appendLE(rec, static_cast<uint32_t>(payload.size()), 4);
    appendLE(rec, crc32(payload.data(), payload.size()), 4);
    rec.insert(rec.end(), payload.begin(), payload.end());
    return rec;
}

// What a legacy record must migrate to: pattern i owns gate/note/velocity set i; the generation
// parameters split by the set that hosts them (probability -> gate, scale -> note,
// humanize/seed/coupling -> velocity). A v1 record has no generation parameters, so its legacy
// struct already holds the defaults.
inline persistence::PersistableConfig expectedMigration(const LegacyConfig& legacy) {
    using namespace persistence;
    PersistableConfig cfg{};
    cfg.patternCount = legacy.patternCount;
    cfg.bpm = legacy.bpm;
    cfg.midiClockEnabled = legacy.midiClockEnabled;
    const uint16_t owned = legacy.patternCount == 0
                               ? static_cast<uint16_t>(1)
                               : static_cast<uint16_t>((1u << legacy.patternCount) - 1u);
    cfg.gateOccupied = cfg.noteOccupied = cfg.velocityOccupied = owned;
    for (uint8_t i = 0; i < legacy.patternCount; ++i) {
        const LegacyPatternConfig& lp = legacy.patterns[i];
        GateSetRecord& g = cfg.gateSets[i];
        g.algorithm = lp.gateAlgorithm;
        g.steps = lp.gateSteps;
        g.pulses = lp.gatePulses;
        g.rotation = lp.gateRotation;
        g.noteLength = lp.gateNoteLength;
        g.gateLength = lp.gateLength;
        g.stepProbCount = lp.genStepProbCount;
        for (uint8_t j = 0; j < lp.genStepProbCount; ++j) g.stepProbability[j] = lp.genStepProbability[j];
        g.gateStepCount = lp.gateStepCount;
        for (uint8_t j = 0; j < lp.gateStepCount; ++j) g.gateStates[j] = lp.gateStates[j];
        NoteSetRecord& n = cfg.noteSets[i];
        n.count = lp.pitchCount;
        for (uint8_t j = 0; j < lp.pitchCount; ++j) n.pitches[j] = lp.pitches[j];
        VelocitySetRecord& v = cfg.velocitySets[i];
        v.count = lp.velocityCount;
        for (uint8_t j = 0; j < lp.velocityCount; ++j) v.velocities[j] = lp.velocities[j];
        PatternConfig& p = cfg.patterns[i];
        p.active = lp.active;
        p.gateRef = p.noteRef = p.velocityRef = i;
        p.pitchOrder = lp.pitchOrder;
        p.velocityOrder = lp.velocityOrder;
        p.scale = lp.genScale;
        p.scaleRoot = lp.genScaleRoot;
        p.quantize = lp.genQuantize;
        p.patternProbability = lp.genPatternProbability;
        p.humanizeRange = lp.genHumanizeRange;
        p.seedSet = lp.genSeedSet;
        p.seed = lp.genSeed;
        p.coupling = lp.genCoupling;
    }
    // One Instrument per distinct channel (clamped to 1..16), ascending, all routes on, unmuted.
    cfg.instrumentOccupied = 0;
    uint8_t slot = 0;
    for (uint8_t ch = 1; ch <= 16; ++ch) {
        uint16_t mask = 0;
        for (uint8_t i = 0; i < legacy.patternCount; ++i) {
            const uint8_t c = legacy.patterns[i].midiChannel;
            if ((c < 1 ? 1 : (c > 16 ? 16 : c)) == ch) mask |= static_cast<uint16_t>(1u << i);
        }
        if (mask == 0) continue;
        cfg.instruments[slot].channel = ch;
        cfg.instruments[slot].members = cfg.instruments[slot].enabled = mask;
        cfg.instrumentOccupied |= static_cast<uint16_t>(1u << slot);
        ++slot;
    }
    if (cfg.instrumentOccupied == 0) cfg.instrumentOccupied = 0x0001;  // default Instrument, empty
    return cfg;
}

// Playback settings that formats v3 and v4 stored inside the Set records, per library slot.
struct LegacySets {
    uint8_t gateProbability[persistence::SET_LIBRARY_SIZE];
    uint8_t noteOrder[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t noteScale[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t noteRoot[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t noteQuantize[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t velocityOrder[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t velocityHumanize[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t velocitySeedSet[persistence::SET_LIBRARY_SIZE] = {0};
    uint32_t velocitySeed[persistence::SET_LIBRARY_SIZE] = {0};
    uint8_t velocityCoupling[persistence::SET_LIBRARY_SIZE] = {0};
    LegacySets() { for (auto& g : gateProbability) g = 100; }
};

// What a v3/v4 record of (`cfg`, `ls`) must load as: `cfg` with every pattern's settings taken
// from the Sets it references, gateOrder FORWARDS (R6.1).
inline persistence::PersistableConfig expectedFromLegacySets(persistence::PersistableConfig cfg,
                                                             const LegacySets& ls) {
    for (uint8_t p = 0; p < cfg.patternCount; ++p) {
        persistence::PatternConfig& pat = cfg.patterns[p];
        pat.gateOrder = 0;
        pat.patternProbability = ls.gateProbability[pat.gateRef];
        pat.pitchOrder = ls.noteOrder[pat.noteRef];
        pat.scale = ls.noteScale[pat.noteRef];
        pat.scaleRoot = ls.noteRoot[pat.noteRef];
        pat.quantize = ls.noteQuantize[pat.noteRef];
        pat.velocityOrder = ls.velocityOrder[pat.velocityRef];
        pat.humanizeRange = ls.velocityHumanize[pat.velocityRef];
        pat.seedSet = ls.velocitySeedSet[pat.velocityRef];
        pat.seed = ls.velocitySeed[pat.velocityRef];
        pat.coupling = ls.velocityCoupling[pat.velocityRef];
    }
    return cfg;
}

// A format v4 (channels == nullptr) or v3 (`channels[p]` after each pattern's active flag, no
// Instrument block) record of `cfg`'s libraries, references and Instruments, with the playback
// settings `ls` stored in the Set records the way those formats did. Pattern settings in `cfg`
// are ignored.
inline std::vector<uint8_t> serializeV3V4(const persistence::PersistableConfig& cfg,
                                          const LegacySets& ls, const uint8_t* channels) {
    using namespace persistence;
    std::vector<uint8_t> pl;
    pl.push_back(cfg.patternCount);
    appendLE(pl, cfg.bpm, 2);
    pl.push_back(cfg.midiClockEnabled);
    appendLE(pl, cfg.gateOccupied, 2);
    appendLE(pl, cfg.noteOccupied, 2);
    appendLE(pl, cfg.velocityOccupied, 2);
    for (uint8_t s = 0; s < SET_LIBRARY_SIZE; ++s) {
        if (!((cfg.gateOccupied >> s) & 1u)) continue;
        const GateSetRecord& g = cfg.gateSets[s];
        for (uint8_t b : {g.algorithm, g.steps, g.pulses, g.rotation, g.noteLength, g.gateLength,
                          ls.gateProbability[s], g.stepProbCount}) pl.push_back(b);
        for (uint8_t i = 0; i < g.stepProbCount; ++i) pl.push_back(g.stepProbability[i]);
        pl.push_back(g.gateStepCount);
        for (uint8_t i = 0; i < g.gateStepCount; ++i) pl.push_back(g.gateStates[i]);
    }
    for (uint8_t s = 0; s < SET_LIBRARY_SIZE; ++s) {
        if (!((cfg.noteOccupied >> s) & 1u)) continue;
        const NoteSetRecord& n = cfg.noteSets[s];
        pl.push_back(n.count);
        pl.push_back(ls.noteOrder[s]);
        for (uint8_t i = 0; i < n.count; ++i) pl.push_back(n.pitches[i]);
        pl.push_back(ls.noteScale[s]);
        pl.push_back(ls.noteRoot[s]);
        pl.push_back(ls.noteQuantize[s]);
    }
    for (uint8_t s = 0; s < SET_LIBRARY_SIZE; ++s) {
        if (!((cfg.velocityOccupied >> s) & 1u)) continue;
        const VelocitySetRecord& v = cfg.velocitySets[s];
        pl.push_back(v.count);
        pl.push_back(ls.velocityOrder[s]);
        for (uint8_t i = 0; i < v.count; ++i) pl.push_back(v.velocities[i]);
        pl.push_back(ls.velocityHumanize[s]);
        pl.push_back(ls.velocitySeedSet[s]);
        appendLE(pl, ls.velocitySeed[s], 4);
        pl.push_back(ls.velocityCoupling[s]);
    }
    for (uint8_t p = 0; p < cfg.patternCount; ++p) {
        pl.push_back(cfg.patterns[p].active);
        if (channels) pl.push_back(channels[p]);
        pl.push_back(cfg.patterns[p].gateRef);
        pl.push_back(cfg.patterns[p].noteRef);
        pl.push_back(cfg.patterns[p].velocityRef);
    }
    if (!channels) {
        appendLE(pl, cfg.instrumentOccupied, 2);
        for (uint8_t s = 0; s < MAX_INSTRUMENTS; ++s) {
            if (!((cfg.instrumentOccupied >> s) & 1u)) continue;
            const InstrumentRecord& in = cfg.instruments[s];
            pl.push_back(in.channel);
            pl.push_back(in.muted);
            appendLE(pl, in.members, 2);
            appendLE(pl, in.enabled, 2);
        }
    }
    std::vector<uint8_t> rec;
    rec.push_back(MAGIC[0]);
    rec.push_back(MAGIC[1]);
    rec.push_back(channels ? FORMAT_VERSION_V3_LEGACY : FORMAT_VERSION_V4_LEGACY);
    rec.push_back(0);
    appendLE(rec, static_cast<uint32_t>(pl.size()), 4);
    appendLE(rec, crc32(pl.data(), pl.size()), 4);
    rec.insert(rec.end(), pl.begin(), pl.end());
    return rec;
}

inline std::vector<uint8_t> serializeV3(const persistence::PersistableConfig& cfg,
                                        const uint8_t* channels,
                                        const LegacySets& ls = LegacySets{}) {
    return serializeV3V4(cfg, ls, channels);
}

}  // namespace persist_test
