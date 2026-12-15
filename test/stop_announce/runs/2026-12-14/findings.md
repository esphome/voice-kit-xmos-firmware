# Findings: 2026-12-14, "stop" during an announcement, stock 1.3.1 against the AEC fixes

## Setup

- **Device:** the VPE on the desk, in the same place and room as the AEC measurement runs
  (`test/aec_measure/runs/2026-12-14-*`). Room noise there is about −82 dBFS.
- **ESP32:** the same build in both runs: the committed `home-assistant-voice.yaml` plus
  the test hooks in `vpe-stop-test.local.yaml`. Only the embedded XMOS image differs:
  - **stock 1.3.1**: the release binary (md5 `964635c5…`, the one the shipping yaml
    pins);
  - **AEC fixes 1.3.106**: the production build of `c38a231` (md5 `7bd740ff…`), a development
    commit with this AEC code plus an extra output stage that PR #13 leaves out, with
    volume tracking (`audio_dac`) and the warm start. The device log confirms both
    were active: the reference gain followed every volume change, and every boot
    loaded the saved filter.
- **Stop word:** the stock path throughout:
  - the stop model (cutoff 0.5, sliding window 5) on channel 1, the NS stage;
  - armed 1 s into the announcement by `activate_stop_word_once`;
  - gated by micro_wake_word's VAD;
  - a detection stops the announcement through `on_wake_word_detected`.
- **Voice:** HA Cloud's en-US JennyNeural. Three announcements, each saying "stop" four
  times: about 2.5, 7, 11 and 15 s in. Every one of those stops scores 1.00 on clean
  audio.
- **Runs:** 8 rounds of the five cases per firmware, so 40 test announcements each.
  Volume 0.5 is −8.5 dB at the DAC, 0.8 is +3.0 dB, and max is +10.5 dB.

## 1. Result: the fixes halve the false stops, but loud playback still stops itself

Announcements the device's own "stop" ended, out of those played:

| case | stock 1.3.1 | AEC fixes 1.3.106 | Fisher p |
|---|---|---|---|
| cold: first announcement after a reboot (0.5) | 2/8 | 2/8 | 1.0 |
| steady: same volume as the last one (0.5) | 0/8 | 0/8 | 1.0 |
| up: right after 0.5 → 0.8 | 8/8 | 6/8 | 0.47 |
| down: right after 0.8 → 0.5 | 6/8 | **0/8** | **0.007** |
| max: at 1.0, after a conditioning announcement there | 8/8 | 4/8 | 0.08 |
| all | **24/40** | **12/40** | **0.013** |

The tables for every announcement are in `summary-cloud.md`.

- **Down is fixed.** On stock, the filter learnt at 0.8 over-subtracts at 0.5. The AEC
  then *adds* echo (−1 dB ERLE in `runs/2026-12-14-tracking`), and the first "stop"
  ended 6 of 8 announcements. With tracking, the reference drops with the volume and
  the residual stays at the room noise: 0 of 8.
- **Max is halved, and the fires come later.**
  - Stock fires on the 1st stop 7 of 8 times.
  - 1.3.106 fires on the 1st stop 3 times, the 2nd once and the 4th once, and never
    in 3 of 8.
- **Up barely changes.** 8/8 → 6/8, not significant. Some fires move from the 1st stop
  to the 2nd or 3rd.
- **Cold is the same, 2/8 on both.** 1.3.106 loaded its saved filter at every one of
  those boots. Stock cold fires much less often than its 1–8 s convergence time would
  suggest (`runs/2026-12-14-cold`). So this case may be driven by something besides
  the AEC that also restarts at boot, such as the IC or NS. This test can't tell.
- **Steady at 0.5 never fires**, on either firmware.

## 2. Why loud playback still fires: the residual only needs to beat the room noise

Every fire on both firmwares is marginal: sliding-average probability 0.50–0.65, against
the 0.5 cutoff and against 1.00 for the same words on clean audio. Stock fires at
0.51–0.65 (mean 0.57); 1.3.106 fires at 0.50–0.64 (mean 0.55). The model's front end
normalises level, so what matters is whether the residual "stop" stands above the room
noise at all, not how loud it is.

The echo levels at the AEC input come from `runs/2026-12-14-tracking`. The residual is
the echo minus the AEC's ERLE with tracking on:

| volume | echo at the mic | ERLE with tracking | residual | above room noise (−82) |
|---|---|---|---|---|
| 0.5 | −61 dBFS | ~20 dB | ~−81 dBFS | ~0 dB: never fires |
| 0.8 | −50 dBFS | 16–21 dB | ~−68 dBFS | ~14 dB: fires 6/8 |
| 1.0 | −45 dBFS | 16–19 dB | ~−62 dBFS | ~20 dB: fires 4–5/8 |

At 0.8 and above, 1.3.106 is already at the linear AEC's limit. The coherence bound
measured 15 dB at 0.8 and at max, and the AEC reaches 16–21 dB. A better adaptive filter
can't close this gap. In a noisier room more of the residual would be masked. This desk
is quiet.

## 3. What would fix the rest

These are the two items left from the original plan, and this data points at them.
The veto is now built and tested: 0/40 false stops on 1.3.106, see `findings-veto.md`.

1. **Stop-word veto (recommended next).** Run the stop model on the ESP32's own playback
   as well. Ignore a microphone detection that lands within about a second of a playback
   detection.
   - It catches these false stops at any volume, in any room, and with any AEC
     state, the cold case included.
   - The cost is one more micro_wake_word model on the S3, which runs 4–5 fine.
   - A person's "stop" still works, unless they say it in the same second the TTS says
     "stop".
2. **Residual echo suppression on the stop-word channel.** Per-bin gain from the AEC's
   echo estimate. It is more general (it would also help wake words over music) but
   harder to tune. Every fire is within 0.15 of the cutoff, so a few dB of extra
   suppression would remove most of them.

Raising the stop model's cutoff during announcements would also work against these
marginal fires. It would also make a person's "stop" less reliable, which is the point
of the stop word.

## 4. Piper side check (2 rounds per firmware)

Piper's en_US-lessac-medium "stop" sounds like "top" and scores 0.48–0.98 on clean audio.
Through the echo path it rarely fires. See `summary-piper.md`. That is why the HA Cloud
voice was the main test.

| | stock 1.3.1 | AEC fixes 1.3.106 |
|---|---|---|
| announcements ended | 0/10 | 0/10 |
| stop model fired at all | once, at max, vetoed by the VAD | never |

The smoke round before these runs, on stock with Piper, did end 2 of 5 (down and max).
So Piper's "stop" can get through, just far less often than HA Cloud's.

## Caveats

- One device, one desk position, one quiet room.
- Eight announcements per cell. Only "down" and the total are significant on their own.
- HA Cloud audio is about 4.5 dB quieter than Piper's (−21 against −16.7 dBFS RMS). It
  was played as it comes, as a VPE would play it.
- A reboot restarts the whole XMOS pipeline, not only the AEC.
