# Devpost submission: QNX Global Hackathon 2026

> ✅ Submitted 29 Nov 2026 · Robotics & Medical · solo entry · results pending.

**Project name:** Pulsekeeper

**Tagline:** A safety-critical infusion pump controller for QNX 8.0: kill its driver, starve its CPU, block its line, and it keeps the patient safe.

**Category:** Robotics & Medical

**Links**
- Code: https://github.com/shineyrbl-byte/pulsekeeper (public, MIT)
- Video: https://youtu.be/QIpSZ84Xz1k. **The rules require Public visibility; switch it from Unlisted to Public before submitting.**

**Image gallery (from ~/Downloads, in order):** pulsekeeper-1-cover, 2-live-dashboard, 3-running-on-qnx, 4-fault-and-occlusion, 5-scheduling, 6-results

**Built with:** qnx, qnx-8.0, c, qcc, mkqnximage, qemu, docker, python, numpy

**Build and run instructions:**
- QNX SDP 8.0 (QNX Everywhere), `qcc` 12.2.0, target QEMU x86_64 built with `mkqnximage`. Binaries also build for aarch64le.
- Full steps are in the README under "Build and run".

---

## About the project (paste into "Story")

## Inspiration
An infusion pump is a computer that must never be late and never stop. It delivers insulin, heparin or chemotherapy one microlitre at a time, often for days. Many pump failures come from software: a frozen UI, a crashed sensor driver, a blocked line noticed too late. I wanted to build a pump controller where the operating system itself is part of the safety case, and then try to break it on purpose.

## What it does
Pulsekeeper is a complete, simulated syringe-pump controller that runs on QNX 8.0:
- **1 kHz control loop driven by kernel timer pulses** (`timer_create` + `SIGEV_PULSE`) into a `name_attach` channel. One high-priority thread receives both ticks and sensor messages, so the kernel's message ordering makes it deterministic.
- **`/dev/pump` is a QNX resource manager.** `cat /dev/pump` gives live JSON status, and `echo "start 5" > /dev/pump` sends a command, which is checked against the safety limits.
- **The pressure-sensor driver is a separate process** (`sensord`) that sends readings at 100 Hz with `MsgSend`. A supervisor (`pkguard`) restarts it if it dies, while the pump's dose state lives safely in `pumpd`.
- **On-device AI occlusion detector:** a small logistic model on median-filtered pressure trends, trained on simulated patients, with its worst-case execution time measured on QNX. It runs alongside the classic 300 mmHg alarm.
- **A live dashboard** on the host streams from the target and has buttons to break things: kill the driver, start a runaway process, block the line.

## Results measured on QNX 8.0
- **`kill -9` the sensor driver mid-infusion:** respawned in **3.6 ms**, inside the 50 ms safety window, so **dosing never paused**.
- **Blocked line at 5 mL/h:** the model stopped the pump after **44–67 s**, at under 50 mmHg. The fixed 300 mmHg alarm needs about **7.5 minutes** at that rate.
- **Runaway process at priority 70** (above the pump, on every CPU): the control loop **froze for 9.3 s** and the patient got **77% less drug**. The safety hold engaged.
- **The same runaway under `SCHED_SPORADIC`** (2 ms budget per 10 ms): worst tick gap **8 ms**, no holds, **full dose**. QNX 8.0 dropped adaptive partitioning, and this is the budgeted scheduling that replaces it.
- **Detector on 200 held-out simulated infusions:**
  - 2 mL/h: 44 s, where the threshold took 15.5 min (4 of 8 never fired)
  - 3 mL/h: 50 s vs 12.8 min
  - 5 mL/h: 39 s vs 7.6 min
  - 2 false alarms in 51 hours

## Why QNX
Each of those results relies on something QNX does natively:
- deterministic priority scheduling and timer pulses
- process isolation, so a dead driver can't corrupt the controller
- message passing with priority inheritance
- resource managers, so devices are just files
- sporadic scheduling budgets

On macOS, the same control code timed by `nanosleep` had an 18 ms worst tick and 287 missed ticks in 98 s.

## How I built it
- **Portable core in C11** (no OS calls, no allocation, time passed in), so it's deterministic and unit-tested on any host: 130 checks with ASan and UBSan.
- **QNX layer:** `pumpd`, `sensord`, `pkguard`, `hog` and `telemetryd`, built with `qcc` 12.2 for x86_64 and aarch64le inside a Docker container (on Apple Silicon via Rosetta).
- **Target image:** built with `mkqnximage` and booted in QEMU.
- **Detector:** trained with a C data generator that reuses the exact runtime code, plus a NumPy logistic regression exported to a C header.

## Challenges
- **Apple Silicon:** SDP 8.0 has no macOS host tools, so I built in Docker. Native aarch64 under Apple's hypervisor fails, because Apple CPUs report no GIC system-register interface for `startup-qemu-virt`. The demo target is therefore emulated x86_64.
- **Measuring starvation honestly:** QNX queues missed timer pulses, so after a freeze the loop catches up in a burst and tick *counts* look normal. I switched to measuring the worst gap between ticks.
- **Bugs that only showed on QNX:**
  - a mid-tick command timestamp a few µs ahead of the tick made an unsigned age wrap around and faked a dead sensor (now fixed and regression-tested)
  - `pidin` showing the control thread at "priority 50" turned out to be QNX's priority inheritance from the sensor client, not a cap

## Limitations
- **Simulation:** the sensor and motor are simulated, and the detector is trained on a physical model, not clinical data. This is not a medical device.
- **Emulated target:** absolute microsecond figures reflect QEMU emulation. The scheduling results (frozen vs on time) don't depend on emulation speed.

## What's next
- Run on a Raspberry Pi 5 with a real pressure sensor (I²C ADC) and stepper driver.
- Measure true jitter on hardware.
- Add a watchdog and a high-availability manager for `pumpd` itself.

## AI disclosure
The on-device detector is a small logistic model I trained (code in `tools/`). Development was assisted by Claude Code.
