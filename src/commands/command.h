#pragma once

#include <cstdint>
#include <vector>
#include "pico/multicore.h"
#include "../common/pitch_set.h"
#include "../common/GenerationParameters.h"

namespace sequencer { class PatternSnapshot; }  // fwd (receive path)

namespace commands {

    // Enum for sequencer commands
    enum class Command {
        NOOP,
        PLAY,
        STOP,
        BPM_SET,
        PATTERN_ACTIVATE,
        PATTERN_DEACTIVATE,
        PATTERN_GATE_SET,
        PATTERN_PITCH_SET,
        PATTERN_VELOCITY_SET,
        PATTERN_ADD,
        PATTERN_REMOVE,
        GEN_PARAMS_SET,  // apply a pattern's Generation Parameters
        // set-library fan-out: core1 holds ticks while a batch of per-pattern set updates
        // lands, so patterns sharing one edited set never play mixed old/new material.
        // BATCH_BEGIN param1 = number of commands that follow (1..MAX_BATCH_COMMANDS).
        BATCH_BEGIN,
        BATCH_END,
        // set-library multicast: one set payload applied to every pattern in a 16-bit mask.
        // Wire: header word (same layout as the single-pattern command, pattern byte unused),
        // then the mask word, then the payload. Sent when a set has more than one user, so the
        // payload is expanded, transferred and decoded once instead of once per pattern.
        PATTERN_GATE_SET_MULTI,
        PATTERN_PITCH_SET_MULTI,
        PATTERN_VELOCITY_SET_MULTI,
        // Instrument routing: replace one route slot. Wire: header word (param1 = slot,
        // param2 = protocol channel 0..15), then the mask word (effective set of patterns that
        // sound on the slot: members AND NOT muted, folded by core0). One command is
        // atomic on core1, so no batch frame is needed.
        INSTRUMENT_SET,
        // Quantized pattern mute / unmute. param1 = pattern index, param2 bit 0 = wanted active
        // state, bits 1-2 = TimingPolicy (0 Immediate, 1 NextBeat, 2 NextBar). A request equal to
        // the applied state cancels the pending one. Counts as a "mute request" for the
        // acknowledgement counter core1 publishes.
        PATTERN_ACTIVE_AT,
        // Release every staged (Manual) mute request: they apply together on the next serviced
        // tick, or at once while stopped. A single header word, no parameters. It is not a mute
        // request for the acknowledgement counter.
        PENDING_RELEASE,
        // Add more commands as needed
    };

    // INSTRUMENT_SET param2 layout: bits 0-3 protocol channel, bit 4 the Instrument's muted
    // flag, bits 5-6 the request mode. Mode 0 is a plain immediate set (editing members or the
    // channel); modes 1 to 4 are mute requests carrying the wire policy + 1 (Immediate, NextBeat,
    // NextBar, Manual), which core1 counts for the acknowledgement. The mode occupies bits 5-7.
    constexpr uint8_t packInstrumentFlags(uint8_t channel, bool muted, uint8_t mode) {
        return static_cast<uint8_t>((channel & 0x0Fu) | (muted ? 0x10u : 0u) | ((mode & 0x07u) << 5));
    }
    constexpr uint8_t instrumentChannel(uint8_t flags) { return flags & 0x0Fu; }
    constexpr bool instrumentMuted(uint8_t flags) { return (flags & 0x10u) != 0; }
    constexpr uint8_t instrumentMode(uint8_t flags) { return (flags >> 5) & 0x07u; }

    // Wire policy of a request: the TimingPolicy values 0 to 2, and 3 for Manual (staged, applied
    // by PENDING_RELEASE).
    constexpr uint8_t kPolicyManual = 3;

    // PATTERN_ACTIVE_AT param2 layout.
    constexpr uint8_t packActiveAt(bool wantActive, uint8_t policy) {
        return static_cast<uint8_t>((wantActive ? 1u : 0u) | ((policy & 0x03u) << 1));
    }
    constexpr bool activeAtWanted(uint8_t flags) { return (flags & 0x01u) != 0; }
    constexpr uint8_t activeAtPolicy(uint8_t flags) { return (flags >> 1) & 0x03u; }

    // 15 patterns x (gate, pitch, velocity, gen params).
    constexpr uint8_t MAX_BATCH_COMMANDS = 60;

    constexpr uint16_t MAX_GATE_SET_LENGTH = 64 * 96;
    constexpr uint8_t MAX_PITCH_SET_LENGTH = 16;

    // Command message structure for inter-core communication
    struct CommandMessage {
        Command cmd = Command::NOOP;
        uint8_t param1 = 0;
        uint8_t param2 = 0;
        uint16_t gateCount = 0;
        std::vector<bool> gates{};
        uint8_t pitchCount = 0;
        std::vector<uint8_t> pitches{};
        uint8_t velocityCount = 0;
        std::vector<uint8_t> velocities{};
        uint16_t patternMask = 0;  // *_SET_MULTI: bit p set == apply to pattern p
    };

    inline bool isMultiSetCommand(Command c) {
        return c == Command::PATTERN_GATE_SET_MULTI || c == Command::PATTERN_PITCH_SET_MULTI ||
               c == Command::PATTERN_VELOCITY_SET_MULTI;
    }

    // Commands whose header word is followed by a 16-bit mask word.
    inline bool hasMaskWord(Command c) {
        return isMultiSetCommand(c) || c == Command::INSTRUMENT_SET;
    }

    // Function to send a command to the sequencer core
    void sendCommand(Command cmd, uint8_t param1 = 0, uint8_t param2 = 0);
    void sendGateSet(uint8_t patternIndex, const std::vector<bool>& gates);
    void sendPitchSet(uint8_t patternIndex, uint8_t count,
                      const std::vector<uint8_t>& pitches);
    void sendVelocitySet(uint8_t patternIndex, uint8_t count,
                         const std::vector<uint8_t>& velocities);

    // Replace Instrument route slot `slot` (0..15) with `protocolChannel` (0..15) and the
    // effective pattern `patternMask`.
    // `muted` is the Instrument's flag (the mask already has it folded in); `mode` is 0 for a
    // plain set and policy + 1 for a mute request (Manual is policy 3, so mode 4).
    void sendInstrumentSet(uint8_t slot, uint8_t protocolChannel, uint16_t patternMask,
                           bool muted = false, uint8_t mode = 0);

    // Ask core1 to mute (wantActive false) or unmute a pattern at the Boundary `policy`.
    void sendPatternActiveAt(uint8_t patternIndex, bool wantActive, uint8_t policy);

    // Multicast variants (set-library fan-out): apply one set to every pattern in `patternMask`.
    void sendGateSetMulti(uint16_t patternMask, const std::vector<bool>& gates);
    void sendPitchSetMulti(uint16_t patternMask, uint8_t count,
                           const std::vector<uint8_t>& pitches);
    void sendVelocitySetMulti(uint16_t patternMask, uint8_t count,
                              const std::vector<uint8_t>& velocities);

    // Send a pattern's Generation
    // Parameters to core1 over the FIFO. Fixed 8-word payload (no per-element
    // count), decoded into the PatternSnapshot's GenerationParameters by
    // receiveCommandInto / receiveCommand. This is the single cross-core path
    // that carries scale / probability / humanize / seed / coupling / stepLength and the
    // three playing orders (gate, pitch, velocity).
    void sendGenParams(uint8_t patternIndex, const common::GenerationParameters& params);

    /**
     * @brief Receive a command message from the UI core
     * 
     * @return CommandMessage with the received command and parameters
     */
    CommandMessage receiveCommand();

    /**
     * @brief Allocation-free receive for the timing-critical core1 path
     *.
     *
     * Decodes one FIFO command exactly like receiveCommand(), but for the
     * multiword pattern-set commands (GATE/PITCH/VELOCITY) it writes the payload
     * into the caller-owned, reused @p snapshot instead of heap-allocating the
     * std::vector members of CommandMessage via .assign(). The returned
     * CommandMessage carries only the SCALAR fields (cmd, param1, counts, order)
     * — its vector members stay empty — so the caller applies set commands from
     * @p snapshot (see Sequencer::processCommand overload). This removes the
     * only steady-state heap allocation on the core1 receive path.
     *
     * @param snapshot  Reused fixed-capacity decode buffer. CLEARED on entry.
     * @return CommandMessage with scalar fields set; vector members empty.
     */
    CommandMessage receiveCommandInto(sequencer::PatternSnapshot& snapshot);

} // namespace commands
