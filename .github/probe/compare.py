"""Compare screenshots with hyprglass on and off.

Checks the two acceptance criteria automatically:
  * text inside the window stays identical to the no-glass render (glass is not on the window);
  * the background just outside the window edge changes (glass refracts the backdrop);
  * far from the window nothing changes.
Usage: compare.py <outdir>   (expects shot-on.png, shot-off.png, clients-on.txt)
Prints ::notice lines so the result is visible in the GitHub check annotations.
"""
import os
import re
import sys

from PIL import Image, ImageChops

out = sys.argv[1]


def note(title, text):
    text = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
    print("::notice title=%s::%s" % (title, text))


def window_rect(path):
    txt = open(path, errors="replace").read()
    at = re.search(r"\bat: (-?\d+),(-?\d+)", txt)
    size = re.search(r"\bsize: (\d+),(\d+)", txt)
    if not at or not size:
        return None
    return int(at.group(1)), int(at.group(2)), int(size.group(1)), int(size.group(2))


def diff_mask(a, b):
    d = ImageChops.difference(a, b).convert("L")
    return d, d.point(lambda v: 255 if v > 8 else 0)


def frac(mask, box_pts):
    n = 0
    hit = 0
    for x, y in box_pts:
        n += 1
        if mask.getpixel((x, y)):
            hit += 1
    return (hit / n) if n else 0.0, n


try:
    on = Image.open(os.path.join(out, "shot-on.png")).convert("RGB")
    off = Image.open(os.path.join(out, "shot-off.png")).convert("RGB")
except Exception as e:
    note("pixel-verdict", "FAIL: screenshots missing: %s" % e)
    sys.exit(0)

rect = window_rect(os.path.join(out, "clients-on.txt"))
if rect is None:
    note("pixel-verdict", "FAIL: no window geometry in clients-on.txt")
    sys.exit(0)

x, y, w, h = rect
W, H = on.size
note("pixel-geometry", "image=%dx%d window=(%d,%d %dx%d)" % (W, H, x, y, w, h))

_, mask = diff_mask(on, off)

inner = []
ring = []
far = []
for py in range(0, H, 2):
    for px in range(0, W, 2):
        inside = x <= px < x + w and y <= py < y + h
        if inside:
            if x + 6 <= px < x + w - 6 and y + 6 <= py < y + h - 6:
                inner.append((px, py))
            continue
        dx = max(x - px, 0, px - (x + w - 1))
        dy = max(y - py, 0, py - (y + h - 1))
        dist = max(dx, dy)
        if 1 <= dist <= 48:
            ring.append((px, py))
        elif dist > 150:
            far.append((px, py))

f_inner, n_inner = frac(mask, inner)
f_ring, n_ring = frac(mask, ring)
f_far, n_far = frac(mask, far)

note(
    "pixel-metrics",
    "inner(text) changed=%.3f%% (n=%d) | ring(1-48px) changed=%.2f%% (n=%d) | far(>150px) changed=%.3f%% (n=%d)"
    % (f_inner * 100, n_inner, f_ring * 100, n_ring, f_far * 100, n_far),
)

text_clean = f_inner < 0.01
refracts = f_ring > 0.02
far_clean = f_far < 0.01

verdict = "PASS" if (text_clean and refracts and far_clean) else "FAIL"
note(
    "pixel-verdict",
    "%s: text_clean=%s refracts_background=%s far_untouched=%s" % (verdict, text_clean, refracts, far_clean),
)
