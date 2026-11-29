#!/usr/bin/env python3
"""Frame anchoring and shadow verdict for weston-shadow-probe.sh.

Extracted from the probe shell script so the verdict logic is testable
without launching weston (packages/native/tests/weston-shadow-probe-test.py).
Issue #1009: a sample outside the frame only counts as shadow evidence when
it DARKENS beyond tolerance relative to the sampled backdrop. Pixels that
are brighter than the backdrop (decoration spill, caption bleed, backdrop
contamination) must never produce SHADOW PRESENT; when they are the only
anomaly the verdict is INCONCLUSIVE with a reason. See
docs/NATIVE_DESKTOP_WINDOW_SHADOW.md.

Exit codes: 0 = SHADOW PRESENT or NO SHADOW, 1 = PROBE FAILED (capture or
frame anchor unusable), 3 = INCONCLUSIVE (contaminated samples, no dark
falloff; must not count as shadow acceptance).
"""
import sys

# The probe backdrop is #FAFAFA. A channel within +/-2 of 250 is backdrop.
# Brightness is the mean over the RGB channels; the drop/rise thresholds are
# set beyond the channel tolerance so noise at the tolerance edge (the exact
# class of false positive issue #1009 reproduced) never classifies as shadow.
BG = (250, 250, 250)
BG_TOL = 2
DARK_DROP = 4
BRIGHT_RISE = 4

# bradient Full margins QMargins(3, 30, 3, 3), zero shadow margin (qtbase
# src/plugins/platforms/wayland/csd/decoration/bradient main.cpp); device px
# at any scale factor (measured at QT_SCALE_FACTOR=1.5, see the probe script).
BORDER_L, TITLE_T, BORDER_R, BORDER_B = 3, 30, 3, 3
CLIENT_W_LOGICAL = 600  # must match view.resize/Main.qml in the probe app


def is_bg(p):
    return all(abs(c - BG[i]) <= BG_TOL for i, c in enumerate(p))


def classify(p):
    """Return 'dark', 'bright' or None for a sample outside the frame."""
    lum = (p[0] + p[1] + p[2]) / 3.0
    bg_lum = sum(BG) / 3.0
    if bg_lum - lum >= DARK_DROP:
        return 'dark'
    if lum - bg_lum >= BRIGHT_RISE:
        return 'bright'
    return None


def grey(p):
    return all(abs(c - 127) <= 14 for c in p)


def find_client_rect(w, h, px):
    """Locate the #7f7f7f client rect; returns (cx0, cx1, cy0, cy1) or None.

    The client rect is the only large grey object in the capture; tiny grey
    specks (caption text anti-aliasing) are excluded by requiring solid
    rows/columns.
    """
    grey_count = lambda y: sum(1 for x in range(0, w, 2) if grey(px(x, y)))
    runs, cur = [], []
    for y in range(h):
        if grey_count(y) > 100:
            cur.append(y)
        elif cur:
            runs.append(cur)
            cur = []
    if cur:
        runs.append(cur)
    if not runs:
        return None
    cyr = max(runs, key=len)
    cy0, cy1 = cyr[0], cyr[-1]
    colrun = lambda x: sum(1 for y in range(cy0, cy1 + 1, 2) if grey(px(x, y)))
    cruns, cur = [], []
    for x in range(w):
        if colrun(x) > (cy1 - cy0) // 4:
            cur.append(x)
        elif cur:
            cruns.append(cur)
            cur = []
    if cur:
        cruns.append(cur)
    if not cruns:
        return None
    cxr = max(cruns, key=len)
    cx0, cx1 = cxr[0], cxr[-1]
    if cx1 - cx0 < 100 or cy1 - cy0 < 100:
        return None
    return cx0, cx1, cy0, cy1


def analyze(w, h, px):
    """Return (exit_code, output_lines) for one capture.

    w, h: capture size; px: (x, y) -> (r, g, b) tuple.
    """
    out = []
    rect = find_client_rect(w, h, px)
    if rect is None:
        return 1, ["PROBE FAILED: grey client rect not found in the capture"]
    cx0, cx1, cy0, cy1 = rect
    midY, midX = (cy0 + cy1) // 2, (cx0 + cx1) // 2
    scale = (cx1 - cx0 + 1) / CLIENT_W_LOGICAL
    xL, xR = cx0 - BORDER_L, cx1 + BORDER_R
    yT, yB = cy0 - TITLE_T, cy1 + BORDER_B
    # Sanity: the band just outside the client rect must be decoration ink,
    # not the backdrop, or this is not a bradient-decorated capture.
    if is_bg(px(cx0 - 1, midY)) or is_bg(px(midX, cy0 - 1)):
        return 1, ["PROBE FAILED: no decoration band outside the client rect"]
    out.append(
        f"client rect: x {cx0}..{cx1} y {cy0}..{cy1} "
        f"(effective scale {scale:.2f}; bradient margins are device px at any scale) ; "
        f"frame edges from bradient geometry: x {xL}..{xR} y {yT}..{yB}")
    dark = []
    bright = []
    for n in range(1, 17):
        for (sx, sy, where) in ((xL - n, midY, "left"),
                                (xR + n, midY, "right"),
                                (midX, yB + n, "below"),
                                (midX, yT - n, "above")):
            if where == "above" and sy < 32:
                continue  # never sample the host weston caption band
            if not (0 <= sx < w and 0 <= sy < h):
                continue
            p = tuple(px(sx, sy))
            kind = classify(p)
            if kind == 'dark':
                dark.append((where, n, p))
            elif kind == 'bright':
                bright.append((where, n, p))
    if dark:
        # Report the values that support the verdict (issue #1009 acceptance):
        # per-side counts plus the strongest luminance drop observed.
        per_side = {}
        for where, n, p in dark:
            drop = sum(BG) / 3.0 - (p[0] + p[1] + p[2]) / 3.0
            count, worst = per_side.get(where, (0, 0.0))
            per_side[where] = (count + 1, max(worst, drop))
        stats = ", ".join(
            f"{side} {count} px maxdrop {worst:.0f}"
            for side, (count, worst) in sorted(per_side.items()))
        hexes = ", ".join(
            f"{where} n={n} #{p[0]:02X}{p[1]:02X}{p[2]:02X}"
            for where, n, p in dark[:4])
        out.append(f"SHADOW PRESENT: {len(dark)} darkened pixels outside the "
                   f"frame ({stats}), e.g. {hexes}")
        if bright:
            out.append(f"note: {len(bright)} brighter-than-backdrop samples "
                       "were also seen and were NOT counted as shadow")
        return 0, out
    if bright:
        hexes = ", ".join(
            f"{where} n={n} #{p[0]:02X}{p[1]:02X}{p[2]:02X}"
            for where, n, p in bright[:4])
        out.append(
            f"INCONCLUSIVE: {len(bright)} samples outside the frame are "
            f"brighter than the #{BG[0]:02X}{BG[1]:02X}{BG[2]:02X} backdrop "
            f"(e.g. {hexes}); brighter pixels cannot be shadow falloff. "
            "This indicates decoration spill or backdrop contamination: "
            "exclude the contaminated region or re-anchor the frame; no dark "
            "falloff was observed.")
        return 3, out
    out.append("NO SHADOW: no sampled pixels outside the frame differ from "
               "the #FAFAFA backdrop beyond the brightness thresholds")
    return 0, out


def main(argv):
    shot = argv[1] if len(argv) > 1 else "shot.png"
    from PIL import Image
    im = Image.open(shot).convert("RGB")
    w, h = im.size
    px = im.load()
    if px is None:  # PIL stubs type load() as possibly None
        raise RuntimeError("PIL could not load pixel access for " + shot)
    rc, lines = analyze(w, h, lambda x, y: px[x, y])
    for line in lines:
        print(line)
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
