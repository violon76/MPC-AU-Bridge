"""Preview values for tools/preview_ui.py: realistic names and texts (what the MPC shows after a example instrument was loaded)."""
import json, sys
src, out = sys.argv[1], sys.argv[2]
d = json.load(open(src)); P = d["params"]
def setp(name, nm=None, disp=None, val=None):
    for p in P:
        if p["name"] == name:
            if nm is not None: p["name"] = nm
            if disp is not None: p["display"] = disp; p["label"] = ""
            if val is not None: p["default"] = val
            return
    raise SystemExit("no param " + name)
aus = [("Glass Piano", "Example Audio"), ("Velvet Strings", "Example Audio"), ("Aurora Pad", "Sample Maker"), ("Brass Section", "Sample Maker"), ("Analog Lead", "Demo Synths"), ("Wave Table", "Demo Synths"), ("Bell Garden", "Demo Synths"), ("Test Synth (network test)", "AU Bridge")]
for i, (n, m) in enumerate(aus): setp("AU Row %d" % (i + 1), n, m)
setp("Selected Row", None, None, 0.0); setp("Page Up", None, "Page 1 / 2")
setp("Status", "Connected", "My-Mac 192.168.0.20"); setp("Loaded", "Glass Piano"); setp("Preset", "Studio Grand")
pres = ["Init", "Studio Grand", "Felt Piano", "Upright", "Electric Piano", "Clav", "Strings Ensemble", "Choir Pad"]
for i, n in enumerate(pres): setp("Preset %d" % (i + 1), n, str(i + 1))
setp("Preset Page Up", None, "Page 1 / 3"); setp("Current Preset Row", None, None, 2 / 8.0)
kn = [("Volume", "-3.0 dB", .8), ("Pan", "0.00", .5), ("Reverb", "22 %", .22), ("Tune", "0.00 st", .5), ("Cutoff", "4200 Hz", .6), ("Resonance", "18 %", .18), ("Attack", "12 ms", .2), ("Release", "480 ms", .5),
      ("Tone", "0.50", .5), ("Width", "100 %", 1.0), ("Hammer", "40 %", .4), ("Resonance 2", "10 %", .1), ("Velocity", "0.35", .35), ("Noise", "0 %", 0.0), ("Chorus", "12 %", .12), ("Delay", "0 ms", 0.0)]
for i, (n, t, v) in enumerate(kn): setp("Knob %d" % (i + 1), n, t, v)
for i in range(16, 64): setp("Knob %d" % (i + 1), "Param %d" % (i + 1), "0.50", .5)
setp("Output", None, "0.0 dB", 0.8); setp("Buffer", None, None, 4 / 9.0)
diag = [("Connected", "My-Mac 192.168.0.20"), ("Glass Piano", "44100 Hz  block 128"), ("11.2 / 18.4 / 24.9 / 31.0", "2048 packets measured"), ("14.8 / 21.3", "buffer 32 ms"), ("0 events / 0 chunks", "late 0 lost 0 last10s 0"),
        ("344 up / 343 down", "2.82 Mbit/s"), ("avg 420 / max 1900", "packet = 2.9 ms  overload 0"), ("32 + 2.9 = 35 ms", "buffer + host block"), ("Buffer fits this link", "margin 14 ms"), ("1a2b3c4d", "52301 chunks sent")]
for i, (a, b) in enumerate(diag): setp("Diag %d" % (i + 1), a, b)
for i in (1, 3, 7): setp("Star %d" % i, None, None, 1.0)
for i in (2, 6): setp("Pstar %d" % i, None, None, 1.0)
setp("Selection Info", "1 / 38"); setp("Preset Selection Info", "2 / 8")
setp("Search Info", "SEARCH: gl_", "12 of 344"); setp("Preset Search Info", "SEARCH: (KEYS TAB)", "8 of 8"); setp("Keys Info", "gl_", "12 instruments found")
setp("Link Banner", "WI-FI: PLUG THE USB-C CABLE", "IT SWITCHES TO USB BY ITSELF")
json.dump(d, open(out, "w"))
