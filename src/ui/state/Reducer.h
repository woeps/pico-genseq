#pragma once

#include "UIState.h"
#include "../Event.h"
#include "../views/IView.h"

namespace ui::state {

// Delegates to the active view's handleEvent method
void reduce(UIState& state, const events::Event& event, ui::IView* activeView);

// State-setter functions: mutate state and send the corresponding command
void setBpm(UIState& state, int bpm);
void setPlaying(UIState& state, bool playing);
void setCurrentView(UIState& state, ViewId viewId);
void beginGateSetEdit(UIState& state);
void moveGateSetProperty(UIState& state, int direction);
void adjustGateSetValue(UIState& state, int delta, bool coarse = false);
void toggleGateStep(UIState& state);
void commitGateSetEdit(UIState& state);
void undoGateSetEdit(UIState& state);
void syncGateSet(const UIState& state, uint8_t index);
void beginPitchSetEdit(UIState& state);
void movePitchSetField(UIState& state, int direction);
void adjustPitchSetValue(UIState& state, int delta, bool coarse = false);
void commitPitchSetEdit(UIState& state);
void undoPitchSetEdit(UIState& state);
void syncPitchSet(const UIState& state, uint8_t index);
void beginVelocitySetEdit(UIState& state);
void moveVelocitySetField(UIState& state, int direction);
void adjustVelocitySetValue(UIState& state, int delta, bool coarse = false);
void commitVelocitySetEdit(UIState& state);
void undoVelocitySetEdit(UIState& state);
void syncVelocitySet(const UIState& state, uint8_t index);
void setSelectedPattern(UIState& state, uint8_t index);
void setSelectedPatternSet(UIState& state, PatternSet patternSet);
void addPattern(UIState& state);
void removePattern(UIState& state, uint8_t index);
void togglePatternActive(UIState& state, uint8_t index);

// --- Pattern settings page ---------------------------
// Switch the Patterns view between its grid page and its settings page. Opening the settings page
// copies the selected Pattern's committed settings into the draft; closing it discards a pending
// draft. No-op on the "new pattern" slot.
void togglePatternPage(UIState& state);
void movePatternSettingField(UIState& state, int direction);
// Edit the selected field of the draft by one step (`coarse`: ten, or sixteen for the seed). The
// draft is sent to core1 at once, built from the draft.
void adjustPatternSetting(UIState& state, int delta, bool coarse = false);
// The draft becomes the Pattern's settings (what Ctrl+S saves).
void commitPatternSettings(UIState& state);
// Discard a pending draft and send the committed settings to core1 again.
void undoPatternSettings(UIState& state);

// Seed core1 from a restored UIState by replaying the existing sync-command
// path. Grows core1's pattern vector with
// PATTERN_ADD to match state.patternCount (pattern 0 already exists by
// default), syncs every pattern's gate/pitch/velocity sets, applies the active
// mask via PATTERN_ACTIVATE / PATTERN_DEACTIVATE, and sets the BPM. Pulls the
// SDK (commands::) so it is firmware-only, not host-compilable.
// --- Set libraries -------------
// Point the three set views at the sets the selected pattern references. Call when
// entering a set view from the PatternsView, before the matching begin*Edit.
void selectSlotsOfSelectedPattern(UIState& state);
// Switch a set view to `slot` of its library: an uncommitted draft is discarded (and the
// committed set re-sent to its users), then the slot's draft is begun. No-op on a free slot.
void selectSetSlot(UIState& state, SetType type, uint8_t slot);
// Open the set view of `type` for the selected pattern (F4-F6 and Enter in the Patterns view): leaves
// the current view (an uncommitted draft there is dropped), points the set views at the sets the
// pattern references and begins the edit. No-op without a selected pattern or when that set view
// is already open. `fromPattern` (Enter in the Patterns view) records the selected pattern as
// state.setContextPattern; F4 to F6 leave it cleared.
void openSetView(UIState& state, SetType type, bool fromPattern = false);
// Step the selected slot to the previous/next occupied slot (wraps).
void stepSetSlot(UIState& state, SetType type, int direction);
// Library actions for the set views. A refused action leaves the libraries untouched and
// sets state.setNotice (LIBRARY_FULL / IN_USE / LAST_SET).
void createSetInView(UIState& state, SetType type);
void copySetInView(UIState& state, SetType type);
void deleteSetInView(UIState& state, SetType type);
// Change which set a pattern references. Rejects a free/out-of-range slot (reference kept).
// Sends the new set and the pattern's gen-params to core1 as one batch.
void assignSetRef(UIState& state, uint8_t pattern, SetType type, uint8_t slot);
// Step a pattern's reference to the previous/next occupied slot of the library (wraps).
void stepSetRef(UIState& state, uint8_t pattern, SetType type, int direction);

// --- Go to pattern -------------------------------------------
// From a set view: jump to a pattern that references the selected set. 0 users -> notice
// UNUSED; 1 user -> jump straight there; several -> open the picker (state.gotoPicker).
// reduce() routes Ctrl+G here while a set view is active, and while the picker is open
// consumes every key except the global ones (see gotoPickerHandleKey).
void openGotoPattern(UIState& state, SetType type);
// Move the picker cursor to the previous/next candidate pattern (ascending, wraps).
void gotoPickerMove(UIState& state, int direction);
// Select the highlighted pattern and switch to the PatternsView; an uncommitted draft is
// discarded.
void gotoPickerConfirm(UIState& state);
// Close the picker; slot, draft and view are unchanged.
void gotoPickerCancel(UIState& state);

// --- Instruments ---------------------------------------
// Each action mutates the Instrument list through the pure helpers in Instruments.h and sends the
// affected slot to core1 as one INSTRUMENT_SET (members AND NOT muted). A refused
// action leaves the state unchanged and sets state.instrumentNotice.
void syncInstrument(const UIState& state, uint8_t slot);
void createInstrument(UIState& state);
void deleteInstrument(UIState& state, uint8_t slot);
void changeInstrumentChannel(UIState& state, uint8_t slot, int direction);
void toggleInstrumentMute(UIState& state, uint8_t slot);
void toggleInstrumentPattern(UIState& state, uint8_t slot, uint8_t pattern);  // assign / unassign

// --- Performance screen: quantized mute and unmute ---
// M on a pattern, Shift+M on an Instrument. The request goes to core1 with the Quantize_Setting;
// the applied state in `state` changes only when core1 reports it (mirrorMuteState). A toggle
// on a target that has a request pending asks for its applied state again, which cancels it.
void requestPatternMuteToggle(UIState& state, uint8_t pattern);
void requestInstrumentMuteToggle(UIState& state, uint8_t slot);
// Cancel the pending changes of the selected pattern and the selected Instrument.
void cancelPending(UIState& state);
// Next beat -> Next bar -> Immediate -> Manual -> Next beat; also raises the overlay.
void cycleQuantize(UIState& state);

// --- Performance screen: quick operations ---
// Each one builds a target mute state and asks core1 for every target that differs from the
// displayed state (the applied state with the pending requests applied), inside one batch frame
// so all flags resolve to one Boundary. Nothing is sent when the target already is the displayed
// state. They use the Quantize_Setting like a mute; under Manual they are staged.
// Undo (U): the state before the last Operation; a second Undo redoes it.
void undoMute(UIState& state);
// Revert (Shift+U): the mute flags of the last save or load.
void revertMutes(UIState& state);
// Solo (S, Shift+S): only the given pattern (Instrument) unmuted. A shortcut, not a mode.
void soloPattern(UIState& state, uint8_t pattern);
void soloInstrument(UIState& state, uint8_t slot);
// Unmute all (A).
void unmuteAll(UIState& state);
// Release every staged request (Shift+Q): they apply together on the next tick.
void releaseStaged(UIState& state);
// The common path: request `target`. Returns true when something was sent. With `remember` the
// displayed state before the request goes to the Undo_Slot.
bool applyMuteTarget(UIState& state, const MuteSnapshot& target, bool remember);

// What core1 publishes (see sequencer_telemetry.h), read in the order counter, pending, applied.
struct MuteTelemetry {
    uint32_t requestsDone = 0;
    uint32_t pendingPatternMask = 0;
    uint32_t pendingInstrumentMask = 0;
    uint32_t activePatternMask = 0;
    uint32_t instrumentMutedMask = 0;
    std::array<uint8_t, MAX_PATTERNS> step{};
};
// Fold the telemetry into the state: resolve acknowledged requests and copy the playhead.
// Returns true when anything visible changed; a moved playhead counts only when `reportPlayhead`
// is set (only the Performance screen draws it).
bool mirrorMuteState(UIState& state, const MuteTelemetry& telemetry, bool reportPlayhead = true);

// The per-step gates a gate set plays (its gateStates, or the Euclidean seed if never written).
GateSetConfig playedGateSet(const GateSetConfig& config);

void restoreSequencerFromState(const UIState& state);

} // namespace ui::state
