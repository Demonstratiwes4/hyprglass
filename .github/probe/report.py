"""Publish probe results as check-run annotations. Runs even when the test step failed.

Usage: report.py <runner_temp>
Every annotation is truncated to the tail of its source, so the newest lines always survive.
"""
import glob
import os
import sys

tmp = sys.argv[1]
out = os.path.join(tmp, "probe")
home_crash = glob.glob(os.path.expanduser("~/.cache/hyprland/hyprlandCrashReport*.txt"))


def read(path, limit):
    try:
        with open(path, errors="replace") as f:
            return f.read()[-limit:]
    except Exception as e:  # report the reason instead of hiding it
        return "unreadable: %s" % e


def emit(title, text, limit=2000):
    text = (text or "").strip()[-limit:] or "(empty)"
    msg = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
    print("::notice title=%s::%s" % (title, msg))


# 1. Verdict lines written by compare.py (they are already ::notice lines).
try:
    for line in open(os.path.join(tmp, "pixel.log"), errors="replace"):
        if line.startswith("::notice"):
            print(line.rstrip("\n"))
except Exception as e:
    emit("pixel-log-missing", str(e))

# 2. Stage summary: which artifacts exist, so a stalled run is visible.
stages = []
for name in ["hl.path", "hyprglass.so"]:
    stages.append("%s=%s" % (name, os.path.exists(os.path.join(tmp, name))))
for mode in ["off", "on"]:
    for f in ["shot-%s.png" % mode, "hypr-%s.out" % mode, "pin-%s.txt" % mode,
              "clients-%s.txt" % mode, "glass-%s.log" % mode]:
        stages.append("%s=%s" % (f, os.path.exists(os.path.join(out, f))))
emit("pixel-stages", "\n".join(stages), 800)

# 3. Hyprland output, pin and clients for each mode.
for mode in ["off", "on"]:
    emit("pin-" + mode, read(os.path.join(out, "pin-%s.txt" % mode), 300), 300)
    emit("hypr-out-" + mode, read(os.path.join(out, "hypr-%s.out" % mode), 1800), 1800)
    emit("clients-" + mode, read(os.path.join(out, "clients-%s.txt" % mode), 500), 500)
    emit("glass-log-" + mode, read(os.path.join(out, "glass-%s.log" % mode), 800), 800)

# 4. Swaybg / wayland / error lines from the "on" run.
hits = []
try:
    for line in open(os.path.join(out, "hypr-on.out"), errors="replace"):
        l = line.lower()
        if any(k in l for k in ("swaybg", "layer", "wayland", "error", "fail", "foot")):
            hits.append(line.rstrip("\n"))
except Exception as e:
    hits = ["unreadable: %s" % e]
emit("swaybg-lines", "\n".join(hits[-20:]), 1500)

# 5. Crash reports, if Hyprland wrote any.
crash = ""
for f in home_crash:
    crash += "== %s\n%s\n" % (f, read(f, 1200))
emit("crash-reports", crash or "none", 2000)

# 5b. Magenta probe: what is inside the glass box in the final frame.
try:
    from PIL import Image
    im = Image.open(os.path.join(out, "shot-magenta.png")).convert("RGB")
    pts = [(241, 241), (501, 401), (763, 507), (213, 384), (10, 10)]
    emit("magenta-probe", " ".join("%s=%s" % (p, im.getpixel(p)) for p in pts), 500)
except Exception as e:
    emit("magenta-probe", "error: %s" % e, 500)

# 6. Build logs.
emit("mesa-build", read(os.path.join(tmp, "mesa-build.txt"), 600), 600)
emit("tools-build", read(os.path.join(tmp, "tools-build.txt"), 600), 600)
