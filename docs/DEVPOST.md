# Devpost submission text: Vigil

**Category:** Robotics & Medical
**Also eligible for:** Best use of QNX-specific Technologies; Best Codelab/Tutorial (see docs/CODELAB.md)

## Tagline
An AI copilot in a bedside monitor that, thanks to the QNX microkernel, can never delay a life-critical alarm.

## Inspiration
Bedside monitors are starting to get AI features that notice a patient is slowly getting worse before any threshold alarm fires. That creates a new problem. A neural network is large, changes with every retrain, and can't be verified like a few hundred lines of alarm logic. If it shares a process, CPU budget or memory with the alarms, a bug in the model becomes a bug in the alarms. We wanted to show that the OS can keep the two apart.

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

## How we built it
- Portable C11 core:
  - Simulator: sum-of-Gaussians ECG with per-rhythm RR processes.
  - Guardian detector.
  - Copilot feature extraction and MLP inference.
  - Unit tests run on any host.
- Copilot: an 8→16→3 MLP trained in numpy on 700 simulated patients and exported as a C header. Inference takes microseconds with no runtime dependencies.
- QNX layer:
  - `resmgr_attach` with an extended OCB. Blocked readers are parked and replied to from a `timer_create` → pulse tick with `MsgReplyv`.
  - `name_attach`/`MsgSendPulse` heartbeats.
  - `posix_spawn` with scheduling attributes, plus `RLIMIT_AS` inherited at spawn.
  - `procmgr_ability` deny + lock.
- Built with `qcc` from SDP 8.0 in an x86_64 Linux container on an Apple Silicon Mac. Runs on QNX 8.0 in QEMU aarch64 with HVF acceleration.

## Challenges
- The SDP host tools don't run on macOS, so we built a Rosetta container toolchain and run the QNX image in native QEMU. The codelab is about this setup.
- Detecting ventricular fibrillation needed a separate rule for wide, fibrillatory complexes. Plain QRS detection either missed VF or reported it as bradycardia.
- An early copilot raised false advisories on every abrupt heart-rate change. The fix was adding abrupt-but-stable windows to the training data, which brought it to 0 false advisories across 18 stable runs.

## Accomplishments
- The alarm path's latency stays flat while the AI is spinning every core, crashing, leaking and trying to escalate. The ablation switch shows the failure that the architecture prevents.
- The AI adds clinical value (a few minutes' early warning, AF detection) without being in the safety path at all.

## What we learned
On QNX, safety comes from structure rather than from careful code. With priority ceilings, abilities locked at startup and per-process address spaces, the copilot doesn't need to be trusted.

## What's next
- Validate on real waveform datasets (MIT-BIH, MIMIC).
- Add adaptive partitioning to guarantee CPU budgets as well as priorities.
- Run a real sensor front end on a Raspberry Pi.

## Honest limits
All data is synthetic, from our own simulator. This is a research demo, not a medical device.

## Evidence of QNX use
See the "Evidence of QNX use" table in the README. It maps each QNX feature to the file and function that uses it:

- `qnx/vitalsd.c`: resource manager.
- `qnx/sentinel.c`: message passing, spawn and supervision.
- `qnx/copilot.c`: `procmgr_ability` lockdown.
- `qnx/guardian.c`: real-time alarm loop.
- `tools/mkimage.sh`: boot customization.
