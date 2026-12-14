# Findings: 2026-12-14, AEC warm start

The VPE ran XMOS 1.3.107: firmware 1.3.106, which adds the warm start, built as a
measurement build. Volume tracking was on and the volume was 0.50, on the same desk
as the earlier runs. The room was noisier this time: −78.5 dBFS, against −81 to
−83 before. Echo was −60.7 dBFS, so the most ERLE measurable here is about 18 dB.

`run.py --cases warmstart --reps 4`. Each round:
1. erased the saved filter ("Forget AEC filter") and rebooted, then recorded
   `cold_N`, the first announcement (ann_a) from a zero filter;
2. played announcements until the XMOS reported a save;
3. rebooted again and recorded `restored_N`, the first announcement (ann_a again)
   with the filter loaded from flash.

The training announcements were ann_b, so each restored filter is tested on speech
it wasn't trained on. All 8 boots reported the expected filter state ("loaded"
false after the erase, true after the save), and all 4 rounds saved.

## Result: cancelled from the first frame

| round | cold: first ≥ 10 dB | restored: first ≥ 10 dB | restored, 0–0.5 s | restored, 0.5–1 s | restored, 4 s–end |
|---|---|---|---|---|---|
| 1 | 8.5 s | 0.06 s | 16.9 dB | 17.5 dB | 15.9 dB |
| 2 | 3.2 s | 0.06 s | 15.3 dB | 16.7 dB | 15.9 dB |
| 3 | 3.2 s | 0.06 s | 14.6 dB | 15.2 dB | 15.6 dB |
| 4 | 8.6 s | 0.06 s | 14.8 dB | 16.0 dB | 15.5 dB |

0.06 s is the first 128 ms ERLE window that can be measured. The cold starts reached
0.0–0.3 dB by 2–4 s; two of them only converged in the last two seconds of the
announcement. A restored filter is as good as a converged one from the start:
`warmstart.png` overlays each pair, and once a cold start converges the two curves
match.

Cold start in this session (3.2–8.6 s) was slower than the 1.3–7.2 s of
`runs/2026-12-14-cold`. The higher room noise makes the shadow filter's copy
condition harder to meet.

## How it works

- **Storage:** the last 256 KB of the XMOS flash, in the data partition, which DFU
  firmware upgrades don't touch. Two 128 KB slots, each a header sector plus the 40
  blocks of the main filter (2 mics × 2 references × 10 phases, 82,560 bytes).
  Saves alternate between the slots, header last. The header carries a sequence
  number, the AEC dimensions, the mic delay and two CRC-32s. A failed or interrupted
  save, or a build with a different AEC layout, falls back to the other slot or to a
  cold start.
- **Saving:** tile 1 counts frames in which the reference is playing and both mics'
  main-filter ERLE (from lib_aec's own energy averages) is ≥ 12 dB. After 3 s of
  such frames it asks to save: once per boot, then at most once an hour.
  - Tile 0 polls it every second, erases the other slot, and pulls one block per
    frame. A save is abandoned if the shadow filter replaces the main filter while
    it runs.
  - Even at the worst case of one save every hour around the clock, plus one per
    boot, the slots alternate, so each sector sees half the saves. A 100k-cycle
    flash then lasts about 20 years.
- **Loading:** 1 s after boot, tile 0 picks the newest valid slot and pushes it to
  tile 1. Tile 1 copies one block per frame into the filter, between frames (0.6 s
  in all). This happens while the ESP32 is still booting, well before anything
  plays.
- **Intertile traffic:** the audio frames share the intertile link, and a message
  nobody is waiting for blocks it. So tile 0 starts every exchange, and tile 1 only
  ever replies to a request tile 0 is waiting on.
- **Cost:** 4 KB of RAM on tile 0 (13.6 KB left) and 8.6 KB on tile 1. Flash work
  happens in a low-priority task on tile 0.
- **Control:** I2C command 0x51 (8 bytes). Read: [loaded at boot, saves since boot,
  last result, slot, seq ×4]. Write 0: erase the saved filters.
  - ESPHome `voice_kit` polls it every 5 s and logs changes.
  - It also has `forget_aec_filter()`, and now sends the reference gain only to
    firmware ≥ 1.3.104 and the warm start command only to ≥ 1.3.106.

## Not tested

- **Moving the device to another room or spot.** The saved filter then models the
  old room. The part inside the enclosure, speaker to mics, is the same and is most
  of the echo, so a restored filter should still help. Whatever no longer fits has
  to re-converge, as after a cold start, and the AEC may add a little echo until it
  does. A one-off "Forget" after a move avoids that; a better fix would detect it
  (output louder than input for a while after boot) and drop the filter.
- **A save and a DFU upgrade at the same time.** DFU only runs at ESP32 boot before
  anything plays, and both take the flash driver's queue in turn, so I don't expect
  trouble. It hasn't been exercised.
- **Power loss during a save.** By design this leaves the other slot in use, and
  the header CRC check covers it. It hasn't been tested by pulling power.
