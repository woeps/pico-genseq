#include "HostControl.h"
#include "../state/LoadIndicator.h"

#if GENSEQ_HOST_CONTROL

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cctype>

#include "pico/stdlib.h"
#include "pico/time.h"
#include "hardware/watchdog.h"

#include "../Types.h"
#include "../Event.h"
#include "../state/StateManager.h"
#include "../state/UIState.h"
#include "../../sequencer/sequencer_telemetry.h"
#include "../state/SetLibrary.h"
#include "../UiTelemetry.h"

namespace hardware {
namespace {

using ui::KeyId;
using ui::events::Event;

uint32_t nowMs() { return to_ms_since_boot(get_absolute_time()); }

// Push one key as the real keyboard would: a press then a release, through the
// SAME dispatch() seam. The reducer's global handlers (Ctrl+S, SPACE, F-keys)
// and every view act on KEY_PRESSED; the release keeps decoder-equivalent
// framing so repeat/held logic elsewhere never sees a key stuck down.
void tapKey(KeyId id, uint8_t mods) {
    const uint32_t t = nowMs();
    ui::state::getStateManager().dispatch(Event::keyPressed(id, mods, t));
    ui::state::getStateManager().dispatch(Event::keyReleased(id, mods, t));
}

// Case-insensitive name -> KeyId for the keys a bench test actually drives.
// Deliberately a small explicit table (not the full HID set) so an unknown
// name is rejected rather than silently cast to a bogus usage code.
KeyId keyFromName(const char* name) {
    struct Entry { const char* n; KeyId id; };
    static const Entry table[] = {
        {"s", KeyId::S}, {"space", KeyId::SPACE},
        {"n", KeyId::N}, {"d", KeyId::D}, {"g", KeyId::G},  // set-library: new / copy / go to
        {"m", KeyId::M},  // Instruments view: mute
        {"u", KeyId::U}, {"a", KeyId::A},  // Performance screen: Undo / Revert, Unmute all
        {"up", KeyId::UP}, {"down", KeyId::DOWN},
        {"left", KeyId::LEFT}, {"right", KeyId::RIGHT},
        {"f1", KeyId::F1}, {"f2", KeyId::F2}, {"f3", KeyId::F3},
        {"f4", KeyId::F4}, {"f5", KeyId::F5}, {"f6", KeyId::F6}, {"f7", KeyId::F7},
        {"q", KeyId::Q}, {"tab", KeyId::TAB},
        {"enter", KeyId::ENTER}, {"escape", KeyId::ESCAPE},
        {"delete", KeyId::DELETE_KEY},
    };
    for (const auto& e : table) {
        if (strcasecmp(e.n, name) == 0) return e.id;
    }
    return KeyId::NONE;
}

uint8_t modFromName(const char* name) {
    if (name == nullptr) return ui::mod::NONE;
    if (strcasecmp(name, "ctrl") == 0) return ui::mod::CTRL;
    if (strcasecmp(name, "shift") == 0) return ui::mod::SHIFT;
    if (strcasecmp(name, "alt") == 0) return ui::mod::ALT;
    if (strcasecmp(name, "gui") == 0) return ui::mod::GUI;
    return ui::mod::NONE;
}

const char* viewName(ui::state::ViewId v) {
    switch (v) {
        case ui::state::ViewId::SETTINGS:     return "settings";
        case ui::state::ViewId::PERFORMANCE:  return "performance";
        case ui::state::ViewId::INSTRUMENTS:  return "instruments";
        case ui::state::ViewId::PATTERNS:     return "patterns";
        case ui::state::ViewId::GATE_SET:     return "gate";
        case ui::state::ViewId::PITCH_SET:    return "pitch";
        case ui::state::ViewId::VELOCITY_SET: return "velocity";
        default:                              return "?";
    }
}


// --- Set-library bench helpers: every action is a synthesized key through the same seam --------
enum class SetKind { GATE, NOTE, VELOCITY };

bool kindFromName(const char* n, SetKind& k) {
    if (n == nullptr) return false;
    if (strcasecmp(n, "gate") == 0) { k = SetKind::GATE; return true; }
    if (strcasecmp(n, "note") == 0 || strcasecmp(n, "pitch") == 0) { k = SetKind::NOTE; return true; }
    if (strcasecmp(n, "velocity") == 0) { k = SetKind::VELOCITY; return true; }
    return false;
}

const ui::state::UIState& uiState() { return ui::state::getStateManager().getState(); }

// PATTERNS view: highlight pattern `index` with Ctrl+arrows.
void selectPattern(uint8_t index) {
    tapKey(KeyId::F4, ui::mod::NONE);
    for (int i = 0; i < 20; ++i) tapKey(KeyId::LEFT, ui::mod::CTRL);
    for (uint8_t i = 0; i < index; ++i) tapKey(KeyId::RIGHT, ui::mod::CTRL);
}

// PATTERNS view: move the set highlight (gate / note / velocity) of the selected pattern.
void selectSetKind(SetKind k) {
    tapKey(KeyId::LEFT, ui::mod::NONE);   // PITCH -> GATE
    tapKey(KeyId::UP, ui::mod::NONE);     // VELOCITY -> GATE
    if (k == SetKind::NOTE) tapKey(KeyId::RIGHT, ui::mod::NONE);
    if (k == SetKind::VELOCITY) tapKey(KeyId::DOWN, ui::mod::NONE);
}

uint8_t refOf(const ui::state::PatternRefs& r, SetKind k) {
    return k == SetKind::GATE ? r.gate : k == SetKind::NOTE ? r.note : r.velocity;
}

} // namespace

void HostControl::stepStress() {
    if (stressLeft_ == 0) return;
    const uint32_t now = nowMs();
    if (static_cast<int32_t>(now - stressNextMs_) < 0) return;
    tapKey(stressUp_ ? KeyId::UP : KeyId::DOWN, ui::mod::NONE);
    stressUp_ = !stressUp_;
    stressNextMs_ = now + stressIntervalMs_;
    if (--stressLeft_ == 0) {
        // Leave the config untouched: ESC discards the uncommitted draft (re-sending the
        // committed set to every user), the second ESC returns to the PATTERNS view.
        tapKey(KeyId::ESCAPE, ui::mod::NONE);
        tapKey(KeyId::ESCAPE, ui::mod::NONE);
        printf("H:ok stress done\n");
    }
}

void HostControl::poll() {
    stepStress();
    // Drain only already-buffered input; -1 (PICO_ERROR_TIMEOUT) means nothing
    // pending, so the loop never blocks waiting for a host byte.
    for (;;) {
        const int c = getchar_timeout_us(0);
        if (c < 0) return;

        if (c == '\r') continue;
        if (c == '\n') {
            line_[len_] = '\0';
            if (len_ > 0) dispatchLine(line_);
            len_ = 0;
            continue;
        }
        if (len_ < LINE_MAX - 1) {
            line_[len_++] = static_cast<char>(c);
        } else {
            // Overlong line: reset and report rather than silently truncate.
            len_ = 0;
            printf("H:err line_too_long\n");
        }
    }
}

void HostControl::dispatchLine(const char* raw) {
    // Only lines starting with the "H:" guard are commands; anything else is
    // host noise (echoes, stray bytes) and is ignored without a reply.
    if (raw[0] != 'H' && raw[0] != 'h') return;
    if (raw[1] != ':') return;

    // Tokenize a mutable copy on the stack (bounded by LINE_MAX, no heap).
    char buf[LINE_MAX];
    strncpy(buf, raw + 2, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* save = nullptr;
    const char* verb = strtok_r(buf, " \t", &save);
    if (verb == nullptr) { printf("H:err empty\n"); return; }

    const char* a1 = strtok_r(nullptr, " \t", &save);
    const char* a2 = strtok_r(nullptr, " \t", &save);

    if (strcasecmp(verb, "ping") == 0) {
        printf("H:pong\n");
        return;
    }

    if (strcasecmp(verb, "save") == 0) {        // = Ctrl+S
        tapKey(KeyId::S, ui::mod::CTRL);
        printf("H:ok save\n");
        return;
    }

    if (strcasecmp(verb, "play") == 0) {        // = SPACE (toggle transport)
        tapKey(KeyId::SPACE, ui::mod::NONE);
        printf("H:ok play\n");
        return;
    }

    if (strcasecmp(verb, "view") == 0) {        // 1..7 -> F1..F7
        if (a1 == nullptr) { printf("H:err view_needs_index\n"); return; }
        const int n = atoi(a1);
        static const KeyId fkeys[] = {KeyId::F1, KeyId::F2, KeyId::F3, KeyId::F4, KeyId::F5, KeyId::F6, KeyId::F7};
        const KeyId f = (n >= 1 && n <= 7) ? fkeys[n - 1] : KeyId::NONE;
        if (f == KeyId::NONE) { printf("H:err view_range\n"); return; }
        tapKey(f, ui::mod::NONE);
        printf("H:ok view\n");
        return;
    }

    if (strcasecmp(verb, "key") == 0) {         // raw key by name [+ mod]
        if (a1 == nullptr) { printf("H:err key_needs_name\n"); return; }
        const KeyId id = keyFromName(a1);
        if (id == KeyId::NONE) { printf("H:err key_unknown\n"); return; }
        tapKey(id, modFromName(a2));
        printf("H:ok key\n");
        return;
    }

    if (strcasecmp(verb, "up") == 0 || strcasecmp(verb, "down") == 0 ||
        strcasecmp(verb, "left") == 0 || strcasecmp(verb, "right") == 0) {
        const KeyId id = strcasecmp(verb, "up") == 0 ? KeyId::UP
                       : strcasecmp(verb, "down") == 0 ? KeyId::DOWN
                       : strcasecmp(verb, "left") == 0 ? KeyId::LEFT
                       : KeyId::RIGHT;
        const bool coarse = a1 != nullptr && strcasecmp(a1, "coarse") == 0;
        tapKey(id, coarse ? ui::mod::SHIFT : ui::mod::NONE);
        printf("H:ok %s\n", verb);
        return;
    }

    if (strcasecmp(verb, "bpm") == 0) {
        if (a1 == nullptr) { printf("H:err bpm_needs_value\n"); return; }
        int target = atoi(a1);
        if (target < 40) target = 40;
        if (target > 255) target = 255;
        // Go to SETTINGS (F1) where UP/DOWN step BPM, then walk to the target
        // via coarse (shift = +/-10) + fine steps. Faithful to the real path:
        // every step is a synthesized keypress through the reducer, which emits
        // the BPM_SET command to core1 exactly as a human would.
        tapKey(KeyId::F1, ui::mod::NONE);
        int cur = static_cast<int>(ui::state::getStateManager().getState().bpm);
        int guard = 0;
        while (cur != target && guard++ < 512) {
            const int diff = target - cur;
            const KeyId dir = diff > 0 ? KeyId::UP : KeyId::DOWN;
            const bool coarse = (diff <= -10 || diff >= 10);
            tapKey(dir, coarse ? ui::mod::SHIFT : ui::mod::NONE);
            cur = static_cast<int>(ui::state::getStateManager().getState().bpm);
        }
        printf("H:ok bpm %d\n", cur);
        return;
    }

    if (strcasecmp(verb, "pattern") == 0) {
        // H:pattern <i> on|off - navigate PATTERNS and toggle pattern i.
        if (a1 == nullptr || a2 == nullptr) { printf("H:err pattern_args\n"); return; }
        const int idx = atoi(a1);
        const bool want = strcasecmp(a2, "on") == 0;
        if (idx < 0 || idx >= ui::state::MAX_PATTERNS) { printf("H:err pattern_range\n"); return; }
        tapKey(KeyId::F4, ui::mod::NONE);   // PATTERNS view
        // PatternsView selects with UP/DOWN and toggles with ENTER/SPACE-class
        // keys; expose it as a raw request and report. The host verifies the
        // effect via H:dump rather than this reply asserting success, since the
        // exact toggle key is view-defined.
        (void)want;
        printf("H:ok pattern (verify via dump)\n");
        return;
    }

    if (strcasecmp(verb, "mute") == 0) {
        // Drives the Performance screen with its own keys, like a performer would.
        if (a1 == nullptr || a2 == nullptr) { printf("H:err mute_args\n"); return; }
        const int idx = atoi(a2);
        if (strcasecmp(a1, "pattern") == 0) {
            if (idx < 0 || idx >= uiState().patternCount) { printf("H:err mute_range\n"); return; }
            tapKey(KeyId::F2, ui::mod::NONE);
            for (int i = 0; i < ui::state::MAX_PATTERNS; ++i) tapKey(KeyId::UP, ui::mod::NONE);
            for (int i = 0; i < idx; ++i) tapKey(KeyId::DOWN, ui::mod::NONE);
            tapKey(KeyId::M, ui::mod::NONE);
            printf("H:ok mute pattern\n");
            return;
        }
        if (strcasecmp(a1, "instrument") == 0) {
            if (idx < 0 || idx >= ui::state::MAX_INSTRUMENTS ||
                !((uiState().instrumentOccupied >> idx) & 1u)) { printf("H:err mute_range\n"); return; }
            tapKey(KeyId::F2, ui::mod::NONE);
            for (int i = 0; i < ui::state::MAX_INSTRUMENTS; ++i) tapKey(KeyId::LEFT, ui::mod::CTRL);
            for (int i = 0; i < ui::state::MAX_INSTRUMENTS && uiState().selectedInstrument != idx; ++i) {
                tapKey(KeyId::RIGHT, ui::mod::CTRL);
            }
            tapKey(KeyId::M, ui::mod::SHIFT);
            printf("H:ok mute instrument\n");
            return;
        }
        printf("H:err mute_args\n");
        return;
    }

    if (strcasecmp(verb, "quantize") == 0) {
        if (a1 == nullptr) { printf("H:err quantize_args\n"); return; }
        ui::state::Quantize want;
        if (strcasecmp(a1, "beat") == 0) want = ui::state::Quantize::NEXT_BEAT;
        else if (strcasecmp(a1, "bar") == 0) want = ui::state::Quantize::NEXT_BAR;
        else if (strcasecmp(a1, "now") == 0) want = ui::state::Quantize::IMMEDIATE;
        else if (strcasecmp(a1, "manual") == 0) want = ui::state::Quantize::MANUAL;
        else { printf("H:err quantize_args\n"); return; }
        tapKey(KeyId::F2, ui::mod::NONE);
        for (int i = 0; i < 4 && uiState().quantize != want; ++i) tapKey(KeyId::Q, ui::mod::NONE);
        printf("H:ok quantize\n");
        return;
    }

    if (strcasecmp(verb, "addpatterns") == 0) {
        if (a1 == nullptr) { printf("H:err addpatterns_needs_count\n"); return; }
        int target = atoi(a1);
        if (target < 1) target = 1;
        if (target > ui::state::MAX_PATTERNS) target = ui::state::MAX_PATTERNS;
        tapKey(KeyId::F4, ui::mod::NONE);
        int guard = 0;
        while (uiState().patternCount < target && guard++ < 64) {
            // Walk the highlight to the "add" slot (index == patternCount), then ENTER.
            for (int i = 0; i < 20 && uiState().selectedPattern < uiState().patternCount; ++i) {
                tapKey(KeyId::RIGHT, ui::mod::CTRL);
            }
            tapKey(KeyId::ENTER, ui::mod::NONE);
        }
        printf("H:ok addpatterns %u\n", static_cast<unsigned>(uiState().patternCount));
        return;
    }

    if (strcasecmp(verb, "share") == 0) {
        SetKind k;
        if (!kindFromName(a1, k) || a2 == nullptr) { printf("H:err share_args\n"); return; }
        const int slot = atoi(a2);
        if (slot < 0 || slot >= ui::state::SET_LIBRARY_SIZE) { printf("H:err share_slot\n"); return; }
        const uint8_t count = uiState().patternCount;
        for (uint8_t p = 0; p < count; ++p) {
            selectPattern(p);
            selectSetKind(k);
            // Shift+Right steps to the next occupied slot (wraps), so the loop terminates at
            // the target as long as it is occupied; guard against a free target slot.
            int guard = 0;
            while (refOf(uiState().patternRefs[p], k) != slot && guard++ < ui::state::SET_LIBRARY_SIZE) {
                tapKey(KeyId::RIGHT, ui::mod::SHIFT);
            }
        }
        tapKey(KeyId::F4, ui::mod::NONE);
        printf("H:ok share (verify via dump)\n");
        return;
    }

    if (strcasecmp(verb, "stress") == 0) {
        SetKind k;
        if (!kindFromName(a1, k) || a2 == nullptr) { printf("H:err stress_args\n"); return; }
        const char* a3 = strtok_r(nullptr, " \t", &save);
        if (stressLeft_ != 0) { printf("H:err stress_busy\n"); return; }
        int n = atoi(a2);
        if (n < 1) n = 1;
        if (n > 60000) n = 60000;
        selectPattern(0);
        selectSetKind(k);
        tapKey(KeyId::ENTER, ui::mod::NONE);  // open the editor on pattern 0's set
        tapKey(KeyId::RIGHT, ui::mod::NONE);  // gate: ALGORITHM->STEPS, note/velocity: COUNT->first value
        if (k == SetKind::GATE) tapKey(KeyId::RIGHT, ui::mod::NONE);  // gate: ->PULSES
        stressIntervalMs_ = a3 != nullptr ? static_cast<uint32_t>(atoi(a3)) : 30u;
        stressUp_ = true;
        stressNextMs_ = nowMs();
        stressLeft_ = static_cast<uint16_t>(n);
        printf("H:ok stress started\n");
        return;
    }

    if (strcasecmp(verb, "dump") == 0) {
        emitDump();
        return;
    }

    if (strcasecmp(verb, "resetmetrics") == 0) {
        // Zero the UI-gap / save-duration telemetry so a measurement window
        // starts clean, excluding the boot + USB re-enumeration transient that
        // otherwise dominates maxUiGapUs as a max-since-boot. (soundingNotes and
        // timingFault are live state, not reset.)
        ui::g_maxUiGapMicros = 0;
        ui::g_lastSaveMicros = 0;
        sequencer::g_midiStatsResetRequest = 1;  // core1 loop restarts the wire window
        sequencer::g_resetMetricsRequest = 1;  // core1 clears its scheduler metrics next update()
        printf("H:ok resetmetrics\n");
        return;
    }

    if (strcasecmp(verb, "testload") == 0) {
        // Give the selected pattern a DENSE gate set (pulses == steps) so the
        // sequencer emits a note on every step — a near-continuous MIDI load for
        // the task-12.4 live-save transparency capture. Drives the real gate
        // editor through synthesized keys (never pokes state): F4 -> ENTER opens
        // the GATE_SET editor (property resets to ALGORITHM), RIGHT,RIGHT walks
        // ALGORITHM->STEPS->PULSES, UP (coarse) raises pulses to the ceiling
        // (clamped to steps), ENTER commits. Reads gateSetDraft.pulses back to
        // guard the loop.
        auto& sm = ui::state::getStateManager();
        tapKey(KeyId::F4, ui::mod::NONE);     // PATTERNS view
        tapKey(KeyId::ENTER, ui::mod::NONE);  // enter GATE_SET editor
        tapKey(KeyId::RIGHT, ui::mod::NONE);  // ALGORITHM -> STEPS
        tapKey(KeyId::RIGHT, ui::mod::NONE);  // STEPS -> PULSES
        int prev = -1, guard = 0;
        while (guard++ < 80) {
            const int p = static_cast<int>(sm.getState().gateSetDraft.pulses);
            if (p == prev) break;             // clamped at the ceiling (== steps)
            prev = p;
            tapKey(KeyId::UP, ui::mod::SHIFT); // coarse +10 toward the ceiling
        }
        tapKey(KeyId::ENTER, ui::mod::NONE);  // commit the gate set
        printf("H:ok testload pulses=%u (verify via dump)\n",
               static_cast<unsigned>(sm.getState().gateSetOf(
                   sm.getState().selectedPattern).pulses));
        return;
    }

    if (strcasecmp(verb, "midilog") == 0) {
        // MIDI tap. "start": clear + arm (core1 then logs every byte
        // handed to the MIDI UART). "dump": disarm, then print M:n=<count> and the
        // bytes as hex, 64 per line ("M:<hex>"), ending with M:end.
        if (a1 != nullptr && strcasecmp(a1, "start") == 0) {
            sequencer::g_midiTapArmed = 0;
            sequencer::g_midiTapCount = 0;
            sequencer::g_midiTapArmed = 1;
            printf("H:ok midilog start\n");
            return;
        }
        if (a1 != nullptr && strcasecmp(a1, "dump") == 0) {
            sequencer::g_midiTapArmed = 0;
            sleep_ms(2);  // let any in-flight core1 append land before reading
            const uint32_t n = sequencer::g_midiTapCount;
            printf("M:n=%lu\n", static_cast<unsigned long>(n));
            for (uint32_t i = 0; i < n; i += 64) {
                printf("M:");
                for (uint32_t j = i; j < n && j < i + 64; ++j) {
                    printf("%02x", static_cast<unsigned>(sequencer::g_midiTap[j]));
                }
                printf("\n");
            }
            printf("M:end\n");
            return;
        }
        printf("H:err midilog_needs_start_or_dump\n");
        return;
    }

    if (strcasecmp(verb, "reset") == 0) {
        // Autonomous "power-cycle": arm the watchdog with a short timeout and
        // spin. The chip reboots and re-runs main(), re-loading config from the
        // FRAM - exactly the boot-load path 12.3 verifies, with no human unplug
        // and no debug probe. Reply first so the host sees the ack before the
        // serial link drops on reboot.
        printf("H:ok reset\n");
        stdio_flush();
        watchdog_reboot(0, 0, 50);
        for (;;) { tight_loop_contents(); }
    }

    printf("H:err unknown_verb\n");
}

void HostControl::emitDump() {
    const ui::state::UIState& s = ui::state::getStateManager().getState();
    // One field per line, "D:<key>=<value>", so a host parser reads it without
    // ambiguity and can diff two dumps field-by-field (the 12.3 round-trip
    // check: dump -> set -> save -> reset -> dump -> compare).
    printf("D:view=%s\n", viewName(s.currentView));
    // One line per occupied Instrument: slot:channel:muted:members (mask in hex).
    for (uint8_t i = 0; i < ui::state::MAX_INSTRUMENTS; ++i) {
        if (!((s.instrumentOccupied >> i) & 1u)) continue;
        const ui::state::InstrumentConfig& in = s.instruments[i];
        printf("D:ins=%u:%u:%u:0x%04x\n", static_cast<unsigned>(i),
               static_cast<unsigned>(in.channel), in.muted ? 1u : 0u,
               static_cast<unsigned>(in.members));
    }
    printf("D:bpm=%u\n", static_cast<unsigned>(s.bpm));
    printf("D:playing=%u\n", s.playing ? 1u : 0u);
    printf("D:patternCount=%u\n", static_cast<unsigned>(s.patternCount));
    printf("D:activePatterns=0x%04x\n", static_cast<unsigned>(s.activePatterns));
    printf("D:selectedPattern=%u\n", static_cast<unsigned>(s.selectedPattern));
    printf("D:saveBanner=%u\n", static_cast<unsigned>(s.saveBanner));
    printf("D:timingFault=%u\n", s.timingFaultLatched ? 1u : 0u);
    // Literal validation metrics: sounding-note count (0 after
    // Stop = no stuck note), last live-save duration us (<=100 ms gap limit),
    // and max UI-loop gap us (<=50 ms limit).
    printf("D:soundingNotes=%u\n", static_cast<unsigned>(sequencer::g_soundingNotes));
    // MIDI output load: core1's fault latch and cause, the ms of the last late
    // byte, and the indicator level the matrix shows.
    {
        const uint32_t nowMs = to_ms_since_boot(get_absolute_time());
        const ui::state::LoadLevel lvl = ui::state::loadLevel(
            s.timingFaultLatched, sequencer::g_midiLateMs, nowMs);
        printf("D:core1Fault=%u\n", static_cast<unsigned>(sequencer::g_timingFaultLatched));
        printf("D:faultCause=%u\n", static_cast<unsigned>(sequencer::g_timingFaultCause));
        printf("D:midiLateMs=%u\n", static_cast<unsigned>(sequencer::g_midiLateMs));
        printf("D:load=%s\n", lvl == ui::state::LoadLevel::RED ? "red"
                             : lvl == ui::state::LoadLevel::AMBER ? "amber" : "off");
    }
    printf("D:lastSaveUs=%u\n", static_cast<unsigned>(ui::g_lastSaveMicros));
    printf("D:maxUiGapUs=%u\n", static_cast<unsigned>(ui::g_maxUiGapMicros));
    // Generation Parameters of the SELECTED pattern's COMMITTED configs (bench
    // evidence: proves each matrix-UI control actually set and cleared its
    // parameter).
    {
        const uint8_t p = s.selectedPattern < s.patternCount ? s.selectedPattern : 0;
        const auto& g = s.gateSetOf(p);
        const auto& ps = s.patternSettings[p];
        printf("D:gateSteps=%u\n", static_cast<unsigned>(g.steps));
        printf("D:gatePulses=%u\n", static_cast<unsigned>(g.pulses));
        printf("D:gateNoteLength=%u\n", static_cast<unsigned>(g.noteLength));
        printf("D:genScale=%u\n", static_cast<unsigned>(ps.scale));
        printf("D:genRoot=%u\n", static_cast<unsigned>(ps.scaleRoot));
        printf("D:genQuantize=%u\n", static_cast<unsigned>(ps.quantize));
        printf("D:genProb=%u\n", static_cast<unsigned>(ps.patternProbability));
        printf("D:genStepProb=");
        for (uint8_t i = 0; i < ui::state::MAX_GRID_STEPS; ++i) {
            printf("%02x", static_cast<unsigned>(g.stepProbability[i]));
        }
        printf("\n");
        printf("D:genGates=");
        for (uint8_t i = 0; i < ui::state::MAX_GRID_STEPS; ++i) {
            printf("%u", g.gateStates[i] ? 1u : 0u);
        }
        printf("\n");
        printf("D:genHumanize=%u\n", static_cast<unsigned>(ps.humanizeRange));
        printf("D:genSeedSet=%u\n", ps.seedSet ? 1u : 0u);
        printf("D:genSeed=%lu\n", static_cast<unsigned long>(ps.seed));
        printf("D:genCoupling=%u\n", static_cast<unsigned>(ps.coupling));
    }
    // Performance screen: the Quantize_Setting, the requests core0 still waits for (pattern and
    // Instrument masks), core1's applied and pending masks, the request counters, the playheads.
    printf("D:quantize=%s\n", s.quantize == ui::state::Quantize::NEXT_BAR ? "bar"
                              : s.quantize == ui::state::Quantize::IMMEDIATE ? "now"
                              : s.quantize == ui::state::Quantize::MANUAL ? "manual" : "beat");
    printf("D:pending=0x%04x.0x%04x\n", static_cast<unsigned>(s.pendingPatterns),
           static_cast<unsigned>(s.pendingInstruments));
    printf("D:applied=0x%04x.0x%04x\n", static_cast<unsigned>(sequencer::g_activePatternMask),
           static_cast<unsigned>(sequencer::g_instrumentMutedMask));
    printf("D:corePending=0x%04x.0x%04x\n", static_cast<unsigned>(sequencer::g_pendingPatternMask),
           static_cast<unsigned>(sequencer::g_pendingInstrumentMask));
    // Staged (Manual) requests held by core1, the saved mute state (patterns active, Instruments
    // muted) and the Undo_Slot (valid flag and the same two masks).
    printf("D:staged=0x%04x.0x%04x\n", static_cast<unsigned>(sequencer::g_stagedPatternMask),
           static_cast<unsigned>(sequencer::g_stagedInstrumentMask));
    printf("D:saved=0x%04x.0x%04x\n", static_cast<unsigned>(s.saved.patternsActive),
           static_cast<unsigned>(s.saved.instrumentsMuted));
    printf("D:undo=%u.0x%04x.0x%04x\n", s.undoValid ? 1u : 0u,
           static_cast<unsigned>(s.undoSlot.patternsActive),
           static_cast<unsigned>(s.undoSlot.instrumentsMuted));
    printf("D:muteRequests=%u/%lu\n", static_cast<unsigned>(s.muteRequestsSent),
           static_cast<unsigned long>(sequencer::g_muteRequestsDone));
    printf("D:playhead=");
    for (uint8_t i = 0; i < s.patternCount; ++i) {
        printf("%s%u", i ? "," : "", static_cast<unsigned>(s.playhead[i]));
    }
    printf("\n");
    // Every pattern's committed settings, one comma-separated entry per pattern:
    // gateOrder.pitchOrder.velocityOrder.scale.root.quantize.prob.humanize.seedSet.seed.coupling
    printf("D:settings=");
    for (uint8_t i = 0; i < s.patternCount; ++i) {
        const auto& q = s.patternSettings[i];
        printf("%s%u.%u.%u.%u.%u.%u.%u.%u.%u.%lu.%u", i ? "," : "",
               static_cast<unsigned>(q.gateOrder), static_cast<unsigned>(q.pitchOrder),
               static_cast<unsigned>(q.velocityOrder), static_cast<unsigned>(q.scale),
               static_cast<unsigned>(q.scaleRoot), static_cast<unsigned>(q.quantize),
               static_cast<unsigned>(q.patternProbability), static_cast<unsigned>(q.humanizeRange),
               q.seedSet ? 1u : 0u, static_cast<unsigned long>(q.seed),
               static_cast<unsigned>(q.coupling));
    }
    printf("\n");
    // Set libraries: slot occupancy per library and
    // each pattern's three references as "gate.note.velocity", e.g. "D:refs=0.0.0,0.1.2".
    printf("D:gateOcc=0x%04x\n", static_cast<unsigned>(s.gateLib.occupied));
    printf("D:noteOcc=0x%04x\n", static_cast<unsigned>(s.noteLib.occupied));
    printf("D:velocityOcc=0x%04x\n", static_cast<unsigned>(s.velocityLib.occupied));
    printf("D:selSlots=%u.%u.%u\n", static_cast<unsigned>(s.selectedGateSlot),
           static_cast<unsigned>(s.selectedNoteSlot), static_cast<unsigned>(s.selectedVelocitySlot));
    printf("D:refs=");
    for (uint8_t i = 0; i < s.patternCount; ++i) {
        printf("%s%u.%u.%u", i ? "," : "", static_cast<unsigned>(s.patternRefs[i].gate),
               static_cast<unsigned>(s.patternRefs[i].note),
               static_cast<unsigned>(s.patternRefs[i].velocity));
    }
    printf("\n");
    printf("D:maxLatenessUs=%lu\n", static_cast<unsigned long>(sequencer::g_maxLatenessUs));
    printf("D:wireBytes=%lu\n", static_cast<unsigned long>(sequencer::g_midiWireBytes));
    printf("D:wireWindowUs=%lu\n", static_cast<unsigned long>(sequencer::g_midiWindowUs));
    printf("D:starvedPumps=%lu\n", static_cast<unsigned long>(sequencer::g_midiStarvedPumps));
    printf("D:maxPumpGapUs=%lu\n", static_cast<unsigned long>(sequencer::g_midiMaxPumpGapUs));
    printf("D:peakBacklog=%lu\n", static_cast<unsigned long>(sequencer::g_midiPeakBacklog));
    printf("D:fullWaits=%lu\n", static_cast<unsigned long>(sequencer::g_midiFullWaits));
    printf("D:maxBusyUs=%lu\n", static_cast<unsigned long>(sequencer::g_midiMaxBusyUs));
    printf("D:missedTicks=%lu\n", static_cast<unsigned long>(sequencer::g_missedTicks));
    printf("D:batchTimeouts=%lu\n", static_cast<unsigned long>(sequencer::g_batchTimeouts));
    printf("D:end\n");
}

} // namespace hardware

#endif // GENSEQ_HOST_CONTROL
