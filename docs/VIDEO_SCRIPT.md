# Demo video script (target 2:45, hard limit 3:00)

Record the screen at 1440×900: the dashboard in a browser plus a terminal ssh'd into the QNX guest. Voice-over can be recorded separately. Keep the QEMU console visible for the first shot so it's clear this is QNX 8.0.

| Time | On screen | Voice-over |
|---|---|---|
| 0:00–0:15 | Title card "Vigil", then the QEMU console showing QNX 8.0 booting | "Bedside monitors are getting AI. But an AI model sitting next to a cardiac-arrest alarm is a new risk. Vigil uses the QNX microkernel so the AI can never get in the alarm's way." |
| 0:15–0:40 | Terminal: `uname -a`, then `pidin -p sentinel,guardian,copilot,vitalsd,gateway` | "Five separate QNX processes. The Guardian alarm engine runs at FIFO priority 70. The AI copilot runs at 10, and at startup it permanently gave up the right to raise that. The sentinel supervises everything." |
| 0:40–1:00 | Dashboard: normal sinus rhythm, waveforms sweeping, latency histogram | "The vitals driver is a QNX resource manager at /dev/vitals, sampling at 250 Hz. Every sample's alarm decision is timed. Here's the Guardian's latency, well under its 2 ms budget." |
| 1:00–1:25 | Click **Deteriorate**. The copilot card turns to "Deteriorating" while the banner stays clear | "Now the patient slowly declines. No threshold has been crossed, so there's no alarm yet. But the copilot spots the trend. In testing it warned almost five minutes before the first alarm." (Cut the wait in editing.) |
| 1:25–2:05 | Turn on **CPU storm**, click **VFib**: red alarm banner, histogram unchanged. Then **Crash**: the event log shows the restart time. Then **Escalate**: "EPERM" in the event log | "Let's attack it. The AI floods every core with busy threads, and the patient goes into VFib. The alarm fires on time anyway. Crash the AI and the sentinel restarts it within milliseconds. When it tries to raise its own priority, the kernel says no." |
| 2:05–2:30 | Turn on **Ablation** with the storm still on: histogram tail moves right, alarm is late | "Here's why it matters. With the Guardian demoted to the AI's priority, the same storm delays the alarm. That's the failure this architecture rules out." |
| 2:30–2:45 | Terminal: `slay vitalsd`. SENSOR FAULT banner, then the driver comes back | "Even the driver can fail. The Guardian raises a sensor fault right away, and the sentinel brings the driver back." |
| 2:45–2:55 | Closing card: GitHub URL, "QNX 8.0 · QEMU aarch64 · MIT" | "Vigil: let the AI help, never let it hurt. Built on QNX 8.0." |

Before uploading:
- The video must be **public** on YouTube and under 3:00.
- Don't show any copyrighted music.
- Paste the real latency numbers from this recording into the README "Results" section.
