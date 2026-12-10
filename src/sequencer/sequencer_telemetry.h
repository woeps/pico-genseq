#pragma once

#include <cstdint>

// Cross-core diagnostic telemetry (literal metrics).
//
// core1 (the sequencer) publishes a snapshot of its sounding-note count after
// every update(); core0 (host-control / UI) reads it for the H:dump stuck-note
// metric. A single aligned 32-bit load/store is atomic on the RP2040, so this
// needs no lock — it is advisory diagnostics, not control state. Declared in a
// dedicated SDK-free header so both cores share one definition.

namespace sequencer {

// Written ONLY by core1 (Sequencer::update), read by anyone. Number of patterns
// currently holding a sounding note. MUST be 0 after Stop / fail-closed fault
// (the post-Stop ownership invariant) — the literal stuck-note signal.
extern volatile uint32_t g_soundingNotes;

// MIDI output load and timing fault. Written only by core1, read by core0 for
// the load indicator pixel and the fault mirror in UIState.
//   g_midiLateMs        : ms since boot when a byte last waited >= 10 ms in the output buffer
//                         (0 = never).
//   g_timingFaultLatched: 1 while core1's timing fault is latched (cleared by Play).
//   g_timingFaultCause  : PerformanceFaultCause of the latched fault (0 = NONE).
extern volatile uint32_t g_midiLateMs;
extern volatile uint32_t g_timingFaultLatched;
extern volatile uint32_t g_timingFaultCause;

// Mute state for the Performance screen. Written only by core1, in this order: the applied
// masks first, then the pending masks, then the request counter. core0 reads them in the
// reverse order (counter, pending, applied), so a cleared pending bit is never seen together
// with a stale applied bit.
//   g_activePatternMask      : applied pattern active flags (bit p = pattern p sounds)
//   g_instrumentMutedMask    : applied Instrument muted flags
//   g_pendingPatternMask     : patterns with a mute or unmute waiting for its Boundary
//   g_pendingInstrumentMask  : Instruments with a mute or unmute waiting for its Boundary
//   g_muteRequestsDone       : mute requests (PATTERN_ACTIVE_AT, INSTRUMENT_SET with a request
//                              mode) processed so far, valid or not; wraps at 32 bits
//   g_patternStep[p]         : the gate step pattern p serviced at its latest tick, 0 when stopped
constexpr uint8_t kTelemetryPatterns = 16;
extern volatile uint32_t g_activePatternMask;
extern volatile uint32_t g_instrumentMutedMask;
extern volatile uint32_t g_pendingPatternMask;
extern volatile uint32_t g_pendingInstrumentMask;
extern volatile uint32_t g_stagedPatternMask;      // pending changes that wait for PENDING_RELEASE
extern volatile uint32_t g_stagedInstrumentMask;
extern volatile uint32_t g_muteRequestsDone;
extern volatile uint8_t g_patternStep[kTelemetryPatterns];

#ifndef GENSEQ_HOST_CONTROL
#define GENSEQ_HOST_CONTROL 0
#endif
#if GENSEQ_HOST_CONTROL
// bench MIDI tap (host-control builds only). core1 appends every byte
// handed to the MIDI UART while armed; core0 reads it only after disarming.
constexpr uint32_t kMidiTapCapacity = 4096;
extern volatile uint32_t g_midiTapArmed;
extern volatile uint32_t g_midiTapCount;
extern uint8_t g_midiTap[kMidiTapCapacity];

// Scheduler metrics snapshot (host-control builds only). core1 republishes its private
// PerformanceMetrics here every update(); core0 reads them for H:dump. core0 asks for a
// fresh measurement window by setting g_resetMetricsRequest; core1 clears the metrics and
// the flag on its next update(). Single aligned 32-bit accesses, advisory diagnostics only.
extern volatile uint32_t g_maxLatenessUs;     // max scheduler lateness since the last reset
extern volatile uint32_t g_missedTicks;       // logical ticks missed since the last reset
extern volatile uint32_t g_batchTimeouts;     // command batches abandoned since the last reset
extern volatile uint32_t g_resetMetricsRequest;

// MIDI wire utilisation (bench diagnostics, published by the core1 loop). Window starts at the
// last H:resetmetrics. Times are us since boot, truncated to 32 bits (wrap ~71 min).
extern volatile uint32_t g_midiStatsResetRequest;  // set by core0 (H:resetmetrics), cleared by the core1 loop
extern volatile uint32_t g_midiWireBytes;      // bytes handed to the UART in the window
extern volatile uint32_t g_midiWindowUs;       // last UART write - window start
extern volatile uint32_t g_midiStarvedPumps;   // FIFO found empty while bytes were waiting
extern volatile uint32_t g_midiMaxPumpGapUs;   // longest gap between two core1 pumps
extern volatile uint32_t g_midiPeakBacklog;    // highest buffered byte count in the window
extern volatile uint32_t g_midiFullWaits;
extern volatile uint32_t g_midiMaxBusyUs;      // longest time the buffer stayed non-empty      // writes that had to wait for a full buffer
#endif

}  // namespace sequencer
