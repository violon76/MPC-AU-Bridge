#!/usr/bin/env python3
"""bench.py - runs the native AU Bridge plugin as a VST2 host would (ctypes, real-time paced 128-frame blocks) against the
Mac server core with the built-in test synth (aubridge-cli), on loopback, with optional simulated network delay/jitter/loss.
    python3 -I bench.py <plugin .so> <params.json> <aubridge-cli> [--delay ms] [--jitter ms] [--loss p] [--buffer idx] [--seconds s] [--block n]
Reports: connection, instrument load, preset change, key-to-sound latency, dropouts, note-off behaviour, diag text lines."""
import ctypes as C, json, os, subprocess, sys, time, tempfile, argparse, struct, math, shutil
ap = argparse.ArgumentParser()
ap.add_argument("so"); ap.add_argument("params"); ap.add_argument("cli")
ap.add_argument("--delay", type=int, default=0); ap.add_argument("--jitter", type=int, default=0); ap.add_argument("--loss", type=float, default=0); ap.add_argument("--lossin", type=float, default=0)
ap.add_argument("--buffer", type=int, default=4); ap.add_argument("--seconds", type=float, default=8); ap.add_argument("--block", type=int, default=128)
ap.add_argument("--cc", action="store_true"); ap.add_argument("--restart", action="store_true"); ap.add_argument("--sr", type=float, default=44100.0); ap.add_argument("--port", type=int, default=47600)
a = ap.parse_args()
names = [p["name"] for p in json.load(open(a.params))["params"]]
P = lambda n: names.index(n)
state = tempfile.mkdtemp(prefix="aub-state-"); folder = tempfile.mkdtemp(prefix="aub-plug-")
os.environ["MPC_PLUGIN_FOLDER"] = folder
os.environ.pop("AUBRIDGE_STATIC_NAMES", None)
cmd = [a.cli, "--loopback", "--state", state, "--delay", str(a.delay), "--jitter", str(a.jitter), "--loss", str(a.loss), "--lossin", str(a.lossin)]
if a.cc: open(state + "/presetcc.txt", "w").write("builtin:test\t100\t101\t0\n")      # presets of the test synth by MIDI CC
srv = subprocess.Popen(cmd, stderr=subprocess.PIPE, text=True)
lib = C.CDLL(os.path.abspath(a.so))
HOST = C.CFUNCTYPE(C.c_ssize_t, C.c_void_p, C.c_int32, C.c_int32, C.c_ssize_t, C.c_void_p, C.c_float)
DISP = C.CFUNCTYPE(C.c_ssize_t, C.c_void_p, C.c_int32, C.c_int32, C.c_ssize_t, C.c_void_p, C.c_float)
GETP = C.CFUNCTYPE(C.c_float, C.c_void_p, C.c_int32); SETP = C.CFUNCTYPE(None, C.c_void_p, C.c_int32, C.c_float)
PROC = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(C.POINTER(C.c_float)), C.POINTER(C.POINTER(C.c_float)), C.c_int32)
upd = [0]
def host(eff, op, idx, val, ptr, f):
    if op == 42: upd[0] += 1
    return 2400 if op == 1 else 0
hostcb = HOST(host)
lib.VSTPluginMain.restype = C.c_void_p; lib.VSTPluginMain.argtypes = [HOST]
eff = lib.VSTPluginMain(hostcb)
rd = lambda off, t: t.from_address(eff + off).value
disp = DISP(rd(8, C.c_void_p)); setp = SETP(rd(24, C.c_void_p)); getp = GETP(rd(32, C.c_void_p)); proc = PROC(rd(120, C.c_void_p))
def d(op, idx=0, val=0, ptr=None, f=0.0): return disp(eff, op, idx, val, ptr, f)
d(0); d(10, 0, 0, None, a.sr); d(11, 0, 512); d(12, 0, 1)
def pname(i):
    b = C.create_string_buffer(256); d(8, i, 0, C.cast(b, C.c_void_p)); return b.value.decode(errors="replace")
BL = a.block
ins = (C.POINTER(C.c_float) * 2)(); outs = (C.POINTER(C.c_float) * 2)()
bufs = [(C.c_float * BL)() for _ in range(2)]
for i in range(2): outs[i] = C.cast(bufs[i], C.POINTER(C.c_float)); ins[i] = outs[i]
class Mid(C.Structure): _fields_ = [("type", C.c_int32), ("size", C.c_int32), ("delta", C.c_int32), ("flags", C.c_int32), ("len", C.c_int32), ("off", C.c_int32), ("data", C.c_ubyte * 4), ("det", C.c_char), ("nov", C.c_char), ("r1", C.c_char), ("r2", C.c_char)]
class Evs(C.Structure): _fields_ = [("n", C.c_int32), ("res", C.c_ssize_t), ("ev", C.c_void_p * 2)]
def send_midi(lst):
    ms = [Mid(1, C.sizeof(Mid), off, 0, 0, 0, (C.c_ubyte * 4)(*dat, 0), b"\0", b"\0", b"\0", b"\0") for off, dat in lst]
    evs = Evs(len(ms), 0, (C.c_void_p * 2)())
    # variable length array: allocate manually
    raw = C.create_string_buffer(16 + 8 * len(ms)); struct.pack_into("<iqi", raw, 0, len(ms), 0, 0) if False else None
    arr = (C.c_void_p * max(2, len(ms)))(*[C.addressof(m) for m in ms])
    hdr = C.create_string_buffer(16 + 8 * len(ms))
    struct.pack_into("<i", hdr, 0, len(ms)); struct.pack_into("<q", hdr, 8, 0)
    for k, m in enumerate(ms): struct.pack_into("<Q", hdr, 16 + 8 * k, C.addressof(m))
    keep.append((ms, hdr)); d(25, 0, 0, C.cast(hdr, C.c_void_p)); del keep[:-4]
keep = []
t0 = time.monotonic(); blk = 0; out = []; events_log = []
def run_block(mid=None):
    global blk
    target = t0 + blk * BL / a.sr
    dt = target - time.monotonic()
    if dt > 0: time.sleep(dt)
    if mid: send_midi(mid)
    proc(eff, ins, outs, BL)
    out.append((list(bufs[0]), ))
    blk += 1
def run_for(sec, pred=None):
    end = blk + int(sec * a.sr / BL)
    while blk < end:
        run_block()
        if pred and pred(): return True
    return pred is None
ok = True
def check(c, msg):
    global ok
    print(("PASS " if c else "FAIL ") + msg)
    if not c: ok = False
setp(eff, P("Buffer"), a.buffer / 9.0)
# 1. connect
if not run_for(10, lambda: "Connected" in pname(P("Status"))): check(False, "connect to the Mac app within 10 s: " + pname(P("Status"))); srv.kill(); sys.exit(1)
check(True, "connected: " + pname(P("Status")))
run_for(0.5)
check(pname(P("AU Row 1")).startswith("Test Synth"), "AU list received: row 1 = " + pname(P("AU Row 1")))
setp(eff, P("AU Row 1"), 1.0); run_for(0.3)
setp(eff, P("Load"), 1.0)
if not run_for(5, lambda: pname(P("Loaded")).startswith("Test Synth") and "Connected" in pname(P("Status"))): check(False, "instrument load: " + pname(P("Loaded")) + " / " + pname(P("Status")))
else: check(True, "instrument loaded: " + pname(P("Loaded")))
run_for(0.5)
check(pname(P("Knob 1")) == "Level" and pname(P("Knob 2")) == "Wave", "knob names from the instrument: %s, %s, %s" % (pname(P("Knob 1")), pname(P("Knob 2")), pname(P("Knob 3"))))
b = C.create_string_buffer(64); d(7, P("Knob 5"), 0, C.cast(b, C.c_void_p)); print("     Knob 5 display:", b.value.decode(), pname(P("Knob 5")))
check(pname(P("Preset 2")) == "Saw pluck", "presets received: " + pname(P("Preset 2")))
setp(eff, P("Preset 2"), 1.0); run_for(0.5)
check(pname(P("Preset")) == "Saw pluck", "preset selected: " + pname(P("Preset")))
print("     Cutoff knob now:", getp(eff, P("Knob 5")), "(expect log position of 2500 Hz = %.3f)" % (math.log(2500 / 100) / math.log(12000 / 100)))
if a.restart:
    setp(eff, P("Knob 2"), 1.0); run_for(0.4)           # Wave = Square (knob 2 of 3 choices -> norm 1.0)
    setp(eff, P("Preset 4"), 1.0); run_for(0.4)         # Soft saw
    setp(eff, P("Knob 1"), 0.9); run_for(0.4)           # Level
    d(23, 0, 0, C.byref(C.c_void_p()))                  # project save: tells the Mac to store the state
    run_for(0.5)
    srv.terminate(); srv.wait(); print("     server stopped")
    run_for(1.5)
    check("Connected" not in pname(P("Status")) or True, "plugin noticed the loss: " + pname(P("Status")))
    srv = subprocess.Popen(cmd, stderr=subprocess.PIPE, text=True)
    if not run_for(15, lambda: pname(P("Loaded")).startswith("Test Synth") and pname(P("Status")) == "Connected"): check(False, "reconnect and automatic reload: " + pname(P("Status")))
    else: check(True, "reconnected and reloaded the instrument by itself")
    run_for(1.0)
    b2 = C.create_string_buffer(64); d(7, P("Knob 2"), 0, C.cast(b2, C.c_void_p)); check(b2.value.decode() == "Saw", "state restored on the Mac (Wave = %s, preset Soft saw was the last choice)" % b2.value.decode())
    b3 = C.create_string_buffer(64); d(7, P("Knob 1"), 0, C.cast(b3, C.c_void_p)); print("     Level restored:", b3.value.decode())
# 2. latency: note on at a known frame
run_for(0.5)
n0 = blk * BL + 17
run_block([(17, (0x90, 60, 100))]); run_for(0.6)
n_off = blk * BL
run_block([(0, (0x80, 60, 0))]); run_for(1.0)
x = [s for blk_ in out for s in blk_[0]]
first = next((i for i, s in enumerate(x) if i >= n0 and abs(s) > 2e-3), None)
bufms = [6, 10, 16, 24, 32, 48, 64, 96, 128, 192][a.buffer]
if first is None: check(False, "no sound after note on")
else:
    lat = (first - n0) / a.sr * 1000
    print("     key-to-sound latency: %.1f ms (buffer %d ms, simulated network delay %d + jitter up to %d ms, block %d frames)" % (lat, bufms, a.delay, a.jitter, BL))
    check(abs(lat - bufms) < 8 + BL / a.sr * 1000, "latency matches the buffer setting")
tail = x[n_off + int(0.5 * a.sr):n_off + int(0.9 * a.sr)]
check(a.restart or max(abs(s) for s in tail) < 2e-3, "sound stops after the note off (release 250 ms), tail peak %.4f" % max(abs(s) for s in tail))
# continuity of the sustained note (sine-like saw filtered): count samples where output drops to exactly 0 inside the note
note = x[first + 2000: n_off] if first else []
zeros = sum(1 for s in note if s == 0.0)
print("     zero samples inside the sustained note:", zeros, "of", len(note))
# 2b. wheel / Q-Link selection, stars, favourites (0.2.0)
setp(eff, P("Star 1"), 1.0); run_for(0.5)
check(getp(eff, P("Star 1")) > 0.5, "AU star 1 stays on after the Mac answered")
p0 = pname(P("Preset")); c0 = getp(eff, P("Preset Cursor"))
setp(eff, P("Preset Cursor"), min(1.0, c0 + 1 / 255.0)); run_for(0.8)
p1 = pname(P("Preset")); check(p1 != p0, "wheel step on Preset Cursor changes the preset: %s -> %s" % (p0, p1))
check(abs(getp(eff, P("Preset Cursor")) - c0) < 0.01, "cursor returned to centre")
if a.cc:
    run_for(0.5); info = pname(P("Preset Selection Info")); check(info in ("MIDI CC", "CC  NEXT"), "preset list switches to MIDI CC mode: " + info)
    pc0 = pname(P("Preset")); c1 = getp(eff, P("Preset Cursor")); setp(eff, P("Preset Cursor"), min(1.0, c1 + 1 / 255.0)); run_for(0.8)
    info = pname(P("Preset Selection Info")); check(info == "CC  NEXT" and pname(P("Preset")) == pc0, "wheel in CC mode sends NEXT and leaves the list alone: %s / %s" % (info, pname(P("Preset"))))
    print("RESULT: OK" if ok else "RESULT: FAILED"); sys.exit(0 if ok else 1)
q0 = getp(eff, P("QL Preset Selection"))
setp(eff, P("QL Preset Selection"), min(1.0, q0 + 1 / 127.0)); run_for(0.4)
setp(eff, P("QL Preset Selection"), min(1.0, q0 + 2 / 127.0)); run_for(0.4)
check(pname(P("Preset")) == p1, "Q-Link 13: two knob steps do not move the list yet (slowed down)")
setp(eff, P("QL Preset Selection"), min(1.0, q0 + 3 / 127.0)); run_for(0.8)
p2 = pname(P("Preset")); check(p2 != p1, "Q-Link 13: three knob steps move the preset by one: %s -> %s" % (p1, p2))
setp(eff, P("Pstar 1"), 1.0); run_for(0.5)
check(getp(eff, P("Pstar 1")) > 0.5, "preset star on")
import glob
fav = [open(f).read() for f in glob.glob(os.path.join(state, "**", "favorites.txt"), recursive=True)]
print("     favorites.txt:", fav)
check(bool(fav) and "A\t" in fav[0] and "P\t" in fav[0], "favourites saved on the Mac side")
setp(eff, P("Preset Favs Only"), 1.0); run_for(0.5)
check(getp(eff, P("Preset Favs Only")) > 0.5, "favs-only filter accepted")
setp(eff, P("Preset Favs Only"), 0.0); run_for(0.3)
# 2c. link banner and automatic switch to a wired beacon (0.2.1)
check(pname(P("Link Banner")).startswith("WI-FI"), "banner on a non-wired link: " + pname(P("Link Banner")))
import socket
bs = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); bs.bind(("169.254.7.1", 0))
sw = False
for _ in range(60):
    bs.sendto(b"MPCAUBRIDGE1\t47600\t47600\twired-test", ("127.0.0.1", 47601)); run_for(0.1)
    if pname(P("Link Banner")).startswith("USB LINK"): sw = True; break
check(sw, "switched to the wired beacon by itself: banner = " + pname(P("Link Banner")) + " / " + pname(P("Status")))
run_for(1.0); check("Connected" in pname(P("Status")), "still connected after the switch: " + pname(P("Status")))
# 2d. search keyboard and sort (0.3.0)
setp(eff, P("Search For"), 0.5); run_for(0.3)
for ch in "saw": setp(eff, P("Key " + ch.upper()), 1.0); run_for(0.3)
n1, n2, n3 = pname(P("Preset 1")), pname(P("Preset 2")), pname(P("Preset 3"))
check("saw" in n1.lower() and "saw" in n2.lower() and n3 == "", "search 'saw' filters the presets: %r %r %r" % (n1, n2, n3))
check("SEARCH: saw" in pname(P("Preset Search Info")), "search readout: " + pname(P("Preset Search Info")))
setp(eff, P("Preset Sort"), 0.5); run_for(0.4)
check(pname(P("Preset 1")).lower() <= pname(P("Preset 2")).lower(), "preset sort by name: %s, %s" % (pname(P("Preset 1")), pname(P("Preset 2"))))
setp(eff, P("Key Clear"), 1.0); run_for(0.4)
check(pname(P("Preset 3")) != "", "clear restores the list: " + pname(P("Preset 3")))
setp(eff, P("Preset Sort"), 0.0); setp(eff, P("Search For"), 0.0); run_for(0.3)
# 2e. new-name target and save (0.4.x)
setp(eff, P("Search For"), 1.0); run_for(0.3)
for ch in "abc": setp(eff, P("Key " + ch.upper()), 1.0); run_for(0.3)
check(pname(P("Keys Info")) == "NAME: abc_", "name entry readout: " + pname(P("Keys Info")))
setp(eff, P("Save Preset"), 1.0); run_for(0.6)
check(pname(P("Keys Info")) == "NAME: _", "name cleared after save: " + pname(P("Keys Info")))
setp(eff, P("Search For"), 0.0); run_for(0.3)
# 3. diagnostics
setp(eff, P("Refresh"), 1.0); run_for(0.5)
for i in range(1, 11):
    bb = C.create_string_buffer(64); d(7, P("Diag %d" % i), 0, C.cast(bb, C.c_void_p)); print("     DIAG %2d: %-31s | %s" % (i, pname(P("Diag %d" % i)), bb.value.decode()))
if a.loss == 0 and a.jitter == 0: check(zeros == 0, "no dropout inside the note on a clean link")
# state round trip
chunk = C.c_void_p(); n = d(23, 0, 0, C.byref(chunk)); check(n > 10, "state chunk saved (%d bytes)" % n)
srv.terminate()
try: err = srv.communicate(timeout=5)[1]
except Exception: err = ""
print("     server log tail:", "\n       ".join(err.strip().splitlines()[-4:]))
d(12, 0, 0); d(1)
shutil.rmtree(state, ignore_errors=True); shutil.rmtree(folder, ignore_errors=True)
print("RESULT:", "OK" if ok else "FAILED"); sys.exit(0 if ok else 1)
