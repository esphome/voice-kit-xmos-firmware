# Findings: 2026-12-14, the stop-word veto

Follows `findings.md`, whose section 3 recommended this veto as the next step.

**Update:** `findings-loopback.md` runs the loopback gist's version of the same idea
through these tests. It also reaches 0/40, and it has a smaller blind spot: it let through
a person's "stop" said 0.2 s after the device's, which this one ignores. The loopback
design is the one to ship.

## What it is

The veto runs on the ESP32-S3. Nothing on the XMOS or in Home Assistant changes.

- **Listening.** A new ESPHome speaker platform, `playback_wake_word`, sits in the
  announcement chain. The chain is announcement resampler → `announcement_stop_listener`
  → the mixer's announcement input → I2S → DAC.
  - It passes the audio on unchanged.
  - It keeps a copy, mixed to mono and decimated from 48 kHz to 16 kHz with a 63-tap
    low-pass.
  - It hears only announcements and TTS, never the media input.
  - It hears them before the mixer and I2S buffers, so about 200–300 ms before the
    loudspeaker plays them.
- **Detecting.** It runs its own instance of the stop model, in its own task (`pww`):
  - the same model bytes in flash as micro_wake_word's;
  - an 18 KB tensor arena in PSRAM;
  - micro_wake_word's feature front end and settings.
- **Deciding.** `on_wake_word_detected` gets one more condition:
  `!id(announcement_stop_listener).heard(wake_word)`. `heard()` is true only for
  "Stop", and only within the window after the playback's last detection of it.

Code and config (home-assistant-voice-pe, all uncommitted):

- `esphome/components/playback_wake_word/`: the component.
- `vpe-stop-veto.local.yaml`: the shipping yaml plus the veto. Its diff against
  `vpe-stop-stock.local.yaml` is the proposed yaml change, about 15 lines.
- `stop-test-components/micro_wake_word/`: micro_wake_word as the shipping yaml pins
  it, plus a lock around TFLite `Invoke()`. This patch is required, see below.
- `vpe-stop-test.local.yaml`: the test build. It adds a "Stop word veto" switch for
  A/B runs, and `run.py --veto on|off` sets it.

### The micro_wake_word patch: needed for upstream

The first build crashed within a minute: an abort inside TFLite's depthwise conv, called
from the `pww` task. esp-nn keeps its conv and depthwise-conv scratch buffer pointers in
file-level statics (`esp_nn_*_esp32s3.c`), and each op sets them as it starts. Two
interpreters invoking at the same time from different tasks write into each other's
arenas. micro_wake_word's task floats between cores, so priorities or pinning can't keep
them apart.

The patch adds one mutex, taken by every `StreamingModel` around `Invoke()`. That covers
micro_wake_word's own models and the veto's, because the veto uses the same class. With
the patch, the 8-round run (24 minutes) logged no crashes, no "fell behind" warnings and
no inference errors.

Any second TFLite user on the device needs this lock, so it belongs in micro_wake_word
itself. An alternative upstream design would have micro_wake_word run "playback models"
itself, on a second audio source in its own task, which needs no lock.

## Setup

- Same device, desk position and room as `findings.md`.
- XMOS 1.3.106 (the AEC fixes) with `--warm-setup`.
- The same stimuli (HA Cloud JennyNeural), cases and 8 rounds.
- Veto window 2 s.

## Result: no false stops

Announcements the device's own "stop" ended, out of those played:

| case | stock 1.3.1 | AEC fixes 1.3.106 | 1.3.106 + veto |
|---|---|---|---|
| cold (0.5) | 2/8 | 2/8 | 0/8 |
| steady (0.5) | 0/8 | 0/8 | 0/8 |
| up (0.5 → 0.8) | 8/8 | 6/8 | 0/8 |
| down (0.8 → 0.5) | 6/8 | 0/8 | 0/8 |
| max (1.0) | 8/8 | 4/8 | 0/8 |
| all | **24/40** | **12/40** | **0/40** |

Per-announcement tables: `summary-veto.md`.

- **The echo still reaches the stop model, and the veto catches all of it.**
  - The mic's stop model fired in 8 of 8 "up" announcements and 7 of 8 "max", about
    as often as without the veto.
  - It fired 24 times, at 0.50–0.64 (mean 0.56). All 24 were ignored, none let
    through.
- **The playback listener heard every stop it played: 160 of 160 sentences.**
  - It logged 200 detections, because "Stop. Stop." counts twice.
  - Its probabilities peaked at 0.98–1.00. That is clean audio, so there is no margin
    problem on this side.
- **It always heard the word first.**
  - Its first detection of a sentence came 0.44–0.50 s (median 0.50) before the mic's.
  - Every ignored mic detection came 45–188 ms after the playback's *last* detection,
    which runs on while its sliding average stays above the cutoff.
  - So a 2 s window was ten times longer than needed. The default is now **1 s**, which
    would have ignored exactly the same 24 detections.
- **Cold: 0/8, but the mic never fired there** (2/8 before). The veto wasn't exercised
  in this case, and 2/8 against 0/8 is within noise.

## A person's "stop" still works

`real_stop.py`, run with the 1 s window and volume 0.5 (data in `real-stop-veto-1s/`).
This computer's desk speakers played the cloud voice's "Stop." at set times during
announcements on the VPE, 3 times per case:

| case | when the "person" says stop | expected | ended |
|---|---|---|---|
| plain | 4 s into an announcement with no "stop" | ends | **3/3** |
| after | 6 s in, about 3 s after the device's own first "stop" | ends | **3/3** |
| inside | 4.0 s in, 0.2 s after the device's own "Stop." (3.3–3.8 s) ends | ignored | ignored 3/3 |

- **Plain and after: the person's stop ended every announcement.**
  - The mic detected it at 0.51–0.68.
  - The announcement went idle about 2 s after the clip started playing.
  - In "after", the mic detection (6.9 s) came 4.3 s after the playback's only
    detection, and before the device's own second "stop" (7.1 s). So it was the
    person's word, not the echo.
- **Inside: the veto ignored the person**, as designed.
  - The person's detection came 935–990 ms after the playback's last detection, just
    inside the 1 s window.
  - The echo's detections in the 8-round run came 45–188 ms after.
- **So the person's and the echo's detections are well separated.**
  - The echo is detected almost at once, while the playback's detection is still on.
  - A person's word is detected about 1 s after they start speaking.
  - With a 1 s window, the blind spot ends about 0.2 s after the device finishes
    saying "stop". A window of 0.5 s would still cover the echo with more than 2×
    margin, and shrink the blind spot to a person who starts talking while the device
    is still saying the word.

## The cost

- **A blind spot.** A person's "stop" detected within 1 s of the playback's last
  detection is ignored. In practice that is a person who starts talking within about
  0.2 s after the device finishes saying "stop" (above). Only announcements that say "stop" are affected. Elsewhere the
  veto never acts, because `heard()` only returns true after the playback said it.
- **Memory and CPU.**
  - PSRAM: an 18 KB arena and a 32 KB ring buffer.
  - Internal RAM: a 4 KB task stack.
  - CPU: one more stop-model inference per 30 ms, only while an announcement plays.
- **The lock.** micro_wake_word can wait for the veto's `Invoke()` to finish, a few ms
  at most. No ring buffer overflows were logged.

## Not tested

- **A person speaking.** The "person" was a TTS clip from desk speakers, at one level,
  distance and volume (0.5).
- **The veto on stock XMOS 1.3.1.** Skipped: the AEC fixes ship anyway, and the veto
  doesn't depend on how much echo gets through.
- **The 1 s window in an 8-round stop test.** Only `real_stop.py` used it. The data
  above says it ignores the same echo detections as 2 s did.
- Announcements at 16 kHz or mono into the listener: only 48 kHz stereo (the VPE's
  chain) was tested. Timer sounds, other wake words over announcements, other voices
  and languages.
