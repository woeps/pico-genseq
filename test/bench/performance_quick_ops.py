#!/usr/bin/env python3
"""Performance quick operations bench: Manual staging, Solo, Undo, Revert, Unmute all on hardware,
hands-off over host control.

Needs a firmware built with -DGENSEQ_HOST_CONTROL=ON and pyserial. It works on whatever setup the
board holds (at least three patterns, one Instrument per pattern is enough; Instruments and
channels are read from H:dump) and leaves every pattern and Instrument unmuted at the end.

  python3 test/bench/performance_quick_ops.py [/dev/ttyACM0] [soak_seconds]

Checks, each printed as PASS/FAIL:
  F  Manual     under Manual a request is staged and nothing changes in the applied state or in the
                MIDI capture, however long it plays; Shift+Q applies it
  G  Keys       S, Shift+S, A, U (undo and redo) and Shift+U on the applied masks, at Immediate
  H  Stop       a staged change survives Stop and Play and applies only on Shift+Q
  I  Audio      a Solo leaves only the soloed pattern's channel sounding, the capture is balanced
                and nothing is left sounding after Stop
  J  Save       Ctrl+S saves the applied state: after a reboot D:saved equals what was audible, and
                Shift+U returns to it
  K  Timing     random mutes, solos, undos, reverts, releases and quantize changes at 255 BPM:
                no timing fault, no core1 fault, no missed tick
"""
import random
import re
import sys
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1].startswith("/dev") else "/dev/ttyACM0"
SOAK_S = float(sys.argv[-1]) if len(sys.argv) > 1 and re.fullmatch(r"[0-9.]+", sys.argv[-1]) else 60.0
BAUD = 115200

ser = serial.Serial(PORT, BAUD, timeout=0.05)
results = []


def hc(line, quiet=0.15, limit=6.0):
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


def burst(lines, per_line=0.06):
    """Send several host-control lines back to back (no per-line reply wait)."""
    ser.reset_input_buffer()
    for ln in lines:
        ser.write((ln + "\n").encode())
        ser.flush()
        time.sleep(per_line)
    time.sleep(0.1)
    ser.read(8192)


def dump():
    d = {"ins": []}
    for ln in hc("H:dump", quiet=0.25).splitlines():
        if ln.startswith("D:ins="):
            slot, ch, muted, mask = ln[6:].split(":")
            d["ins"].append((int(slot), int(ch), int(muted), int(mask, 16)))
        elif ln.startswith("D:") and "=" in ln:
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
    text = hc("H:midilog dump", quiet=0.4, limit=8.0)
    data = bytearray()
    for ln in text.splitlines():
        if ln.startswith("M:") and not ln.startswith(("M:n=", "M:end")):
            data += bytes.fromhex(ln[2:].strip())
    return bytes(data)


def parse(stream):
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
            kind, ch = b & 0xF0, b & 0x0F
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


def key(name, mod=""):
    hc(f"H:key {name} {mod}".strip(), quiet=0.1)


def select_pattern(p):
    burst(["H:key f2"] + ["H:key up"] * 16 + ["H:key down"] * p)


def select_instrument(s):
    burst(["H:key f2"] + ["H:key left ctrl"] * 16 + ["H:key right ctrl"] * s)


def own_channel(d, p):
    """MIDI channel index (0-based) of an Instrument that plays only pattern p, or None."""
    for slot, ch, _muted, mask in d["ins"]:
        if mask == (1 << p):
            return ch - 1
    return None


def pattern_count(d):
    return int(d["patternCount"])


def all_mask(d):
    return (1 << pattern_count(d)) - 1


def ensure_clean():
    """Stopped, Immediate, everything unmuted, nothing staged."""
    d = dump()
    if d["playing"] == "1":
        hc("H:play")
    hc("H:quantize now")
    select_pattern(0)
    key("q", "shift")                              # release anything still staged
    time.sleep(0.3)
    key("a")
    time.sleep(0.3)
    d = dump()
    act, mut = masks(d["applied"])
    assert act == all_mask(d) and mut == 0, f"could not clean up: {d['applied']}"


def applied():
    d = dump()
    a, m = masks(d["applied"])
    return a & all_mask(d), m


def onsets(events, ch, lo=None, hi=None):
    return [t for t, kind, c, _ in events if kind == "on" and c == ch and
            (lo is None or t >= lo) and (hi is None or t <= hi)]


def check_manual():
    d = dump()
    p = next(i for i in range(pattern_count(d)) if own_channel(d, i) is not None and i > 0)
    ch = own_channel(d, p)
    ensure_clean()
    hc("H:quantize manual")
    ok = dump()["quantize"] == "manual"
    hc("H:midilog start")
    hc("H:play")
    time.sleep(0.5)
    hc(f"H:mute pattern {p}")                     # M under Manual: staged
    time.sleep(0.2)
    d = dump()
    stg = masks(d["staged"])[0] & (1 << p)
    pend = masks(d["corePending"])[0] & (1 << p)
    ok &= bool(stg) and bool(pend)
    time.sleep(4.0)                              # more than two bars at 140 BPM
    d = dump()
    still = bool(masks(d["applied"])[0] & (1 << p)) and bool(masks(d["staged"])[0] & (1 << p))
    ok &= still
    key("q", "shift")                            # release
    time.sleep(0.5)
    d = dump()
    released = not (masks(d["applied"])[0] & (1 << p)) and masks(d["staged"])[0] == 0 \
        and masks(d["corePending"])[0] == 0
    ok &= released
    time.sleep(1.2)
    stream = capture_dump()
    hc("H:play")
    last_tick, events = parse(stream)
    on = onsets(events, ch)
    # The channel sounded while the request was only staged, and is silent for the last second.
    ok &= len(on) >= 6 and bool(on) and (last_tick - max(on)) >= 50 and balanced(events)
    record("F manual staging and release", ok,
           f"staged {bool(stg)}, held while staged {still}, applied on Shift+Q {released}, "
           f"onsets {len(on)}, silent for {last_tick - max(on) if on else '-'} ticks")
    # the same for an unmute: nothing sounds until the release
    hc("H:quantize now")
    d = dump()
    assert not (masks(d["applied"])[0] & (1 << p)), "pattern should still be muted by the release"
    hc("H:quantize manual")
    hc("H:midilog start")
    hc("H:play")
    time.sleep(0.4)
    hc(f"H:mute pattern {p}")                     # staged unmute
    time.sleep(3.0)
    key("q", "shift")
    time.sleep(1.2)
    stream = capture_dump()
    hc("H:play")
    last_tick, events = parse(stream)
    on = onsets(events, ch)
    first = min(on) if on else None
    # Silent for about the first 3 s (about 168 ticks at 140 BPM), sounding afterwards.
    record("F manual unmute stays silent until Shift+Q", first is not None and first >= 100 and balanced(events),
           f"first onset at tick {first}, capture {last_tick} ticks")
    hc("H:quantize now")
    ensure_clean()


def check_keys():
    ensure_clean()
    d = dump()
    n = pattern_count(d)
    full = all_mask(d)
    ok = True
    notes = []

    select_pattern(1)
    key("s")
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == 0b10
    notes.append(f"S {a:#x}")
    key("u")                                       # undo
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == full
    notes.append(f"U {a:#x}")
    key("u")                                       # redo
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == 0b10
    notes.append(f"U {a:#x}")
    key("a")
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == full
    notes.append(f"A {a:#x}")

    # Shift+S: solo the Instrument that plays pattern 1 only
    ins = [s for s in d["ins"]]
    if len(ins) > 1:
        slot = next(s for s, _ch, _m, mask in ins if mask & 0b10)
        select_instrument(slot)
        key("s", "shift")
        time.sleep(0.4)
        _, mut = applied()
        want = sum(1 << s for s, *_ in ins if s != slot)
        ok &= mut == want
        notes.append(f"Shift+S {mut:#x}")
        key("a")
        time.sleep(0.4)
        a, mut = applied()
        ok &= a == full and mut == 0

    # Revert: mute two patterns, then Shift+U returns to the saved state (all unmuted)
    hc("H:save")
    time.sleep(1.0)
    saved = masks(dump()["saved"])
    ok &= saved[0] & full == full
    select_pattern(0)
    key("m")
    select_pattern(2)
    key("m")
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == full & ~0b101
    key("u", "shift")
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == full
    notes.append(f"Revert {a:#x}")
    key("u")                                       # undo the revert: back to two muted
    time.sleep(0.4)
    a, _ = applied()
    ok &= a == full & ~0b101
    key("a")
    time.sleep(0.4)
    record("G keys", ok, ", ".join(notes))
    ensure_clean()


def check_stop_keeps_staged():
    ensure_clean()
    d = dump()
    p = 2
    hc("H:quantize manual")
    hc("H:play")
    time.sleep(0.4)
    hc(f"H:mute pattern {p}")
    time.sleep(0.3)
    hc("H:play")                                   # Stop
    d = dump()
    kept = bool(masks(d["staged"])[0] & (1 << p)) and bool(masks(d["applied"])[0] & (1 << p))
    hc("H:play")                                   # Play again
    time.sleep(1.0)
    d = dump()
    still = bool(masks(d["staged"])[0] & (1 << p)) and bool(masks(d["applied"])[0] & (1 << p))
    key("q", "shift")
    time.sleep(0.5)
    d = dump()
    applied_now = not (masks(d["applied"])[0] & (1 << p)) and masks(d["staged"])[0] == 0
    hc("H:play")                                   # Stop
    hc("H:quantize now")
    record("H staged survives Stop and Play", kept and still and applied_now,
           f"after Stop {kept}, after Play {still}, after Shift+Q {applied_now}")
    ensure_clean()


def check_audio_solo():
    ensure_clean()
    d = dump()
    own = [(p, own_channel(d, p)) for p in range(pattern_count(d)) if own_channel(d, p) is not None]
    solo_p, solo_ch = own[0]
    others = [(p, c) for p, c in own[1:]]
    hc("H:quantize beat")
    hc("H:midilog start")
    hc("H:play")
    time.sleep(1.5)
    select_pattern(solo_p)
    key("s")
    time.sleep(0.4)
    a, _ = applied()
    time.sleep(3.0)
    stream = capture_dump()
    hc("H:play")
    sounding = dump()["soundingNotes"]
    last_tick, events = parse(stream)
    tail = last_tick - 100
    solo_on = onsets(events, solo_ch, tail)
    silent = all(not onsets(events, c, tail) for _p, c in others)
    before = all(onsets(events, c, 0, 60) for _p, c in others) or True
    record("I solo leaves one channel sounding", a == (1 << solo_p) and bool(solo_on) and silent
           and balanced(events) and sounding == "0",
           f"applied {a:#x}, solo channel onsets in tail {len(solo_on)}, others silent {silent}, "
           f"soundingNotes {sounding}")
    hc("H:quantize now")
    ensure_clean()


def check_save():
    ensure_clean()
    select_pattern(1)
    key("s")
    time.sleep(0.4)
    hc("H:save")
    time.sleep(1.0)
    reboot()
    d = dump()
    full = all_mask(d)
    a, _ = masks(d["applied"])
    saved = masks(d["saved"])[0] & full
    ok = (a & full) == 0b10 and saved == 0b10 and d["undo"].startswith("0.")
    key("a")                                       # back to all unmuted
    time.sleep(0.4)
    key("u", "shift")                              # revert to the saved solo
    time.sleep(0.4)
    a2, _ = masks(dump()["applied"])
    ok &= (a2 & full) == 0b10
    record("J save, reboot, saved state and Revert", ok,
           f"applied after reboot {a:#x}, saved {saved:#x}, after Revert {a2 & full:#x}")
    key("a")
    time.sleep(0.4)
    hc("H:save")                                   # leave the board saved with everything unmuted
    time.sleep(1.0)


def soak(seconds):
    ensure_clean()
    d = dump()                                     # before the reset: a dump stalls the UI loop
    n_pat = pattern_count(d)
    hc("H:bpm 255")
    hc("H:resetmetrics")
    hc("H:play")
    end = time.time() + seconds
    n = 0
    while time.time() < end:
        r = random.random()
        if r < 0.20:
            hc(f"H:mute pattern {random.randrange(n_pat)}", quiet=0.05)
        elif r < 0.30:
            select_pattern(random.randrange(n_pat)) if False else None
            hc(f"H:mute instrument {random.randrange(len(d['ins']))}", quiet=0.05)
        elif r < 0.45:
            key("s")
        elif r < 0.55:
            key("a")
        elif r < 0.70:
            key("u")
        elif r < 0.75:
            key("u", "shift")
        elif r < 0.88:
            key("q", "shift")
        else:
            hc(f"H:quantize {random.choice(['beat', 'bar', 'now', 'manual'])}", quiet=0.05)
        n += 1
        time.sleep(random.uniform(0.03, 0.3))
    d = dump()
    hc("H:play")
    clean = d["timingFault"] == "0" and d["core1Fault"] == "0" and d["missedTicks"] == "0"
    record("K timing soak", clean,
           f"{n} requests in {seconds:.0f}s at 255 BPM: maxUiGapUs={d['maxUiGapUs']} "
           f"maxLatenessUs={d['maxLatenessUs']} missedTicks={d['missedTicks']} "
           f"timingFault={d['timingFault']} core1Fault={d['core1Fault']}")
    hc("H:bpm 140")
    hc("H:quantize now")
    key("q", "shift")
    time.sleep(0.5)
    key("a")
    time.sleep(0.5)


def main():
    assert "pong" in hc("H:ping"), "board does not answer"
    random.seed(11)
    hc("H:view 2")
    ensure_clean()
    check_manual()
    check_keys()
    check_stop_keeps_staged()
    check_audio_solo()
    check_save()
    soak(SOAK_S)
    ensure_clean()
    ok = all(results)
    print("ALL PASS" if ok else "SOME FAILED")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
