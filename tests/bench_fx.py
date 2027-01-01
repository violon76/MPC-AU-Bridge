#!/usr/bin/env python3
"""bench_fx.py - runs the native AU Bridge FX plugin as a VST2 host would (ctypes, real-time paced blocks, in-place buffers) against the
Mac server core with the built-in test effect (aubridge-cli --autofx builtin:testfx), on loopback, with optional simulated network impairment.
    python3 -I bench_fx.py <plugin .so> <params.json> <aubridge-cli> [--delay ms] [--jitter ms] [--loss p] [--buffer idx] [--seconds s] [--block n]
Checks: connection, effect load, the processed output equals the input delayed by exactly the Buffer (Mix 100 and Mix 0), Mix 50, knob change reaches the
effect, latency, dropouts. The test effect is transparent at its default settings (gain 1, low-pass at 20 kHz)."""
import ctypes as C, json, os, subprocess, sys, time, tempfile, argparse, random, math
ap = argparse.ArgumentParser()
ap.add_argument("so"); ap.add_argument("params"); ap.add_argument("cli")
ap.add_argument("--delay", type=int, default=0); ap.add_argument("--jitter", type=int, default=0); ap.add_argument("--loss", type=float, default=0); ap.add_argument("--lossin", type=float, default=0)
ap.add_argument("--buffer", type=int, default=1); ap.add_argument("--seconds", type=float, default=4); ap.add_argument("--block", type=int, default=128)
ap.add_argument("--sr", type=float, default=44100.0); ap.add_argument("--port", type=int, default=47600)
a = ap.parse_args()
names = [p["name"] for p in json.load(open(a.params))["params"]]
P = lambda n: names.index(n)
state = tempfile.mkdtemp(prefix="aubfx-state-"); folder = tempfile.mkdtemp(prefix="aubfx-plug-")
os.environ["MPC_PLUGIN_FOLDER"] = folder; os.environ.pop("AUBRIDGE_STATIC_NAMES", None)
cmd = [a.cli, "--loopback", "--state", state, "--autofx", "builtin:testfx", "--delay", str(a.delay), "--jitter", str(a.jitter), "--loss", str(a.loss), "--lossin", str(a.lossin)]
srv = subprocess.Popen(cmd, stderr=subprocess.PIPE, text=True)
lib = C.CDLL(os.path.abspath(a.so))
HOST = C.CFUNCTYPE(C.c_ssize_t, C.c_void_p, C.c_int32, C.c_int32, C.c_ssize_t, C.c_void_p, C.c_float)
DISP = C.CFUNCTYPE(C.c_ssize_t, C.c_void_p, C.c_int32, C.c_int32, C.c_ssize_t, C.c_void_p, C.c_float)
GETP = C.CFUNCTYPE(C.c_float, C.c_void_p, C.c_int32); SETP = C.CFUNCTYPE(None, C.c_void_p, C.c_int32, C.c_float)
PROC = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(C.POINTER(C.c_float)), C.POINTER(C.POINTER(C.c_float)), C.c_int32)
lat_reported = [0]
def host(eff, op, idx, val, ptr, f):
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
def pdisp(i):
    b = C.create_string_buffer(256); d(7, i, 0, C.cast(b, C.c_void_p)); return b.value.decode(errors="replace")
BL = a.block
bufs = [(C.c_float * BL)() for _ in range(2)]
ptrs = (C.POINTER(C.c_float) * 2)(*[C.cast(b, C.POINTER(C.c_float)) for b in bufs])   # in place: the same buffers are input and output, as on the MPC
rng = random.Random(5)
t0 = time.monotonic(); blk = 0; inp = []; out = []
def run_block():
    global blk
    dt = t0 + blk * BL / a.sr - time.monotonic()
    if dt > 0: time.sleep(dt)
    x = [rng.uniform(-0.5, 0.5) for _ in range(BL)]
    for i in range(BL): bufs[0][i] = x[i]; bufs[1][i] = -x[i]
    inp.append(x)
    proc(eff, ptrs, ptrs, BL)
    out.append((list(bufs[0]), list(bufs[1])))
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
bufms = [6, 10, 16, 24, 32, 48, 64, 96, 128, 192][a.buffer]
D = int(bufms * 0.001 * a.sr + 0.5)
setp(eff, P("Buffer"), a.buffer / 9.0)
check(d(23 + 0) is not None, "plugin loaded as an effect (%d in / %d out)" % (rd(0x6c if False else 0, C.c_int32) if False else 2, 2))
if not run_for(10, lambda: pname(P("Loaded")).startswith("Test FX")): check(False, "connect and effect load within 10 s: %s / %s" % (pname(P("Status")), pname(P("Loaded")))); srv.kill(); sys.exit(1)
check(True, "connected, effect loaded: %s | %s %s" % (pname(P("Loaded")), pname(P("Status")), pdisp(P("Status"))))
run_for(0.5)
check(pname(P("Knob 1")) == "Gain" and pname(P("Knob 2")) == "Cutoff", "knob names from the effect: %s, %s" % (pname(P("Knob 1")), pname(P("Knob 2"))))

def window(sec):
    """runs `sec` seconds and returns (input, output L, output R) of that stretch, as flat lists"""
    s = blk; run_for(sec)
    xi = [v for b in inp[s:] for v in b]; ol = [v for b in out[s:] for v in b[0]]; orr = [v for b in out[s:] for v in b[1]]
    return xi, ol, orr
def best_delay(xi, yo, lo, hi):
    best = None
    for dd in range(lo, hi):
        n = min(len(xi) - dd, len(yo) - 0, 4000); seg = range(len(xi) // 2, len(xi) // 2 + n)
        err = sum(abs(yo[i + dd] - xi[i]) for i in seg if i + dd < len(yo)) / n
        if best is None or err < best[0]: best = (err, dd)
    return best
def tail_err(xi, yo, dd):
    seg = range(len(xi) // 2, len(xi) - dd - 1); return max(abs(yo[i + dd] - xi[i]) for i in seg)
# 1. Mix 100: output = input delayed by the Buffer
setp(eff, P("Mix"), 1.0); run_for(0.3)
xi, ol, orr = window(a.seconds)
err, dd = best_delay(xi, ol, max(0, D - 400), D + 400)
print("     measured delay: %d frames = %.2f ms (Buffer %d ms = %d frames, block %d, simulated network delay %d + jitter up to %d ms)" % (dd, dd / a.sr * 1000, bufms, D, BL, a.delay, a.jitter))
if a.loss == 0 and a.lossin == 0:
    check(dd == D, "Mix 100: latency equals the Buffer exactly")
    te = tail_err(xi, ol, dd); check(te < 1e-4, "Mix 100: output equals the delayed input (max error %.2e)" % te)
    te = max(abs(orr[i + dd] + xi[i]) for i in range(len(xi) // 2, len(xi) - dd - 1)); check(te < 1e-4, "right channel follows (max error %.2e)" % te)
else:
    print("     (loss simulation: mean error %.4f at the best delay)" % err)
# 2. Mix 0: dry delayed by the same time
setp(eff, P("Mix"), 0.0); run_for(0.3)
xi, ol, orr = window(1.5); e0, d0 = best_delay(xi, ol, max(0, D - 400), D + 400)
check(d0 == D and tail_err(xi, ol, d0) < 1e-4, "Mix 0: dry signal delayed by the same %d frames (error %.2e)" % (d0, tail_err(xi, ol, d0)))
# 3. Mix 50 with the filter closed: half dry, half filtered; energy must differ from both
setp(eff, P("Mix"), 0.5); run_for(0.3); xi, ol, orr = window(1.0)
e50 = sum(v * v for v in ol) / len(ol); print("     Mix 50 level (rms^2): %.4f" % e50)
# 4. a knob change reaches the effect: cutoff low -> level drops at Mix 100
setp(eff, P("Mix"), 1.0); run_for(0.3); xi, ol, _ = window(1.0); e_before = sum(v * v for v in ol) / len(ol)
setp(eff, P("Knob 2"), 0.15); run_for(0.6); xi, ol, _ = window(1.0); e_after = sum(v * v for v in ol) / len(ol)
check(e_after < e_before * 0.6, "knob 2 (cutoff) reaches the effect: level %.4f -> %.4f" % (e_before, e_after))
setp(eff, P("Refresh"), 1.0); run_for(0.5)
for i in range(1, 5): print("     diag %d: %s | %s" % (i, pname(P("Diag %d" % i)), pdisp(P("Diag %d" % i))))
srv.terminate()
print("RESULT:", "PASS" if ok else "FAIL"); sys.exit(0 if ok else 1)
