# Bench test harnesses

Host-side scripts that drive the firmware on real hardware over the serial
**host-control channel** (see `src/ui/hardware/HostControl.*`, built with
`-DGENSEQ_HOST_CONTROL=ON`). The channel synthesizes the same input events a
keyboard would and self-resets via the watchdog, so these run with no keypress
and no human power-cycle.

## `roundtrip_12_3.py` — boot-load round-trip (FRAM)

Proves the external-FRAM persistence path end-to-end: set a distinctive config,
commit it (the real Ctrl+S / A/B transactional commit), self-reboot, and confirm
the boot load restores it from FRAM.

```
H:bpm N -> H:dump -> H:save -> H:reset -> (reconnect) -> H:dump -> assert survived
```

Verifies `bpm`, `patternCount` and `activePatterns` all survive save + reboot
(`view` correctly resets — it is transient, not persisted).

### Run

```bash
# 1. Build + flash a host-control firmware (over the picoprobe/SWD):
cmake -B build-hostctl -DGENSEQ_HOST_CONTROL=ON
cmake --build build-hostctl --target genseq
openocd -f interface/cmsis-dap.cfg -c "adapter speed 5000" -f target/rp2040.cfg \
        -c "program build-hostctl/genseq.elf verify reset exit"
# 2. One clean power-cycle (the SWD program+reset multidrop quirk); thereafter
#    H:reset makes every run hands-off.
# 3. Run the round-trip (pyserial required):
python3 test/bench/roundtrip_12_3.py /dev/ttyACM0 177
```

`/dev/ttyACM0` is the picoprobe's UART bridge to the target's UART0 (GP0/GP1),
which carries genseq's stdio. Expect `PASS` and exit 0. Re-run with any BPM in
[40,255]; distinct successive values confirm the A/B slot alternation.

## `soak_12_3_12_4.py` — soak gates

Runs the remaining Milestone-2 hardware gates hands-off and reports pass/fail:

- **A — BPM sweep transparency** (12.3): at 40/120/255 BPM, the max inter-tick
  interval while saves fire equals the quiet baseline equals the nominal period
  (no stall at any tempo). Free-run tick sampling (window under the BS05U
  trigger-timeout ceiling) so slow tempos still measure.
- **B — edit storm** (12.3): 200 synthesized edit keys + saves; channel stays
  alive and `timingFault` never latches.
- **C — endurance / power-cycle soak** (12.4): N× `save` → watchdog `reset`; the
  persisted config must survive every cycle, zero faults.
- **D — long-run playback** (12.4): play for SECS; zero faults.

Needs a firmware built with trace pins + `GENSEQ_HOST_CONTROL` +
`GENSEQ_TRACE_TICK_WIDEN_US=200` (so the scope latches the ~5.5 µs tick pulse).

```bash
cmake -B build-12_4 -DGENSEQ_PERFORMANCE_TRACE_ENABLED=ON \
  -DGENSEQ_TRACE_TICK_PIN=2 -DGENSEQ_TRACE_MIDI_PIN=3 -DGENSEQ_TRACE_SAVE_PIN=5 \
  -DGENSEQ_TRACE_TICK_WIDEN_US=200 -DGENSEQ_HOST_CONTROL=ON
cmake --build build-12_4 --target genseq
# flash (hands-off reset via the chip watchdog — OpenOCD's own reset wedges this RP2040):
openocd -f interface/cmsis-dap.cfg -c "adapter speed 5000" -f target/rp2040.cfg \
        -c "init; halt; program build-12_4/genseq.elf verify; exit"
openocd -f interface/cmsis-dap.cfg -c "adapter speed 5000" -f target/rp2040.cfg \
        -c "init; halt; mww 0x40010008 0x0001ffff; mww 0x40058008 1; mww 0x40058000 0x80000000; exit"
python3 test/bench/soak_12_3_12_4.py /dev/ttyACM0 --cycles 20 --longrun 60
```

## `performance_mute.py` — Performance screen mute and unmute

Drives the Performance screen (F2) with its own keys over host control (`H:mute pattern N`,
`H:mute instrument N`, `H:quantize beat|bar|now`) and checks the result in `H:dump` and in the
`H:midilog` capture:

- **A — Boundary:** mute and unmute of pattern 1 at Next beat and Next bar, requested at a random
  moment. The change must apply within one period (plus the serial round-trip), and the first
  silent or first sounding onset in the capture must sit right after a beat or bar boundary
  (ticks counted from the MIDI Clock bytes).
- **B — Notes:** every capture has no Note On for a key that is on and no Note Off for a key that
  is off, and `soundingNotes` is 0 after Stop.
- **C — Stop:** a change pending at Stop is still pending after it and applies at the next Play,
  before the first note.
- **D — Save:** Ctrl+S with a change pending saves the applied state; after a reboot nothing is
  pending.
- **E — Timing:** random mute, unmute and quantize requests at 255 BPM for 60 s: no timing fault,
  no core1 fault, no missed tick.

```bash
cmake -B build-hostctl -DGENSEQ_HOST_CONTROL=ON
cmake --build build-hostctl --target genseq
# flash, reboot, then:
python3 test/bench/performance_mute.py /dev/ttyACM0 60
```

It expects three patterns, each on its own Instrument, and leaves every pattern and Instrument
unmuted at the end. Check D saves the board's setup (with everything unmuted).

Result on the bench board (2026-12-08, 140 BPM, three patterns on channels 1, 4 and 6): all
checks pass. Apply delay as seen over the serial line at most 0.90 s at Next beat (period
0.43 s) and 1.61 s at Next bar (period 1.71 s). Soak: 189 requests in 60 s at 255 BPM,
`maxUiGapUs` 9078, `maxLatenessUs` 67, 0 missed ticks, no fault.

## `performance_quick_ops.py` — Manual staging, Solo, Undo, Revert

Drives the Performance screen (F2) over host control with its own keys (`H:key q shift`,
`H:key s`, `H:key u`, ...) and checks `H:dump` (`D:applied`, `D:staged`, `D:saved`, `D:undo`) and
the `H:midilog` capture. It works on whatever setup the board holds (at least three patterns;
Instruments and channels are read from the dump) and leaves everything unmuted:

- **F — Manual:** a mute staged under Manual changes nothing for several bars, the channel keeps
  sounding, and Shift+Q applies it; a staged unmute stays silent until Shift+Q.
- **G — Keys:** S, Shift+S, A, U (undo and redo) and Shift+U on the applied masks.
- **H — Stop:** a staged change survives Stop and Play and applies only on Shift+Q.
- **I — Audio:** after a Solo only the soloed pattern's channel sounds, the capture is balanced
  and nothing sounds after Stop.
- **J — Save:** after Ctrl+S and a reboot `D:saved` equals what was audible, and Shift+U
  returns to it.
- **K — Timing:** 60 s of random mutes, solos, undos, reverts, releases and quantize changes at
  255 BPM: no timing fault, no core1 fault, no missed tick.

```bash
python3 test/bench/performance_quick_ops.py /dev/ttyACM0 60
```

Check J saves the board's setup (with everything unmuted at the end).

Result on the bench board (2026-12-10, 140 BPM, five patterns on five Instruments): all checks
pass. Soak: 204 requests in 60 s at 255 BPM, `maxUiGapUs` 12893, `maxLatenessUs` 219, 0 missed
ticks, no fault.
