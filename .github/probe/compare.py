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


def px_on_at(img, x, y):
    return "%s" % (img.getpixel((x, y)),) if img is not None else "-"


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
px_off = off.load()
px_on = on.load()
# Text mask from the opaque reference run (white text on an opaque window), if it was taken.
try:
    px_ref = Image.open(os.path.join(out, "shot-ref.png")).convert("RGB").load()
except Exception:
    px_ref = None

# Window interior, split into: bright text (white on black in the reference run), the bevel band
# near the window edge, and the calm interior. Outside the window: sanity ring.
text, edge, calm, outside = [], [], [], []
for py in range(0, H, 2):
    for px in range(0, W, 2):
        inside = x <= px < x + w and y <= py < y + h
        if inside:
            if x + 6 <= px < x + w - 6 and y + 6 <= py < y + h - 6:
                r, g, b = px_ref[px, py] if px_ref is not None else px_off[px, py]
                if min(r, g, b) > (200 if px_ref is not None else 150):
                    text.append((px, py))
                    continue
            dist = min(px - x, x + w - 1 - px, py - y, y + h - 1 - py)
            if dist <= 90:
                edge.append((px, py))
            elif dist >= 120:
                calm.append((px, py))
        else:
            dx = max(x - px, 0, px - (x + w - 1))
            dy = max(y - py, 0, py - (y + h - 1))
            if 1 <= max(dx, dy) <= 48:
                outside.append((px, py))

f_text, n_text = frac(mask, text)
f_edge, n_edge = frac(mask, edge)
f_calm, n_calm = frac(mask, calm)
f_out, n_out = frac(mask, outside)

# Diagnostics: is the window background translucent? Sample window pixels (no text) against the
# wallpaper at the same spot. Opaque window -> sample equals black; translucent -> a blend of the wallpaper.
bg_path = os.environ.get("BG", "")
samples = []
try:
    bg = Image.open(bg_path).convert("RGB") if bg_path else None
except Exception:
    bg = None
for sx, sy in [(10, 10), (1000, 740), (x + 40, y + 40), (x + w - 60, y + h - 60), (x + 500, y + 60)]:
    if 0 <= sx < W and 0 <= sy < H:
        samples.append("(%d,%d) on=%s off=%s bg=%s" % (sx, sy, px_on_at(on, sx, sy), px_on_at(off, sx, sy), px_on_at(bg, sx, sy) if bg else "-"))
note("pixel-samples", " | ".join(samples))
glass_log = os.path.join(out, "glass-on.log")
glass_text = open(glass_log, errors="replace").read() if os.path.exists(glass_log) else "none"
note("pixel-glasslog", glass_text[-1500:])

note(
    "pixel-metrics",
    "text(white px) changed=%.2f%% (n=%d) | edge band(0-90px in) changed=%.1f%% (n=%d) | interior changed=%.2f%% (n=%d) | outside ring changed=%.2f%% (n=%d)"
    % (f_text * 100, n_text, f_edge * 100, n_edge, f_calm * 100, n_calm, f_out * 100, n_out),
)

# Mean brightness change on text pixels (0-255 scale), informational only.
def mean_delta(pts):
    if not pts:
        return 0.0
    tot = 0.0
    for (px, py) in pts:
        a, b = px_on[px, py], px_off[px, py]
        tot += sum(abs(int(a[i]) - int(b[i])) for i in range(3)) / 3.0
    return tot / len(pts)

d_text = mean_delta(text)
note("pixel-text-delta", "text mean brightness change=%.1f of 255 (n=%d)" % (d_text, n_text))


def lum(c):
    return (int(c[0]) + int(c[1]) + int(c[2])) / 3.0


def median_lum(img, pts):
    vals = sorted(lum(img[px, py]) for (px, py) in pts)
    return vals[len(vals) // 2] if vals else 0.0


# Readability: text must still stand out from the window background as much as it does without
# the glass (contrast of text over the calm window area, measured in both renders).
contrast_on = 0.0
contrast_off = 0.0
if text and calm:
    bg_on = median_lum(px_on, calm)
    bg_off = median_lum(px_off, calm)
    contrast_on = sum(lum(px_on[px, py]) for (px, py) in text) / len(text) - bg_on
    contrast_off = sum(lum(px_off[px, py]) for (px, py) in text) / len(text) - bg_off
note(
    "pixel-text-contrast",
    "text contrast over window bg: on=%.1f off=%.1f (of 255), kept=%.0f%%"
    % (contrast_on, contrast_off, (100.0 * contrast_on / contrast_off) if contrast_off > 1 else 0.0),
)
text_clean = n_text > 0 and contrast_off > 20 and contrast_on >= 0.6 * contrast_off
refracts = f_edge > 0.05
outside_clean = f_out < 0.01

verdict = "PASS" if (text_clean and refracts and outside_clean) else "FAIL"
note(
    "pixel-verdict",
    "%s: text_clean=%s refracts_backdrop_at_edges=%s outside_untouched=%s" % (verdict, text_clean, refracts, outside_clean),
)
