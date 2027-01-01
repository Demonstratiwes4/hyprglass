"""Publish probe results as check-run annotations. Runs even when the test step failed.

Usage: report.py <runner_temp> <A|B|C>
GitHub keeps only about 10 annotations per step, so the report is split into sections,
one workflow step each:
  A - verdict lines from compare.py, stage list, magenta probe
  B - Hyprland output, pin, clients and glass log for each mode
  C - swaybg lines, crash reports, build logs
"""
import glob
import os
import sys

tmp = sys.argv[1]
section = sys.argv[2] if len(sys.argv) > 2 else "A"
out = os.path.join(tmp, "probe")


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


if section == "A":
    # Verdict lines written by compare.py (already ::notice lines in pixel.log).
    try:
        for line in open(os.path.join(tmp, "pixel.log"), errors="replace"):
            if line.startswith("::notice"):
                print(line.rstrip("\n"))
    except Exception as e:
        emit("pixel-log-missing", str(e))

    stages = []
    for name in ["hl.path", "hyprglass.so"]:
        stages.append("%s=%s" % (name, os.path.exists(os.path.join(tmp, name))))
    for mode in ["off", "on", "magenta", "post"]:
        stages.append("shot-%s.png=%s" % (mode, os.path.exists(os.path.join(out, "shot-%s.png" % mode))))
    emit("pixel-stages", "\n".join(stages), 800)

    try:
        from PIL import Image
        pts = [(241, 241), (501, 401), (213, 384), (10, 10)]
        for name in ["off", "on", "magenta", "post"]:
            im = Image.open(os.path.join(out, "shot-%s.png" % name)).convert("RGB")
            white = sum(1 for x in range(201, 823, 2) for y in range(201, 567, 2)
                        if min(im.getpixel((x, y))) > 200)
            magenta = sum(1 for x in range(201, 823, 2) for y in range(201, 567, 2)
                          if im.getpixel((x, y)) == (255, 0, 255))
            emit("probe-" + name, "white_in_window=%d magenta_in_window=%d %s" % (
                white, magenta, " ".join("%s=%s" % (p, im.getpixel(p)) for p in pts)), 300)
    except Exception as e:
        emit("probe-error", "error: %s" % e, 300)

elif section == "B":
    for mode in ["off", "on"]:
        emit("pin-" + mode, read(os.path.join(out, "pin-%s.txt" % mode), 300), 300)
        emit("hypr-out-" + mode, read(os.path.join(out, "hypr-%s.out" % mode), 1800), 1800)
        emit("clients-" + mode, read(os.path.join(out, "clients-%s.txt" % mode), 500), 500)
        emit("glass-log-" + mode, read(os.path.join(out, "glass-%s.log" % mode), 800), 800)
    emit("hypr-out-magenta", read(os.path.join(out, "hypr-magenta.out"), 600), 600)
    # Pass order: marker elements and the glass pass, in execution order.
    lines = []
    try:
        for line in open(os.path.join(out, "glass-on.log"), errors="replace"):
            if "order seq=" in line or "glass draws=" in line or "glass pass drawing" in line or "glass shader" in line:
                lines.append(line.strip())
    except Exception as e:
        lines = ["unreadable: %s" % e]
    emit("order-log", "\n".join(l for l in lines if "glass pass drawing" not in l), 1500)
    fmt = [l for l in lines if "glass pass drawing" in l]
    emit("glass-format", "\n".join(fmt) or "no format line", 400)

else:
    hits = []
    try:
        for line in open(os.path.join(out, "hypr-on.out"), errors="replace"):
            l = line.lower()
            if any(k in l for k in ("swaybg", "layer", "wayland", "error", "fail", "foot")):
                hits.append(line.rstrip("\n"))
    except Exception as e:
        hits = ["unreadable: %s" % e]
    emit("swaybg-lines", "\n".join(hits[-20:]), 1500)
    crash = ""
    for f in glob.glob(os.path.expanduser("~/.cache/hyprland/hyprlandCrashReport*.txt")):
        crash += "== %s\n%s\n" % (f, read(f, 1200))
    emit("crash-reports", crash or "none", 2000)
    emit("mesa-build", read(os.path.join(tmp, "mesa-build.txt"), 600), 600)
    emit("tools-build", read(os.path.join(tmp, "tools-build.txt"), 600), 600)
