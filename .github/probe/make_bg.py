"""Test background: vertical stripes plus high-contrast circles (like the reference image)."""
import sys

from PIL import Image, ImageDraw

W, H = 1024, 768
out = sys.argv[1]

img = Image.new("RGB", (W, H), (20, 20, 20))
draw = ImageDraw.Draw(img)
for x in range(0, W, 40):
    color = (230, 60, 60) if (x // 40) % 2 == 0 else (40, 90, 230)
    draw.rectangle([x, 0, x + 19, H], fill=color)
for cx, cy, r, color in [
    (150, 380, 120, (250, 230, 40)),
    (520, 300, 90, (40, 220, 120)),
    (860, 520, 140, (250, 250, 250)),
    (300, 650, 70, (20, 20, 20)),
]:
    draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=color, outline=(0, 0, 0), width=6)
img.save(out)
print("bg written", out)
# run marker: 213918
