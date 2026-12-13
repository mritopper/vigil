# Vigil

**A bedside patient monitor that runs an AI copilot next to its life-critical alarms, and uses the QNX 8.0 microkernel to guarantee the AI can never delay an alarm.**

Hospitals want AI in medical devices: models that notice a patient is slowly getting worse minutes before any threshold alarm fires. But an AI model is large, changes often, and can't be verified the way alarm logic is. If it shares a CPU and memory with the alarms, then a bug in the model is a bug in the alarms.

Vigil splits the monitor into separate QNX processes, each with its own address space, priority and permissions:

| Process | Role | Scheduling | Trust |
|---|---|---|---|
| `vitalsd` | Resource manager at `/dev/vitals/{ecg,ctl,status}`; produces 250 Hz ECG / pleth / respiration / SpO2 from a physiological simulator | FIFO 60, 250 Hz timer pulse | trusted |
| `guardian` | Deterministic alarm engine (Pan-Tompkins QRS detection, IEC 60601-1-8 alarm priorities: asystole, VT/VF, SpO2, brady/tachy, lead-off) | **FIFO 70**, memory locked | trusted, small, auditable |
| `copilot` | On-device neural net that predicts deterioration and AF from heart-rate variability and SpO2 trends; **advisory only** | RR 10, 256 MB `RLIMIT_AS`, gives up its abilities at start | **untrusted** |
| `sentinel` | Supervisor: spawns everything with explicit priorities, watches heartbeat pulses, restarts on crash or hang, runs a fail-safe if the Guardian goes silent | FIFO 65 | trusted |
| `gateway` | HTTP + Server-Sent Events dashboard on port 8080 | RR 12 | untrusted |

The Guardian runs above 63, the highest priority a process without `PROCMGR_AID_PRIORITY` may use. Right after it starts, the copilot calls `procmgr_ability()` to deny *and lock* its own priority, spawn, fork, I/O, interrupt and physical-memory abilities. Whatever the model does later, the microkernel will not let it pre-empt the alarm path.

The dashboard has buttons to break the AI on purpose while you watch the Guardian's latency histogram:

- **CPU storm**: the copilot spins `2 × ncpu` busy threads.
- **Crash**: a NULL write. The sentinel restarts the copilot and reports detect-to-ready time.
- **Hang**: heartbeats stop. The watchdog kills and restarts the copilot.
- **Memory leak**: 16 MB every 50 ms until `RLIMIT_AS` stops it.
- **Escalate**: the copilot tries `pthread_setschedparam(FIFO, 75)` and gets `EPERM`.
- **Kill driver**: the Guardian raises SENSOR FAULT within one sample period and reconnects.
- **Ablation**: demotes the Guardian to the copilot's priority, which shows what this design prevents.

## Results

**Simulated data.** All results below use synthetic data from Vigil's own physiological simulator, not real patients. Vigil is a research demo, not a medical device.

Host unit tests (`make test`, 5 seeds × 8 rhythms):

- Guardian: every scenario alarms correctly, with no false alarms during normal sinus rhythm (NSR) or AF.
  - Alarm times: VTach in 1.7–2.3 s, VFib in 1.4–3.7 s, asystole in about 3.3 s.
- Copilot (8→16→3 MLP, trained on 700 simulated patients, tested on 150 held-out patients):
  - Accuracy: 0.997.
  - Deterioration: an advisory came a **mean of 4.9 minutes before the Guardian's first threshold alarm**, over 24 unseen deterioration runs, with none missed.
  - AF: flagged in 17 s on average (12/12). The Guardian has no AF rule.
  - False advisories: 0 across 18 stable 10-minute runs. 4 of the 12 AF onsets briefly showed "deteriorating" before AF.

On QNX 8.0 (QEMU aarch64, HVF on Apple Silicon): *Guardian p50/p99/max latency, with and without the chaos modes, plus restart times. These will be filled in from the dashboard during the demo run.*

## Evidence of QNX use

| QNX feature | Where |
|---|---|
| Resource manager (`resmgr_attach`, extended OCB, `io_read`/`io_write`/`io_unblock`, blocked readers replied later with `MsgReplyv` + `_RESMGR_NOREPLY`) | [`qnx/vitalsd.c`](qnx/vitalsd.c): `io_read`, `reply_samples`, `io_unblock`, `main` |
| Timer to pulse to dispatch (`timer_create` + `SIGEV_PULSE`, `pulse_attach`, `message_connect(MSG_FLAG_SIDE_CHANNEL)`) | [`qnx/vitalsd.c`](qnx/vitalsd.c): `on_tick`, `main` |
| Native message passing (`name_attach`, `name_open`, `MsgReceive`/`MsgReply`, `MsgSendPulse` heartbeats) | [`qnx/sentinel.c`](qnx/sentinel.c): `main`, `reaper`; [`qnx/common.c`](qnx/common.c): `sentinel_connect`; [`qnx/guardian.c`](qnx/guardian.c), [`qnx/copilot.c`](qnx/copilot.c) heartbeat loops |
| Priority-based real-time scheduling, `posix_spawn` with scheduling attributes, `mlockall` | [`qnx/sentinel.c`](qnx/sentinel.c): `spawn_child`; [`qnx/guardian.c`](qnx/guardian.c): `main`, `set_prio` |
| Security policy via `procmgr_ability` (deny and lock) | [`qnx/copilot.c`](qnx/copilot.c): `lock_down`, `chaos` (escalate mode) |
| Process isolation, crash containment, supervised restart, `RLIMIT_AS` | [`qnx/sentinel.c`](qnx/sentinel.c): `restart`, `ready`, `spawn_child` |
| Boot customization (mkqnximage snippets start the system at boot) | [`tools/mkimage.sh`](tools/mkimage.sh) |

## Build and run

- **QNX version:** QNX SDP 8.0 (QNX Everywhere license)
- **Target:** QEMU `virt` aarch64le, built with `mkqnximage --type=qemu --arch=aarch64le`. The aarch64le binaries should also run on a Raspberry Pi 4 QNX image, but this is untested.
- **Toolchain:** `qcc -Vgcc_ntoaarch64le` (GCC for QNX 8.0), run in an x86_64 Ubuntu 22.04 container

### Host prerequisites

The SDP host tools ship for Linux x86_64 and Windows. On a Mac (including Apple Silicon):

1. Install QNX Software Center for macOS and activate your QNX license.
2. Install **QNX SDP 8.0** to `~/qnx800`, then add **QNX SDP Host Tools (Linux 64-bit)**.
3. Install Docker. Colima on Apple Silicon works well: `brew install colima docker qemu && colima start --vm-type vz --vz-rosetta`.

On Ubuntu 22.04/24.04 x86_64, source `~/qnx800/qnxsdp-env.sh` and run the same commands without `tools/qnxenv`.

### Build

```bash
make test                                 # host unit tests: detector + copilot (any OS)
tools/qnxenv make qnx                     # cross-compile 5 QNX binaries -> build/qnx-aarch64le/
tools/qnxenv tools/mkimage.sh             # QNX 8.0 QEMU image with Vigil in /data/vigil
```

### Run

```bash
tools/run-qemu.sh                         # boots QNX; Vigil starts automatically
open http://localhost:8080                # dashboard
ssh -p 2222 root@localhost                # optional: pidin, slay copilot, cat /dev/vitals/status ...
```

Things to try on the target:

```bash
pidin -p sentinel,guardian,copilot,vitalsd,gateway   # priorities: guardian 70f, copilot 10r
cat /dev/vitals/status                               # driver tick jitter and readers
echo vfib > /dev/vitals/ctl                           # change the patient's rhythm
slay copilot                                          # sentinel restarts it; Guardian unaffected
```

### Desktop UI harness (not QNX)

`make desktop && build/host/vigil-desktop web 8090` runs everything in one process on macOS or Linux, for working on the dashboard. It has none of the isolation and is not the product.

## Repository layout

```
core/     portable C11: simulator, Guardian detector, copilot features + model, shared-state layout, HTTP/SSE
qnx/      the QNX 8.0 system: vitalsd, guardian, copilot, sentinel, gateway
web/      dashboard (vanilla JS, canvas)
tools/    qnxenv (build container), mkimage.sh, run-qemu.sh, train_copilot.py
docs/     codelab, design notes
```

To retrain the copilot: `make model PYTHON=python3`. Use `arch -x86_64 python3` if your numpy is an Intel build.

## License

MIT. See [LICENSE](LICENSE).
