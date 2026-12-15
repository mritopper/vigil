# Vigil

**A bedside patient monitor that runs an AI copilot next to its life-critical alarms, and uses the QNX 8.0 microkernel to keep the AI out of the alarms' way.**

Hospitals want AI in medical devices: models that notice a patient is slowly getting worse minutes before any threshold alarm fires. But an AI model is large, changes often, and can't be verified the way alarm logic is. If it shares a CPU and memory with the alarms, then a bug in the model is a bug in the alarms.

Vigil splits the monitor into separate QNX processes, each with its own address space, priority and permissions:

| Process | Role | Scheduling | Trust |
|---|---|---|---|
| `vitalsd` | Resource manager at `/dev/vitals/{ecg,ctl,status}`; produces 250 Hz ECG / pleth / respiration / SpO2 from a physiological simulator | FIFO 60, 250 Hz timer pulse | trusted |
| `guardian` | Deterministic alarm engine (Pan-Tompkins QRS detection, IEC 60601-1-8 alarm priorities: asystole, VT/VF, SpO2, brady/tachy, lead-off) | **FIFO 70**, memory locked | trusted, small, auditable |
| `copilot` | On-device neural net that predicts deterioration and AF from heart-rate variability and SpO2 trends; **advisory only** | RR 10, 256 MB `RLIMIT_AS`, gives up its abilities at start | **untrusted** |
| `sentinel` | Supervisor: spawns everything with explicit priorities, watches heartbeat pulses, restarts on crash or hang, runs a fail-safe if the Guardian goes silent | FIFO 65 | trusted |
| `gateway` | HTTP + Server-Sent Events dashboard on port 8080 | RR 12 | untrusted |

The Guardian runs above 63, the highest priority a process without `PROCMGR_AID_PRIORITY` may use. Right after it starts, the copilot calls `procmgr_ability()` to deny *and lock* its own priority, spawn, fork, I/O, interrupt and physical-memory abilities. From then on, the kernel refuses any attempt by the copilot to run above priority 63, so it can't preempt the alarm path.

The dashboard has buttons to break the AI on purpose while you watch the Guardian's latency histogram:

- **CPU storm**: the copilot spins `2 × ncpu` busy threads.
- **Crash**: a NULL write. The sentinel restarts the copilot and reports detect-to-ready time.
- **Hang**: heartbeats stop. The watchdog kills and restarts the copilot.
- **Memory leak**: 16 MB every 50 ms until `RLIMIT_AS` stops it.
- **Escalate**: the copilot tries `pthread_setschedparam(FIFO, 75)` and gets `EPERM`.
- **Kill driver**: the Guardian raises SENSOR FAULT and reconnects once the sentinel has restarted the driver.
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

On QNX 8.0 (QEMU aarch64le on an Apple Silicon Mac). Measured on the running target, 24 s per row. Latency is the time from sample acquisition to alarm decision, against a 2 ms budget:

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
- **Target:** QEMU aarch64le (`virt-7.2`, Cortex-A76, 4 CPUs, 1 GB RAM), image built with `mkqnximage --type=qemu --arch=aarch64le`. Tested with QEMU 11.1.4 on an Apple Silicon Mac. The aarch64le binaries should also run on a Raspberry Pi 4 QNX image, but this is untested.
- **Toolchain:** `qcc -Vgcc_ntoaarch64le` (GCC for QNX 8.0), run in an x86_64 Ubuntu 22.04 container

### Host prerequisites

The SDP 8.0 host tools run on Linux x86_64 and Windows. On a Mac, use an x86_64 Linux container:

1. Get a free QNX Everywhere license at http://www.qnx.com/products/everywhere/ and deploy it to yourself in the myQNX License Manager.
2. Install a container runtime and QEMU: `brew install colima docker qemu && colima start --vm-type vz --vz-rosetta --cpu 4 --memory 6`.
3. Download QNX Software Center for Linux and, inside the container, install **QNX SDP 8.0** (`com.qnx.qnx800`) to `~/qnx800`. Then add these packages: `com.qnx.qnx800.host.mkqnximage`, `com.qnx.qnx800.target.driver.virtio` and `com.qnx.qnx800.target.qemuvirt`. The exact commands are in [docs/CODELAB.md](docs/CODELAB.md).

On Ubuntu 22.04/24.04 x86_64, source `~/qnx800/qnxsdp-env.sh` and run the commands below without `tools/qnxenv`.

### Build

```bash
make test                                 # host unit tests: detector + copilot (any OS)
tools/qnxenv make qnx                     # cross-compile 5 QNX binaries -> build/qnx-aarch64le/
tools/qnxenv tools/mkimage.sh             # QNX 8.0 QEMU image with Vigil in /data/vigil
```

### Run

```bash
tools/run-qemu.sh                         # boots QNX in about 20 s; Vigil starts automatically
open http://localhost:8080                # dashboard
ssh -p 2222 root@localhost                # optional (development image, password: root)
```

Things to try on the target:

```bash
pidin -p guardian                                    # priority 70f (FIFO)
pidin -p copilot                                     # priority 10r (round robin)
cat /dev/vitals/status                               # driver tick jitter and readers
echo vfib > /dev/vitals/ctl                           # change the patient's rhythm
slay copilot                                          # sentinel restarts it; Guardian unaffected
```

### Desktop UI harness (not QNX)

`make desktop && build/host/vigil-desktop web 8090` runs everything in one process on macOS or Linux, for working on the dashboard. It has none of the isolation and is not the product.

## Known limits

- **Emulated target.** QEMU runs QNX without hardware acceleration on a desktop OS that isn't real-time, so host scheduling adds latency spikes. The comparison between configurations is meaningful; the absolute numbers are not a certification of anything. Real hardware is the next step.
- **Rare stalls.** A longer run (50,734 samples, no CPU flood) had a worst case of 14.5 ms, with 15 samples over budget. Once, with no fault injected, the Guardian and the copilot both missed heartbeats together, and the sentinel raised the failsafe and restarted the Guardian in 17 ms. A pause of the whole emulator is the likely cause, but I haven't confirmed it.
- **Shared telemetry is writable.** All processes map one shared-memory block for dashboard statistics, and the copilot's mapping is read-write. It also holds the ablation switch. The Guardian takes its samples from the driver and not from this block, but a product would give the copilot a separate region and drop the ablation switch.
- **Everything starts as root.** The copilot drops abilities rather than running under its own user and a `secpol` policy.
- **The failsafe is a flag on the dashboard.** A real device would drive independent alarm hardware.

## Repository layout

```
core/     portable C11: simulator, Guardian detector, copilot features + model, shared-state layout, HTTP/SSE
qnx/      the QNX 8.0 system: vitalsd, guardian, copilot, sentinel, gateway
web/      dashboard (vanilla JS, canvas)
tools/    qnxenv (build container), mkimage.sh, run-qemu.sh, train_copilot.py
docs/     codelab (tested end to end), Devpost text
```

To retrain the copilot: `make model PYTHON=python3`. Use `arch -x86_64 python3` if your numpy is an Intel build.

## License

MIT. See [LICENSE](LICENSE).
