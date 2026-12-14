# Findings: 2026-12-14, VPE on the desk next to the PC

The VPE ran XMOS 1.3.103 (the stock AEC plus packed outputs). Room noise was −80 to
−84 dBFS. At volume 0.5, echo at mic 0 was −61.6 dBFS, so the most ERLE this room
lets us measure there is about 22 dB. Numbers are median ERLE from `summary.md`.
Volumes are the media player's 0–1 scale.

## 1. The AEC can't see volume changes, and they cost seconds of echo

The echo level stepped exactly as the DAC's digital volume predicts. The XMOS
reference is taken before the DAC, so it doesn't change.

| step (clicks) | predicted | measured echo change |
|---|---|---|
| +1 (0.50→0.55) | +2.0 dB | +2.0 dB |
| +3 (0.50→0.65) | +6.0 dB | +5.9 dB |
| +6 (0.50→0.80) | +11.5 dB | +11.3 dB |
| max (0.50→1.00) | +19.0 dB | +16.7 dB (compressed: clipping) |

ERLE after the change, made while idle, then an announcement:

| case | 0–0.5 s | 0.5–1 s | 1–2 s | 2–4 s | 4 s–end |
|---|---|---|---|---|---|
| no change (base_for_*) | 15–18 | 20–22 | 21 | 17–19 | 19 |
| up 3 clicks | 10.4 | 11.3 | 17.8 | 19.1 | 22.8 |
| up 6 clicks | 6.8 | 8.6 | 14.8 | 17.3 | 21.6 |
| down 3 clicks | 4.3 | 6.4 | 13.2 | 14.2 | 20.0 |
| down 6 clicks | **−3.5** | 0.9 | 5.1 | 11.4 | 18.3 |

Turning the volume down is worse than turning it up. The filter then subtracts an
echo estimate that is too loud, so for half a second after a 6-click drop the AEC
adds echo.

## 2. Cold start takes 2–4 s

First announcement after a reboot: 0.4, 1.3, 6.6, 13.3 and 19.0 dB over the same
spans.

## 3. At max volume the echo is mostly nonlinear

At volume 1.0 the DAC's digital gain is +10.5 dB. The TTS reference peaks at
0 dBFS, so the DAC clips; the user also hears distortion at max volume. ERLE stays
at 5–8 dB even after a whole announcement to adapt, although the echo is 36 dB
above the noise.

Magnitude-squared coherence between the reference (delay-aligned; the echo
arrives 15.7 ms after the reference in the AEC's input) and the mic bounds what any
linear AEC can remove:

| volume | DAC gain | linear bound 200–1k / 1–3k / 3–7k Hz | measured ERLE |
|---|---|---|---|
| 0.50 | −8.5 dB | 23 / 21 / 18 dB | 20 dB |
| 0.65 | −2.5 dB | 23 / 22 / 20 dB | 23 dB |
| 0.80 | +3.0 dB | 21 / 19 / 19 dB | 22 dB |
| 1.00 | +10.5 dB | 12 / 5 / 13 dB | 7 dB |

At max volume the stock AEC already sits at the linear bound. A better adaptive
filter can't help there; gain staging (no positive digital gain after the
reference) and echo suppression can.

## 4. Steady state at normal volume is about 20 dB

That is at this room's noise floor and close to the coherence bound. The AEC is
not the bottleneck once converged.

## 5. Music (inconclusive)

The synthetic stereo clip is very tonal, so the filter only converges at its
harmonics. When the announcement started over the ducked music, ERLE fell to
≤0 dB for about 2 s. With this stimulus that can't be separated from the
mono/stereo switch. It needs a rerun with real music.
