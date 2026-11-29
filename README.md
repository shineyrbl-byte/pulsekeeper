# 🫀 Pulsekeeper

**A safety-critical infusion pump controller for QNX 8.0**, built to show what a real-time microkernel guarantees and a desktop OS can't:

- a **1 kHz control loop driven by kernel timer pulses**, not sleeps
- a **`/dev/pump` resource manager**: the pump is a file (`cat` for status, `echo` for commands)
- the pressure-sensor driver in its **own process**, talking by **message passing**: `kill -9` it mid-infusion and the dose is never lost
- **`SCHED_SPORADIC` budgets** that stop a runaway process from starving the pump (QNX 8.0's replacement for adaptive partitioning)
- an **on-device AI occlusion detector** with a measured worst-case execution time, catching blocked IV lines minutes before the classic pressure alarm

> Category: **Robotics & Medical** · QNX Global Hackathon 2026 · Simulation only. This is not a medical device.

> ✅ **Submitted to the QNX Global Hackathon 2026** (Robotics & Medical) on 29 Nov 2026. Reviewers: the [Where QNX is used](#where-qnx-is-used-for-reviewers) table maps each QNX 8.0 feature to files and functions; [Build and run](#build-and-run) gives QNX SDP 8.0, qcc 12.2.0 and the QEMU target. Measured results are in [`docs/`](docs).

**▶️ Demo video (2:23): https://youtu.be/QIpSZ84Xz1k**. Chapters: 0:12 QNX terminal · 0:33 live dashboard · 0:44 kill -9 driver · 1:00 occlusion · 1:17 SCHED_FIFO runaway · 1:35 SCHED_SPORADIC · 1:48 results

![Pulsekeeper](docs/gallery/1-cover.png)

## Results measured on QNX 8.0

| What | Result |
|---|---|
| **Kill the sensor driver** (`kill -9 sensord` mid-infusion) | `pkguard` respawned it in **2.4 ms**. The gap was under the 50 ms safety timeout, so dosing **never paused**. If a driver stays down longer, the pump holds the motor within 50 ms and resumes automatically (unit-tested). |
| **Blocked IV line at 5 mL/h** | The AI detector raised the alarm **44 s** after the block, at **36.5 mmHg**. A fixed 300 mmHg alarm needs about 7.5 minutes at this rate. |
| **Runaway process at priority 70** (`SCHED_FIFO`, one busy thread per CPU) | The control loop froze for **9.3 s** and the patient got **77% less drug** in that window. The safety hold engaged. |
| **The same runaway under `SCHED_SPORADIC`** (2 ms budget per 10 ms) | Worst tick gap **8.0 ms**, **0** safe holds, and the dose was **identical to baseline**. |

Data: [`docs/scheduling_experiment.json`](docs/scheduling_experiment.json) and [`docs/occlusion_eval.json`](docs/occlusion_eval.json).

### About the timing numbers

The demo target is QNX 8.0 on **QEMU x86_64, fully emulated** on an Apple Silicon Mac. Emulation adds its own delay, so absolute jitter (a few ms worst case) reflects QEMU, not QNX. That's why the experiment measures **scheduler behaviour**: whether the control loop runs at all while a higher-priority process misbehaves. That result doesn't depend on emulation speed.

We tried native-speed aarch64 under Apple's hypervisor (HVF). It fails because Apple CPUs report no GIC system-register interface, which `startup-qemu-virt` requires for GICv3. On a Raspberry Pi 5 or x86 hardware the same binaries apply.

For contrast, the same control code timed by `nanosleep()` on macOS (`tools/hostsim.c`, native, not emulated) had a worst tick of **18 ms** and 287 missed ticks in 98 s.

## Gallery

| | |
|---|---|
| ![Live dashboard](docs/gallery/2-live-dashboard.png) | ![Running on QNX](docs/gallery/3-running-on-qnx.png) |
| ![Fault isolation and occlusion](docs/gallery/4-fault-and-occlusion.png) | ![SCHED_SPORADIC](docs/gallery/5-scheduling.png) |

## How it works

```
                 ┌──────────────── pumpd ─────────────────────────────────┐
 timer_create +  │ control thread (SCHED_FIFO 60)                          │
 SIGEV_PULSE ───▶│   MsgReceive() on one name_attach channel               │
 every 1 ms      │     tick pulse → pk_tick(): motor steps, safety checks  │
                 │     sensor msg → occlusion detector → MsgReply(flow)    │
  sensord ──────▶│                                                         │
  (own process,  │ resource manager thread (prio 15): /dev/pump            │◀── telemetryd ◀──TCP── dashboard (host)
   MsgSend 100Hz)│   read → JSON status, write → validated commands        │◀── echo "start 5" > /dev/pump
                 └─────────────────────────────────────────────────────────┘
  pkguard: posix_spawn + waitpid supervisor that restarts sensord
  hog: runaway generator (SCHED_FIFO or SCHED_SPORADIC), for the scheduling demo
```

- **One thread does everything time-critical.** It's fed by the kernel's priority-ordered message queue, so there's no polling and no sleep-based timing. Shared state uses QNX's priority-inheritance mutexes.
- **The portable core** (`core/`) is plain C with no OS calls, no allocation, and time passed in. That makes it deterministic and unit-testable on any host:
  - drift-free Bresenham step scheduling: 1-hour dosing error under one motor step
  - safety limits and bolus lockout
  - sensor-loss hold
  - VTBI, then KVO (keep vein open)
  - occlusion latch that needs an operator to clear it
- **The occlusion detector** (`core/occlusion.c`) works like this:
  - median-filters 100 Hz pressure into 1 s samples, so cough spikes vanish
  - computes 5 trend features over 60 s, relative to what the current flow rate *should* produce if the line were blocked
  - a logistic model trained by `tools/train.py` turns them into a probability
  - the model and a 300 mmHg backstop run in parallel; the model is faster at low rates, the backstop at high rates
- **Detector evaluation:** 200 held-out simulated infusions, scored the way an alarm is judged clinically:

| Rate | Model, median time to alarm | 300 mmHg threshold |
|---|---|---|
| 1 mL/h | 88 s (1 of 9 missed) | never fired in the 25-minute run (9 of 9) |
| 2 mL/h | 44 s | 932 s (4 of 8 never fired) |
| 3 mL/h | 50 s | 767 s |
| 5 mL/h | 39 s | 456 s |
| 10 mL/h | 37 s | 236 s |
| 50 mL/h | 34 s | 51 s |

False alarms: **2 in 51 hours** of normal infusion, with coughs and drift included.

## Where QNX is used (for reviewers)

| QNX feature | Where |
|---|---|
| Timer pulses: `timer_create` + `SIGEV_PULSE_INIT`, `TIMER_TOLERANCE` high-resolution request | `qnx/pumpd.c` → `control_thread()` |
| Native message passing: `name_attach`, `MsgReceive`, `MsgReply`, `MsgError`, `_IO_CONNECT`, `_PULSE_CODE_DISCONNECT` | `qnx/pumpd.c` → `control_thread()`; `qnx/sensord.c` (`name_open`, `MsgSend`, `MsgReceivePulse`) |
| Resource manager `/dev/pump`: `resmgr_attach`, `iofunc_*`, `dispatch_*`, `resmgr_msgget` | `qnx/pumpd.c` → `resmgr_thread()`, `io_read()`, `io_write()` |
| Cycle-accurate timing: `ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec` | `qnx/pumpd.c` (jitter, loop work time, detector WCET) |
| `SCHED_SPORADIC` budgets (`sched_ss_*`), per-thread CPU-time clocks | `qnx/hog.c` |
| Process supervision: `posix_spawnp`, `waitpid`, `slay` | `qnx/pkguard.c`, `qnx/telemetryd.c` |
| `procmgr_ability`, `mlockall` | `qnx/pumpd.c` → `main()` |
| QNX image build: `mkqnximage --type=qemu` | instructions below |

## Build and run

**QNX version:** QNX SDP 8.0 (QNX Everywhere, non-commercial licence).
**Toolchain:** `qcc` 12.2.0 (`gcc_ntox86_64`, `gcc_ntoaarch64le`).
**Target:** QEMU x86_64, built with `mkqnximage` (aarch64le binaries also build, for Raspberry Pi 5 or other boards).

### 1. Install QNX SDP 8.0
1. Get a free licence at https://www.qnx.com/getqnx.
2. Install the **QNX Software Center**. On Apple Silicon it's an Intel app, so install Rosetta first: `softwareupdate --install-rosetta`.
3. In Software Center, install:
   - **QNX Software Development Platform 8.0**, into `~/qnx800`
   - **QNX SDP Host Tools (Linux 64-bit)**
   - *(for aarch64 QEMU)* `com.qnx.qnx800.target.qemuvirt`

### 2. Build (Linux, or macOS/Windows via Docker)
```bash
git clone https://github.com/shineyrbl-byte/pulsekeeper && cd pulsekeeper
make -C tests                              # 130 host unit-test checks (ASan + UBSan)
docker/qnx-build.sh make -C qnx ARCH=x86_64     # → build/x86_64/{pumpd,sensord,pkguard,hog,telemetryd}
docker/qnx-build.sh make -C qnx ARCH=aarch64le  # → build/aarch64le/...
```
On a Linux host with the SDP, just run `source ~/qnx800/qnxsdp-env.sh && make -C qnx`. `docker/qnx-build.sh` runs the same command in an x86_64 Ubuntu container with `~/qnx800` and your licence mounted. On Apple Silicon, start the Docker VM with Rosetta, for example `colima start --vm-type vz --vz-rosetta`.

### 3. Make and boot a QNX image
```bash
mkdir -p target/vm-x86 && ssh-keygen -q -t ed25519 -N '' -f target/id_ed25519
docker/qnx-build.sh bash -c 'cd target/vm-x86 && mkqnximage --type=qemu --arch=x86_64 --cpu=2 --ram=1G \
    --ssh-ident=$PWD/../id_ed25519.pub --hostname=pulsekeeper --noprompt --build'
cd target/vm-x86 && qemu-system-x86_64 -smp 2 -cpu max -m 1G -nographic -kernel output/ifs.bin \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:10022-:22,hostfwd=tcp:127.0.0.1:8090-:8090 -device virtio-net-pci,netdev=net0
```

### 4. Deploy and run
```bash
target/qsh 'mkdir -p /tmp/pk' && target/qcp build/x86_64/* /tmp/pk/
target/qsh 'cd /tmp/pk && export PATH=/tmp/pk:$PATH && (./pumpd &) ; sleep 1; (./pkguard /tmp/pk/sensord &) ; (./telemetryd &)'
target/qsh 'echo "start 5" > /dev/pump; sleep 2; cat /dev/pump'
python3 host/dashboard.py --target 127.0.0.1:8090        # → http://localhost:8080
python3 tools/experiment.py                              # the scheduling experiment
```

**`/dev/pump` commands:**
- `start <mL/h> [vtbi mL]`, `stop`, `bolus <mL> <mL/h>`, `clear`
- `sim occlude` / `sim clear` (demo: block or unblock the simulated line)
- `stats reset`

**Without a target**, `make -C tools && build/hostsim` runs the same core on your desktop with the same protocol. It labels itself "host simulation".

## Repository

```
core/        portable C: dosing state machine, timing histogram, IV-line model, occlusion detector (+ generated model)
qnx/         QNX 8.0 processes: pumpd, sensord, pkguard, hog, telemetryd + Makefile (qcc)
tests/       host unit tests
tools/       gen_data.c + train.py (detector training), hostsim.c, experiment.py
host/        dashboard (Python standard library + one HTML page)
docker/      QNX build container
docs/        measured results (JSON)
target/qsh, target/qcp   ssh/scp helpers for the QEMU target
```

## Testing

- **130 host checks** (`make -C tests`, with AddressSanitizer and UndefinedBehaviorSanitizer):
  - 1-hour dosing accuracy at 120 mL/h and 0.1 mL/h
  - limits, bolus lockout
  - hold within the timeout, then resume
  - occlusion latch
  - VTBI, then KVO
  - no burst of steps after a 2 s stall
  - histogram bounds
  - detector: 10 of 10 low-rate occlusions caught within 2 minutes; no false alarms over 20 normal minutes at 4 rates
- **Bugs found by running on QNX, now fixed with tests:**
  - A command applied mid-tick stamped the sensor time a few µs *after* the tick, and the unsigned age wrapped around, faking a dead sensor for 3 ms.
  - Supervisor notes weren't prefixed, so restarts weren't counted.
  - QNX's resource manager OCB type, `mlockall`'s header, and the `spawn()` name clash were caught at the first `qcc` build.
- **A measurement pitfall caught on QNX:** while starved, the control thread's timer pulses queue up and are processed in a burst afterwards, so tick *counts* hide a freeze. The experiment therefore reports the worst gap between ticks.

## Limitations

- **Simulation:** the pressure sensor and motor are simulated in software (`core/plant.c`). On hardware, `sensord` becomes an ADC/I²C driver and the motor step output becomes a GPIO. Nothing else changes.
- **Training data:** the detector is trained and evaluated on the simulated line model, not on clinical data.
- **Timing:** absolute timing figures come from an emulated target (see above).

## AI tools used

- **Claude Code (Anthropic)** was the coding assistant during development (code, QNX docs research, debugging qcc builds, running experiments). The design decisions, review and testing are mine.
- **The on-device occlusion detector** is my own logistic model, trained with NumPy (`tools/train.py`) on data from the same C code that runs on QNX (`tools/gen_data.c`). No cloud AI is used at runtime.
- The demo video's voiceover is synthesized with macOS text-to-speech.

## Built with

C11, QNX SDP 8.0 (`qcc`, `mkqnximage`), QEMU, Docker, Python 3 (dashboard, training with NumPy). Developed with Claude Code as a coding assistant.

## License

MIT
