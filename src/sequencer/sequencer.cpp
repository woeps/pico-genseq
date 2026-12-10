#include "sequencer.h"
#include "MidiByteQueue.h"
#include "midi_messages.h"
#include "Scheduler.h"
#include "sequencer_telemetry.h"
#include "PatternSnapshot.h"
#include "../common/pitch_set.h"
#include "../common/velocity_set.h"
#include "../common/gate_set.h"
#include "../common/Scale.h"
#include "../common/const.h"
#include "../common/pattern.h"
#include "../instrumentation/PerformanceTrace.h"

#include <utility>

namespace sequencer {

// Cross-core stuck-note telemetry. Written by core1 in update();
// read lock-free by core0 for H:dump.
volatile uint32_t g_soundingNotes = 0;
volatile uint32_t g_midiLateMs = 0;
volatile uint32_t g_timingFaultLatched = 0;
volatile uint32_t g_timingFaultCause = 0;
volatile uint32_t g_activePatternMask = 0;
volatile uint32_t g_instrumentMutedMask = 0;
volatile uint32_t g_pendingPatternMask = 0;
volatile uint32_t g_pendingInstrumentMask = 0;
volatile uint32_t g_stagedPatternMask = 0;
volatile uint32_t g_stagedInstrumentMask = 0;
volatile uint32_t g_muteRequestsDone = 0;
volatile uint8_t g_patternStep[kTelemetryPatterns] = {};

Sequencer::Sequencer(IMidiOutput& output, IMonotonicClock& clock)
    : output(output),
      clock(clock),
      meteredOutput(output, metrics.midiBytesDispatched),
      patterns({common::Pattern()}),
      playing(false),
      midiClockEnabled(true),
      noteLifecycle(meteredOutput) {
    // MIDI transport and monotonic time are injected; no hardware setup here.
    timeline.setBpm(120);
    // Fixed-capacity reservation (core1 boot-fault fix). The boot-sync
    // PATTERN_ADD burst calls addPattern() repeatedly on core1 while restoring a
    // saved config; without this, each grow reallocates the ~160-byte Pattern
    // vector (and the parallel id/RNG vectors) on core1 mid-boot, which faults
    // this build. PATTERN_CAPACITY is the hard cap addPattern() already enforces,
    // so reserving it here allocates the backing store exactly once at
    // construction (on core0, before core1 launches) and no push_back/emplace_back
    // below ever moves it again.
    patterns.reserve(common::PATTERN_CAPACITY);
    patternIds.reserve(common::PATTERN_CAPACITY);
    patternRng.reserve(common::PATTERN_CAPACITY);
    // Allocate a stable identity for the initial pattern slot.
    patternIds.push_back(idAllocator.allocate());
    // One generation RNG per pattern slot, kept parallel to `patterns`.
    patternRng.emplace_back();
}

#if GENSEQ_HOST_CONTROL
// bench MIDI tap: a single-producer (core1) / single-consumer (core0,
// only while disarmed) byte log of EXACTLY what is handed to the MIDI UART, so a
// host can compare decoded MIDI across runs (seed determinism) with no analyzer
// wire. Host-control builds only; shipping firmware is byte-identical.
volatile uint32_t g_midiTapArmed = 0;
volatile uint32_t g_midiTapCount = 0;
uint8_t g_midiTap[kMidiTapCapacity];
volatile uint32_t g_maxLatenessUs = 0;
volatile uint32_t g_missedTicks = 0;
volatile uint32_t g_batchTimeouts = 0;
volatile uint32_t g_resetMetricsRequest = 0;
volatile uint32_t g_midiStatsResetRequest = 0;
volatile uint32_t g_midiWireBytes = 0;
volatile uint32_t g_midiWindowUs = 0;
volatile uint32_t g_midiStarvedPumps = 0;
volatile uint32_t g_midiMaxPumpGapUs = 0;
volatile uint32_t g_midiPeakBacklog = 0;
volatile uint32_t g_midiFullWaits = 0;
volatile uint32_t g_midiMaxBusyUs = 0;
#endif

void MeteredMidiOutput::write(uint8_t byte) {
    instrumentation::PerformanceTrace::midiDispatchBegin();
    inner_.write(byte);
    instrumentation::PerformanceTrace::midiDispatchEnd();
    ++byteCounter_;
#if GENSEQ_HOST_CONTROL
    if (g_midiTapArmed) {
        const uint32_t n = g_midiTapCount;
        if (n < kMidiTapCapacity) { g_midiTap[n] = byte; g_midiTapCount = n + 1; }
    }
#endif
}

void Sequencer::init() {
    // Reset runtime transport state to the defined power-on baseline. Idempotent
    // and safe to call on an already-constructed Sequencer (createSequencerTask
    // calls it once after construction; a future re-init path can call it again).
    //
    // Working State is preserved except for runtime positions: the pattern slots
    // and their identities are kept (no vector churn / reallocation), but every
    // pattern's gate/pitch/velocity runtime position is reset to its defined
    // start, playback is stopped, all note ownership is released, any latched
    // Timing Fault is acknowledged, and the default tempo is restored.
    fault.acknowledge();
    instrumentation::PerformanceTrace::setFault(false);

    playing = false;
    timeline.stop();
    noteLifecycle.releaseAll();

    midiClockEnabled = true;
    timeline.setBpm(120);

    for (auto& pattern : patterns) {
        pattern.getGateSet().reset();
        pattern.getPitchSet().reset();
        pattern.getVelocitySet().reset();
    }
}

void Sequencer::update() {

    // Publish the sounding-note count every call — BEFORE the not-playing early
    // return — so it reflects Stop's releaseAll() (0 after Stop) rather than
    // freezing at the last played value. Single aligned 32-bit store, read
    // lock-free by core0 (literal stuck-note metric).
    g_soundingNotes = noteLifecycle.soundingCount();
    g_timingFaultLatched = fault.latched() ? 1u : 0u;
    g_timingFaultCause = static_cast<uint32_t>(fault.cause());
#if GENSEQ_HOST_CONTROL
    // Bench measurement window (host-control builds only): honour a reset request from core0,
    // then republish the scheduler metrics.
    if (g_resetMetricsRequest) {
        metrics = PerformanceMetrics{};
        g_resetMetricsRequest = 0;
    }
    g_maxLatenessUs = static_cast<uint32_t>(metrics.maxSchedulerLatenessUs);
    g_missedTicks = static_cast<uint32_t>(metrics.missedLogicalTicks);
    g_batchTimeouts = metrics.batchTimeouts;
#endif

    // Hold the tick path while a command batch is open; abandon it if it stalls for more
    // than one tick period so the clock can never freeze.
    if (batchRemaining > 0) {
        const uint64_t now = clock.nowMicros();
        const uint64_t tickPeriodUs = 60000000ULL / (static_cast<uint64_t>(timeline.bpm()) * 24ULL);
        if (now - batchLastActivityUs > tickPeriodUs) {
            batchRemaining = 0;
            ++metrics.batchTimeouts;
        } else {
            return;
        }
    }

    if (!playing) return;

    // All musical time advances through Scheduler::service(now). The scheduler runs immediate safety work first, advances
    // every due tick up to its documented per-service work budget, reconciles
    // missed ticks below one beat WITHOUT obsolete Note On output, and signals a
    // fault when lateness reaches one beat.
    const uint64_t currentTime = clock.nowMicros();

    auto safety = []() { /* reserved: pending safety-op draining */ };
    auto tick = [this](uint64_t /*intendedMicros*/) {
        instrumentation::PerformanceTrace::tickBegin();
        serviceTick(/*reconcileOnly=*/false);
        instrumentation::PerformanceTrace::tickEnd();
    };
    auto reconcile = [this](uint64_t /*intendedMicros*/) {
        // Missed tick: advance phase and emit crossed releases only,
        // no obsolete Note On and no obsolete Clock byte.
        serviceTick(/*reconcileOnly=*/true);
    };

    Scheduler<decltype(safety), decltype(tick), decltype(reconcile)> scheduler(timeline,
                                                                               metrics);
    const ServiceReport report =
        scheduler.service(currentTime, std::move(safety), std::move(tick), std::move(reconcile));

    // Fail closed at one beat of lateness: the scheduler
    // serviced nothing this call and asked us to fault.
    if (report.faulted) {
        enterTimingFault(PerformanceFaultCause::SCHEDULER_LATENESS, report.faultLatenessUs);
        return;
    }

    // MIDI output overload: the buffered bytes would leave the wire 250 ms or
    // more late. Short surges below that only smear the timing (and show amber); a load the
    // cable cannot carry keeps growing the buffer and reaches it. Fail closed.
    const uint32_t backlog = meteredOutput.backlog();
    if (backlog >= kMidiOverloadBacklogBytes) {
        enterTimingFault(PerformanceFaultCause::MIDI_OUTPUT_OVERLOAD, backlog);
    }
}

void Sequencer::enterTimingFault(PerformanceFaultCause cause, uint64_t measurementUs) {
    const FaultTransition t = fault.enter(cause, measurementUs, metrics);
    if (!t.entered) return;  // already latched — idempotent, no second cleanup

    instrumentation::PerformanceTrace::setFault(true);

    // Stop generating new Pattern events and release every owned note. Working State (patterns + their configuration) is preserved; only
    // runtime transport stops.
    playing = false;
    timeline.stop();
    const bool emitStop = midiClockEnabled;
    noteLifecycle.releaseAll();

    // Emit MIDI Stop when MIDI Clock Output is enabled.
    if (emitStop) {
        sendMidiByte(midi::SystemRealTimeMessage::STOP);
    }
    // Runtime positions are reset on the next explicit Play acknowledgement
    // not here, so Working State inspection after a fault is stable.
}

void Sequencer::serviceTick(bool reconcileOnly) {
    // The scheduler has already advanced the timeline, so the tick being serviced is one behind.
    applyDue(timeline.tickIndex() > 0 ? timeline.tickIndex() - 1 : 0);

    const TelemetryGuard telemetry{*this};  // publish masks and steps when the tick is done

    // MIDI Clock: at PPQN 24, 24 Clock messages per quarter note means exactly
    // one Clock per logical tick. Emitted only when the unified setting is on
    // A reconciled (missed) tick emits NO Clock byte — the
    // missed clock pulse is obsolete and must not be replayed in a burst
    if (midiClockEnabled && !reconcileOnly) {
        sendMidiByte(midi::SystemRealTimeMessage::TIMING_CLOCK);
    }

    for (size_t i = 0; i < patterns.size(); ++i) {
        common::Pattern& pattern = patterns[i];
        if (!pattern.isActive()) {
            // A muted pattern keeps its gate phase so an unmute comes back in time with the
            // others. It emits nothing and draws no random numbers.
            pattern.getGateSet().advance();
            continue;
        }

        common::GateSet& gateSet = pattern.getGateSet();
        common::PitchSet& pitchSet = pattern.getPitchSet();
        common::VelocitySet& velocitySet = pattern.getVelocitySet();

        if (pitchSet.getPitches().empty() || velocitySet.getVelocities().empty() ||
            gateSet.getGates().empty()) {
            continue;
        }

        const common::PatternId id = patternIds[i];
        const common::Flank flank = gateSet.getFlank();

        if (flank == common::RISING) {
            // A reconciled (missed) tick must NOT emit an obsolete Note On
            //: the authoritative phase has already moved past
            // this onset. Advance the material so the next authoritative tick is
            // phase-correct, but emit nothing on the wire.
            if (!reconcileOnly) {
                // Route the onset through the emission lens: it applies
                // the Pattern's Generation Parameters and either emits the note-on
                // via NoteLifecycle (recording ownership by canonical channel and
                // the exact sounding pitch) or suppresses the step. A suppressed
                // step strands no note; stream positions still advance on the
                // FALLING edge exactly as an emitted step, so phrase length and
                // determinism are unchanged.
                const EmitDecision decision = emitStep(i);
                if (decision.result == EmitResult::EMITTED) {
                    // One note, sent on every Instrument route of this pattern in ascending
                    // slot order (deterministic wire order). A pattern without a route still
                    // drew its random numbers above and advances below, so enabling a route
                    // resumes in phase.
                    const uint16_t routeMask = i < common::MAX_ROUTE_PATTERNS ? routeTable.routes[i] : 0;
                    for (uint16_t m = routeMask; m != 0; m &= static_cast<uint16_t>(m - 1)) {
                        const uint8_t slot = static_cast<uint8_t>(__builtin_ctz(m));
                        noteLifecycle.noteOn(id, slot,
                                             common::MidiChannel(routeTable.channel[slot]),
                                             decision.note, decision.velocity);
                    }
                }
            }
        } else if (flank == common::FALLING) {
            // Release the captured onset via its recorded identity, NOT the
            // pattern's current (possibly edited) pitch. This
            // IS emitted during reconciliation: a note whose release boundary was
            // crossed must be released so it does not hang.
            noteLifecycle.releasePattern(id);
            advanceStreams(i, pitchSet, velocitySet);
        }
        gateSet.advance();
    }
}

Sequencer::EmitDecision Sequencer::emitStep(size_t patternIndex) {
    common::Pattern& pattern = patterns[patternIndex];
    common::PitchSet& pitchSet = pattern.getPitchSet();
    common::VelocitySet& velocitySet = pattern.getVelocitySet();
    const common::GenerationParameters& gp = pattern.getGenerationParameters();

    // Default short-circuit (design invariant 1): when every Generation
    // Parameter is at its behavior-preserving default, emit EXACTLY the
    // pre-milestone note-on — same pitch, same velocity, same ownership record —
    // with no lens cost. This is what keeps property2/property5 byte-identical.
    if (gp.isDefault()) {
        return EmitDecision{EmitResult::EMITTED, pitchSet.getPitch(), velocitySet.getVelocity()};
    }

    PatternRng& rng = patternRng[patternIndex];

    // Non-default path. Fixed evaluation order (design §2): probability roll ->
    // scale resolve -> velocity humanize -> note-on. Ordering is load-bearing: a
    // suppressed step consumes exactly one probability draw and NO pitch/velocity
    // draw, so the RNG stream stays aligned and seeded replay is identical.

    // Step probability: per-step override (if not INHERIT) else the
    // per-Pattern value. The per-step array is indexed by PROGRAMMED STEP, not
    // tick position: createEuclidean places step N at tick N*stepLength, so the
    // owning programmed step of the current onset is getPosition()/stepLength
    // (design §2, resolved). stepLength==0 (unknown) disables per-step lookup and
    // falls back to the per-Pattern value, never dividing by zero.
    uint8_t p = gp.patternProbability;
    if (gp.stepLength > 0) {
        const uint32_t tickPos = pattern.getGateSet().getPosition();
        const uint32_t step = tickPos / gp.stepLength;
        if (step < common::GenerationParameters::kMaxSteps &&
            gp.stepProbability[step] != common::STEP_PROB_INHERIT) {
            p = gp.stepProbability[step];
        }
    }
    if (p < 100 && rng.rollPercent() >= p) {
        return EmitDecision{};  // probability suppressed this step
    }

    // Scale constraint. SKIP on an out-of-scale pitch suppresses the step
    // without stranding a note.
    uint8_t note = pitchSet.getPitch();
    if (gp.scale != common::ScaleId::CHROMATIC) {
        const uint16_t mask = common::scale::membershipMask(gp.scale, gp.scaleRoot);
        uint8_t resolved = note;
        if (!common::scale::quantize(mask, gp.quantize, note, resolved)) {
            return EmitDecision{};  // SKIP mode, out of scale
        }
        note = resolved;
    }

    // Velocity humanization: perturb within +/- range, clamp to 1..127
    // (never 0 — that reads as note-off — and never above 127). Under LOCKED
    // coupling the velocity is read from the index driven by the pitch position
    // not the velocity stream's own position.
    uint8_t vel;
    if (gp.coupling == common::CouplingMode::LOCKED) {
        // Length reconciliation: a bounded, allocation-free modulo map
        // of the pitch position onto the velocity set. Read-only — it does not
        // advance or mutate the velocity stream, so the FALLING-edge release path
        // is untouched. An empty velocity set falls back to the stream getter
        // (which yields the set's defined empty value) rather than emitting a 0
        // velocity, which would read as a note-off; serviceTick already skips
        // patterns with an empty velocity set, so this is a defensive floor.
        const auto& vels = velocitySet.getVelocities();
        if (vels.empty()) {
            vel = velocitySet.getVelocity();
        } else {
            const uint8_t idx = static_cast<uint8_t>(pitchSet.getPosition() % vels.size());
            vel = vels[idx];
        }
    } else {
        vel = velocitySet.getVelocity();
    }
    if (gp.humanizeRange > 0) {
        int v = static_cast<int>(vel) + rng.signedRange(gp.humanizeRange);
        if (v < 1) v = 1;
        if (v > 127) v = 127;
        vel = static_cast<uint8_t>(v);
    }

    return EmitDecision{EmitResult::EMITTED, note, vel};
}

namespace {
// Seeded RANDOM-order step (design §3): same position rule as the
// stream's own lcgNext() path, but the draw comes from the Pattern RNG so the
// seed reproduces the order. Non-RANDOM orders keep their own advance().
template <typename Stream>
void advanceSeeded(Stream& stream, size_t size, PatternRng& rng) {
    if (stream.getOrder() != common::PlayingOrder::RANDOM || size <= 1) {
        stream.advance();
        return;
    }
    const uint8_t draw = static_cast<uint8_t>((rng.next() >> 16) & 0xFF);
    stream.setPosition(static_cast<uint8_t>(draw % size));
}
}  // namespace

void Sequencer::advanceStreams(size_t patternIndex, common::PitchSet& pitchSet,
                               common::VelocitySet& velocitySet) {
    const common::GenerationParameters& gp = patterns[patternIndex].getGenerationParameters();
    if (!gp.seedSet || patternIndex >= patternRng.size()) {
        // Unseeded: the per-stream LCGs are left exactly as before, so RANDOM
        // output stays byte-identical to pre-milestone (property2).
        pitchSet.advance();
        velocitySet.advance();
        return;
    }
    PatternRng& rng = patternRng[patternIndex];
    advanceSeeded(pitchSet, pitchSet.getPitches().size(), rng);
    advanceSeeded(velocitySet, velocitySet.getVelocities().size(), rng);
}

void Sequencer::reseedGenerationState() {
    for (size_t i = 0; i < patterns.size() && i < patternRng.size(); ++i) {
        const common::GenerationParameters& gp = patterns[i].getGenerationParameters();
        if (gp.seedSet) {
            patternRng[i].seed(gp.seed);  // deterministic from the explicit seed
        } else {
            patternRng[i] = PatternRng{};  // documented free-running default
        }
    }
}

void Sequencer::setPatternGenerationParameters(size_t patternIndex,
                                               const common::GenerationParameters& params) {
    if (patternIndex >= patterns.size()) return;
    patterns[patternIndex].setGenerationParameters(params);
    // Honor a (possibly new) seed immediately so the next draw is deterministic
    // from the defined start. Unseeded resets to the free-running default.
    if (patternIndex < patternRng.size()) {
        if (params.seedSet) {
            patternRng[patternIndex].seed(params.seed);
        } else {
            patternRng[patternIndex] = PatternRng{};
        }
    }
}

bool Sequencer::handleBatchFrame(const commands::CommandMessage& msg) {
    if (msg.cmd == commands::Command::BATCH_BEGIN) {
        const uint8_t n = msg.param1 > commands::MAX_BATCH_COMMANDS ? commands::MAX_BATCH_COMMANDS
                                                                    : msg.param1;
        batchRemaining = n;
        batchLastActivityUs = clock.nowMicros();
        return true;
    }
    if (msg.cmd == commands::Command::BATCH_END) {
        batchRemaining = 0;
        return true;
    }
    return false;
}

void Sequencer::noteBatchCommand(const commands::CommandMessage& msg) {
    if (batchRemaining == 0 || msg.cmd == commands::Command::NOOP) return;
    --batchRemaining;
    batchLastActivityUs = clock.nowMicros();
}

bool Sequencer::isMuteRequest(const commands::CommandMessage& msg) {
    return msg.cmd == commands::Command::PATTERN_ACTIVE_AT ||
           (msg.cmd == commands::Command::INSTRUMENT_SET &&
            commands::instrumentMode(msg.param2) != 0);
}

void Sequencer::requestPatternWire(uint8_t index, uint8_t flags) {
    const uint8_t policy = commands::activeAtPolicy(flags);
    const bool staged = policy == commands::kPolicyManual;
    requestPatternActive(index, commands::activeAtWanted(flags),
                         staged ? TimingPolicy::Immediate : static_cast<TimingPolicy>(policy),
                         staged);
}

void Sequencer::applyInstrumentCommand(const commands::CommandMessage& msg) {
    const uint8_t channel = commands::instrumentChannel(msg.param2);
    const bool muted = commands::instrumentMuted(msg.param2);
    const uint8_t mode = commands::instrumentMode(msg.param2);
    if (mode == 0) {
        applyInstrument(msg.param1, channel, msg.patternMask, muted);
    } else {
        const bool staged = mode - 1 == commands::kPolicyManual;
        requestInstrument(msg.param1, channel, muted, msg.patternMask,
                          staged ? TimingPolicy::Immediate : static_cast<TimingPolicy>(mode - 1),
                          staged);
    }
}

void Sequencer::publishTelemetry() const {
    // Applied masks first, then pending, then the counter (see sequencer_telemetry.h).
    g_activePatternMask = activePatternMask();
    g_instrumentMutedMask = instrumentMuted;
    g_pendingPatternMask = pending.patternMask;
    g_pendingInstrumentMask = pending.instrumentMask;
    g_stagedPatternMask = pending.stagedPatternMask;
    g_stagedInstrumentMask = pending.stagedInstrumentMask;
    for (uint8_t p = 0; p < kTelemetryPatterns; ++p) {
        uint8_t step = 0;
        if (p < patterns.size() && playing) {
            // The gate vector holds `stepLength` ticks per programmed step; the screen shows steps.
            const common::GateSet& gates = patterns[p].getGateSet();
            const uint32_t perStep = gates.getStepLength() > 0 ? gates.getStepLength() : 1u;
            const uint32_t index = gates.getPreviousPosition() / perStep;
            step = static_cast<uint8_t>(index > 255u ? 255u : index);
        }
        g_patternStep[p] = step;
    }
    g_muteRequestsDone = muteRequestsDone;
}

void Sequencer::processCommand(commands::CommandMessage msg) {
    if (handleBatchFrame(msg)) return;
    noteBatchCommand(msg);
    if (isMuteRequest(msg)) ++muteRequestsDone;
    const TelemetryGuard telemetry{*this};
    if (!canApplyCommand(msg)) return;

    instrumentation::PerformanceTrace::operationApplyBegin();

    switch (msg.cmd) {
        case commands::Command::PLAY:
            play();
            break;
        case commands::Command::STOP:
            stop();
            break;
        case commands::Command::BPM_SET:
            setBPM(msg.param1);
            break;
        case commands::Command::PATTERN_ACTIVATE:
            activatePattern(msg.param1);
            break;
        case commands::Command::PATTERN_DEACTIVATE:
            deactivatePattern(msg.param1);
            break;
        case commands::Command::PATTERN_GATE_SET:
            setPatternGateSet(msg.param1, msg.gates);
            break;
        case commands::Command::PATTERN_PITCH_SET:
            setPatternPitchSet(msg.param1, msg.pitchCount, msg.pitches);
            break;
        case commands::Command::PATTERN_VELOCITY_SET:
            setPatternVelocitySet(msg.param1, msg.velocityCount, msg.velocities);
            break;
        case commands::Command::PATTERN_ADD:
            addPattern(common::Pattern());
            break;
        case commands::Command::PATTERN_REMOVE:
            removePattern(msg.param1);
            break;
        case commands::Command::INSTRUMENT_SET:
            applyInstrumentCommand(msg);
            break;
        case commands::Command::PATTERN_ACTIVE_AT:
            requestPatternWire(msg.param1, msg.param2);
            break;
        case commands::Command::PENDING_RELEASE:
            releaseStaged();
            break;
        case commands::Command::PATTERN_GATE_SET_MULTI:
            applyGateSetToMask(msg.patternMask, msg.gates);
            break;
        case commands::Command::PATTERN_PITCH_SET_MULTI:
            applyPitchSetToMask(msg.patternMask,
                                common::PitchSet(std::vector<uint8_t>(msg.pitches.begin(),
                                                                      msg.pitches.begin() + msg.pitchCount)));
            break;
        case commands::Command::PATTERN_VELOCITY_SET_MULTI:
            applyVelocitySetToMask(
                msg.patternMask,
                common::VelocitySet(std::vector<uint8_t>(msg.velocities.begin(),
                                                         msg.velocities.begin() + msg.velocityCount)));
            break;
        default:
            break;
    }

    ++metrics.operationsApplied;
    instrumentation::PerformanceTrace::operationApplyEnd();
}

bool Sequencer::canApplyCommand(const commands::CommandMessage& msg) const {
    switch (msg.cmd) {
        case commands::Command::PLAY:
        case commands::Command::STOP:
        case commands::Command::BPM_SET:
        case commands::Command::PATTERN_ADD:
            return true;
        case commands::Command::PATTERN_ACTIVATE:
        case commands::Command::PATTERN_DEACTIVATE:
        case commands::Command::PATTERN_GATE_SET:
            return msg.param1 < patterns.size();
        case commands::Command::PATTERN_PITCH_SET:
            return msg.param1 < patterns.size() && msg.pitchCount <= msg.pitches.size();
        case commands::Command::PATTERN_VELOCITY_SET:
            return msg.param1 < patterns.size() &&
                   msg.velocityCount <= msg.velocities.size();
        case commands::Command::PATTERN_REMOVE:
            return patterns.size() > 1 && msg.param1 < patterns.size();
        case commands::Command::GEN_PARAMS_SET:
            // Payload rides the snapshot, not CommandMessage; the scalar path
            // only validates the target index.
            return msg.param1 < patterns.size();
        case commands::Command::INSTRUMENT_SET:
            // An empty mask is valid here (muted, deleted or fully disabled Instrument).
            return msg.param1 < common::MAX_INSTRUMENTS && commands::instrumentMode(msg.param2) <= commands::kPolicyManual + 1 &&
                   (patterns.size() >= 16 || (msg.patternMask >> patterns.size()) == 0);
        case commands::Command::PATTERN_ACTIVE_AT:
            return msg.param1 < patterns.size() && commands::activeAtPolicy(msg.param2) <= commands::kPolicyManual &&
                   (msg.param2 & 0xF8u) == 0;
        case commands::Command::PATTERN_GATE_SET_MULTI:
            return maskFits(msg.patternMask);
        case commands::Command::PATTERN_PITCH_SET_MULTI:
            return maskFits(msg.patternMask) && msg.pitchCount <= msg.pitches.size();
        case commands::Command::PATTERN_VELOCITY_SET_MULTI:
            return maskFits(msg.patternMask) && msg.velocityCount <= msg.velocities.size();
        case commands::Command::PENDING_RELEASE:
            return true;
        case commands::Command::NOOP:
        default:
            return false;
    }
}

void Sequencer::processCommand(const commands::CommandMessage& msg,
                               const sequencer::PatternSnapshot& snapshot) {
    // Allocation-free core1 path. Validation and metrics are
    // identical to processCommand(msg); only the three multiword pattern-set
    // commands read their payload from `snapshot` instead of CommandMessage's
    // (now-empty) vectors. canApplyCommand checks `count <= vector.size()` for
    // set commands, which is vacuously false here (empty vectors) — so validate
    // those against the snapshot's counts instead.
    if (handleBatchFrame(msg)) return;
    noteBatchCommand(msg);
    if (isMuteRequest(msg)) ++muteRequestsDone;
    const TelemetryGuard telemetry{*this};
    bool applicable;
    switch (msg.cmd) {
        case commands::Command::PATTERN_GATE_SET:
            applicable = msg.param1 < patterns.size();
            break;
        case commands::Command::PATTERN_PITCH_SET:
            applicable = msg.param1 < patterns.size() &&
                         msg.pitchCount <= snapshot.pitchCount();
            break;
        case commands::Command::PATTERN_VELOCITY_SET:
            applicable = msg.param1 < patterns.size() &&
                         msg.velocityCount <= snapshot.velocityCount();
            break;
        case commands::Command::PATTERN_GATE_SET_MULTI:
            applicable = maskFits(msg.patternMask);
            break;
        case commands::Command::PATTERN_PITCH_SET_MULTI:
            applicable = maskFits(msg.patternMask) && msg.pitchCount <= snapshot.pitchCount();
            break;
        case commands::Command::PATTERN_VELOCITY_SET_MULTI:
            applicable = maskFits(msg.patternMask) && msg.velocityCount <= snapshot.velocityCount();
            break;
        default:
            // Non-set commands carry no vector payload; the scalar path validates
            // them correctly.
            applicable = canApplyCommand(msg);
            break;
    }
    if (!applicable) return;

    instrumentation::PerformanceTrace::operationApplyBegin();


    switch (msg.cmd) {
        case commands::Command::PATTERN_GATE_SET:
            setPatternGateSetFromSnapshot(msg.param1, snapshot);
            break;
        case commands::Command::PATTERN_PITCH_SET:
            setPatternPitchSetFromSnapshot(msg.param1, snapshot);
            break;
        case commands::Command::PATTERN_VELOCITY_SET:
            setPatternVelocitySetFromSnapshot(msg.param1, snapshot);
            break;
        case commands::Command::GEN_PARAMS_SET:
            setPatternGenParamsFromSnapshot(msg.param1, snapshot);
            break;
        case commands::Command::PLAY:            play(); break;
        case commands::Command::STOP:            stop(); break;
        case commands::Command::BPM_SET:         setBPM(msg.param1); break;
        case commands::Command::PATTERN_ACTIVATE:   activatePattern(msg.param1); break;
        case commands::Command::PATTERN_DEACTIVATE: deactivatePattern(msg.param1); break;
        case commands::Command::PATTERN_ADD:     addPattern(common::Pattern()); break;
        case commands::Command::PATTERN_REMOVE:  removePattern(msg.param1); break;
        case commands::Command::INSTRUMENT_SET:
            applyInstrumentCommand(msg);
            break;
        case commands::Command::PATTERN_ACTIVE_AT:
            requestPatternWire(msg.param1, msg.param2);
            break;
        case commands::Command::PENDING_RELEASE:
            releaseStaged();
            break;
        case commands::Command::PATTERN_GATE_SET_MULTI: {
            std::vector<bool> gates(snapshot.gateCount());
            for (uint16_t i = 0; i < snapshot.gateCount(); ++i) gates[i] = snapshot.gate(i);
            applyGateSetToMask(msg.patternMask, gates);
            break;
        }
        case commands::Command::PATTERN_PITCH_SET_MULTI: {
            std::vector<uint8_t> pitches(snapshot.pitchCount());
            for (uint8_t i = 0; i < snapshot.pitchCount(); ++i) pitches[i] = snapshot.pitch(i);
            applyPitchSetToMask(msg.patternMask, common::PitchSet(pitches));
            break;
        }
        case commands::Command::PATTERN_VELOCITY_SET_MULTI: {
            std::vector<uint8_t> velocities(snapshot.velocityCount());
            for (uint8_t i = 0; i < snapshot.velocityCount(); ++i) velocities[i] = snapshot.velocity(i);
            applyVelocitySetToMask(msg.patternMask,
                                   common::VelocitySet(velocities));
            break;
        }
        default: break;
    }

    ++metrics.operationsApplied;
    instrumentation::PerformanceTrace::operationApplyEnd();
}

// A replacement gate set takes over the order and step length of the one it replaces; while
// playing it also keeps the phase and direction.
static void adoptGatePlayback(common::GateSet& next, const common::GateSet& old, bool playing) {
    if (playing) {
        next.continueFrom(old);  // keep phase, order, step length
    } else {
        next.setOrder(old.getOrder());
        next.setStepLength(old.getStepLength());
    }
}

void Sequencer::setPatternGateSetFromSnapshot(size_t patternIndex,
                                              const sequencer::PatternSnapshot& snap) {
    if (patternIndex >= patterns.size()) return;
    std::vector<bool> gates(snap.gateCount());
    for (uint16_t i = 0; i < snap.gateCount(); ++i) gates[i] = snap.gate(i);
    common::GateSet next(gates);
    adoptGatePlayback(next, patterns[patternIndex].getGateSet(), playing);
    patterns[patternIndex].setGateSet(next);
}

void Sequencer::setPatternPitchSetFromSnapshot(size_t patternIndex,
                                               const sequencer::PatternSnapshot& snap) {
    if (patternIndex >= patterns.size()) return;
    std::vector<uint8_t> pitches(snap.pitchCount());
    for (uint8_t i = 0; i < snap.pitchCount(); ++i) pitches[i] = snap.pitch(i);
    patterns[patternIndex].setPitchSet(
        common::PitchSet(pitches, patterns[patternIndex].getPitchSet().getOrder()));
}

void Sequencer::setPatternVelocitySetFromSnapshot(size_t patternIndex,
                                                  const sequencer::PatternSnapshot& snap) {
    if (patternIndex >= patterns.size()) return;
    std::vector<uint8_t> velocities(snap.velocityCount());
    for (uint8_t i = 0; i < snap.velocityCount(); ++i) velocities[i] = snap.velocity(i);
    patterns[patternIndex].setVelocitySet(
        common::VelocitySet(velocities, patterns[patternIndex].getVelocitySet().getOrder()));
}

bool Sequencer::maskFits(uint16_t mask) const {
    // Non-empty and no bit at or beyond the live pattern count.
    if (mask == 0) return false;
    return patterns.size() >= 16 || (mask >> patterns.size()) == 0;
}

void Sequencer::applyGateSetToMask(uint16_t mask, const std::vector<bool>& gates) {
    // One GateSet built from the decoded payload; each user gets a copy that takes over its own
    // phase (continueFrom), identical to setPatternGateSetFromSnapshot per pattern.
    const common::GateSet built(gates);
    for (size_t p = 0; p < patterns.size() && p < 16; ++p) {
        if (!((mask >> p) & 1u)) continue;
        common::GateSet next = built;
        adoptGatePlayback(next, patterns[p].getGateSet(), playing);
        patterns[p].setGateSet(next);
    }
}

void Sequencer::applyPitchSetToMask(uint16_t mask, const common::PitchSet& pitchSet) {
    for (size_t p = 0; p < patterns.size() && p < 16; ++p) {
        if (!((mask >> p) & 1u)) continue;
        common::PitchSet next = pitchSet;
        next.setOrder(patterns[p].getPitchSet().getOrder());  // a Set swap keeps the Pattern's order
        patterns[p].setPitchSet(next);
    }
}

void Sequencer::applyVelocitySetToMask(uint16_t mask, const common::VelocitySet& velocitySet) {
    for (size_t p = 0; p < patterns.size() && p < 16; ++p) {
        if (!((mask >> p) & 1u)) continue;
        common::VelocitySet next = velocitySet;
        next.setOrder(patterns[p].getVelocitySet().getOrder());
        patterns[p].setVelocitySet(next);
    }
}

void Sequencer::setPatternGenParamsFromSnapshot(size_t patternIndex,
                                                const sequencer::PatternSnapshot& snap) {
    // Routes through the same application point as the test/UI setter so a
    // freshly-set seed is honored (allocation-free: POD copy only).
    setPatternGenerationParameters(patternIndex, snap.generationParameters());
    if (patternIndex >= patterns.size()) return;
    // The three playing orders belong to the Pattern; the sets only hold values.
    const common::GenerationParameters& gp = snap.generationParameters();
    patterns[patternIndex].getGateSet().setOrder(gp.gateOrder);
    patterns[patternIndex].getGateSet().setStepLength(gp.stepLength);
    // Only on a real change: PitchSet::setOrder restarts the pendulum direction.
    if (patterns[patternIndex].getPitchSet().getOrder() != gp.pitchOrder)
        patterns[patternIndex].getPitchSet().setOrder(gp.pitchOrder);
    if (patterns[patternIndex].getVelocitySet().getOrder() != gp.velocityOrder)
        patterns[patternIndex].getVelocitySet().setOrder(gp.velocityOrder);
}

void Sequencer::resetPerformanceMetrics() {
    metrics = PerformanceMetrics{};
}

void Sequencer::play() {
    // Explicit Play acknowledges a latched Timing Fault:
    // clear the fault so playback can restart from defined positions below. The
    // acknowledge() is idempotent — a no-op when not faulted.
    const FaultTransition ack = fault.acknowledge();
    if (ack.acknowledged) {
        instrumentation::PerformanceTrace::setFault(false);
    }

    // Deterministic repeated Play: a Play while already playing does
    // NOT abandon existing ownership and does NOT emit an unmatched Start/Stop.
    if (playing) return;

    // Fresh start from defined positions: reset every pattern's
    // runtime positions so playback begins at the start of each cycle.
    for (auto& pattern : patterns) {
        pattern.getGateSet().reset();
        pattern.getPitchSet().reset();
        pattern.getVelocitySet().reset();
    }

    // Re-establish each pattern's generation random state at this boundary so a
    // seeded pattern reproduces its material from the defined start.
    reseedGenerationState();

    // Begin one monotonic Transport Timeline shared by every pattern.
    timeline.start(clock.nowMicros());
    playing = true;

    // Changes requested before a Stop (or while stopped) take effect at the start of playback,
    // before the first note.
    applyAllPending();

    // Unified MIDI Clock Output: exactly one Start before
    // the first Clock or note event, only when enabled.
    if (midiClockEnabled) {
        sendMidiByte(midi::SystemRealTimeMessage::START);
    }
}

void Sequencer::stop() {
    const bool wasPlaying = playing;
    playing = false;
    timeline.stop();

    // Release every owned note and clear all ownership.
    noteLifecycle.releaseAll();

    // Unified MIDI Clock Output: exactly one Stop for this
    // transition to stopped, only when enabled. Emitted only if we were actually
    // playing so a redundant Stop produces no unmatched transport message.
    if (midiClockEnabled && wasPlaying) {
        sendMidiByte(midi::SystemRealTimeMessage::STOP);
    }

    // Reset every pattern's runtime positions to their defined start.
    for (auto& pattern : patterns) {
        pattern.getGateSet().reset();
        pattern.getPitchSet().reset();
        pattern.getVelocitySet().reset();
    }
}

void Sequencer::setBPM(uint16_t bpm) {
    // Phase-preserving BPM change: the timeline keeps the current tick
    // index and intended timestamp and applies the new duration from the next
    // tick. It does not restart pattern positions.
    timeline.setBpm(bpm);
}

void Sequencer::addPattern(const common::Pattern& pattern) {
    if (patterns.size() >= common::PATTERN_CAPACITY) return;  // fixed capacity
    patterns.push_back(pattern);
    patternIds.push_back(idAllocator.allocate());
    patternRng.emplace_back();  // keep generation RNG parallel to patterns
}

void Sequencer::removePattern(size_t index) {
    if (patterns.size() <= 1 || index >= patterns.size()) return;
    // Release every note this pattern owns BEFORE destroying its runtime state
    // so removal can never strand a sounding note.
    noteLifecycle.releasePattern(patternIds[index]);
    idAllocator.release(patternIds[index]);
    patterns.erase(patterns.begin() + index);
    patternIds.erase(patternIds.begin() + index);
    patternRng.erase(patternRng.begin() + index);  // keep RNG parallel
    // Shift the route masks the same way the UI shifts its Instrument masks.
    routeTable.removePattern(static_cast<uint8_t>(index));
    pending.removePattern(static_cast<uint8_t>(index));
}

void Sequencer::applyInstrument(uint8_t slot, uint8_t protocolChannel, uint16_t mask) {
    if (slot >= common::MAX_INSTRUMENTS) return;
    applyInstrument(slot, protocolChannel, mask, ((instrumentMuted >> slot) & 1u) != 0);
}

void Sequencer::applyInstrument(uint8_t slot, uint8_t protocolChannel, uint16_t mask, bool muted) {
    if (slot >= common::MAX_INSTRUMENTS || protocolChannel > 15) return;
    pending.clearInstrument(slot);
    applyInstrumentNow(slot, protocolChannel, mask, muted);
}

void Sequencer::applyInstrumentNow(uint8_t slot, uint8_t protocolChannel, uint16_t mask, bool muted) {
    instrumentMuted = muted ? static_cast<uint16_t>(instrumentMuted | (1u << slot))
                            : static_cast<uint16_t>(instrumentMuted & ~(1u << slot));
    mask &= common::ROUTE_PATTERN_MASK;
    const uint16_t old = routeTable.patterns[slot];
    const bool channelChanged = routeTable.channel[slot] != protocolChannel;
    // Patterns that leave the slot (and, on a channel change, every pattern on it) lose their
    // voice here; NoteLifecycle emits the Note Off on the channel recorded at Note On.
    const uint16_t release = channelChanged ? old : static_cast<uint16_t>(old & ~mask);
    for (uint8_t p = 0; p < patterns.size() && p < common::MAX_ROUTE_PATTERNS; ++p) {
        if ((release >> p) & 1u) noteLifecycle.releaseRoute(patternIds[p], slot);
    }
    routeTable.set(slot, protocolChannel, mask);
}

uint16_t Sequencer::activePatternMask() const {
    uint16_t mask = 0;
    for (size_t p = 0; p < patterns.size() && p < common::MAX_ROUTE_PATTERNS; ++p) {
        if (patterns[p].isActive()) mask = static_cast<uint16_t>(mask | (1u << p));
    }
    return mask;
}

void Sequencer::requestPatternActive(size_t patternIndex, bool wantActive, TimingPolicy policy,
                                     bool staged) {
    if (patternIndex >= patterns.size() || patternIndex >= common::MAX_ROUTE_PATTERNS) return;
    const uint8_t p = static_cast<uint8_t>(patternIndex);
    if (patterns[p].isActive() == wantActive) {
        pending.clearPattern(p);  // the applied state is what was asked for: cancel
        return;
    }
    if (staged) {
        pending.setPattern(p, wantActive, UINT64_MAX, true);
        return;
    }
    if (!playing || policy == TimingPolicy::Immediate) {
        if (wantActive) activatePattern(p); else deactivatePattern(p);
        return;
    }
    pending.setPattern(p, wantActive, timing_policy::effectiveTick(policy, timeline));
}

void Sequencer::requestInstrument(uint8_t slot, uint8_t protocolChannel, bool muted, uint16_t mask,
                                  TimingPolicy policy, bool staged) {
    if (slot >= common::MAX_INSTRUMENTS || protocolChannel > 15) return;
    if ((((instrumentMuted >> slot) & 1u) != 0) == muted) {
        pending.clearInstrument(slot);  // equal to the applied state: cancel
        return;
    }
    if (staged) {
        pending.setInstrument(slot, protocolChannel, mask & common::ROUTE_PATTERN_MASK, muted,
                              UINT64_MAX, true);
        return;
    }
    if (!playing || policy == TimingPolicy::Immediate) {
        applyInstrument(slot, protocolChannel, mask, muted);
        return;
    }
    pending.setInstrument(slot, protocolChannel, mask & common::ROUTE_PATTERN_MASK, muted,
                          timing_policy::effectiveTick(policy, timeline));
}

// Apply every pending change whose Boundary tick has been reached. `servicedTick` is the index
// of the tick being serviced; this runs before that tick emits anything, so a mute takes effect
// from its first tick.
void Sequencer::applyDue(uint64_t servicedTick, uint16_t patternFilter,
                         uint16_t instrumentFilter) {
    for (uint16_t m = pending.patternMask & patternFilter; m != 0; m &= static_cast<uint16_t>(m - 1)) {
        const uint8_t p = static_cast<uint8_t>(__builtin_ctz(m));
        if (pending.stagedPattern(p) || pending.patternTick[p] > servicedTick) continue;
        const bool want = ((pending.patternWant >> p) & 1u) != 0;
        if (want) activatePattern(p); else deactivatePattern(p);  // both clear the entry
    }
    for (uint16_t m = pending.instrumentMask & instrumentFilter; m != 0; m &= static_cast<uint16_t>(m - 1)) {
        const uint8_t s = static_cast<uint8_t>(__builtin_ctz(m));
        if (pending.stagedInstrument(s) || pending.instrumentTick[s] > servicedTick) continue;
        const PendingOps::InstrumentEntry e = pending.instrument[s];
        applyInstrument(s, e.channel, e.mask, e.muted);  // clears the entry
    }
}

// Release the staged (Manual) requests. While playing they become due at once, so the next
// serviced tick applies them together before it emits anything. While stopped there is no next
// tick, so they apply now.
void Sequencer::releaseStaged() {
    const uint16_t sp = pending.stagedPatternMask;
    const uint16_t si = pending.stagedInstrumentMask;
    if (sp == 0 && si == 0) return;
    pending.releaseStaged(0);
    if (!playing) applyDue(0, sp, si);
}

// Apply every pending change at once (start of playback).
void Sequencer::applyAllPending() {
    applyDue(UINT64_MAX);
}

void Sequencer::activatePattern(size_t index) {
    if (index < patterns.size()) {
        pending.clearPattern(static_cast<uint8_t>(index));
        patterns[index].setActive(true);
    }
}

void Sequencer::deactivatePattern(size_t index) {
    if (index < patterns.size()) {
        pending.clearPattern(static_cast<uint8_t>(index));
        // Mute releases ownership at its effective boundary so a muted pattern
        // leaves no hanging note.
        noteLifecycle.releasePattern(patternIds[index]);
        patterns[index].setActive(false);
    }
}

void Sequencer::setPatternGateSet(size_t patternIndex,
                                  const std::vector<bool>& gates) {
    // Set replacement is note-safe without extra work: NoteLifecycle holds the
    // sounding note by its recorded onset identity, independent of the pattern's
    // gate/pitch/velocity material, so the currently sounding note completes
    // using its original lifecycle and the replacement controls the NEXT note
    // An empty gate set simply produces no further edges.
    if (patternIndex < patterns.size()) {
        common::GateSet next(gates);
        adoptGatePlayback(next, patterns[patternIndex].getGateSet(), playing);
        patterns[patternIndex].setGateSet(next);
    }
}

void Sequencer::setPatternPitchSet(size_t patternIndex, uint8_t count,
                                   const std::vector<uint8_t>& pitches) {
    if (patternIndex >= patterns.size()) return;
    std::vector<uint8_t> activePitches(pitches.begin(), pitches.begin() + count);
    common::PitchSet pitchSet(activePitches, patterns[patternIndex].getPitchSet().getOrder());
    patterns[patternIndex].setPitchSet(pitchSet);
}

void Sequencer::setPatternVelocitySet(size_t patternIndex, uint8_t count,
                                      const std::vector<uint8_t>& velocities) {
    if (patternIndex >= patterns.size()) return;
    std::vector<uint8_t> activeVelocities(velocities.begin(), velocities.begin() + count);
    common::VelocitySet velocitySet(activeVelocities,
                                    patterns[patternIndex].getVelocitySet().getOrder());
    patterns[patternIndex].setVelocitySet(velocitySet);
}

void Sequencer::sendMidiByte(uint8_t byte) {
    // Transport bytes (Start/Clock/Stop) emit through the same instrumented
    // path as note bytes so counting and tracing stay consistent.
    meteredOutput.write(byte);
}

}  // namespace sequencer
