# AEC measurement on a VPE

Measures how well, and how quickly, the XMOS echo canceller removes the VPE's own
playback: after a reboot, after volume changes made while idle, at max volume,
and with an announcement over stereo music.

## Pieces

- **XMOS firmware 1.3.107**, built with `-DFFVA_MEASURE_AEC=ON`. Stage NONE then
  carries what the AEC saw and produced, two 16-bit signals per 32-bit sample:
  - channel 0: mic 0 into the AEC (after the static delay), and reference L;
  - channel 1: mic 0 out of the AEC, and reference R.

  See `measure_pack()` in `modules/audio_pipelines/reference/fixed_delay/audio_pipeline_t1.c`.
  The references are packed after the reference gain (below) has been applied.
  1.3.103 was the same build without the reference gain, and 1.3.105 the same
  without the warm start.
- **AEC reference gain** (1.3.104 and later, all builds): I2C command 0x50 on
  resource 241 takes a float32 gain that multiplies both references before the
  AEC. The ESP32 `voice_kit` component sets it to the AIC3204 DAC's digital gain,
  so a volume change no longer looks like a room change to the AEC. Set
  `aec_reference_gain_tracking: false`, or turn off the "AEC volume tracking"
  switch in the measurement yaml, to keep the gain at 1.
- **AEC warm start** (1.3.106 and later, all builds): the XMOS saves the converged
  main AEC filter to the end of its flash and loads it at boot
  (`modules/audio_pipelines/reference/fixed_delay/aec_warm_start.h`).
  - It saves after 3 s of playback with ≥ 12 dB ERLE on both mics: once per boot,
    then at most once an hour.
  - I2C command 0x51 reads the status (filter loaded at boot, saves since) and, with
    a 0 written, erases the saved filter.
  - The measurement yaml has a "Forget AEC filter" button and "AEC filter loaded" /
    "AEC filter saves" sensors.
- **ESPHome config** `vpe-measure-aec.local.yaml` in home-assistant-voice-pe. It
  selects stage NONE on both channels and adds `esphome/components/aec_capture`,
  which streams both raw channels over UDP to `capture_host` (this PC).
  Wake words never start, and the plaintext API keeps Home Assistant out.
- **This directory:**
  - `capture.py`: the UDP receiver;
  - `run.py`: the test driver (aioesphomeapi);
  - `analyze.py`: ERLE curves and the summary;
  - `compare.py`: tracking off against on, from a `--tracking off on` run;
  - `make_stimuli.py`: piper TTS announcements, synthetic stereo music, and
    clips cut from real music (`--music FILE[@START]`) or strung together from
    3 s FMA clips (`--fma-dir`).

## Build and flash

```bash
. ./xtc_env.sh
cmake -B build-measure-vpe -DCMAKE_TOOLCHAIN_FILE=xmos_cmake_toolchain/xs3a.cmake -DFFVA_MEASURE_AEC=ON
make -C build-measure-vpe -j8 create_upgrade_img_example_ffva_int_fixed_delay
# Serve it as ffva_v1.3.103_measure_upgrade.bin on 127.0.0.1:8765 and put its md5 in the yaml,
# then from home-assistant-voice-pe:
~/.pyenv/versions/esphome/bin/esphome run --device /dev/ttyACM0 vpe-measure-aec.local.yaml
```

On boot the ESP32 updates the XMOS to 1.3.105; `voice_kit` reports the version in
its config dump, and logs "AEC reference gain" whenever the gain it sends changes.

## Run

```bash
~/.pyenv/versions/ir-capture/bin/python make_stimuli.py stimuli \
    --piper ~/.pyenv/versions/piper1-gpl/bin/piper --voice ~/.local/share/piper/en_US-lessac-medium.onnx
PYTHONPATH=<aioesphomeapi copy without .so files> ~/.pyenv/versions/esphome/bin/python \
    run.py --host <vpe ip> --out runs/<name>
~/.pyenv/versions/ir-capture/bin/python analyze.py runs/<name>
```

`--cases` picks from `smoke cold volume max music warmstart`; `--steps` sets the dial clicks
per volume change (default 1 3 6, where one click is 0.05, about 2 dB at the DAC);
`--music` names the stimuli to play an announcement over. A full run takes about
5 minutes and plays at max volume for about 20 s. Keep the room quiet: ERLE is
only meaningful with no near-end speech.

To compare volume tracking off and on, run both settings in one session and
analyse each half:

```bash
PYTHONPATH=... ~/.pyenv/versions/esphome/bin/python run.py --host <vpe ip> --out runs/<name> \
    --tracking off on --steps 3 6 --music music_1 music_2 music_3 music_fma
~/.pyenv/versions/ir-capture/bin/python analyze.py runs/<name>/off
~/.pyenv/versions/ir-capture/bin/python analyze.py runs/<name>/on
~/.pyenv/versions/ir-capture/bin/python compare.py runs/<name>
```

Each setting starts with a reboot, so both get the same cold start. `compare.py`
writes `compare.png` (ERLE for both settings, one panel per case) and
`compare.md` (the span table, off / on). Cold start varies from 1.3 s to 7 s
between reboots, so compare it over repeats (`--cases cold`) rather than over
one pair.

`--cases warmstart --reps N` measures the warm start. Each round:
1. erases the saved filter and reboots, then records `cold_N`, the first
   announcement from a zero filter;
2. plays announcements until the XMOS reports a save;
3. reboots again and records `restored_N`, the first announcement with the filter
   loaded from flash.

For each case, `analyze.py` writes:
- `<case>.wav`: the four signals, unpacked, for listening;
- `<case>.png`: levels and ERLE against time from playback start;
- `erle_all.png`: every case overlaid;
- `summary.md`: median ERLE per time span, echo and noise levels, and the left/right
  reference difference.

The dashed "most measurable" line is the echo-to-noise ratio. An ERLE on that
line means the AEC removed everything down to the room noise.

## Gotchas

- The device's decoder rejects WAV over HTTP ("Could not determine audio file
  type"), so `run.py` serves the FLAC copies.
- Announcements are reported as `PLAYING`, not `ANNOUNCING`.
- In this aioesphomeapi, `media_player_command` and `button_command` are
  synchronous.
- 16-bit packing puts quantisation at about −101 dBFS. Room noise at the desk
  measured −77 to −81 dBFS, so the noise floor, not packing, limits the
  measurable ERLE.
