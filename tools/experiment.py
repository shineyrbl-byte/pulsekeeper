"""Scheduling experiment on the QNX target: does a runaway process disturb the pump's control loop?

    python3 tools/experiment.py [host:port]      # telemetryd (QNX) — default 127.0.0.1:8090

Phases (each WINDOW seconds, pump infusing at 5 mL/h):
  1. baseline                 nothing else running
  2. runaway SCHED_FIFO 70    one busy thread per CPU at a priority ABOVE pumpd (60)
  3. runaway SCHED_SPORADIC   the same code, budgeted to 2 ms per 10 ms at priority 70, then priority 1

For each phase it reports the worst gap between two control ticks (a starved loop shows a gap as long as the
starvation, even though QNX queues the missed timer pulses and pumpd works through them afterwards), missed
ticks, safe holds, sensor messages and the volume delivered. These are counts of what the scheduler let happen, so they are meaningful
even on an emulated target, unlike absolute microsecond jitter. Results go to docs/scheduling_experiment.json.
"""
from __future__ import annotations

import json
import socket
import sys
import time
from pathlib import Path

WINDOW = 10
ROOT = Path(__file__).resolve().parents[1]


class Link:
    def __init__(self, addr: str):
        host, port = addr.rsplit(":", 1)
        self.s = socket.create_connection((host, int(port)), timeout=10)
        self.f = self.s.makefile("r")

    def status(self) -> dict:
        # drain to the newest line
        line = self.f.readline()
        return json.loads(line)

    def send(self, cmd: str):
        self.s.sendall((cmd + "\n").encode())


def window(link: Link, label: str, chaos: str | None) -> dict:
    link.send("stats reset")
    time.sleep(0.3)
    a = link.status()
    t0 = time.time()
    if chaos:
        link.send(chaos)
    states = set()
    b = a
    while time.time() - t0 < WINDOW:
        b = link.status()
        states.add(b["state"])
    dt = (b["uptime_ms"] - a["uptime_ms"]) / 1000.0
    r = {
        "phase": label,
        "seconds": round(dt, 2),
        "ticks_per_s_incl_backlog": round((b["ticks"] - a["ticks"]) / dt, 1),
        "missed_ticks": b["overruns"],
        # the worst gap between two control ticks in this window: a frozen loop shows up here even if
        # queued timer pulses are processed in a burst afterwards
        "worst_tick_gap_ms": round(1 + b["jitter_us"]["max"] / 1000.0, 2),
        "jitter_p99_us": b["jitter_us"]["p99"],
        "sensor_msgs_per_s": round((b["sensor_msgs"] - a["sensor_msgs"]) / dt, 1),
        "safe_holds": b["holds"] - a["holds"],
        "states_seen": sorted(states),
        "delivered_ml": round(b["delivered_ml"] - a["delivered_ml"], 4),
    }
    print(json.dumps(r))
    return r


def main():
    addr = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1:8090"
    link = Link(addr)
    s = link.status()
    print("target:", s.get("platform"), "state:", s.get("state"))
    link.send("stop")
    time.sleep(0.5)
    link.send("start 5")
    time.sleep(3)
    results = [window(link, "baseline", None)]
    time.sleep(2)
    results.append(window(link, "runaway SCHED_FIFO prio 70 (all CPUs)", "chaos hog-fifo"))
    time.sleep(3)  # let it finish and the pump recover
    results.append(window(link, "same runaway under SCHED_SPORADIC 2ms/10ms", "chaos hog-sporadic"))
    out = {"platform": s.get("platform"), "window_s": WINDOW, "rate_ml_h": 5, "results": results}
    (ROOT / "docs/scheduling_experiment.json").write_text(json.dumps(out, indent=1))


if __name__ == "__main__":
    main()
