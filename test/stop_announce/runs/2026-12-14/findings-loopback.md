# Findings: 2026-12-14, the loopback gist's stop-word rejection, on our stop test

The gist ("Testing a timestamped loopback microphone on Home Assistant Voice Preview
Edition", balloobbot) proposes the same idea as our `playback_wake_word` veto
(`findings-veto.md`), built differently. This runs it through the same tests.

## The build

- **ESPHome:** the gist's Voice PE yaml (balloobbot/home-assistant-voice-pe@7d30a83). It
  is `dev`'s yaml plus 23 lines:
  - a `loopback` speaker between the mixer and the I²S speaker;
  - its microphone, resampled to 16 kHz;
  - `micro_wake_word: playback_rejection` (stop model, window 250 ms), all from
    balloobbot/esphome@7918735.
- **Test hooks:** the same as every other run here (`vpe-stop-test-loopback.local.yaml`):
  - our local `voice_kit`, for the AEC fixes;
  - plaintext API, the arm, update and forget buttons.

  None of our veto code or our micro_wake_word lock patch is in it.
- **XMOS:** the PR build (esphome/voice-kit-xmos-firmware#13: 1.3.106 rebased onto
  `dev`). Our veto run used the development build of 1.3.106; the AEC code is the same.
- **Stimuli, cases, rounds and room:** the same as `findings.md` and
  `findings-veto.md`, with `--warm-setup`.

## Result: also no false stops

Announcements the device's own "stop" ended, out of those played:

| case | AEC fixes 1.3.106 | + our veto (2 s window) | + loopback (250 ms) |
|---|---|---|---|
| cold (0.5) | 2/8 | 0/8 | 0/8 |
| steady (0.5) | 0/8 | 0/8 | 0/8 |
| up (0.5 → 0.8) | 6/8 | 0/8 | 0/8 |
| down (0.8 → 0.5) | 0/8 | 0/8 | 0/8 |
| max (1.0) | 4/8 | 0/8 | 0/8 |
| all | **12/40** | **0/40** | **0/40** |

Per-announcement tables: `summary-loopback.md`.

| | our veto | loopback |
|---|---|---|
| stop sentences the playback copy heard | 160/160 | 160/160 |
| mic detections, all ignored | 24 | 17 |
| from the playback's last detection to the ignored mic detection | 45–188 ms (clock time) | 25–64 ms (DAC-aligned) |
| margin to the window | 2 s: 10×, 1 s: 5× | 250 ms: 4× |
| errors, missed reference blocks, crashes | none (with the lock patch) | none |

- **Both caught every echo detection.** The loopback build logged no "Missed …
  playback reference blocks" and no inference errors.
- **24 against 17 mic fires** is run-to-run variation in how often the echo gets
  through. The AEC firmware was the same, and the veto doesn't change the echo. It is
  not a difference between the vetoes.
- **The loopback's timing is tighter, because it is aligned to the DAC.**
  - Its rejections came 25–64 ms after the playback copy's last above-cutoff frame.
    That is close to the gist's own 29–58 ms.
  - Ours times by the clock, on audio taken 200–300 ms before the DAC. So it needs a
    wider window, and how wide depends on the buffer sizes.

## A person's "stop": the loopback's blind spot is smaller

`real_stop.py`, the same as for our veto: desk speakers playing the cloud voice's "Stop.",
VPE at 0.5, 3 times per case (data in `real-stop-loopback/`, ours in
`real-stop-veto-1s/`):

| when the "person" says stop | our veto (1 s window) | loopback (250 ms) |
|---|---|---|
| 4 s into an announcement with no "stop" | ended 3/3 | ended 3/3 |
| about 3 s after the device's own first "stop" | ended 3/3 | ended 3/3 |
| 0.2 s after the device's own "Stop." ends | **ignored 3/3** | **ended 3/3** |

A person who answers the device's "stop" straight away is heard by the loopback build
and ignored by ours. To ignore that person's word, the loopback's window would have to
reach past their reaction time, not just past the echo's path.

## Conclusion

Both vetoes take false stops from 12/40 to 0/40 on top of the AEC fixes. The loopback
design is the one to ship:
- **Smaller blind spot:** it lets through a person's "stop" said right after the device's.
- **Timing that doesn't depend on buffer sizes,** thanks to the DAC timestamps.
- **No concurrency problem:** its model runs inside micro_wake_word's task.
- **It hears everything the device plays,** not only announcements.

Our `playback_wake_word` component and the micro_wake_word lock patch can be dropped.

## Not compared

- CPU load and memory use.
- Music or media playing under an announcement. The loopback hears the media too, so
  while the stop model is armed it would also reject the echo of a "stop" sung in a
  song. Ours would not.
- A real person's voice, other rooms and other volumes for the person check.
