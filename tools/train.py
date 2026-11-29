"""Train the occlusion detector and write core/occlusion_model.h.

    python3 tools/train.py            # uses build/train.csv and build/test.csv from tools/gen_data

Model: logistic regression on 5 standardised features (see core/occlusion.c). It is deliberately tiny:
it must run in bounded time inside a 1 kHz real-time loop and be auditable line by line.

Labels: a second counts as "occluded" once the line has been blocked for 30 s (earlier than that, even a
perfect detector has almost nothing to see at low rates). Evaluation is done the way an alarm is judged
clinically, on held-out runs with different random patients:
  * time-to-alarm after an occlusion starts, per flow rate, vs a fixed 300 mmHg threshold alarm
  * false alarms per hour of normal infusion (coughs and drift included)
"""
from __future__ import annotations

import csv
import json
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
FEATS = ["f0", "f1", "f2", "f3", "f4"]
LABEL_AFTER_S = 30
THRESHOLD_ALARM_X10 = 3000  # a typical fixed occlusion alarm setting (300 mmHg)


def load(path: Path):
    rows = list(csv.DictReader(path.open()))
    X = np.array([[float(r[f]) for f in FEATS] for r in rows])
    occl_for = np.array([int(r["occluded_for_s"]) for r in rows])
    meta = [(int(r["run"]), int(r["rate_ul_h"]), int(r["t_s"]), int(r["pressure_x10"])) for r in rows]
    return X, occl_for, meta


def train(X, y, l2=1e-3, iters=4000, lr=0.5):
    mean, std = X.mean(0), X.std(0) + 1e-9
    Z = (X - mean) / std
    w, b = np.zeros(Z.shape[1]), 0.0
    pos = y.mean()
    sw = np.where(y == 1, 0.5 / pos, 0.5 / (1 - pos))  # balance classes
    for _ in range(iters):
        p = 1 / (1 + np.exp(-(Z @ w + b)))
        g = (p - y) * sw
        w -= lr * (Z.T @ g / len(y) + l2 * w)
        b -= lr * g.mean()
    return mean, std, w, b


def simulate_alarms(X, occl_for, meta, mean, std, w, b, thr, confirm):
    """Replay the runtime decision rule (prob >= thr for `confirm` consecutive seconds) per run."""
    p = 1 / (1 + np.exp(-(((X - mean) / std) @ w + b)))
    runs = defaultdict(list)
    for i, (run, rate, t, pr) in enumerate(meta):
        runs[run].append((t, occl_for[i], p[i], pr, rate))
    res = []
    for run, seq in runs.items():
        seq.sort()
        rate = seq[0][4]
        occluded = any(o >= 0 for _, o, _, _, _ in seq)
        streak, model_t, thr_t = 0, None, None
        false_alarm = False
        for t, o, prob, pr, _ in seq:
            streak = streak + 1 if prob >= thr else 0
            if streak >= confirm and model_t is None:
                if o < 0:
                    false_alarm = True
                    streak = 0  # a nurse would silence it; keep watching
                else:
                    model_t = o
            if pr >= THRESHOLD_ALARM_X10 and thr_t is None and o >= 0:
                thr_t = o
        seconds_normal = sum(1 for _, o, _, _, _ in seq if o < 0)
        res.append({"run": run, "rate": rate, "occluded": occluded, "model_t": model_t, "thr_t": thr_t,
                    "false_alarm": false_alarm, "normal_s": seconds_normal})
    return res


def summarise(res):
    by_rate = defaultdict(lambda: {"model": [], "thr": [], "missed_model": 0, "missed_thr": 0, "n": 0})
    fa, normal_h = 0, 0.0
    for r in res:
        normal_h += r["normal_s"] / 3600
        fa += r["false_alarm"]
        if not r["occluded"]:
            continue
        d = by_rate[r["rate"]]
        d["n"] += 1
        if r["model_t"] is not None:
            d["model"].append(r["model_t"])
        else:
            d["missed_model"] += 1
        if r["thr_t"] is not None:
            d["thr"].append(r["thr_t"])
        else:
            d["missed_thr"] += 1
    table = []
    for rate in sorted(by_rate):
        d = by_rate[rate]
        med = lambda xs: float(np.median(xs)) if xs else None
        table.append({"rate_ml_h": rate / 1000, "occlusions": d["n"], "model_median_s": med(d["model"]), "model_missed": d["missed_model"],
                      "threshold_median_s": med(d["thr"]), "threshold_missed_within_run": d["missed_thr"]})
    return table, fa, normal_h


def main():
    Xtr, otr, mtr = load(ROOT / "build/train.csv")
    Xte, ote, mte = load(ROOT / "build/test.csv")
    ytr = (otr >= LABEL_AFTER_S).astype(float)
    keep = (otr < 0) | (otr >= LABEL_AFTER_S)  # drop the ambiguous first 30 s of each occlusion
    mean, std, w, b = train(Xtr[keep], ytr[keep])

    # choose the operating point on TRAINING data: zero false alarms first, then fastest detection
    best = None
    for thr in [0.8, 0.9, 0.95, 0.98, 0.99, 0.995]:
        for confirm in [3, 5, 8, 12]:
            r = simulate_alarms(Xtr, otr, mtr, mean, std, w, b, thr, confirm)
            fas = sum(x["false_alarm"] for x in r)
            times = [x["model_t"] for x in r if x["occluded"] and x["model_t"] is not None]
            missed = sum(1 for x in r if x["occluded"] and x["model_t"] is None)
            score = (fas, missed, float(np.median(times)) if times else 1e9)
            if best is None or score < best[0]:
                best = (score, thr, confirm)
    _, thr, confirm = best

    res = simulate_alarms(Xte, ote, mte, mean, std, w, b, thr, confirm)
    table, fa, normal_h = summarise(res)
    report = {"threshold": thr, "confirm_s": confirm, "weights": w.round(4).tolist(), "bias": round(b, 4),
              "test_runs": len(res), "test_false_alarms": fa, "test_normal_hours": round(normal_h, 1), "by_rate": table}
    print(json.dumps(report, indent=1))
    (ROOT / "docs/occlusion_eval.json").write_text(json.dumps(report, indent=1))

    fmt = lambda a: "{" + ", ".join(f"{x:.6f}" for x in a) + "}"
    (ROOT / "core/occlusion_model.h").write_text(f"""/* Generated by tools/train.py — do not edit. Logistic regression on standardised features. */
#ifndef PK_OCCLUSION_MODEL_H
#define PK_OCCLUSION_MODEL_H
static const double PK_OCC_MEAN[5] = {fmt(mean)};
static const double PK_OCC_STD[5] = {fmt(std)};
static const double PK_OCC_W[5] = {fmt(w)};
static const double PK_OCC_BIAS = {b:.6f};
#define PK_OCC_THRESHOLD {thr}
#define PK_OCC_CONFIRM_S {confirm}
#endif
""")


if __name__ == "__main__":
    sys.exit(main())
