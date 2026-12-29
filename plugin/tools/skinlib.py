#!/usr/bin/env python3
"""make_skin.py - hand-written MPC skin for Loader / Loader FX 1.2.2 (TUI.json, Q-Links.json, PNGs).

usage: make_skin.py inst|fx <out skins dir> [params.json to cross-check parameter order]
Pages (function keys): BROWSE (LIST and TILES sub-pages), PLAY, PRESETS, FAVS, KEYS, SETUP.
Palette and card layout follow the OdyssOS plugin browser (dark cards, 6 px accent strip, caps maker line);
the MPC only has the Titillium Web and Roboto fonts, so OdyssOS's Barlow cannot be reproduced.
All text that changes (plugin names, settings, preset names) comes from Label components bound to parameters.
"""
import json, os, shutil, sys
from PIL import Image, ImageDraw, ImageFont

TOOLS = os.environ.get("SDK_TOOLS", "/home/user/inmusic-software/mpc-plugin-builder-sdk/tools")
FONT = TOOLS + "/fonts/TitilliumWeb-SemiBold.ttf"
FONTB = TOOLS + "/fonts/TitilliumWeb-Bold.ttf"
FONTR = TOOLS + "/fonts/TitilliumWeb-Regular.ttf"
W, H = 1280, 628
# OdyssOS dark palette
BG = (8, 9, 12); PN = (16, 18, 23); BD = (35, 40, 51); TX = (242, 244, 248); DM = (168, 177, 194); LB = (114, 123, 141)
TQ = (56, 198, 244); OR = (255, 106, 19); VI = (150, 110, 230); YE = (255, 200, 60); GY = (54, 61, 77); BT = (24, 27, 34)
SS = 3
QMAX = 4


def font(sz, bold=True): return ImageFont.truetype(FONTB if bold else FONTR, int(sz * SS))
def hexa(c, a=255): return "%02x%02x%02x%02x" % (a, c[0], c[1], c[2])


# ------------------------------------------------------------------ parameter order (mirror of loader_plugin.h)
CUR_STEPS, PCUR_STEPS, FCUR_STEPS, QL_STEPS = 256, 1024, 256, 128


FX_BUILD = len(sys.argv) > 1 and sys.argv[1] == "fx"


def param_names():
    n = ["Output"]
    n += ["Plugin %d" % i for i in range(1, 9)]
    n += ["Star %d" % i for i in range(1, 9)]
    n += ["Page Up", "Page Down", "Filter", "Sort", "Maker", "Maker Prev", "Maker Next", "Search", "Rescan", "Unload", "Favourite", "Loaded"]
    n += [chr(65 + i) for i in range(26)] + ["Space", "Delete", "Clear"]
    n += ["Preset %d" % i for i in range(1, 9)]
    n += ["Pstar %d" % i for i in range(1, 9)]
    n += ["Preset Page Up", "Preset Page Dn", "Folder", "Folder Prev", "Folder Next", "Prev Preset", "Next Preset", "Fav Preset", "Save Preset", "Preset"]
    n += ["Knob %d" % i for i in range(1, 9)]
    n += ["Bank", "Bank Prev", "Bank Next", "Bypass"]
    n += ["Selection", "Selected Row", "Load", "Selection Info", "Preset Selection", "Selected Preset Row", "Load Preset", "Preset Selection Info"]
    n += ["Favourite %d" % i for i in range(1, 9)]
    n += ["Fstar %d" % i for i in range(1, 9)]
    n += ["Fav Page Up", "Fav Page Dn", "Fav Selection", "Fav Selected Row", "Load Favourite", "Fav Selection Info"]
    n += ["Favourites Only", "Preset Favourites Only", "Preset View", "Preset Back", "Cursor Debug", "QL Selection", "QL Preset Selection", "QL Fav Selection"]
    if not FX_BUILD:
        n += ["Panel", "Panel Info"] + ["Param %d" % i for i in range(1, 257)] + ["QL %d.%d" % (i // 16 + 1, i % 16 + 1) for i in range(112)]
    return n


NAMES = param_names()
def P(name): return NAMES.index(name)


# ------------------------------------------------------------------ image helpers
def canvas(w, h, color=None):
    return Image.new("RGBA", (w * SS, h * SS), color or (0, 0, 0, 0))
def down(im): return im.resize((im.width // SS, im.height // SS), Image.LANCZOS)
def rr(d, box, r, fill=None, outline=None, width=1):
    d.rounded_rectangle([int(v * SS) for v in box], int(r * SS), fill=fill, outline=outline, width=int(width * SS))
def text(d, xy, s, sz, fill, anchor="la", bold=True, spacing=0):
    if spacing:
        x = xy[0] * SS
        total = sum(font(sz, bold).getlength(c) + spacing * SS for c in s) - spacing * SS
        if anchor[0] == "m": x -= total / 2
        elif anchor[0] == "r": x -= total
        for c in s:
            d.text((x, xy[1] * SS), c, font=font(sz, bold), fill=fill, anchor="l" + anchor[1]); x += font(sz, bold).getlength(c) + spacing * SS
    else:
        d.text((xy[0] * SS, xy[1] * SS), s, font=font(sz, bold), fill=fill, anchor=anchor)


def star(on, size=48, big=False):
    import math
    im = canvas(size, size); d = ImageDraw.Draw(im)
    cx = cy = size / 2; pts = []
    for i in range(10):
        r = size * (0.42 if big else 0.40) if i % 2 == 0 else size * 0.18
        a = -math.pi / 2 + i * math.pi / 5
        pts.append(((cx + r * math.cos(a)) * SS, (cy + r * math.sin(a)) * SS))
    if on: d.polygon(pts, fill=YE)
    else: d.polygon(pts, outline=GY, fill=None, width=int(2.2 * SS)); d.line(pts + [pts[0]], fill=LB, width=int(2.4 * SS), joint="curve")
    return down(im)


def star_chip(on, w=64, h=48):
    im = canvas(w, h); d = ImageDraw.Draw(im)
    rr(d, [1, 1, w - 1, h - 1], 4, fill=BT, outline=YE if on else GY, width=2 if on else 1)
    st = star(on, 40, True).resize((40 * SS, 40 * SS))
    im.alpha_composite(st, (int((w - 40) / 2 * SS), int((h - 40) / 2 * SS)))
    return down(im)


def arrow(left, on, size=48):
    im = canvas(size, size); d = ImageDraw.Draw(im)
    rr(d, [1, 1, size - 1, size - 1], 4, fill=GY if on else BT, outline=BD, width=1)
    c = TQ if on else DM
    pts = [(0.60, 0.25), (0.35, 0.50), (0.60, 0.75)] if left else [(0.40, 0.25), (0.65, 0.50), (0.40, 0.75)]
    d.polygon([(x * size * SS, y * size * SS) for x, y in pts], fill=c)
    return down(im)


def chip(label, on, w, h, color=TQ, sz=18):
    im = canvas(w, h); d = ImageDraw.Draw(im)
    rr(d, [1, 1, w - 1, h - 1], 4, fill=color if on else BT, outline=None if on else BD, width=1)
    text(d, (w / 2, h / 2 + 1), label, sz, (8, 9, 12) if on else DM, "mm", spacing=1)
    return down(im)


def load_btn(label, on, w, h, color):
    im = canvas(w, h); d = ImageDraw.Draw(im)
    c = tuple(min(255, int(v * (1.0 if on else 0.82))) for v in color)
    rr(d, [1, 1, w - 1, h - 1], 4, fill=c)
    text(d, (w / 2, h / 2 + 1), label, 22, (8, 9, 12), "mm", spacing=2)
    return down(im)


def sel_overlay(w, h, color, on):
    """Highlight of the selected row / tile (radio button image)."""
    im = canvas(w, h); d = ImageDraw.Draw(im)
    if on:
        rr(d, [0, 0, w, h], 4, fill=color + (46,), outline=color, width=2)
    return down(im)


def transparent(w, h): return Image.new("RGBA", (w, h), (0, 0, 0, 0))


def selbox_img(w, h, color, focused):
    im = canvas(w, h); d = ImageDraw.Draw(im)
    rr(d, [1, 1, w - 1, h - 1], 4, fill=PN, outline=color if focused else BD, width=3 if focused else 1)
    text(d, (14, h / 2 + 1), "SELECT", 15, color if focused else LB, "lm", spacing=1.5)
    text(d, (w - 12, h / 2 + 1), "", 15, LB, "rm")
    return down(im)


# ------------------------------------------------------------------ JSON helpers
def style(sz, color, just="left verticallyCentred", bold=True, case="Original"):
    return {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "SemiBold" if bold else "Regular", "height": float(sz)},
            "colour": color, "justification": just, "case": case}


def bounds(x, y, w, h, focus="No"):
    return {"version": 1, "acceptsHWFocus": focus, "showWhenDataModelInvalid": "Show", "whenVisible": "Always", "boundsType": "Absolute", "bounds": "%d %d %d %d" % (x, y, w, h)}


def entry(name, ctype, data, b, param=None, focus="No", remap=None):
    m = [] if param is None else [{"key": "Data", "value": "Parameter %d" % param}]
    for k, v in (remap or []): m.append({"key": k, "value": "Parameter %d" % v})
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": ctype, "data": data},
            "handle remapping": {"version": 1, "map": m}, "bounds": bounds(*b, focus=focus)}


def label(kind, param, b, sz, color, just="left verticallyCentred", bold=True, case="Original"):
    return entry(kind.lower(), "Label", {"version": 1, "textStyle": style(sz, color, just, bold, case), "type": kind, "handleName": "Data"}, b, param)


def button(param, on, off, b, bid=1, grp=1):
    return entry("btn", "Button", {"version": 2, "onImage": on, "offImage": off, "buttonId": bid, "numButtonsInGroup": grp,
                                   "handleName": "Data", "gestureBehaviour": "Instant"}, b, param)


def hit(param, b): return button(param, "hit.png", "hit.png", b)


def selinfo(info, b):
    """Position text of a selection box ("6 / 38"): a Label on top of the box's right end (it also covers the box's wheel slider)."""
    x, y, w, h = b
    return label("Name", info, (x + 150, y, w - 150, h), 26, hexa(TX), "right verticallyCentred")


def selbox(cursor, selrow_unused, load, info, b):
    """Focusable box: the data wheel changes `cursor`, a wheel click presses `load`, the Q-Link action selects the Q-Link bank."""
    return entry("selbox", "selbox", {"version": 1, "handleName": "Data"}, b, cursor, focus="Yes", remap=[("Load", load)])


def acc_hex(c): return hexa(c)


def selbox_def(color, w=300):
    acts = [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""},
            {"version": 1, "onAction": "Enter Pressed", "handler": "Toggle Switch", "handleName": "Load", "additionalData": ""}]
    children = [
        {"version": 2, "componentData": {"version": 1, "name": "wheel", "type": "Slider",
                                         "data": {"version": 2, "sliderType": "ColourBar", "direction": "Horizontal", "backgroundColour": "ff101217", "outlineColour": "ff101217",
                                                  "valueColour": "ff101217", "isBipolar": False, "handleName": "Data"}},
         "handle remapping": {"version": 1, "map": []}, "bounds": bounds(w - 48, 0, 48, 48)}]
    return {"version": 2, "actions": acts,
            "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "0", "image": "selbox_on.png"},
                               "unfocussed": {"version": 1, "colour": "0", "image": "selbox_off.png"}},
            "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": children}


class Skin:
    def __init__(self, fx, out):
        self.fx = fx; self.out = out; self.images = {}; self.tabs = []; self.qlinks = []; self.defs = []
        os.makedirs(out, exist_ok=True)

    def img(self, name, im):
        self.images[name] = im; im.save(os.path.join(self.out, name))
        return name

    def tab(self, name, fn, sub, bgname, entries, qmap=None, qbounds=None, bank="RowTopDown"):
        self.tabs.append({"version": 1, "tabName": name, "fnKeyIndex": fn, "fnKeySubIndex": sub,
                          "componentDefinition": {"version": 2, "actions": [],
                              "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "ff08090c", "image": bgname},
                                                 "unfocussed": {"version": 1, "colour": "ff08090c", "image": bgname}},
                              "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": entries},
                          "qlinkBoundsData": qbounds or []})
        q = {"Q-Link %d" % i: -1 for i in range(1, 17)}
        for k, v in (qmap or {}).items(): q["Q-Link %d" % k] = v
        self.qlinks.append({"Tab": fn + 1, "SubTab": sub + 1, "Bank Direction": bank, "Q-Links": q})

    def write(self):
        num = lambda n: [str(i + 1) for i in range(n)]
        rows8 = [str(i + 1) for i in range(8)]
        repl = [{"key": "Parameter %d" % P("Sort"), "value": ["Name", "Maker", "Newest"]},
                {"key": "Parameter %d" % P("Filter"), "value": ["All", "Recent"]},
                {"key": "Parameter %d" % P("Selection"), "value": num(CUR_STEPS)},
                {"key": "Parameter %d" % P("QL Selection"), "value": num(QL_STEPS)},
                {"key": "Parameter %d" % P("QL Preset Selection"), "value": num(QL_STEPS)},
                {"key": "Parameter %d" % P("QL Fav Selection"), "value": num(QL_STEPS)},
                {"key": "Parameter %d" % P("Selected Row"), "value": rows8},
                {"key": "Parameter %d" % P("Preset Selection"), "value": num(PCUR_STEPS)},
                {"key": "Parameter %d" % P("Selected Preset Row"), "value": rows8},
                {"key": "Parameter %d" % P("Fav Selection"), "value": num(FCUR_STEPS)},
                {"key": "Parameter %d" % P("Fav Selected Row"), "value": rows8},
                {"key": "Parameter %d" % P("Preset View"), "value": ["All", "Folders"]}]
        comp = {"version": 1, "componentDefinitions": {"version": 2, "importFiles": [],
                                                       "localComponentDefinitions": [{"key": k, "value": v} for k, v in self.defs]},
                "replacementStrings": repl, "info": {"version": 1, "type": "CompleteDescription"}, "tabs": self.tabs}
        json.dump({"pageData": comp}, open(self.out + "/TUI.json", "w"), indent=1)
        prog = {"Q-Link %d" % i: (P("Knob 1") + i - 1 if i <= 8 else -1) for i in range(1, 17)}
        json.dump({"version": 4, "info": {"version": 1, "type": "CompleteDescription"},
                   "Screen Mode Q-Links": {"version": 4, "map": self.qlinks}, "Program Mode Q-Links": prog},
                  open(self.out + "/Q-Links.json", "w"), indent=1)


# ------------------------------------------------------------------ page backgrounds
def page_bg(draw_fn):
    im = canvas(W, H, BG + (255,)); d = ImageDraw.Draw(im)
    draw_fn(d)
    return down(im).convert("RGB")


def card(d, box, color):
    """OdyssOS card: dark fill, 1 px border, 6 px accent strip on the left."""
    x0, y0, x1, y1 = box
    rr(d, box, 3, fill=PN, outline=BD, width=1)
    d.rectangle([x0 * SS, (y0 + 1) * SS, (x0 + 6) * SS, (y1 - 1) * SS], fill=color)


def list_rows(d, y0, color, n=8):
    for i in range(n): card(d, [23, y0 + i * 54, 1257, y0 + i * 54 + 48], color)


def hint(d, x, y, lines, sz=17):
    for i, t in enumerate(lines): text(d, (x, y + i * 21), t, sz, LB, "lm", spacing=0.6)


def build(fx, out):
    S = Skin(fx, out)
    acc = VI if fx else TQ
    ACC = hexa(acc)
    S.img("hit.png", transparent(8, 8))
    for on in (0, 1):
        S.img("star_%s.png" % ("on" if on else "off"), star(on))
        S.img("arL_%s.png" % ("on" if on else "off"), arrow(True, on))
        S.img("arR_%s.png" % ("on" if on else "off"), arrow(False, on))
        S.img("favonly_%s.png" % ("on" if on else "off"), star_chip(bool(on)))
        S.img("selbox_%s.png" % ("on" if on else "off"), selbox_img(300, 48, acc, bool(on)))
    S.img("row_on.png", sel_overlay(1150, 48, acc, True)); S.img("row_off.png", sel_overlay(1150, 48, acc, False))
    S.img("tile_on.png", sel_overlay(298, 210, acc, True)); S.img("tile_off.png", sel_overlay(298, 210, acc, False))
    S.defs.append(("selbox", selbox_def(acc)))
    S.defs.append(("knobc", {"version": 2,
        "actions": [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""}],
        "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "0", "image": ""}, "unfocussed": {"version": 1, "colour": "0", "image": ""}},
        "ignoreMousePresses": False, "disableCoarseDataWheel": False,
        "componentsData": [
            {**entry("focus", "Focus", {"version": 1, "backgroundColour": "19ffffff", "outlineColour": acc_hex(acc), "backgroundInset": 4.0, "outlineThickness": 1.0}, (0, 0, 292, 216)),
             "bounds": {**bounds(0, 0, 292, 216), "whenVisible": "WhenFocussed"}},
            label("Name", None, (12, 12, 268, 34), 24, hexa(DM), "horizontallyCentred verticallyCentred", False),
            entry("knob", "Knob", {"version": 2, "knobType": "FilmStrip", "filmStrip": "knob_uni.png", "numFrames": 127, "invert": False, "handleName": "Data"}, (101, 56, 90, 90)),
            label("Value", None, (12, 156, 268, 48), 30, hexa(TX), "horizontallyCentred verticallyCentred")]}))

    # ---------------- BROWSE (shared top bar for the list and tiles sub-pages)
    def browse_top(E):
        E += [label("Name", P("Search"), (40, 8, 330, 48), 28, hexa(TX)), label("Value", P("Search"), (380, 8, 170, 48), 22, hexa(LB), "right verticallyCentred", False),
              hit(P("Search"), (23, 8, 537, 48))]
        for i, t in enumerate(["NAME", "MAKER", "NEWEST"]):
            S.img("sort_%d_on.png" % i, chip(t, True, 120, 48, acc, 18)); S.img("sort_%d_off.png" % i, chip(t, False, 120, 48, acc, 18))
            E.append(button(P("Sort"), "sort_%d_on.png" % i, "sort_%d_off.png" % i, (585 + i * 128, 8, 120, 48), i, 3))
        E += [button(P("Maker Prev"), "arL_on.png", "arL_off.png", (965, 8, 48, 48)), label("Value", P("Maker"), (1018, 8, 186, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
              button(P("Maker Next"), "arR_on.png", "arR_off.png", (1209, 8, 48, 48))]
        for i, (t, w, x) in enumerate([("ALL", 100, 23), ("RECENT", 130, 131)]):
            S.img("flt_%d_on.png" % i, chip(t, True, w, 48, OR, 18)); S.img("flt_%d_off.png" % i, chip(t, False, w, 48, OR, 18))
            E.append(button(P("Filter"), "flt_%d_on.png" % i, "flt_%d_off.png" % i, (x, 60, w, 48), i, 2))
        E.append(button(P("Favourites Only"), "favonly_on.png", "favonly_off.png", (269, 60, 64, 48)))
        E += [selbox(P("Selection"), P("Selected Row"), P("Load"), P("Selection Info"), (345, 60, 300, 48)), selinfo(P("Selection Info"), (345, 60, 300, 48))]
        S.img("load_on.png", load_btn("LOAD", True, 600, 48, acc)); S.img("load_off.png", load_btn("LOAD", False, 600, 48, acc))
        E.append(button(P("Load"), "load_on.png", "load_off.png", (657, 60, 600, 48)))

    def browse_bottom(E):
        S.img("btn_rescan_on.png", chip("RESCAN", True, 170, 48, GY, 18)); S.img("btn_rescan_off.png", chip("RESCAN", False, 170, 48, GY, 18))
        S.img("btn_unload_on.png", chip("UNLOAD", True, 170, 48, GY, 18)); S.img("btn_unload_off.png", chip("UNLOAD", False, 170, 48, GY, 18))
        E += [button(P("Rescan"), "btn_rescan_on.png", "btn_rescan_off.png", (23, 565, 170, 48)), button(P("Unload"), "btn_unload_on.png", "btn_unload_off.png", (205, 565, 170, 48)),
              button(P("Page Up"), "arL_on.png", "arL_off.png", (905, 565, 48, 48)), label("Value", P("Page Up"), (960, 565, 200, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
              button(P("Page Down"), "arR_on.png", "arR_off.png", (1209, 565, 48, 48))]

    BQ = {13: P("QL Selection"), 14: P("Filter"), 15: P("Sort"), 16: P("Maker"), 9: P("Output")}

    def d_browse(d):
        rr(d, [23, 8, 560, 56], 4, fill=PN, outline=BD)
        list_rows(d, 112, acc)
        hint(d, 395, 589, ["WHEEL / Q-LINK 1: SELECT     WHEEL CLICK or LOAD: LOAD", "BROWSE KEY AGAIN: LIST / TILES"])
    S.img("bg_browse.png", page_bg(d_browse))
    E = []
    browse_top(E)
    for i in range(8):
        y = 112 + i * 54
        E += [label("Name", P("Plugin %d" % (i + 1)), (45, y, 760, 48), 30, hexa(TX)),
              label("Value", P("Plugin %d" % (i + 1)), (820, y, 340, 48), 22, hexa(DM), "right verticallyCentred", True, "Upper Case"),
              button(P("Selected Row"), "row_on.png", "row_off.png", (23, y, 1150, 48), i, 8),
              button(P("Star %d" % (i + 1)), "star_on.png", "star_off.png", (1185, y, 60, 48))]
    browse_bottom(E)
    S.tab("LIST", 0, 0, "bg_browse.png", E, BQ, [], "RowTopDown")

    # tiles: 4 x 2 cards of 298 x 210
    TW, TH, GAP = 298, 210, 12

    def d_tiles(d):
        rr(d, [23, 8, 560, 56], 4, fill=PN, outline=BD)
        for i in range(8):
            r, c = divmod(i, 4); x = 24 + c * (TW + GAP); y = 112 + r * (TH + GAP)
            card(d, [x, y, x + TW, y + TH], acc)
        hint(d, 395, 589, ["WHEEL / Q-LINK 1: SELECT     WHEEL CLICK or LOAD: LOAD", "BROWSE KEY AGAIN: LIST / TILES"])
    S.img("bg_tiles.png", page_bg(d_tiles))
    E = []
    browse_top(E)
    for i in range(8):
        r, c = divmod(i, 4); x = 24 + c * (TW + GAP); y = 112 + r * (TH + GAP)
        E += [label("Name", P("Plugin %d" % (i + 1)), (x + 24, y + 20, TW - 40, 70), 32, hexa(TX)),
              label("Value", P("Plugin %d" % (i + 1)), (x + 24, y + 96, TW - 40, 34), 22, hexa(DM), "left verticallyCentred", True, "Upper Case"),
              button(P("Selected Row"), "tile_on.png", "tile_off.png", (x, y, TW, TH), i, 8),
              button(P("Star %d" % (i + 1)), "star_on.png", "star_off.png", (x + TW - 70, y + TH - 58, 60, 48))]
    browse_bottom(E)
    S.tab("TILES", 0, 1, "bg_tiles.png", E, BQ, [], "RowTopDown")

    # ---------------- PLAY
    def d_play(d):
        rr(d, [23, 8, 1257, 62], 4, fill=PN, outline=BD)
        for r in range(2):
            for c in range(4):
                x = 23 + c * 314; y = 74 + r * 230
                rr(d, [x, y, x + 292, y + 216], 4, fill=PN, outline=BD)
                d.rectangle([x * SS, y * SS, (x + 292) * SS, (y + 6) * SS], fill=(acc if r == 0 else OR))
        text(d, (23, 546), "BANK", 14, LB)
    S.img("bg_play.png", page_bg(d_play))
    E = [label("Name", P("Loaded"), (40, 8, 400, 54), 32, ACC),
         button(P("Prev Preset"), "arL_on.png", "arL_off.png", (470, 11, 48, 48)),
         label("Name", P("Preset"), (525, 8, 420, 54), 26, hexa(TX), "horizontallyCentred verticallyCentred"),
         button(P("Next Preset"), "arR_on.png", "arR_off.png", (950, 11, 48, 48)),
         button(P("Fav Preset"), "star_on.png", "star_off.png", (1190, 11, 48, 48))]
    for i in range(8):
        r, c = divmod(i, 4); x = 23 + c * 314; y = 74 + r * 230
        E += [entry("knobc", "knobc", {"version": 1, "handleName": "Data"}, (x, y, 292, 216), P("Knob %d" % (i + 1)), focus="Yes")]
    E += [button(P("Bank Prev"), "arL_on.png", "arL_off.png", (520, 566, 48, 48)), label("Value", P("Bank"), (575, 566, 130, 48), 24, hexa(TX), "horizontallyCentred verticallyCentred"),
          button(P("Bank Next"), "arR_on.png", "arR_off.png", (712, 566, 48, 48))]
    qb = ["23 68 1234 222", "23 298 1234 222"]
    S.tab("PLAY", 1, 0, "bg_play.png", E, {13: P("Knob 1"), 14: P("Knob 2"), 15: P("Knob 3"), 16: P("Knob 4"), 9: P("Knob 5"), 10: P("Knob 6"), 11: P("Knob 7"), 12: P("Knob 8")}, qb, "RowTopDown")
    shutil.copy(KNOB, os.path.join(out, "knob_uni.png"))

    # ---------------- PRESETS
    def d_pre(d):
        rr(d, [23, 8, 770, 56], 4, fill=PN, outline=BD)
        list_rows(d, 112, VI)
        hint(d, 23, 589, ["WHEEL / Q-LINK 1: SELECT     WHEEL CLICK or LOAD: LOAD LOAD ON A FOLDER OPENS IT"]) if False else hint(d, 23, 589, ["WHEEL / Q-LINK 1: SELECT     WHEEL CLICK or LOAD: LOAD PRESET / OPEN FOLDER     TAP A FOLDER: OPEN IT"])
    S.img("bg_presets.png", page_bg(d_pre))
    E = [label("Name", P("Search"), (40, 8, 500, 48), 28, hexa(TX)), hit(P("Search"), (23, 8, 747, 48))]
    E.append(button(P("Preset Favourites Only"), "favonly_on.png", "favonly_off.png", (785, 8, 64, 48)))
    S.img("btn_save_on.png", chip("SAVE USER PRESET", True, 260, 48, VI, 18)); S.img("btn_save_off.png", chip("SAVE USER PRESET", False, 260, 48, VI, 18))
    E.append(button(P("Save Preset"), "btn_save_on.png", "btn_save_off.png", (997, 8, 260, 48)))
    S.img("pload_on.png", load_btn("LOAD", True, 377, 48, VI)); S.img("pload_off.png", load_btn("LOAD", False, 377, 48, VI))
    for i, (t, w, x) in enumerate([("ALL", 90, 23), ("FOLDERS", 130, 121)]):
        S.img("pv_%d_on.png" % i, chip(t, True, w, 48, VI, 18)); S.img("pv_%d_off.png" % i, chip(t, False, w, 48, VI, 18))
        E.append(button(P("Preset View"), "pv_%d_on.png" % i, "pv_%d_off.png" % i, (x, 58, w, 48), i, 2))
    S.img("back_on.png", chip("< BACK", True, 100, 48, GY, 18)); S.img("back_off.png", chip("< BACK", False, 100, 48, GY, 18))
    E += [button(P("Preset Back"), "back_on.png", "back_off.png", (259, 58, 100, 48)),
          label("Value", P("Folder"), (367, 58, 195, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
          selbox(P("Preset Selection"), P("Selected Preset Row"), P("Load Preset"), P("Preset Selection Info"), (570, 58, 300, 48)), selinfo(P("Preset Selection Info"), (570, 58, 300, 48)),
          button(P("Load Preset"), "pload_on.png", "pload_off.png", (880, 58, 377, 48))]
    for i in range(8):
        y = 112 + i * 54
        E += [label("Name", P("Preset %d" % (i + 1)), (45, y, 760, 48), 30, hexa(TX)),
              label("Value", P("Preset %d" % (i + 1)), (820, y, 340, 48), 22, hexa(DM), "right verticallyCentred", True, "Upper Case"),
              button(P("Selected Preset Row"), "prow_on.png", "prow_off.png", (23, y, 1150, 48), i, 8),
              hit(P("Preset %d" % (i + 1)), (23, y, 1150, 48)),
              button(P("Pstar %d" % (i + 1)), "star_on.png", "star_off.png", (1185, y, 60, 48))]
    S.img("prow_on.png", sel_overlay(1150, 48, VI, True)); S.img("prow_off.png", sel_overlay(1150, 48, VI, False))
    E += [button(P("Preset Page Up"), "arL_on.png", "arL_off.png", (905, 565, 48, 48)), label("Value", P("Preset Page Up"), (960, 565, 200, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
          button(P("Preset Page Dn"), "arR_on.png", "arR_off.png", (1209, 565, 48, 48))]
    S.tab("PRESETS", 2, 0, "bg_presets.png", E, {13: P("QL Preset Selection"), 14: P("Preset View")}, [], "RowTopDown")

    # ---------------- FAVS: favourite presets of ALL plugins
    def d_favs(d):
        rr(d, [23, 8, 560, 56], 4, fill=PN, outline=BD)
        text(d, (40, 32), "FAVOURITE PRESETS", 22, YE, "lm", spacing=2)
        list_rows(d, 112, YE)
        hint(d, 23, 82, ["TAP A ROW: LOAD THE PLUGIN ON THIS PRESET     WHEEL / Q-LINK 1: SELECT     WHEEL CLICK or LOAD: LOAD"], 17)
    S.img("bg_favs.png", page_bg(d_favs))
    S.img("frow_on.png", sel_overlay(1150, 48, YE, True)); S.img("frow_off.png", sel_overlay(1150, 48, YE, False))
    S.img("fload_on.png", load_btn("LOAD", True, 367, 48, YE)); S.img("fload_off.png", load_btn("LOAD", False, 367, 48, YE))
    E = [selbox(P("Fav Selection"), P("Fav Selected Row"), P("Load Favourite"), P("Fav Selection Info"), (575, 8, 300, 48)), selinfo(P("Fav Selection Info"), (575, 8, 300, 48)),
         button(P("Load Favourite"), "fload_on.png", "fload_off.png", (890, 8, 367, 48))]
    for i in range(8):
        y = 112 + i * 54
        E += [label("Name", P("Favourite %d" % (i + 1)), (45, y, 560, 48), 30, hexa(TX)),
              label("Value", P("Favourite %d" % (i + 1)), (620, y, 540, 48), 22, ACC, "right verticallyCentred", True, "Upper Case"),
              button(P("Fav Selected Row"), "frow_on.png", "frow_off.png", (23, y, 1150, 48), i, 8),
              hit(P("Favourite %d" % (i + 1)), (23, y, 1150, 48)),
              button(P("Fstar %d" % (i + 1)), "star_on.png", "star_off.png", (1185, y, 60, 48))]
    E += [button(P("Fav Page Up"), "arL_on.png", "arL_off.png", (905, 565, 48, 48)), label("Value", P("Fav Page Up"), (960, 565, 200, 48), 22, hexa(TX), "horizontallyCentred verticallyCentred"),
          button(P("Fav Page Dn"), "arR_on.png", "arR_off.png", (1209, 565, 48, 48))]
    S.tab("FAVS", 3, 0, "bg_favs.png", E, {13: P("QL Fav Selection")}, [], "RowTopDown")

    # ---------------- KEYS
    def d_keys(d):
        rr(d, [23, 8, 1257, 74], 4, fill=PN, outline=BD)
    S.img("bg_keys.png", page_bg(d_keys))
    E = [label("Name", P("Search"), (40, 8, 800, 66), 40, hexa(TX)), label("Value", P("Search"), (850, 8, 390, 66), 26, hexa(LB), "right verticallyCentred", False),
         hit(P("Search"), (23, 8, 1234, 66))]
    rows = ["QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"]
    for ri, row in enumerate(rows):
        x0 = 23 + (10 - len(row)) * 62
        for ci, ch in enumerate(row):
            S.img("key_%s_on.png" % ch, chip(ch, True, 112, 84, acc, 34)); S.img("key_%s_off.png" % ch, chip(ch, False, 112, 84, acc, 34))
            E.append(button(P(ch), "key_%s_on.png" % ch, "key_%s_off.png" % ch, (x0 + ci * 124, 90 + ri * 96, 112, 84)))
    y4 = 90 + 3 * 96
    for t, nm, x, w, col in [("SPACE", "Space", 300, 520, acc), ("DELETE", "Delete", 835, 200, OR), ("CLEAR", "Clear", 1047, 200, OR)]:
        S.img("kk_%s_on.png" % nm, chip(t, True, w, 84, col, 26)); S.img("kk_%s_off.png" % nm, chip(t, False, w, 84, col, 26))
        E.append(button(P(nm), "kk_%s_on.png" % nm, "kk_%s_off.png" % nm, (x, y4, w, 84)))
    S.tab("KEYS", 4, 0, "bg_keys.png", E, {}, [], "RowTopDown")

    # ---------------- SETUP
    def d_setup(d):
        rr(d, [23, 20, 640, 150], 4, fill=PN, outline=BD); d.rectangle([23 * SS, 20 * SS, 640 * SS, 26 * SS], fill=OR)
        if fx: rr(d, [663, 20, 1257, 150], 4, fill=PN, outline=BD); d.rectangle([663 * SS, 20 * SS, 1257 * SS, 26 * SS], fill=VI)
        text(d, (45, 176), "DIAGNOSTIC: LAST STEP FROM THE WHEEL / Q-LINK (raw value change, gap since previous, count)", 16, LB, "lm", spacing=1)
    S.img("bg_setup.png", page_bg(d_setup))
    E = [label("Name", P("Output"), (45, 34, 300, 40), 26, hexa(DM), "left verticallyCentred", False), label("Value", P("Output"), (380, 34, 240, 40), 30, hexa(TX), "right verticallyCentred"),
         entry("slider", "Slider", {"version": 2, "sliderType": "ColourBar", "direction": "Horizontal", "backgroundColour": "ff12141a", "outlineColour": "ff46506a", "valueColour": hexa(OR), "isBipolar": False, "handleName": "Data"},
               (45, 86, 575, 48), P("Output"), focus="Yes")]
    if fx:
        S.img("byp_on.png", chip("BYPASS ON", True, 300, 60, VI, 24)); S.img("byp_off.png", chip("BYPASS OFF", False, 300, 60, VI, 24))
        E.append(button(P("Bypass"), "byp_on.png", "byp_off.png", (810, 55, 300, 60)))
    S.img("bg_setup_dbg.png", None) if False else None
    E.append(label("Name", P("Cursor Debug"), (45, 200, 1190, 40), 24, hexa(DM), "left verticallyCentred", False))
    S.tab("SETUP", 5, 0, "bg_setup.png", E, {13: P("Output")}, [], "RowTopDown")
    S.write()
    return S


if __name__ == "__main__":
    fx = sys.argv[1] == "fx"; out = sys.argv[2]
    KNOB = os.environ.get("KNOB_PNG", "/home/user/loader-src/knob_uni.png")
    if len(sys.argv) > 3:
        dump = json.load(open(sys.argv[3])); got = [p["name"] for p in dump["params"]]
        assert got == NAMES, "parameter order mismatch: %s" % [(i, a, b) for i, (a, b) in enumerate(zip(got, NAMES)) if a != b][:5]
        print("parameter order OK (%d)" % len(got))
    build(fx, out)
    print("skin written to", out)
