#!/usr/bin/env python3
"""make_skin.py - hand-written MPC skin for AU Bridge (TUI.json, Q-Links.json, PNGs).
usage: make_skin.py <out skins dir> [params.json to cross-check the parameter order]
Pages (function keys): SOUND (instruments found on the Mac), PRESETS, PARAMS 1-16 / 17-32 / 33-48 / 49-64 (sub-pages of one key),
LINK (buffer, output, diagnostics). Text that changes comes from Label components bound to parameter names / value texts."""
import json, os, shutil, sys
sys.argv = [sys.argv[0]] + sys.argv[1:]          # skinlib reads argv[1] only to detect "fx"; harmless here
os.environ.setdefault("SDK_TOOLS", "/home/user/inmusic-sdk/tools")
import skinlib as L
from skinlib import *      # helpers, palette, Skin base class

HERE = os.path.dirname(os.path.abspath(__file__))
FX = os.environ.get("AUB_FX") == "1"      # effect version: Mix parameter, no Report Latency on the LINK page
K0 = None
NAMES = ["Output", "Buffer", "Report Latency", "Auto Refresh", "Selected Row", "Load", "Page Up", "Page Down", "Rescan", "Unload", "Open on Mac"]
NAMES += ["AU Row %d" % i for i in range(1, 9)] + ["Preset %d" % i for i in range(1, 9)]
NAMES += ["Preset Page Up", "Preset Page Down", "Prev Preset", "Next Preset", "Sync From Mac", "Current Preset Row", "Status", "Loaded", "Preset"]
NAMES += ["Diag %d" % i for i in range(1, 11)] + ["Refresh", "Reset Stats"] + ["Knob %d" % i for i in range(1, 65)]
NAMES += ["Cursor", "Preset Cursor", "QL Selection", "QL Preset Selection", "Favs Only", "Preset Favs Only"] + ["Star %d" % i for i in range(1, 9)] + ["Pstar %d" % i for i in range(1, 9)] + ["Selection Info", "Preset Selection Info", "Link Banner", "Test A", "Test B", "Test C", "Test D", "Wheel Info"] + ["Key %s" % c for c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ"] + ["Key %d" % i for i in range(10)] + ["Key Space", "Key Delete", "Key Clear", "Search For", "Sort", "Preset Sort", "Search Info", "Preset Search Info", "Keys Info", "Save Preset", "Keys Open", "Open Search Inst", "Open Search Pre", "Open Name", "Keys Done"]
if FX: NAMES += ["Mix"]
K0 = NAMES.index("Knob 1")
def P(n): return NAMES.index(n)

ACC = YE if FX else TQ      # FX version: yellow instead of turquoise, to tell it from the instrument
LBL = [("LINK", ""), ("EFFECT" if FX else "INSTRUMENT", ""), ("ROUND TRIP ms  avg / p95 / p99 / max", ""), ("ARRIVAL MARGIN ms  min / avg", ""), ("DROPOUTS  events / chunks", ""),
       ("PACKETS per second", ""), ("MAC RENDER us  avg / max", ""), ("KEY TO SOUND (estimate)", ""), ("ADVICE", ""), ("SESSION", "")]


class MySkin(Skin):
    def write(self):
        rows8 = [str(i + 1) for i in range(8)]
        repl = [{"key": "Parameter %d" % P("Buffer"), "value": ["6 ms", "10 ms", "16 ms", "24 ms", "32 ms", "48 ms", "64 ms", "96 ms", "128 ms", "192 ms"]},
                {"key": "Parameter %d" % P("Report Latency"), "value": ["Off", "On"]},
                {"key": "Parameter %d" % P("Selected Row"), "value": rows8},
                {"key": "Parameter %d" % P("Current Preset Row"), "value": ["-"] + rows8},
                {"key": "Parameter %d" % P("Cursor"), "value": [str(i + 1) for i in range(256)]},
                {"key": "Parameter %d" % P("Preset Cursor"), "value": [str(i + 1) for i in range(256)]},
                {"key": "Parameter %d" % P("QL Selection"), "value": [str(i + 1) for i in range(128)]},
                {"key": "Parameter %d" % P("QL Preset Selection"), "value": [str(i + 1) for i in range(128)]},
                {"key": "Parameter %d" % P("Search For"), "value": ["Instruments", "Presets", "Preset Name"]},
                {"key": "Parameter %d" % P("Keys Open"), "value": ["Off", "On"]},
                {"key": "Parameter %d" % P("Sort"), "value": ["Name", "Maker", "Favs First"]},
                {"key": "Parameter %d" % P("Preset Sort"), "value": ["Original", "Name", "Favs First"]},
                {"key": "Parameter %d" % P("Test B"), "value": [str(i + 1) for i in range(16)]},
                {"key": "Parameter %d" % P("Test C"), "value": [str(i + 1) for i in range(256)]},
                {"key": "Parameter %d" % P("Test D"), "value": [str(i + 1) for i in range(256)]}]
        comp = {"version": 1, "componentDefinitions": {"version": 2, "importFiles": [], "localComponentDefinitions": [{"key": k, "value": v} for k, v in self.defs]},
                "replacementStrings": repl, "info": {"version": 1, "type": "CompleteDescription"}, "tabs": self.tabs}
        json.dump({"pageData": comp}, open(self.out + "/TUI.json", "w"), indent=1)
        prog = {"Q-Link %d" % i: (K0 + i - 1) for i in range(1, 17)}
        json.dump({"version": 4, "info": {"version": 1, "type": "CompleteDescription"}, "Screen Mode Q-Links": {"version": 4, "map": self.qlinks}, "Program Mode Q-Links": prog},
                  open(self.out + "/Q-Links.json", "w"), indent=1)


def led(on, size=26):
    im = canvas(size, size); d = ImageDraw.Draw(im)
    c = (80, 230, 140) if on else (70, 76, 92)
    d.ellipse([3 * SS, 3 * SS, (size - 3) * SS, (size - 3) * SS], fill=c)
    return down(im)


def build(out):
    S = MySkin(False, out)
    ACCH = hexa(ACC)
    S.img("hit.png", transparent(8, 8))
    for on in (0, 1):
        t = "on" if on else "off"
        S.img("arL_%s.png" % t, arrow(True, on)); S.img("arR_%s.png" % t, arrow(False, on))
    shutil.copy(os.path.join(HERE, "knob_uni.png"), os.path.join(out, "knob_uni.png"))
    for on in (0, 1):
        t = "on" if on else "off"
        S.img("star_%s.png" % t, star(bool(on)))
        S.img("favonly_%s.png" % t, chip("FAVS ONLY", bool(on), 140, 48, YE, 16))
        S.img("selbox_%s.png" % t, selbox_img(170, 48, ACC, bool(on)))
    S.defs.append(("selbox", selbox_def(ACC, 170)))
    S.img("row_on.png", sel_overlay(1234, 48, ACC, True)); S.img("row_off.png", sel_overlay(1234, 48, ACC, False))
    S.img("prow_on.png", sel_overlay(1234, 48, VI, True)); S.img("prow_off.png", sel_overlay(1234, 48, VI, False))

    # knob cell: name, value, knob, focus rectangle
    S.defs.append(("kc", {"version": 2,
        "actions": [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""}],
        "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "0", "image": ""}, "unfocussed": {"version": 1, "colour": "0", "image": ""}},
        "ignoreMousePresses": False, "disableCoarseDataWheel": False,
        "componentsData": [
            {**entry("focus", "Focus", {"version": 1, "backgroundColour": "19ffffff", "outlineColour": ACCH, "backgroundInset": 2.0, "outlineThickness": 1.0}, (0, 0, 278, 107)),
             "bounds": {**bounds(0, 0, 278, 107), "whenVisible": "WhenFocussed"}},
            entry("knob", "Knob", {"version": 2, "knobType": "FilmStrip", "filmStrip": "knob_uni.png", "numFrames": 127, "invert": False, "handleName": "Data"}, (12, 8, 90, 90)),
            label("Name", None, (112, 8, 160, 44), 22, hexa(DM), "left verticallyCentred", False),
            label("Value", None, (112, 54, 160, 44), 28, hexa(TX), "left verticallyCentred")]}))

    # ---------------------------------------------------------------- KEYS (search + sort)
    def d_keys(d):
        rr(d, [23, 8, 1257, 74], 4, fill=PN, outline=BD)
        text(d, (23, 531), "SORT INSTRUMENTS", 15, LB, "lm", spacing=1.5); text(d, (23, 593), "SORT PRESETS", 15, LB, "lm", spacing=1.5)
    S.img("bg_keys.png", page_bg(d_keys))
    EK = [entry("keysbg", "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": "bg_keys.png"}, (0, 0, 1280, 628), 0),
          label("Name", P("Keys Info"), (40, 8, 560, 66), 40, hexa(TX)), label("Value", P("Keys Info"), (600, 8, 300, 66), 22, hexa(LB), "right verticallyCentred", False)]
    S.img("kdone_on.png", chip("DONE", True, 150, 50, ACC, 20)); S.img("kdone_off.png", chip("DONE", False, 150, 50, ACC, 20))
    EK.append(button(P("Keys Done"), "kdone_on.png", "kdone_off.png", (1100, 16, 150, 50)))
    rows = [("0123456789", "Key %s"), ("QWERTYUIOP", "Key %s"), ("ASDFGHJKL", "Key %s"), ("ZXCVBNM", "Key %s")]
    for ri, (row, fmt) in enumerate(rows):
        x0 = 23 + (10 - len(row)) * 62
        for ci, ch in enumerate(row):
            S.img("key_%s_on.png" % ch, chip(ch, True, 112, 72, ACC, 32)); S.img("key_%s_off.png" % ch, chip(ch, False, 112, 72, ACC, 32))
            EK.append(button(P(fmt % ch), "key_%s_on.png" % ch, "key_%s_off.png" % ch, (x0 + ci * 124, 86 + ri * 80, 112, 72)))
    y4 = 86 + 4 * 80
    for t, nm, x, w, col in [("SPACE", "Key Space", 300, 520, ACC), ("DELETE", "Key Delete", 835, 200, OR), ("CLEAR", "Key Clear", 1047, 200, OR)]:
        S.img("kk_%s_on.png" % nm.replace(" ", ""), chip(t, True, w, 72, col, 24)); S.img("kk_%s_off.png" % nm.replace(" ", ""), chip(t, False, w, 72, col, 24))
        EK.append(button(P(nm), "kk_%s_on.png" % nm.replace(" ", ""), "kk_%s_off.png" % nm.replace(" ", ""), (x, y4, w, 72)))
    S.img("ksv_on.png", chip("SAVE PRESET", True, 265, 72, OR, 22)); S.img("ksv_off.png", chip("SAVE PRESET", False, 265, 72, OR, 22))
    EK.append(button(P("Save Preset"), "ksv_on.png", "ksv_off.png", (23, y4, 265, 72)))
    for (par, names, y) in [("Sort", ["NAME", "MAKER", "FAVS FIRST"], 520), ("Preset Sort", ["ORIGINAL", "NAME", "FAVS FIRST"], 582)]:
        for i, t in enumerate(names):
            S.img("so_%s_%d_on.png" % (par[0], i), chip(t, True, 300, 50, YE, 18)); S.img("so_%s_%d_off.png" % (par[0], i), chip(t, False, 300, 50, YE, 18))
            EK.append(button(P(par), "so_%s_%d_on.png" % (par[0], i), "so_%s_%d_off.png" % (par[0], i), (300 + i * 312, y - 14 if y == 520 else y - 14, 300, 50), i, 3))

    def gate(entries, idx):
        out = []
        for e in entries:
            e = dict(e); bd = dict(e["bounds"]); bd["version"] = 2; bd["showWhenDataModelInvalid"] = "Hide"
            bd["additionalInvalidatingHandles"] = ["IndexedEnabling/%d/2/Parameter %d" % (idx, P("Keys Open"))]; e["bounds"] = bd; out.append(e)
        return out
    def icon_chip(kind, on, w, h, col):
        im = canvas(w, h); d = ImageDraw.Draw(im)
        rr(d, [1, 1, w - 1, h - 1], 4, fill=col if on else BT, outline=None if on else BD, width=1)
        c = (8, 9, 12) if on else (200, 206, 220); k = SS; cx, cy_ = w / 2, h / 2
        if kind == "loupe":
            d.ellipse([(cx - 15) * k, (cy_ - 17) * k, (cx + 9) * k, (cy_ + 7) * k], outline=c, width=int(4 * k))
            d.line([(cx + 6) * k, (cy_ + 4) * k, (cx + 18) * k, (cy_ + 16) * k], fill=c, width=int(6 * k))
        else:
            d.rectangle([(cx - 15) * k, (cy_ - 15) * k, (cx + 15) * k, (cy_ + 15) * k], outline=c, width=int(3 * k))
            d.rectangle([(cx - 8) * k, (cy_ - 15) * k, (cx + 7) * k, (cy_ - 5) * k], fill=c)
            d.rectangle([(cx - 9) * k, (cy_ + 3) * k, (cx + 9) * k, (cy_ + 15) * k], outline=c, width=int(2 * k))
        return down(im)
    for kind, col in (("loupe", ACC), ("floppy", OR)):
        S.img("ic_%s_on.png" % kind, icon_chip(kind, True, 80, 48, col)); S.img("ic_%s_off.png" % kind, icon_chip(kind, False, 80, 48, col))

    # ---------------------------------------------------------------- SOUND
    def d_sound(d):
        rr(d, [23, 8, 700, 56], 4, fill=PN, outline=BD); d.rectangle([23 * SS, 8 * SS, 29 * SS, 56 * SS], fill=ACC)
        rr(d, [715, 8, 1257, 56], 4, fill=PN, outline=BD)
        text(d, (733, 20), "PLAYING", 13, LB, "lm", spacing=1.5)
        list_rows(d, 112, ACC)
    S.img("bg_sound.png", page_bg(d_sound))
    S.img("lednull.png", transparent(4, 4))
    E = [label("Name", P("Status"), (45, 8, 330, 48), 28, ACCH), label("Value", P("Status"), (380, 8, 316, 48), 22, hexa(DM), "right verticallyCentred", False),
         label("Name", P("Loaded"), (733, 22, 380, 34), 28, hexa(TX))]
    S.img("btn_open_on.png", chip("OPEN ON MAC", True, 130, 40, ACC, 15)); S.img("btn_open_off.png", chip("OPEN ON MAC", False, 130, 40, ACC, 15))
    E.append(button(P("Open on Mac"), "btn_open_on.png", "btn_open_off.png", (1118, 12, 130, 40)))
    for i in range(8):
        y = 112 + i * 54
        E += [label("Name", P("AU Row %d" % (i + 1)), (100, y, 705, 48), 30, hexa(TX)),
              label("Value", P("AU Row %d" % (i + 1)), (820, y, 420, 48), 22, hexa(DM), "right verticallyCentred", True, "Upper Case"),
              button(P("Selected Row"), "row_on.png", "row_off.png", (23, y, 1234, 48), i, 8),
              hit(P("AU Row %d" % (i + 1)), (23, y, 1234, 48)),
              button(P("Star %d" % (i + 1)), "star_on.png", "star_off.png", (36, y, 56, 48))]
    E += [label("Name", P("Link Banner"), (30, 58, 460, 30), 26, hexa(ACC), "left verticallyCentred", False),
          label("Value", P("Link Banner"), (490, 58, 450, 30), 21, hexa(DM), "right verticallyCentred", True, "Upper Case")]
    E += [label("Name", P("Search Info"), (30, 87, 560, 24), 21, hexa(LB), "left verticallyCentred"), label("Value", P("Search Info"), (600, 87, 340, 24), 21, hexa(DM), "right verticallyCentred", False)]
    E += [selbox(P("Cursor"), P("Selected Row"), P("Load"), P("Selection Info"), (957, 58, 170, 48)), label("Name", P("Selection Info"), (1133, 58, 124, 48), 24, hexa(TX), "right verticallyCentred")]
    E.append(button(P("Favs Only"), "favonly_on.png", "favonly_off.png", (343, 565, 140, 48)))
    for nm, t, w, x, col in [("Rescan", "RESCAN", 150, 23, GY), ("Unload", "UNLOAD", 150, 183, GY)]:
        S.img("btn_%s_on.png" % nm, chip(t, True, w, 48, col, 18)); S.img("btn_%s_off.png" % nm, chip(t, False, w, 48, col, 18))
        E.append(button(P(nm), "btn_%s_on.png" % nm, "btn_%s_off.png" % nm, (x, 565, w, 48)))
    S.img("load_on.png", load_btn("LOAD  (Q-LINK 9)", True, 307, 48, ACC)); S.img("load_off.png", load_btn("LOAD  (Q-LINK 9)", False, 307, 48, ACC))
    E += [button(P("Load"), "load_on.png", "load_off.png", (493, 565, 307, 48)), button(P("Open Search Inst"), "ic_loupe_on.png", "ic_loupe_off.png", (815, 565, 80, 48)),
          button(P("Page Up"), "arL_on.png", "arL_off.png", (985, 565, 48, 48)), label("Value", P("Page Up"), (1038, 565, 170, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
          button(P("Page Down"), "arR_on.png", "arR_off.png", (1209, 565, 48, 48))]
    E = gate(E, 0) + gate(EK, 1)
    S.tab("SOUND", 0, 0, "bg_sound.png", E, {13: P("QL Selection"), 9: P("Load")}, [], "Column")

    # ---------------------------------------------------------------- PRESETS
    def d_pre(d):
        rr(d, [23, 8, 700, 56], 4, fill=PN, outline=BD); d.rectangle([23 * SS, 8 * SS, 29 * SS, 56 * SS], fill=VI)
        list_rows(d, 112, VI)
        text(d, (215, 589), "TAP A ROW = LOAD   -   STAR = FAVOURITE", 16, LB, "lm", spacing=1.5)
    S.img("bg_presets.png", page_bg(d_pre))
    E = [label("Name", P("Loaded"), (45, 8, 330, 48), 28, hexa(TX)), label("Name", P("Preset"), (380, 8, 316, 48), 24, hexa(VI), "right verticallyCentred")]
    S.img("btn_sync_on.png", chip("SYNC KNOBS FROM MAC", True, 280, 40, VI, 15)); S.img("btn_sync_off.png", chip("SYNC KNOBS FROM MAC", False, 280, 40, VI, 15))
    E += [button(P("Prev Preset"), "arL_on.png", "arL_off.png", (730, 12, 48, 40)), button(P("Next Preset"), "arR_on.png", "arR_off.png", (785, 12, 48, 40)),
          button(P("Sync From Mac"), "btn_sync_on.png", "btn_sync_off.png", (977, 12, 280, 40))]
    for i in range(8):
        y = 112 + i * 54
        E += [label("Value", P("Preset %d" % (i + 1)), (45, y, 60, 48), 22, hexa(LB), "left verticallyCentred", False),
              label("Name", P("Preset %d" % (i + 1)), (160, y, 1080, 48), 30, hexa(TX)),
              button(P("Current Preset Row"), "prow_on.png", "prow_off.png", (23, y, 1234, 48), i + 1, 9),
              hit(P("Preset %d" % (i + 1)), (23, y, 1234, 48)),
              button(P("Pstar %d" % (i + 1)), "star_on.png", "star_off.png", (83, y, 56, 48))]
    E += [label("Name", P("Link Banner"), (30, 58, 460, 30), 26, hexa(ACC), "left verticallyCentred", False),
          label("Value", P("Link Banner"), (490, 58, 450, 30), 21, hexa(DM), "right verticallyCentred", True, "Upper Case")]
    E += [label("Name", P("Preset Search Info"), (30, 87, 560, 24), 21, hexa(LB), "left verticallyCentred"), label("Value", P("Preset Search Info"), (600, 87, 340, 24), 21, hexa(DM), "right verticallyCentred", False)]
    E += [entry("selbox", "selbox", {"version": 1, "handleName": "Data"}, (957, 58, 170, 48), P("Preset Cursor"), focus="Yes"), label("Name", P("Preset Selection Info"), (1133, 58, 124, 48), 24, hexa(TX), "right verticallyCentred"),
          button(P("Preset Favs Only"), "favonly_on.png", "favonly_off.png", (830, 565, 140, 48)),
          button(P("Open Search Pre"), "ic_loupe_on.png", "ic_loupe_off.png", (23, 565, 80, 48)), button(P("Open Name"), "ic_floppy_on.png", "ic_floppy_off.png", (113, 565, 80, 48)),
          button(P("Preset Page Up"), "arL_on.png", "arL_off.png", (985, 565, 48, 48)), label("Value", P("Preset Page Up"), (1038, 565, 170, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
          button(P("Preset Page Down"), "arR_on.png", "arR_off.png", (1209, 565, 48, 48))]
    E = gate(E, 0) + gate(EK, 1)
    S.tab("PRESETS", 1, 0, "bg_presets.png", E, {13: P("QL Preset Selection")}, [], "Column")

    # ---------------------------------------------------------------- PARAMS 1-16 ... 49-64
    XS = [23, 343, 663, 983]; YS = [45, 196, 346, 497]
    qb = ["%d 35 298 579" % (x - 10) for x in XS]
    for page in range(4):
        def d_knobs(d, page=page):
            rr(d, [23, 4, 1257, 38], 4, fill=PN, outline=BD)
            text(d, (40, 21), "PARAMETERS %d - %d" % (page * 16 + 1, page * 16 + 16), 15, LB, "lm", spacing=2)
            for c in range(4):
                for r in range(4):
                    x, y = XS[c], YS[r]
                    rr(d, [x, y, x + 278, y + 107], 4, fill=PN, outline=BD)
                    d.rectangle([x * SS, y * SS, (x + 5) * SS, (y + 107) * SS], fill=(ACC if page % 2 == 0 else VI))
        S.img("bg_knobs%d.png" % page, page_bg(d_knobs))
        E = [label("Name", P("Loaded"), (300, 4, 420, 30), 20, hexa(TX), "left verticallyCentred"), label("Name", P("Preset"), (730, 4, 400, 30), 20, hexa(VI), "left verticallyCentred")]
        qmap = {}
        for c in range(4):
            for r in range(4):
                k = page * 16 + c * 4 + r
                E.append(entry("kc", "kc", {"version": 1, "handleName": "Data"}, (XS[c], YS[r], 278, 107), K0 + k, focus="Yes"))
                qmap[13 - 4 * r + c] = K0 + k
        S.tab("PARAMS %d" % (page + 1), 2, page, "bg_knobs%d.png" % page, E, qmap, qb, "Column")

    # ---------------------------------------------------------------- LINK
    def d_link(d):
        rr(d, [23, 8, 1257, 62], 4, fill=PN, outline=BD); text(d, (40, 35), "BUFFER", 16, LB, "lm", spacing=2)
        rr(d, [23, 70, 1257, 124], 4, fill=PN, outline=BD); text(d, (40, 97), "OUTPUT", 16, LB, "lm", spacing=2)
        text(d, (740, 97), "MIX" if FX else "REPORT LATENCY", 16 if FX else 13, LB, "lm", spacing=2 if FX else 1.2)
        for i in range(10):
            y = 134 + i * 42
            rr(d, [23, y, 1257, y + 38], 3, fill=PN, outline=BD)
            text(d, (40, y + 19), LBL[i][0], 14, LB, "lm", spacing=1)
    S.img("bg_link.png", page_bg(d_link))
    E = []
    for i, t in enumerate(["6", "10", "16", "24", "32", "48", "64", "96", "128", "192"]):
        S.img("buf_%d_on.png" % i, chip(t + " ms", True, 96, 44, OR, 17)); S.img("buf_%d_off.png" % i, chip(t + " ms", False, 96, 44, OR, 17))
        E.append(button(P("Buffer"), "buf_%d_on.png" % i, "buf_%d_off.png" % i, (160 + i * 108, 17, 96, 44), i, 10))
    E += [label("Value", P("Output"), (160, 72, 110, 50), 26, hexa(TX), "right verticallyCentred"),
          entry("slider", "Slider", {"version": 2, "sliderType": "ColourBar", "direction": "Horizontal", "backgroundColour": "ff12141a", "outlineColour": "ff46506a", "valueColour": hexa(OR), "isBipolar": False, "handleName": "Data"},
                (285, 80, 430, 36), P("Output"), focus="Yes")]
    if FX:
        E += [label("Value", P("Mix"), (800, 72, 100, 50), 26, hexa(TX), "right verticallyCentred"),
              entry("slider", "Slider", {"version": 2, "sliderType": "ColourBar", "direction": "Horizontal", "backgroundColour": "ff12141a", "outlineColour": "ff46506a", "valueColour": hexa(VI), "isBipolar": False, "handleName": "Data"},
                    (915, 80, 325, 36), P("Mix"), focus="Yes")]
        S.img("auto_on.png", chip("AUTO REFRESH", True, 150, 48, ACC, 14)); S.img("auto_off.png", chip("AUTO REFRESH", False, 150, 48, ACC, 14))
        E.append(button(P("Auto Refresh"), "auto_on.png", "auto_off.png", (387, 568, 150, 48)))
    else:
        for i, t in enumerate(["OFF", "ON"]):
            S.img("lat_%d_on.png" % i, chip(t, True, 70, 40, ACC, 16)); S.img("lat_%d_off.png" % i, chip(t, False, 70, 40, ACC, 16))
            E.append(button(P("Report Latency"), "lat_%d_on.png" % i, "lat_%d_off.png" % i, (900 + i * 76, 77, 70, 40), i, 2))
        S.img("auto_on.png", chip("AUTO REFRESH", True, 150, 40, ACC, 14)); S.img("auto_off.png", chip("AUTO REFRESH", False, 150, 40, ACC, 14))
        E.append(button(P("Auto Refresh"), "auto_on.png", "auto_off.png", (1070, 77, 150, 40)))
    for i in range(10):
        y = 134 + i * 42
        E += [label("Name", P("Diag %d" % (i + 1)), (460, y, 400, 38), 22, hexa(TX), "left verticallyCentred"), label("Value", P("Diag %d" % (i + 1)), (870, y, 380, 38), 19, hexa(DM), "left verticallyCentred", False)]
    for nm, t, x in [("Refresh", "REFRESH", 23), ("Reset Stats", "RESET STATS", 205)]:
        S.img("btn_%s_on.png" % nm.replace(" ", ""), chip(t, True, 170, 48, GY, 18)); S.img("btn_%s_off.png" % nm.replace(" ", ""), chip(t, False, 170, 48, GY, 18))
        E.append(button(P(nm), "btn_%s_on.png" % nm.replace(" ", ""), "btn_%s_off.png" % nm.replace(" ", ""), (x, 568, 170, 48)))
    S.tab("LINK", 3, 0, "bg_link.png", E, ({13: P("Output"), 14: P("Mix")} if FX else {13: P("Output")}), [], "Column")

    S.write()


if __name__ == "__main__":
    out = sys.argv[1]
    if len(sys.argv) > 2:
        got = [p["name"] for p in json.load(open(sys.argv[2]))["params"]]
        assert got == NAMES, "parameter order mismatch: %s" % [(i, a, b) for i, (a, b) in enumerate(zip(got, NAMES)) if a != b][:6]
        print("parameter order OK (%d)" % len(got))
    build(out); print("skin written to", out)
