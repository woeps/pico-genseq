#pragma once

#include <cstdint>
#include <vector>

#include "IMidiOutput.h"
#include "IMonotonicClock.h"
#include "NoteLifecycle.h"
#include "PatternRng.h"
#include "PendingOps.h"
#include "PerformanceFault.h"
#include "PerformanceMetrics.h"
#include "TimingPolicy.h"
#include "TransportTimeline.h"
#include "hardware/uart.h"
#include "../commands/command.h"
#include "../common/InstrumentRouting.h"
#include "../common/pattern.h"
#include "../common/PatternId.h"

namespace sequencer {

class PatternSnapshot;  // fwd (allocation-free receive path)

// Instrumented MIDI output adapter: forwards every byte to the real transport
// while counting it and firing the dispatch trace markers. ALL MIDI emission —
// transport bytes via sendMidiByte and note bytes via NoteLifecycle — goes
// through one instrumented path so midiBytesDispatched and the PerformanceTrace
// dispatch markers see the complete stream. Defined in the
// header because it is tiny and used by the Sequencer's member layout below.
class MeteredMidiOutput : public IMidiOutput {
public:
    MeteredMidiOutput(IMidiOutput& inner, uint64_t& byteCounter)
        : inner_(inner), byteCounter_(byteCounter) {}
    void write(uint8_t byte) override;  // defined in sequencer.cpp (uses PerformanceTrace)
    uint32_t backlog() const override { return inner_.backlog(); }

private:
    IMidiOutput& inner_;
    uint64_t& byteCounter_;
};

// Main sequencer class
class Sequencer {
public:
    Sequencer(IMidiOutput& output, IMonotonicClock& clock);

    void init();
    void update();
    void processCommand(commands::CommandMessage msg);

    // Allocation-free command application for the core1 timing path. The multiword pattern-set payloads are read from `snapshot`
    // (filled by commands::receiveCommandInto) instead of from heap-backed
    // CommandMessage vectors. Non-set commands behave exactly like
    // processCommand(msg); set commands apply from the snapshot's fixed buffers.
    void processCommand(const commands::CommandMessage& msg,
                        const sequencer::PatternSnapshot& snapshot);

    // Replace one Instrument route slot (INSTRUMENT_SET application point, public so host tests
    // can route patterns directly). `protocolChannel` is 0..15; `mask` is the EFFECTIVE set of
    // patterns that sound on that slot (members AND NOT muted, folded by core0).
    // Voices of patterns that leave the mask, and every voice of the slot when its channel
    // changes, are released first, with the Note Off on the channel recorded at Note On.
    void applyInstrument(uint8_t slot, uint8_t protocolChannel, uint16_t mask);
    // Same, and records the Instrument's muted flag (the mask already has the mute folded in).
    // An immediate application cancels a pending change of that slot.
    void applyInstrument(uint8_t slot, uint8_t protocolChannel, uint16_t mask, bool muted);

    // Mute / unmute requests that take effect at a musical Boundary. A request that equals the
    // applied state cancels the pending one; otherwise it is applied at once (stopped, or
    // Immediate) or kept in the pending table until its tick. `policy` is already the effective
    // policy (the caller's Quantize_Setting).
    // `staged` (Manual policy): the request waits in the table without a Boundary until
    // releaseStaged(); `policy` is then ignored.
    void requestPatternActive(size_t patternIndex, bool wantActive, TimingPolicy policy,
                              bool staged = false);
    void requestInstrument(uint8_t slot, uint8_t protocolChannel, bool muted, uint16_t mask,
                           TimingPolicy policy, bool staged = false);
    // Apply every staged request together: on the next serviced tick while playing, at once
    // while stopped. Timed pending requests are left alone.
    void releaseStaged();
    uint16_t stagedPatternMask() const { return pending.stagedPatternMask; }
    uint16_t stagedInstrumentMask() const { return pending.stagedInstrumentMask; }

    // Applied and pending mute state, as published to core0.
    uint16_t activePatternMask() const;
    uint16_t instrumentMutedMask() const { return instrumentMuted; }
    uint16_t pendingPatternMask() const { return pending.patternMask; }
    uint16_t pendingInstrumentMask() const { return pending.instrumentMask; }

    const PerformanceMetrics& performanceMetrics() const { return metrics; }
    bool timingFaultLatched() const { return fault.latched(); }
    PerformanceFaultCause timingFaultCause() const { return fault.cause(); }
    void resetPerformanceMetrics();

    // Set a pattern's Generation Parameters. This
    // is the application point the command/boundary path routes through in task
    // 6; it is public so host tests can inject parameters directly before the
    // full command plumbing exists. Applying new parameters re-establishes the
    // pattern's generation random state so a freshly-set seed is honored.
    void setPatternGenerationParameters(size_t patternIndex,
                                        const common::GenerationParameters& params);

private:
    friend struct GateOrderTestAccess;  // tests set a gate order before the command path exists
    IMidiOutput& output;
    IMonotonicClock& clock;
    PerformanceMetrics metrics{};
    // Instrumented wrapper around `output`; constructed before noteLifecycle so
    // the note service emits through the same counted/traced path.
    MeteredMidiOutput meteredOutput;
    std::vector<common::Pattern> patterns;
    // Stable identity for each pattern slot, parallel to `patterns`. Note
    // ownership binds to these ids, so removing/reordering a pattern never
    // retargets another pattern's sounding note.
    std::vector<common::PatternId> patternIds;
    common::PatternIdAllocator idAllocator;
    // Per-Pattern generation random state,
    // parallel to `patterns`. Drives probability/humanization always, and RANDOM
    // playing order ONLY when the Pattern has a Deterministic Seed set — the
    // unseeded path leaves the per-stream LCGs untouched so RANDOM output is
    // byte-identical to pre-milestone.
    std::vector<PatternRng> patternRng;
    bool playing;
    bool midiClockEnabled;

    // Command batch framing (set-library fan-out). While batchRemaining > 0 the tick
    // path is held so a multi-pattern set update is applied as one unit. A batch is
    // abandoned if no command arrives within one tick period (never stalls the clock).
    uint8_t batchRemaining = 0;
    uint64_t batchLastActivityUs = 0;

    // Global musical timeline and the single note-ownership service
    // all emission passes through.
    TransportTimeline timeline;
    NoteLifecycle noteLifecycle;
    // Latched fail-closed Timing Fault. Entering it stops new events,
    // releases ownership, optionally emits Stop, and prohibits auto-restart; an
    // explicit Play acknowledges and restarts.
    PerformanceFault fault;
    // Instrument routing (core1's copy): which channels each pattern sounds on.
    common::RouteTable routeTable;
    // Mute requests waiting for their Boundary, and the applied Instrument muted flags.
    PendingOps pending{};
    uint16_t instrumentMuted = 0;
    // Mute requests processed so far (acknowledgement counter published to core0).
    uint32_t muteRequestsDone = 0;
    // Publishes the applied and pending mute state and the gate steps to core0.
    void publishTelemetry() const;
    // Publishes on scope exit, so every return path of processCommand does.
    struct TelemetryGuard {
        const Sequencer& seq;
        ~TelemetryGuard() { seq.publishTelemetry(); }
    };
    static bool isMuteRequest(const commands::CommandMessage& msg);
    void applyInstrumentCommand(const commands::CommandMessage& msg);
    void applyDue(uint64_t servicedTick, uint16_t patternFilter = 0xFFFF,
                  uint16_t instrumentFilter = 0xFFFF);
    void requestPatternWire(uint8_t index, uint8_t flags);
    void applyAllPending();
    void applyInstrumentNow(uint8_t slot, uint8_t protocolChannel, uint16_t mask, bool muted);

    void play();
    void stop();
    void setBPM(uint16_t bpm);
    void sendMidiClock();

    void addPattern(const common::Pattern& pattern);
    void removePattern(size_t index);
    void activatePattern(size_t index);
    void deactivatePattern(size_t index);
    void setPatternGateSet(size_t patternIndex, const std::vector<bool>& gates);
    void setPatternPitchSet(size_t patternIndex, uint8_t count,
                            const std::vector<uint8_t>& pitches);
    void setPatternVelocitySet(size_t patternIndex, uint8_t count,
                               const std::vector<uint8_t>& velocities);

    // Snapshot-reading appliers: construct the replacement set from
    // the fixed-capacity PatternSnapshot buffers, so no CommandMessage vector is
    // populated on the core1 receive path. Each replaces ONLY its own set,
    // preserving the pattern's other material (the wire sends gate/pitch/velocity
    // as separate commands).
    void setPatternGateSetFromSnapshot(size_t patternIndex,
                                       const sequencer::PatternSnapshot& snap);
    void setPatternPitchSetFromSnapshot(size_t patternIndex,
                                        const sequencer::PatternSnapshot& snap);
    void setPatternVelocitySetFromSnapshot(size_t patternIndex,
                                           const sequencer::PatternSnapshot& snap);

    // Apply Generation Parameters from the snapshot's POD member,
    // on the allocation-free core1 path.
    // Multicast (set-library fan-out): build the set ONCE, then copy it into every pattern in
    // `mask`; each pattern keeps its own playback phase exactly as the single-pattern apply.
    void applyGateSetToMask(uint16_t mask, const std::vector<bool>& gates);
    void applyPitchSetToMask(uint16_t mask, const common::PitchSet& pitchSet);
    void applyVelocitySetToMask(uint16_t mask, const common::VelocitySet& velocitySet);
    bool maskFits(uint16_t mask) const;
    void setPatternGenParamsFromSnapshot(size_t patternIndex,
                                         const sequencer::PatternSnapshot& snap);

    // Advance one logical tick. When reconcileOnly is true the tick is a MISSED
    // tick being reconciled: pattern phase advances and crossed
    // releases are emitted, but NO obsolete Note On and NO MIDI Clock byte are
    // produced. When false it is the authoritative-phase tick (normal emission).
    void serviceTick(bool reconcileOnly = false);

    // Emission lens. The single point where
    // a Pattern's Generation Parameters are applied between the stored stream
    // values and the MIDI note-on. Returns whether a note was emitted or the
    // step was suppressed (by SKIP-mode scale resolution, or — once wired in
    // — by a probability roll). A SUPPRESSED step emits no note-on and
    // strands no prior note; the caller advances stream positions exactly as the
    // unsuppressed case so phrase length and determinism are unchanged.
    //
    // The lens only DECIDES: it consumes the generation random draws exactly once per onset
    // and returns the note and velocity. The caller fans an EMITTED step out to every Instrument
    // route of the pattern, so seeded output never depends on how many routes a pattern has.
    enum class EmitResult { EMITTED, SUPPRESSED };
    struct EmitDecision {
        EmitResult result = EmitResult::SUPPRESSED;
        uint8_t note = 0;
        uint8_t velocity = 0;
    };
    EmitDecision emitStep(size_t patternIndex);

    // Re-establish each Pattern's generation random state at a defined musical
    // boundary: a Pattern with a Deterministic Seed resets its
    // PatternRng to seed(); a Pattern without one gets the documented default
    // seeding. Called on Play and on fault-recovery restart so seeded Patterns
    // reproduce their material from the defined starting position.
    void reseedGenerationState();

    // FALLING-edge stream advance. Unseeded: each stream's own advance() (and
    // its private RANDOM LCG), unchanged. Seeded: RANDOM-order streams draw
    // their next position from the Pattern RNG (design §3).
    void advanceStreams(size_t patternIndex, common::PitchSet& pitchSet,
                        common::VelocitySet& velocitySet);

    // Fail-closed Timing Fault entry: release all ownership, emit Stop
    // when enabled, stop playback, and latch the cause. Working State (the
    // patterns and their configuration) is preserved; only runtime transport
    // stops. Idempotent via the PerformanceFault latch.
    void enterTimingFault(PerformanceFaultCause cause, uint64_t measurementUs);

    void sendMidiByte(uint8_t byte);
    bool canApplyCommand(const commands::CommandMessage& msg) const;
    // Consumes BATCH_BEGIN/BATCH_END; returns true when `msg` was a batch frame.
    bool handleBatchFrame(const commands::CommandMessage& msg);
    // Counts a real command against an open batch.
    void noteBatchCommand(const commands::CommandMessage& msg);
};

// Function to create the sequencer task for the second core
void createSequencerTask(uart_inst_t* uart, uint txPin, uint rxPin);

}  // namespace sequencer
