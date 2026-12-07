#include "sequencer.h"
#include "PicoMonotonicClock.h"
#include "UartMidiOutput.h"
#include "MidiByteQueue.h"
#include "sequencer_telemetry.h"
#include "PatternSnapshot.h"
#include "pico/multicore.h"
#include "core_pause.h"
#include "stack_guard.h"
#include "../commands/command.h"
#include "../instrumentation/PerformanceTrace.h"


namespace sequencer {

// Global pointer for multicore communication (moved from sequencer.cpp)
static Sequencer* globalSequencer = nullptr;
// Non-blocking MIDI output: the sequencer writes into this buffer and the core1
// loop below moves the bytes to the UART.
static QueuedMidiOutput<UartMidiOutput>* globalMidiQueue = nullptr;
static PicoMonotonicClock* globalClock = nullptr;

// Reused fixed-capacity decode buffer. Hoisted from a
// FUNCTION-LOCAL static inside sequencer_task() to FILE SCOPE so its
// construction is a zero-init in BSS at image load — NOT a lazy, __cxa_guard-
// protected first-use construction that runs ON CORE1. The guarded local-static
// init path runs the C++ ABI guard acquire/release and the guarded zeroing on
// core1 during its very first loop entry, which hangs core1 in the bootrom memset. A file-scope POD has no
// guard and no runtime constructor, so core1 never executes that path.
static sequencer::PatternSnapshot g_commandSnapshot;



// Sequencer task for the second core
static void sequencer_task() {
    // NOTE: we deliberately do NOT use multicore_lockout_victim_init() here.
    // The SDK's multicore lockout commandeers the SIO inter-core FIFO for its
    // handshake, but that same FIFO carries our commands:: messages
    // (PLAY/STOP/BPM/pattern edits). Combining the two makes the lockout IRQ
    // swallow command words, so the sequencer never sees PLAY and MIDI stops.
    // Instead core0 pauses this core cooperatively for flash writes via
    // corePauseCheck() below (see core_pause.h), leaving the FIFO untouched.
    if (globalSequencer) {
        // Decode buffer is the file-scope g_commandSnapshot (see above): no
        // function-local-static guard runs on core1.
        sequencer::PatternSnapshot& commandSnapshot = g_commandSnapshot;
        while (true) {
            // Cooperative pause point: if core0 is about to write flash it
            // sets the pause request; we acknowledge and spin in RAM (IRQs
            // off) until released, so this core never fetches from flash
            // (XIP) mid-erase/program.
            corePauseCheck();
            globalMidiQueue->pump(globalClock->nowMicros());
            g_midiLateMs = globalMidiQueue->lastLateMs();
#if GENSEQ_HOST_CONTROL
            // Wire-utilisation window: restart on H:resetmetrics (own flag, so the scheduler's
            // reset cannot clear it first), then publish.
            if (g_midiStatsResetRequest) {
                globalMidiQueue->resetStats(globalClock->nowMicros());
                g_midiStatsResetRequest = 0;
            }
            g_midiWireBytes = globalMidiQueue->wireBytes();
            g_midiWindowUs = static_cast<uint32_t>(globalMidiQueue->lastPutUs() -
                                                   globalMidiQueue->windowStartUs());
            g_midiStarvedPumps = globalMidiQueue->starvedPumps();
            g_midiMaxPumpGapUs = globalMidiQueue->maxPumpGapUs();
            g_midiPeakBacklog = globalMidiQueue->peakBacklog();
            g_midiFullWaits = globalMidiQueue->fullWaits();
            g_midiMaxBusyUs = globalMidiQueue->maxBusyUs();
#endif

            // Dual-core stack-overflow guard: cheap
            // sentinel check of the inter-stack gap. If a core0 boot-path stack
            // local ever overflows toward core1 again, this latches it LOUDLY
            // (g_stackGuardTripped + fault pin) instead of silently corrupting
            // core1. ~2 loads+compares; negligible on the idle path.
            if (stackGuardCheck() != 0) {
                instrumentation::PerformanceTrace::setFault(true);
            }

            commands::CommandMessage msg = commands::receiveCommandInto(commandSnapshot);
            globalSequencer->processCommand(msg, commandSnapshot);
            globalSequencer->update();
            globalMidiQueue->pump(globalClock->nowMicros());
        }
    }
}

void createSequencerTask(uart_inst_t* uart, uint txPin, uint rxPin) {
    // Dependencies are constructed before Sequencer so their lifetimes enclose
    // every core1 access to the injected references.
    static UartMidiOutput uartOutput(uart, txPin, rxPin);
    static QueuedMidiOutput<UartMidiOutput> midiOutput(uartOutput);
    static PicoMonotonicClock monotonicClock;
    static Sequencer sequencer(midiOutput, monotonicClock);
    globalMidiQueue = &midiOutput;
    globalClock = &monotonicClock;
    static bool launched = false;

    globalSequencer = &sequencer;
    globalSequencer->init();

    if (!launched) {
        // Initialize traces exactly once immediately before launching core1.
        // Repeated factory calls must not drive live trace pins back to zero.
        instrumentation::PerformanceTrace::initialize();
        // Seed the inter-stack gap canaries BEFORE launching core1, while both
        // stacks are idle, so core1's per-loop stackGuardCheck() can catch any
        // future core0 boot-path stack overflow toward core1.
        stackGuardInit();
        launched = true;
        multicore_launch_core1(sequencer_task);
    }
}

}  // namespace sequencer
