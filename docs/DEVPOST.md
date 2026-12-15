# Devpost submission text: Vigil

**Category:** Robotics & Medical
**Also eligible for:** Best use of QNX-specific Technologies; Best Codelab/Tutorial (see docs/CODELAB.md)

## Tagline
An AI copilot for a bedside monitor that QNX keeps out of the life-critical alarm's way.

## Inspiration
Bedside monitors are starting to get AI features that notice a patient is slowly getting worse before any threshold alarm fires. That creates a new problem. A neural network is large, changes with every retrain, and can't be verified like a few hundred lines of alarm logic. If it shares a process, CPU budget or memory with the alarms, a bug in the model becomes a bug in the alarms. Vigil shows how the OS can keep the two apart.

## What it does
Vigil is a patient monitor split into five QNX 8.0 processes:

- **vitalsd** is a resource manager that publishes 250 Hz ECG, pleth, respiration and SpO2 at `/dev/vitals/ecg`. It is driven by a physiological simulator that can play NSR, AF, VTach, VFib, asystole, brady, tachy and slow deterioration.
- **Guardian** is the deterministic alarm engine. It does Pan-Tompkins QRS detection and raises IEC 60601-1-8 alarm priorities. It runs at FIFO 70 with memory locked.
- **Copilot** is a small on-device neural net that reads heart-rate variability and SpO2 trends.
  - On unseen simulated patients it warned of deterioration a mean of **4.9 minutes before the first threshold alarm**, and flagged AF in 17 s.
  - It is advisory only and untrusted: it runs at RR 10 under a 256 MB memory cap. At startup it calls `procmgr_ability` to deny and lock its own priority, spawn, fork and I/O abilities.
- **Sentinel** spawns everything with explicit priorities. It watches heartbeat pulses, restarts crashed or hung processes, and runs a fail-safe if the Guardian goes silent.
- **Gateway** serves the live dashboard.

The dashboard has buttons to attack the AI: CPU storm, crash, hang, memory leak, and a priority-escalation attempt. You watch the Guardian's latency histogram and the alarms while it happens. An **ablation** switch demotes the Guardian to the copilot's priority, so you can see the failure the architecture prevents.

## How I built it
- **Portable C11 core:** the patient simulator (sum-of-Gaussians ECG with a beat-interval model per rhythm), the Guardian detector, and the copilot's features and neural net. Unit tests run on any host.
- **Copilot:** an 8→16→3 neural net trained in numpy on 700 simulated patients and exported as a C header. On the QNX target, one inference takes about 22 µs.
- **QNX layer:**
  - A resource manager (`resmgr_attach` with an extended OCB). Blocked readers are parked, then answered with `MsgReplyv` from a 250 Hz timer pulse.
  - `name_attach` and `MsgSendPulse` for heartbeats and control messages.
  - `posix_spawn` with scheduling attributes, and `RLIMIT_AS` inherited at spawn.
  - `procmgr_ability` to deny and lock the copilot's abilities.
- **Toolchain:** `qcc` from QNX SDP 8.0 in an x86_64 Linux container on an Apple Silicon Mac. The target is a QNX 8.0 aarch64le image built with `mkqnximage`, running in QEMU.
- I used Claude Code as an AI coding assistant throughout: design, code, tests and this write-up.

## Results on QNX 8.0 (QEMU aarch64le)
Measured on the running target, 24 s per row. Latency is the time from sample acquisition to alarm decision, against a 2 ms budget:

| Condition | Typical (p50) | p99 | Worst | Over budget |
|---|---|---|---|---|
| Normal | 0.32 ms | 0.77 ms | 2.5 ms | 1 of 5,932 |
| AI floods all 4 cores (8 busy threads) | 0.04 ms | 0.19 ms | 4.0 ms | 3 of 5,987 |
| Same flood, **Guardian demoted to the AI's priority** | > 3 ms | > 3 ms | 21.6 ms | **5,859 of 5,999 (98%)** |

The flood lowers typical latency, probably because the emulated CPUs never go idle and so have no wake-up delay. The few over-budget samples at priority 70 also show up with no fault active.

| Fault | What happened |
|---|---|
| AI tries to set its own priority to 75 | Refused: `Operation not permitted` |
| AI crashes (NULL write) | Restarted; first heartbeat from the new process about 1.0 s later |
| AI hangs | Watchdog kills it after 3 s of silence, then the same 1.0 s restart |
| AI leaks memory | `malloc` fails at the 256 MB cap, the AI aborts and is restarted |
| Sensor driver killed | SENSOR FAULT alarm raised; driver back in 23-48 ms |

In the recorded demo, the AI's deterioration warning came 109 s before the Guardian's first alarm (a faster deterioration than in the unit tests).

## Challenges
- **No macOS host tools.** The SDP compiler runs on Linux and Windows, so I built a container toolchain. The codelab documents it.
- **Hardware acceleration doesn't boot.** With QEMU's HVF accelerator, QNX's `startup-qemu-virt` stops on an assertion in its GICv3 code, so Vigil runs in software emulation.
- **My own lockdown nearly broke the copilot.** It gives up the right to use priorities above 63, but its heartbeat pulse was set to 65. I caught this in review just before the first boot and moved the heartbeat to 60.
- **Ventricular fibrillation** needed its own detection rule. Plain beat detection missed it.
- **False AI warnings.** An early copilot flagged every abrupt heart-rate change. Adding abrupt-but-stable examples to the training data brought false advisories to 0 across 18 stable 10-minute runs.

## What I'm proud of
- The ablation switch. It turns "trust the architecture" into something you can see: same code and same CPU flood, with one priority changed.
- The AI can give minutes of early warning without being part of the alarm path.

## What I learned
Much of the safety here comes from structure: priorities, locked abilities and separate address spaces limit what the copilot can do even when it misbehaves.

## What's next
- Validate on real waveform datasets (MIT-BIH, MIMIC).
- Add adaptive partitioning to guarantee CPU budgets as well as priorities.
- Run a real sensor front end on a Raspberry Pi.

## Honest limits
All patient data is synthetic, from Vigil's own simulator. The target is emulated, so the latency numbers compare configurations and don't certify anything. A longer run had a 14.5 ms worst case, and once the Guardian missed heartbeats with no fault injected and was restarted in 17 ms, probably because the whole emulator paused. The copilot can also still write to the shared dashboard statistics; see "Known limits" in the README. This is a research demo, not a medical device.

## Evidence of QNX use
See the "Evidence of QNX use" table in the README. It maps each QNX feature to the file and function that uses it:

- `qnx/vitalsd.c`: resource manager.
- `qnx/sentinel.c`: message passing, spawn and supervision.
- `qnx/copilot.c`: `procmgr_ability` lockdown.
- `qnx/guardian.c`: real-time alarm loop.
- `tools/mkimage.sh`: boot customization.

In the demo video:

- 0:11: QNX 8.0 boot log, `uname`, and live `pidin` output showing the Guardian at 70f and the copilot at 10r
- 0:24: resource manager stream and per-sample latency
- 0:38: the AI's early warning (10x speed)
- 0:53: CPU flood during ventricular fibrillation
- 1:06: refused priority escalation, then crash and restart
- 1:18: ablation, with the Guardian at the AI's priority
- 1:27: driver killed and restarted
