"""Assemble the Pulsekeeper demo: real dashboard recording from the QNX target + real terminal output +
result cards + voiceover + captions → video/pulsekeeper-demo.mp4 (1920×1080)."""
import json
import os
import re
import subprocess

from PIL import Image, ImageDraw, ImageFont

W, H = 1920, 1080
VX, VY, VW, VH = 192, 14, 1536, 864
GAP = 0.6
FB = "/System/Library/Fonts/Supplemental/Arial Bold.ttf"
F = "/System/Library/Fonts/Supplemental/Arial Unicode.ttf"
MONO = "/System/Library/Fonts/Menlo.ttc"
font = lambda p, s: ImageFont.truetype(p, s)
dur = lambda f: float(subprocess.check_output(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", f]))
run = lambda args: subprocess.run(args, check=True, capture_output=True)

lines = [l.strip() for l in open("video/lines.txt") if l.strip()]
marks = json.load(open("video/marks.json"))
frames = json.load(open("video/raw/frames.json"))
term = json.load(open("video/term.json"))
exp = json.load(open("docs/scheduling_experiment.json"))
vo = [dur(f"video/vo{i + 1:02}.aiff") for i in range(len(lines))]
scene = [d + GAP for d in vo]
os.makedirs("video/seg", exist_ok=True)
os.makedirs("video/panels", exist_ok=True)

BG_TOP, BG_BOT = (7, 11, 16), (16, 26, 36)


def bg(d):
    for y in range(H):
        k = y / H
        d.line([(0, y), (W, y)], fill=tuple(int(BG_TOP[i] + (BG_BOT[i] - BG_TOP[i]) * k) for i in range(3)))


def wrap(d, text, f, maxw):
    out, cur = [], ""
    for w in text.split():
        t = (cur + " " + w).strip()
        if d.textlength(t, font=f) <= maxw:
            cur = t
        else:
            out.append(cur)
            cur = w
    out.append(cur)
    return out


def caption_text(line):
    return (line.replace("kill minus nine", "kill -9").replace("slash dev slash pump", "/dev/pump").replace("one kilohertz", "1 kHz")
            .replace("priority sixty", "priority 60").replace("priority seventy", "priority 70").replace("priority one", "priority 1")
            .replace("fifty millisecond", "50 ms").replace("three hundred millimetre", "300 mmHg").replace("sixty seven seconds", "67 seconds")
            .replace("forty six millimetres", "46 mmHg").replace("five millilitres an hour", "5 mL/h").replace("nine point three seconds", "9.3 seconds")
            .replace("seventy seven percent", "77%").replace("eight milliseconds", "8 ms").replace("forty seconds", "40 seconds")
            .replace("two milliseconds in every ten", "2 ms in every 10").replace("3.6 milliseconds", "3.6 ms")
            .replace("seven to thirteen minutes", "7–13 minutes").replace("seven minutes", "7 minutes").replace("Nine seconds", "9 seconds"))


def chunks(line):
    parts = [p.strip() for p in re.split(r"(?<=[.!?:])\s+", caption_text(line)) if p.strip()]
    merged = []
    for p in parts:
        if merged and len(merged[-1]) + len(p) < 100:
            merged[-1] += " " + p
        else:
            merged.append(p)
    return merged


def caption_panel(path, title, text, frame=True):
    c = Image.new("RGB", (W, H)); d = ImageDraw.Draw(c); bg(d)
    if frame:
        d.rounded_rectangle([VX - 6, VY - 6, VX + VW + 6, VY + VH + 6], radius=18, fill="#000000", outline="#1d4a63", width=3)
    d.text((40, 910), title.upper(), font=font(FB, 26), fill="#4fc3f7")
    fc = font(F, 42)
    for i, l in enumerate(wrap(d, text, fc, W - 80)[:3]):
        d.text((40, 950 + i * 54), l, font=fc, fill="#ffffff")
    c.save(path)


def ecg(d, cx, cy, w, color="#ff5c5c", width=8):
    """A heartbeat trace: flat, P bump, QRS spike, T bump, flat."""
    pts = [(0, 0), (0.30, 0), (0.36, -0.10), (0.42, 0), (0.46, 0), (0.50, 0.25), (0.54, -1.0), (0.58, 0.45), (0.62, 0),
           (0.72, 0), (0.80, -0.22), (0.88, 0), (1, 0)]
    d.line([(cx - w / 2 + x * w, cy + y * w * 0.18) for x, y in pts], fill=color, width=width, joint="curve")


def card_title(path):
    c = Image.new("RGB", (W, H)); d = ImageDraw.Draw(c); bg(d)
    ecg(d, W / 2, 300, 520)
    for txt, f, y, col in [("Pulsekeeper", font(FB, 110), 400, "#ffffff"),
                           ("A safety-critical infusion pump controller for QNX 8.0", font(F, 48), 560, "#cfe6f5"),
                           ("Timer pulses · message passing · resource manager · SCHED_SPORADIC · on-device AI", font(F, 34), 650, "#4fc3f7"),
                           ("QNX Global Hackathon 2026 · Robotics & Medical · simulation, not a medical device", font(F, 28), 900, "#8296a8")]:
        d.text(((W - d.textlength(txt, font=f)) / 2, y), txt, font=f, fill=col)
    c.save(path)


def card_terminal(path, caption):
    c = Image.new("RGB", (W, H)); d = ImageDraw.Draw(c); bg(d)
    d.rounded_rectangle([120, 40, W - 120, 860], radius=16, fill="#05080b", outline="#1d4a63", width=3)
    d.text((150, 58), "ssh root@pulsekeeper  ·  QNX 8.0 target (QEMU x86_64)", font=font(F, 24), fill="#8296a8")
    fm = font(MONO, 25)
    y = 110
    for cmd, out in term:
        d.text((150, y), "# " + cmd, font=fm, fill="#33d17a"); y += 36
        for ol in out.splitlines():
            if not ol.strip():
                continue
            ol = ol if len(ol) <= 108 else ol[:105] + "…"
            d.text((150, y), ol, font=fm, fill="#e6eef6"); y += 32
        y += 14
    d.text((40, 910), "RUNNING ON QNX 8.0", font=font(FB, 26), fill="#4fc3f7")
    fc = font(F, 42)
    for i, l in enumerate(wrap(d, caption, fc, W - 80)[:3]):
        d.text((40, 950 + i * 54), l, font=fc, fill="#ffffff")
    c.save(path)


def card_results(path, caption):
    c = Image.new("RGB", (W, H)); d = ImageDraw.Draw(c); bg(d)
    d.text((120, 60), "Measured on QNX 8.0", font=font(FB, 56), fill="#ffffff")
    r = {x["phase"]: x for x in exp["results"]}
    rows = [("", "Worst gap between control ticks", "Safe holds", "Dose (10 s)")]
    names = [("Baseline", "baseline"), ("Runaway, SCHED_FIFO 70", "runaway SCHED_FIFO prio 70 (all CPUs)"), ("Same, SCHED_SPORADIC 2/10 ms", "same runaway under SCHED_SPORADIC 2ms/10ms")]
    for label, key in names:
        x = r[key]
        rows.append((label, f"{x['worst_tick_gap_ms']:,.1f} ms", str(x["safe_holds"]), f"{x['delivered_ml']*1000:.1f} µL"))
    cols = [120, 900, 1400, 1640]
    for i, row in enumerate(rows):
        y = 180 + i * 78
        for j, cell in enumerate(row):
            col = "#8296a8" if i == 0 else ("#ff5c5c" if i == 2 and j > 0 else "#33d17a" if i == 3 and j > 0 else "#e6eef6")
            d.text((cols[j], y), cell, font=font(FB if i == 0 or j == 0 else F, 34 if i else 26), fill=col)
        if i == 0:
            d.line([(120, y + 52), (W - 120, y + 52)], fill="#1d2a36", width=2)
    d.text((120, 520), "Occlusion detection, 200 held-out simulated infusions (median time to alarm)", font=font(FB, 32), fill="#ffffff")
    occ = json.load(open("docs/occlusion_eval.json"))
    y = 580
    d.text((120, y), "Rate", font=font(FB, 26), fill="#8296a8"); d.text((420, y), "On-device model", font=font(FB, 26), fill="#8296a8"); d.text((820, y), "300 mmHg alarm", font=font(FB, 26), fill="#8296a8")
    for row in [x for x in occ["by_rate"] if x["rate_ml_h"] in (2.0, 3.0, 5.0, 10.0)]:
        y += 48
        thr = f"{row['threshold_median_s']/60:.1f} min" if row["threshold_median_s"] else "never"
        if row["threshold_missed_within_run"]:
            thr += f"  ({row['threshold_missed_within_run']} of {row['occlusions']} never fired)"
        d.text((120, y), f"{row['rate_ml_h']:.0f} mL/h", font=font(F, 30), fill="#e6eef6")
        d.text((420, y), f"{row['model_median_s']:.0f} s", font=font(F, 30), fill="#33d17a")
        d.text((820, y), thr, font=font(F, 30), fill="#f6c343")
    d.text((120, 830), f"False alarms: {occ['test_false_alarms']} in {occ['test_normal_hours']} h of normal infusion (coughs and drift included)", font=font(F, 28), fill="#8296a8")
    d.text((40, 910), "RESULTS", font=font(FB, 26), fill="#4fc3f7")
    fc = font(F, 42)
    for i, l in enumerate(wrap(d, caption, fc, W - 80)[:3]):
        d.text((40, 950 + i * 54), l, font=fc, fill="#ffffff")
    c.save(path)


def card_outro(path):
    c = Image.new("RGB", (W, H)); d = ImageDraw.Draw(c); bg(d)
    ecg(d, W / 2, 220, 420)
    for txt, f, y, col in [("Pulsekeeper", font(FB, 96), 300, "#ffffff"),
                           ("github.com/shineyrbl-byte/pulsekeeper", font(F, 46), 450, "#4fc3f7"),
                           ("QNX 8.0 · qcc 12.2 · mkqnximage · QEMU · MIT licence", font(F, 34), 540, "#cfe6f5"),
                           ("Target emulated (QEMU x86_64): absolute µs reflect emulation; scheduler results do not.", font(F, 30), 700, "#8296a8"),
                           ("Simulation only. Not a medical device.", font(F, 30), 750, "#8296a8")]:
        d.text(((W - d.textlength(txt, font=f)) / 2, y), txt, font=f, fill=col)
    c.save(path)


def still_mp4(png, seconds, out):
    run(["ffmpeg", "-y", "-loop", "1", "-t", f"{seconds:.3f}", "-i", png, "-vf", "fps=30,format=yuv420p", "-c:v", "libx264", "-crf", "18", out])


def rec_mp4(a, b, seconds, out):
    """Frames from recording time a..b, sped up to fit `seconds` if longer, last frame held if shorter."""
    t0 = marks["t0"]
    keep = [f for f in frames if a <= f["t"] - t0 <= b]
    before = [f for f in frames if f["t"] - t0 < a]
    if before:
        keep = [dict(before[-1], t=t0 + a)] + keep
    lst = "video/seg/list.txt"
    with open(lst, "w") as fh:
        for i, f in enumerate(keep):
            nxt = keep[i + 1]["t"] if i + 1 < len(keep) else t0 + b
            fh.write(f"file '../raw/{os.path.basename(f['name'])}'\nduration {max(0.001, nxt - f['t']):.4f}\n")
        fh.write(f"file '../raw/{os.path.basename(keep[-1]['name'])}'\n")
    length = b - a
    speed = max(1.0, length / seconds)
    run(["ffmpeg", "-y", "-f", "concat", "-safe", "0", "-i", lst, "-vf",
         f"setpts=PTS/{speed:.4f},fps=30,scale={VW}:{VH},tpad=stop_mode=clone:stop_duration={seconds:.3f},format=yuv420p",
         "-t", f"{seconds:.3f}", "-c:v", "libx264", "-crf", "18", out])
    return speed


def rec_scene(i, title, a, b):
    """Recording overlaid on caption panels (one per caption chunk)."""
    seconds = scene[i]
    speed = rec_mp4(a, b, seconds, f"video/seg/rec{i}.mp4")
    if speed > 1.3:
        title += f" · {speed:.0f}× speed"
    parts = chunks(lines[i]); total = sum(len(p) for p in parts)
    lst = f"video/seg/cap{i}.txt"
    with open(lst, "w") as fh:
        t = 0
        for j, p in enumerate(parts):
            span = vo[i] * len(p) / total if j < len(parts) - 1 else seconds - t
            png = f"video/panels/{i:02}_{j}.png"
            caption_panel(png, title, p)
            fh.write(f"file '../panels/{os.path.basename(png)}'\nduration {span:.3f}\n")
            t += span
        fh.write(f"file '../panels/{os.path.basename(png)}'\n")
    run(["ffmpeg", "-y", "-f", "concat", "-safe", "0", "-i", lst, "-i", f"video/seg/rec{i}.mp4", "-filter_complex",
         f"[0:v]fps=30,format=yuv420p[bg];[bg][1:v]overlay={VX}:{VY}:shortest=1,format=yuv420p", "-t", f"{seconds:.3f}",
         "-c:v", "libx264", "-crf", "18", f"video/seg/s{i}.mp4"])


# ---- scenes
card_title("video/panels/title.png"); still_mp4("video/panels/title.png", scene[0], "video/seg/s0.mp4")
card_terminal("video/panels/term.png", caption_text(lines[1])[:200].rsplit(".", 2)[0] + ".")
still_mp4("video/panels/term.png", scene[1], "video/seg/s1.mp4")
m = marks
rec_scene(2, "Live from the QNX target", m["start"], m["kill"])
rec_scene(3, "Fault isolation: kill -9 the sensor driver", m["kill"], m["block"])
rec_scene(4, "On-device AI: blocked IV line", m["block"], m["occlusion"] + 4)
rec_scene(5, "Runaway process, SCHED_FIFO priority 70", m["fifo"], m["fifo_end"])
rec_scene(6, "Same runaway under SCHED_SPORADIC", m["sporadic"], m["end"])
card_results("video/panels/results.png", "The budget turns a 9.3 s freeze into an 8 ms worst case, and a 77% under-dose into a full dose.")
still_mp4("video/panels/results.png", scene[7], "video/seg/s7.mp4")
card_outro("video/panels/outro.png"); still_mp4("video/panels/outro.png", scene[8] + 1.5, "video/seg/s8.mp4")

with open("video/seg/all.txt", "w") as fh:
    for i in range(9):
        fh.write(f"file 's{i}.mp4'\n")
run(["ffmpeg", "-y", "-f", "concat", "-safe", "0", "-i", "video/seg/all.txt", "-c", "copy", "video/seg/video.mp4"])

starts = [sum(scene[:i]) for i in range(9)]
END = sum(scene) + 1.5
inputs, filt = [], []
for i in range(9):
    inputs += ["-i", f"video/vo{i + 1:02}.aiff"]
    delay = int(round((starts[i] + 0.25) * 1000))
    filt.append(f"[{i}:a]aresample=44100,adelay={delay}|{delay}[a{i}]")
filt.append("".join(f"[a{i}]" for i in range(9)) + f"amix=inputs=9:normalize=0,apad,atrim=0:{END:.3f}[aout]")
run(["ffmpeg", "-y", *inputs, "-filter_complex", ";".join(filt), "-map", "[aout]", "-ac", "2", "video/voice.wav"])
run(["ffmpeg", "-y", "-i", "video/seg/video.mp4", "-i", "video/voice.wav", "-map", "0:v", "-map", "1:a", "-c:v", "copy",
     "-c:a", "aac", "-b:a", "160k", "-t", f"{END:.3f}", "-movflags", "+faststart", "video/pulsekeeper-demo.mp4"])

# subtitles
def ts(x):
    ms = int(round(x * 1000)); return f"{ms // 3600000:02}:{ms // 60000 % 60:02}:{ms // 1000 % 60:02},{ms % 1000:03}"
with open("video/pulsekeeper-demo.srt", "w") as fh:
    k = 1
    for i in range(9):
        parts = chunks(lines[i]); total = sum(len(p) for p in parts); t = starts[i]
        for p in parts:
            span = vo[i] * len(p) / total
            fh.write(f"{k}\n{ts(t)} --> {ts(t + span)}\n{p}\n\n"); k += 1; t += span
print(f"done: {END:.1f}s")
