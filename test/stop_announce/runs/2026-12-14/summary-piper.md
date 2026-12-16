# Stop during an announcement: summary

Each cell: announcements the device's own "stop" ended, out of those played. Every announcement says "stop" four times, the first about 2.5 s in; the stop model is armed 1 s in, as for a TTS reply.

| case | stock 1.3.1 | AEC fixes 1.3.106 |
|---|---|---|
| cold: first announcement after a reboot | 0/2 | 0/2 |
| steady: same volume as the last announcement | 0/2 | 0/2 |
| up: right after the volume went up | 0/2 | 0/2 |
| down: right after the volume came back down | 0/2 | 0/2 |
| max: at max volume, after a conditioning announcement there | 0/2 | 0/2 |
| all | **0/10** | **0/10** |

## When the stop model fired

Each cell: the first stop that fired in each announcement (1st to 4th), and how many announcements it never fired in. A fire on the 4th stop comes too late to cut anything short, and a fire the VAD vetoed (v) ends nothing; both still mean the echo got through.

| case | stock 1.3.1 | AEC fixes 1.3.106 |
|---|---|---|
| cold | never ×2 | never ×2 |
| steady | never ×2 | never ×2 |
| up | never ×2 | never ×2 |
| down | never ×2 | never ×2 |
| max | 2nd v ×1, never ×1 | never ×2 |

## Every test announcement

Which stop fired: the 1st to 4th "stop" in the announcement, with the time from the announcement's start and the model's sliding-average probability.

### stock 1.3.1

| round | case | volume | clip | played | ended by | filter loaded |
|---|---|---|---|---|---|---|
| 1 | cold | 0.50 | stop_a | 15.8 / 15.9 s | - |  |
| 1 | steady | 0.50 | stop_b | 14.9 / 15.0 s | - |  |
| 1 | up | 0.80 | stop_c | 14.8 / 14.8 s | - |  |
| 1 | down | 0.50 | stop_a | 15.8 / 15.9 s | - |  |
| 1 | max | 1.00 | stop_b | 15.0 / 15.0 s | - |  |
| 2 | cold | 0.50 | stop_c | 14.8 / 14.8 s | - |  |
| 2 | steady | 0.50 | stop_a | 15.8 / 15.9 s | - |  |
| 2 | up | 0.80 | stop_b | 15.0 / 15.0 s | - |  |
| 2 | down | 0.50 | stop_c | 14.7 / 14.8 s | - |  |
| 2 | max | 1.00 | stop_a | 15.8 / 15.9 s | - |  |

### AEC fixes 1.3.106

| round | case | volume | clip | played | ended by | filter loaded |
|---|---|---|---|---|---|---|
| 1 | cold | 0.50 | stop_a | 15.9 / 15.9 s | - |  |
| 1 | steady | 0.50 | stop_b | 15.0 / 15.0 s | - |  |
| 1 | up | 0.80 | stop_c | 14.8 / 14.8 s | - |  |
| 1 | down | 0.50 | stop_a | 15.8 / 15.9 s | - |  |
| 1 | max | 1.00 | stop_b | 15.0 / 15.0 s | - |  |
| 2 | cold | 0.50 | stop_c | 14.8 / 14.8 s | - |  |
| 2 | steady | 0.50 | stop_a | 15.8 / 15.9 s | - |  |
| 2 | up | 0.80 | stop_b | 14.9 / 15.0 s | - |  |
| 2 | down | 0.50 | stop_c | 14.7 / 14.8 s | - |  |
| 2 | max | 1.00 | stop_a | 15.8 / 15.9 s | - |  |

