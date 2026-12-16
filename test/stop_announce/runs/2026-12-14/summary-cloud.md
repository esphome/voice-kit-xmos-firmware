# Stop during an announcement: summary

Each cell: announcements the device's own "stop" ended, out of those played. Every announcement says "stop" four times, the first about 2.5 s in; the stop model is armed 1 s in, as for a TTS reply.

| case | stock 1.3.1 | AEC fixes 1.3.106 |
|---|---|---|
| cold: first announcement after a reboot | 2/8 | 2/8 |
| steady: same volume as the last announcement | 0/8 | 0/8 |
| up: right after the volume went up | 8/8 | 6/8 |
| down: right after the volume came back down | 6/8 | 0/8 |
| max: at max volume, after a conditioning announcement there | 8/8 | 4/8 |
| all | **24/40** | **12/40** |

## When the stop model fired

Each cell: the first stop that fired in each announcement (1st to 4th), and how many announcements it never fired in. A fire on the 4th stop comes too late to cut anything short, and a fire the VAD vetoed (v) ends nothing; both still mean the echo got through.

| case | stock 1.3.1 | AEC fixes 1.3.106 |
|---|---|---|
| cold | 1st ×2, never ×6 | 1st ×1, 2nd ×1, never ×6 |
| steady | never ×8 | never ×8 |
| up | 1st ×8 | 1st ×4, 2nd ×1, 3rd ×1, never ×2 |
| down | 1st ×6, never ×2 | never ×8 |
| max | 1st ×7, 2nd ×1 | 1st ×3, 2nd ×1, 4th ×1, never ×3 |

## Every test announcement

Which stop fired: the 1st to 4th "stop" in the announcement, with the time from the announcement's start and the model's sliding-average probability.

### stock 1.3.1

| round | case | volume | clip | played | ended by | filter loaded |
|---|---|---|---|---|---|---|
| 1 | cold | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 1 | steady | 0.50 | stop_b | 16.7 / 16.8 s | - |  |
| 1 | up | 0.80 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.60) |  |
| 1 | down | 0.50 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.1 s, p 0.55) |  |
| 1 | max | 1.00 | stop_b | 4.3 / 16.8 s | Stop (1st, 4.1 s, p 0.58) |  |
| 2 | cold | 0.50 | stop_c | 3.7 / 16.6 s | Stop (1st, 3.6 s, p 0.56) |  |
| 2 | steady | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 2 | up | 0.80 | stop_b | 4.3 / 16.8 s | Stop (1st, 4.1 s, p 0.52) |  |
| 2 | down | 0.50 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.7 s, p 0.56) |  |
| 2 | max | 1.00 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.1 s, p 0.51) |  |
| 3 | cold | 0.50 | stop_b | 16.8 / 16.8 s | - |  |
| 3 | steady | 0.50 | stop_c | 16.5 / 16.6 s | - |  |
| 3 | up | 0.80 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.1 s, p 0.65) |  |
| 3 | down | 0.50 | stop_b | 16.7 / 16.8 s | - |  |
| 3 | max | 1.00 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.55) |  |
| 4 | cold | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 4 | steady | 0.50 | stop_b | 16.8 / 16.8 s | - |  |
| 4 | up | 0.80 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.65) |  |
| 4 | down | 0.50 | stop_a | 3.2 / 17.1 s | Stop (1st, 3.1 s, p 0.54) |  |
| 4 | max | 1.00 | stop_b | 4.3 / 16.8 s | Stop (1st, 4.1 s, p 0.61) |  |
| 5 | cold | 0.50 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.64) |  |
| 5 | steady | 0.50 | stop_a | 17.1 / 17.1 s | - |  |
| 5 | up | 0.80 | stop_b | 4.3 / 16.8 s | Stop (1st, 4.1 s, p 0.55) |  |
| 5 | down | 0.50 | stop_c | 3.9 / 16.6 s | Stop (1st, 3.7 s, p 0.56) |  |
| 5 | max | 1.00 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.1 s, p 0.53) |  |
| 6 | cold | 0.50 | stop_b | 16.8 / 16.8 s | - |  |
| 6 | steady | 0.50 | stop_c | 16.5 / 16.6 s | - |  |
| 6 | up | 0.80 | stop_a | 3.2 / 17.1 s | Stop (1st, 3.1 s, p 0.63) |  |
| 6 | down | 0.50 | stop_b | 4.4 / 16.8 s | Stop (1st, 4.2 s, p 0.51) |  |
| 6 | max | 1.00 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.65) |  |
| 7 | cold | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 7 | steady | 0.50 | stop_b | 16.7 / 16.8 s | - |  |
| 7 | up | 0.80 | stop_c | 3.7 / 16.6 s | Stop (1st, 3.6 s, p 0.56) |  |
| 7 | down | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 7 | max | 1.00 | stop_b | 7.4 / 16.8 s | Stop (2nd, 7.3 s, p 0.62) |  |
| 8 | cold | 0.50 | stop_c | 16.5 / 16.6 s | - |  |
| 8 | steady | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 8 | up | 0.80 | stop_b | 4.2 / 16.8 s | Stop (1st, 4.1 s, p 0.53) |  |
| 8 | down | 0.50 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.60) |  |
| 8 | max | 1.00 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.1 s, p 0.53) |  |

### AEC fixes 1.3.106

| round | case | volume | clip | played | ended by | filter loaded |
|---|---|---|---|---|---|---|
| 1 | cold | 0.50 | stop_a | 3.4 / 17.1 s | Stop (1st, 3.2 s, p 0.53) | yes |
| 1 | steady | 0.50 | stop_b | 16.7 / 16.8 s | - |  |
| 1 | up | 0.80 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.7 s, p 0.58) |  |
| 1 | down | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 1 | max | 1.00 | stop_b | 4.4 / 16.8 s | Stop (1st, 4.2 s, p 0.50) |  |
| 2 | cold | 0.50 | stop_c | 16.6 / 16.6 s | - | yes |
| 2 | steady | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 2 | up | 0.80 | stop_b | 7.4 / 16.8 s | Stop (2nd, 7.2 s, p 0.61) |  |
| 2 | down | 0.50 | stop_c | 16.4 / 16.6 s | - |  |
| 2 | max | 1.00 | stop_a | 16.5 / 17.1 s | Stop (4th, 16.4 s, p 0.55) |  |
| 3 | cold | 0.50 | stop_b | 16.8 / 16.8 s | - | yes |
| 3 | steady | 0.50 | stop_c | 16.6 / 16.6 s | - |  |
| 3 | up | 0.80 | stop_a | 13.4 / 17.1 s | Stop (3rd, 13.2 s, p 0.53) |  |
| 3 | down | 0.50 | stop_b | 16.7 / 16.8 s | - |  |
| 3 | max | 1.00 | stop_c | 3.9 / 16.6 s | Stop (1st, 3.7 s, p 0.53) |  |
| 4 | cold | 0.50 | stop_a | 17.1 / 17.1 s | - | yes |
| 4 | steady | 0.50 | stop_b | 16.7 / 16.8 s | - |  |
| 4 | up | 0.80 | stop_c | 16.6 / 16.6 s | - |  |
| 4 | down | 0.50 | stop_a | 17.1 / 17.1 s | - |  |
| 4 | max | 1.00 | stop_b | 16.8 / 16.8 s | - |  |
| 5 | cold | 0.50 | stop_c | 16.6 / 16.6 s | - | yes |
| 5 | steady | 0.50 | stop_a | 17.1 / 17.1 s | - |  |
| 5 | up | 0.80 | stop_b | 16.7 / 16.8 s | - |  |
| 5 | down | 0.50 | stop_c | 16.5 / 16.6 s | - |  |
| 5 | max | 1.00 | stop_a | 17.0 / 17.1 s | - |  |
| 6 | cold | 0.50 | stop_b | 16.8 / 16.8 s | - | yes |
| 6 | steady | 0.50 | stop_c | 16.6 / 16.6 s | - |  |
| 6 | up | 0.80 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.2 s, p 0.55) |  |
| 6 | down | 0.50 | stop_b | 16.8 / 16.8 s | - |  |
| 6 | max | 1.00 | stop_c | 16.6 / 16.6 s | - |  |
| 7 | cold | 0.50 | stop_a | 8.1 / 17.1 s | Stop (2nd, 7.8 s, p 0.64) | yes |
| 7 | steady | 0.50 | stop_b | 16.6 / 16.8 s | - |  |
| 7 | up | 0.80 | stop_c | 3.8 / 16.6 s | Stop (1st, 3.6 s, p 0.51) |  |
| 7 | down | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 7 | max | 1.00 | stop_b | 7.5 / 16.8 s | Stop (2nd, 7.3 s, p 0.63) |  |
| 8 | cold | 0.50 | stop_c | 16.6 / 16.6 s | - | yes |
| 8 | steady | 0.50 | stop_a | 17.0 / 17.1 s | - |  |
| 8 | up | 0.80 | stop_b | 4.3 / 16.8 s | Stop (1st, 4.2 s, p 0.53) |  |
| 8 | down | 0.50 | stop_c | 16.6 / 16.6 s | - |  |
| 8 | max | 1.00 | stop_a | 3.3 / 17.1 s | Stop (1st, 3.1 s, p 0.52) |  |

