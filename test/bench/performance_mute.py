#!/usr/bin/env python3
"""Performance screen bench: quantized mute and unmute on hardware, hands-off over host control.

Needs a firmware built with -DGENSEQ_HOST_CONTROL=ON, three patterns each on its own Instrument
(the default test record of the bench board), and pyserial.

  python3 test/bench/performance_mute.py [/dev/ttyACM0] [soak_seconds]

Checks, each printed as PASS/FAIL:
  A  Boundary   mute and unmute at Next beat and Next bar: the change is pending right after the
                request, applies within one period, and the MIDI capture shows it on a beat / bar
                boundary (ticks counted from the MIDI Clock bytes)
  B  Notes      every capture is balanced: no stray Note Off, no hanging key after Stop
  C  Stop       a pending change survives Stop and applies at the start of the next Play, before
                the first note
  D  Save       a Ctrl+S with a pending change saves the applied state (nothing pending after
                the reboot)
  E  Timing     60 s (default) of random mute / unmute / quantize at 255 BPM: no timing fault,
                no core1 fault, UI gap and scheduler lateness reported
"""
import random
import re
import sys
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1].startswith("/dev") else "/dev/ttyACM0"
SOAK_S = float(sys.argv[-1]) if len(sys.argv) > 1 and re.fullmatch(r"[0-9.]+", sys.argv[-1]) else 60.0
BAUD = 115200
TICKS_PER_BEAT = 24
TICKS_PER_BAR = 96

ser = serial.Serial(PORT, BAUD, timeout=0.05)
results = []


def hc(line, quiet=0.15, limit=6.0):
    """Send one command, return the reply text (read until the line goes quiet)."""
    ser.reset_input_buffer()
    ser.write((line + "\n").encode())
    ser.flush()
    out = b""
    t0 = last = time.time()
    while time.time() - t0 < limit:
        d = ser.read(4096)
        if d:
            out += d
            last = time.time()
        elif time.time() - last > quiet and out:
            break
    return out.decode(errors="replace")


def dump():
    d = {}
    for ln in hc("H:dump", quiet=0.25).splitlines():
        if ln.startswith("D:") and "=" in ln:
            k, v = ln[2:].split("=", 1)
            d[k] = v
    return d


def masks(text):
    a, b = text.split(".")
    return int(a, 16), int(b, 16)


def reboot():
    global ser
    hc("H:reset", quiet=0.3, limit=1.0)
    ser.close()
    time.sleep(5)
    for _ in range(20):
        try:
            ser = serial.Serial(PORT, BAUD, timeout=0.05)
            break
        except serial.SerialException:
            time.sleep(0.5)
    assert "pong" in hc("H:ping"), "no pong after reboot"


def capture_dump():
    """Return the captured byte stream from H:midilog dump."""
    text = hc("H:midilog dump", quiet=0.4, limit=8.0)
    data = bytearray()
    for ln in text.splitlines():
        if ln.startswith("M:") and not ln.startswith(("M:n=", "M:end")):
            data += bytes.fromhex(ln[2:].strip())
    return bytes(data)


def parse(stream):
    """Walk the stream: tick counter from Clock bytes, events (tick, kind, channel, note)."""
    tick = -1
    events = []
    i = 0
    while i < len(stream):
        b = stream[i]
        if b == 0xF8:
            tick += 1
            i += 1
        elif b >= 0xF8:
            i += 1
        elif b & 0x80 and i + 2 < len(stream):
            kind = b & 0xF0
            ch = b & 0x0F
            note, vel = stream[i + 1], stream[i + 2]
            if kind == 0x90 and vel > 0:
                events.append((tick, "on", ch, note))
            elif kind in (0x80, 0x90):
                events.append((tick, "off", ch, note))
            i += 3
        else:
            i += 1
    return tick, events


def balanced(events):
    """No Note On for a key that is already on, no Note Off for a key that is off. (The capture
    ends while playing, so keys may still be held at its end.)"""
    held = set()
    for _, kind, ch, note in events:
        key = (ch, note)
        if kind == "on":
            if key in held:
                return False
            held.add(key)
        else:
            if key not in held:
                return False
            held.discard(key)
    return True


def record(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (" -- " + detail if detail else ""))


def ensure_all_active():
    d = dump()
    if d["playing"] == "1":
        hc("H:play")                      # stop, so requests apply at once
        d = dump()
    act, mut = masks(d["applied"])
    for p in range(int(d["patternCount"])):
        if not (act >> p) & 1:
            hc(f"H:mute pattern {p}")
    for slot in range(16):
        if (mut >> slot) & 1:
            hc(f"H:mute instrument {slot}")
    time.sleep(0.4)


def trial(policy, mute, offset_s):
    """One request at a random moment while playing. Returns (period_ok, aligned, balanced_ok, detail)."""
    period = TICKS_PER_BEAT if policy == "beat" else TICKS_PER_BAR
    hc(f"H:quantize {policy}")
    if not mute:
        hc("H:mute pattern 0")           # stopped: applies at once, pattern 0 is now muted
        time.sleep(0.3)
    hc("H:midilog start")
    hc("H:play")
    time.sleep(0.4 + offset_s)
    t0 = time.time()
    hc("H:mute pattern 0")
    pending_seen = False
    t1 = None
    for _ in range(300):
        d = dump()
        act, _ = masks(d["applied"])
        pend, _ = masks(d["corePending"])
        if pend & 1:
            pending_seen = True
        want_active = not mute
        if bool(act & 1) == want_active:
            t1 = time.time()
            break
    time.sleep(0.5)
    stream = capture_dump()
    hc("H:play")                          # stop
    sounding = dump()["soundingNotes"]
    last_tick, events = parse(stream)
    ch0 = 0
    ons = [e[0] for e in events if e[1] == "on" and e[2] == ch0]
    gaps = [b - a for a, b in zip(ons, ons[1:])]
    spacing = max(gaps) if gaps else period
    if mute:
        # last onset L: the change applies at the first boundary after L, no later than L + spacing
        lastOn = max(ons) if ons else 0
        aligned = any(lastOn < t <= lastOn + spacing for t in range(0, last_tick + 2, period))
    else:
        firstOn = min(e[0] for e in events if e[1] == "on" and e[2] == ch0 and e[0] > 0) if ons else 0
        aligned = any(firstOn - spacing < t <= firstOn for t in range(0, last_tick + 2, period))
    return pending_seen, t1 is not None and (t1 - t0), aligned, balanced(events) and sounding == "0", len(ons)


def check_boundaries():
    d = dump()
    bpm = int(d["bpm"])
    for policy in ("beat", "bar"):
        period_s = (TICKS_PER_BEAT if policy == "beat" else TICKS_PER_BAR) * 60.0 / (bpm * TICKS_PER_BEAT)
        worst = 0.0
        ok = True
        bal = True
        for mute in (True, False):
            for k in range(3):
                pending, elapsed, aligned, balanced_ok, n = trial(policy, mute, random.uniform(0, period_s))
                worst = max(worst, elapsed or 99)
                # Each dump takes ~0.25 s over the serial line, so the delay has that much slack, and
                # at Next beat the first dump often comes after the boundary: the pending state is
                # required only where the period is longer than a dump (Next bar). The capture's
                # alignment is the real check.
                trial_ok = (bool(pending) or period_s < 1.0) and bool(elapsed) and \
                    elapsed <= period_s + 0.7 and aligned
                if not trial_ok:
                    print(f"  trial {policy} mute={mute}: pending={pending} elapsed={elapsed} aligned={aligned}")
                ok &= trial_ok
                bal &= balanced_ok
                ensure_all_active()
        record(f"A boundary {policy}", ok, f"worst apply delay {worst:.2f}s, period {period_s:.2f}s")
        record(f"B notes balanced ({policy})", bal)


def check_stop_keeps_pending():
    hc("H:quantize bar")
    hc("H:midilog start")
    hc("H:play")
    time.sleep(0.5)
    hc("H:mute pattern 1")
    d = dump()
    stayed = masks(d["corePending"])[0] & 2
    hc("H:play")                          # Stop
    d = dump()
    kept = bool(masks(d["corePending"])[0] & 2) and bool(masks(d["applied"])[0] & 2)
    hc("H:midilog dump", quiet=0.2)       # disarm and discard
    hc("H:midilog start")
    hc("H:play")
    time.sleep(0.4)
    d = dump()
    applied_at_start = not (masks(d["applied"])[0] & 2) and masks(d["corePending"])[0] == 0
    time.sleep(0.8)
    stream = capture_dump()
    hc("H:play")
    _, events = parse(stream)
    silent = not any(e[1] == "on" and e[2] == 3 for e in events)   # pattern 1 is on channel 4 (index 3)
    record("C stop keeps pending, applies at Play", bool(stayed) and kept and applied_at_start and silent,
           f"pending before Stop {bool(stayed)}, kept {kept}, applied {applied_at_start}, silent {silent}")
    hc("H:mute pattern 1")                # stopped: applies at once, pattern 1 sounds again
    time.sleep(0.3)


def check_save_with_pending():
    hc("H:quantize bar")
    hc("H:play")
    time.sleep(0.3)
    hc("H:mute pattern 2")
    pend = masks(dump()["corePending"])[0] & 4
    hc("H:save")
    time.sleep(1.0)
    hc("H:play")
    reboot()
    d = dump()
    act, mut = masks(d["applied"])
    ok = bool(pend) and act == (1 << int(d["patternCount"])) - 1 and mut == 0 and d["pending"] == "0x0000.0x0000"
    record("D save keeps the applied state", ok, f"pending at save {bool(pend)}, applied after reboot {d['applied']}")


def soak(seconds):
    hc("H:bpm 255")
    hc("H:resetmetrics")
    hc("H:play")
    end = time.time() + seconds
    n = 0
    while time.time() < end:
        r = random.random()
        if r < 0.5:
            hc(f"H:mute pattern {random.randrange(3)}", quiet=0.05)
        elif r < 0.7:
            hc(f"H:mute instrument {random.randrange(3)}", quiet=0.05)
        else:
            hc(f"H:quantize {random.choice(['beat', 'bar', 'now'])}", quiet=0.05)
        n += 1
        time.sleep(random.uniform(0.05, 0.4))
    d = dump()
    hc("H:play")
    ensure_all_active()
    clean = d["timingFault"] == "0" and d["core1Fault"] == "0" and d["missedTicks"] == "0"
    record("E timing soak", clean,
           f"{n} requests in {seconds:.0f}s at 255 BPM: maxUiGapUs={d['maxUiGapUs']} "
           f"maxLatenessUs={d['maxLatenessUs']} missedTicks={d['missedTicks']} "
           f"timingFault={d['timingFault']} core1Fault={d['core1Fault']}")
    hc("H:bpm 140")


def main():
    assert "pong" in hc("H:ping"), "board does not answer"
    random.seed(7)
    hc("H:view 2")
    ensure_all_active()
    check_boundaries()
    check_stop_keeps_pending()
    check_save_with_pending()
    soak(SOAK_S)
    ensure_all_active()
    ok = all(results)
    print("ALL PASS" if ok else "SOME FAILED")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
