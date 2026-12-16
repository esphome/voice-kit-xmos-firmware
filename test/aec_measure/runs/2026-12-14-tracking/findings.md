# Findings: 2026-12-14, AEC volume tracking off against on

The VPE ran XMOS 1.3.105: firmware 1.3.104, which adds the AEC reference gain,
built as a measurement build. One session played every case twice:
- first with tracking off (gain fixed at 1, which is the stock behaviour);
- then with tracking on (the ESP32 sends the AIC3204 DAC's digital gain, and the
  XMOS scales both references by it, saturating, before the AEC).

Each half started with a reboot. Same desk, same room as `runs/2026-12-14-desk`.
Room noise was −81 to −83 dBFS. Numbers are median ERLE in dB, off / on, from
`compare.md`. Of all 28 cases, only `on/music_3` lost frames (1024, i.e. 64 ms).

## 1. Volume changes: fixed

With tracking on, the first half second after a volume change is as good as no
change at all. Each change was made while idle, followed by an announcement.

| case | 0–0.5 s | 0.5–1 s | 1–2 s | 2–4 s | 4 s–end |
|---|---|---|---|---|---|
| no change (base_for_3) | 12.9 / 16.7 | 23.4 / 22.7 | 21.6 / 22.4 | 19.2 / 19.0 | 17.6 / 17.2 |
| up 3 clicks (0.50→0.65) | 9.8 / **20.9** | 10.5 / **20.9** | 17.1 / 20.3 | 19.0 / 22.2 | 22.8 / 23.0 |
| up 6 clicks (0.50→0.80) | 6.5 / **16.1** | 7.2 / **20.2** | 14.8 / 17.9 | 17.5 / 21.0 | 21.8 / 21.2 |
| down 3 clicks | 3.8 / **19.6** | 4.2 / **19.9** | 11.7 / 20.2 | 15.2 / 18.9 | 18.9 / 19.7 |
| down 6 clicks | −1.0 / **18.4** | 1.1 / **19.2** | 6.8 / 19.6 | 11.8 / 19.6 | 18.5 / 18.5 |
| down from max (1.00→0.50), music_1 | −10.5 / **12.4** | 9.2 / 13.6 | 9.1 / 14.3 | 13.6 / 15.8 | 16.2 / 16.4 |

The last row is the start of `music_1`, which followed the max-volume cases.
With tracking off, a 19 dB volume drop made the AEC *add* 10 dB of echo for the
first half second.

## 2. Max volume: from 4–11 dB to 16–19 dB

| case | 0–0.5 s | 0.5–1 s | 1–2 s | 2–4 s | 4 s–end |
|---|---|---|---|---|---|
| max_first (0.50→1.00) | 1.9 / **16.1** | 4.6 / 17.8 | 4.5 / 17.5 | 7.4 / 18.3 | 10.8 / 15.7 |
| max_steady | 4.0 / **16.5** | 10.6 / 18.6 | 4.8 / 16.7 | 7.1 / 18.0 | 7.3 / 18.6 |

This is more than gain tracking alone. At +10.5 dB the DAC clips, and the XMOS
now clips the reference the same way: it saturates the scaled reference at full
scale. 7–9% of reference samples saturate at max volume. 0.5% saturate at 0.80,
where the DAC gain is +3 dB.

With the clipped reference, the linear-AEC coherence bound at max volume rises to
match normal volume (whole case, delay-aligned, 100–7000 Hz, energy-weighted):

| case | bound, off | bound, on |
|---|---|---|
| base_for_3 (0.50) | 15.0 dB | 15.3 dB |
| up_6 (0.80) | 15.3 dB | 15.3 dB |
| max_first (1.00) | 8.9 dB | 14.7 dB |
| max_steady (1.00) | 9.3 dB | 14.8 dB |

So most of the "nonlinear" echo at max volume, `runs/2026-12-14-desk` §3, was
the DAC's own clipping, and a reference clipped the same way models it.
The speaker still sounds distorted at max volume: that needs gain staging, not
the AEC.

One weakness remains at max volume. In `on/max_first`, 4.5 s in, a 300 ms pause in
speech left the main filter subtracting more echo than there was (output −68 dBFS,
mic −77 dBFS). The shadow filter then looked better and was copied over the main
filter. The AEC passed echo through for about 0.4 s until it reconverged. This
happened once, in two max-volume cases. The next most likely cause is what's left
of the speaker or amp nonlinearity, which a saturating reference does not model.

## 3. Real music: an announcement over music is fine either way

These cases played music at 0.50 for 10 s, then an announcement over it, then 5 s
more. Median ERLE relative to the start of the announcement:

| case | −2–0 s | 0–0.5 s | 0.5–1 s | 1–2 s | 2–4 s | 4–8 s |
|---|---|---|---|---|---|---|
| music_1 (Ben Folds Five, L/R corr 0.61) | 16.4 / 16.9 | 17.5 / 16.6 | 12.2 / 17.6 | 18.4 / 18.6 | 16.0 / 15.3 | 18.2 / 18.0 |
| music_2 (Snail Mail, 0.88) | 19.2 / 18.9 | 17.1 / 17.5 | 19.9 / 16.6 | 19.0 / 19.7 | 15.9 / 15.2 | 18.5 / 17.9 |
| music_3 (Daughter, 0.74) | 21.0 / 19.9 | 20.6 / 19.8 | 16.8 / 18.1 | 20.1 / 19.1 | 15.9 / 16.0 | 18.3 / 18.0 |
| music_fma (13 FMA clips, mono) | 16.1 / 15.5 | 17.9 / 15.6 | 14.2 / 20.5 | 19.5 / 19.0 | 18.1 / 15.1 | 18.8 / 16.9 |

ERLE holds at 15–20 dB through the change from music to announcement. Stereo
tracks do no worse than the mono control. (The VPE's amp is mono, so the AEC learns
one path from L+R.) The ≤ 0 dB stretch after the announcement started in
`runs/2026-12-14-desk` came from the synthetic music, which is too tonal to train
a filter on. Real music doesn't do that. Tracking makes no difference here
because the volume doesn't change.

## 4. Cold start: unchanged, and highly variable

In this session's pair, tracking on looked slower: no adaptation for 3 s, against
0.8 s off. Nothing in lib_aec depends on the reference's scale apart from
thresholds about 90 dB below full scale. The normalisation floor, delta, is relative
to the reference energy. To check, `runs/2026-12-14-cold` repeats the cold start
three more times per setting, alternating which runs first.

The table gives the time from playback start to the first 128 ms window at
≥ 10 dB ERLE. Every case is the first announcement (ann_a) after a reboot.

| run | off | on |
|---|---|---|
| 2026-12-14-desk (1.3.103, no gain command) | 1.3 s | |
| 2026-12-14-tracking | 1.3 s | 3.2 s |
| 2026-12-14-cold rep1 (on first) | **7.2 s** | 3.2 s |
| 2026-12-14-cold rep2 (off first) | 3.2 s | 3.2 s |
| 2026-12-14-cold rep3 (on first) | 2.9 s | 3.2 s |

Tracking doesn't make cold start slower. Off takes 1.3–7.2 s (median 2.9 s), and
on took 3.2 s every time. The 3.2 s is where ann_a has a pause after its first
phrase; convergence lands there or later.

Cold start is slow by design. A zeroed main filter predicts no echo, so its
coherence with the mic is low, which holds its step size at 0. The main filter
can only start from a copy of the shadow filter. That copy needs two things (`aec_priv_compare_filters()`):
- the shadow's error is at least 2.2 dB below the main filter's for more than 5
  frames (75 ms) in a row;
- then a frame where it is at least 3 dB below.

Any frame that misses resets the count. Speech with gaps
makes that a matter of luck. A warm start (save the converged filter, reload it
at boot) would remove the cold start almost entirely.

## What this means for "stop" during an announcement

- Volume changes no longer cost seconds of echo. Before, a volume change followed by
  an announcement gave 1–4 s of 0–10 dB ERLE. That was the most likely cause of a
  self-triggered "stop".
- Max volume improves by about 10 dB.
- The first announcement after a reboot is still unprotected for 1–7 s. A warm
  start is the fix.
- The steady state stays at about 20 dB at normal volume, limited by room noise and
  the coherence bound. Residual echo suppression on the stop-word channel is the
  next lever for the margin that's left.

## For production

- XMOS: firmware 1.3.104 (not the measurement build) has the command.
- ESPHome: `voice_kit` needs `audio_dac: <the aic3204 id>`, and tracking defaults
  to on. As written it sends command 0x50 to any XMOS firmware. Older firmware
  rejects the unknown command harmlessly, but the component should check for
  firmware ≥ 1.3.104 before sending.
