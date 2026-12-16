# Stop during an announcement

An end-to-end test of what the AEC work set out to fix: a VPE whose announcement says
"stop" hears itself and ends the announcement. It plays announcements that say "stop"
four times each and records whether the device's own stop word ends them. It runs once
per XMOS firmware, with the ESP32 side the same in every run.

## Results

Under `runs/2026-12-14/`, 8 rounds of 5 announcements per build:
- `findings.md`: stock 1.3.1 against the AEC fixes (1.3.106). False stops go from 24/40
  to 12/40.
- `findings-veto.md`: 1.3.106 plus a stop-word veto on the ESP32 that runs the stop
  model on the announcement too. 0/40.
- `findings-loopback.md`: 1.3.106 plus the loopback gist's `playback_rejection`, which
  does the same from a loopback of everything the device plays. Also 0/40, and it lets a
  person's "stop" through 0.2 s after the device's own, which our veto ignores. That is
  the design to take forward. Our `playback_wake_word` component was an experiment.

The 1.3.106 build tested here also had an AEC warm start: it saved the converged filter
to flash and loaded it at boot, and the runs used `--warm-setup` to erase and relearn it
first. The warm start has since been dropped, so the firmware is now 1.3.104 (reference
gain only) and those options are gone from `run.py`. It made no difference to the cold
case here: 2/8 false stops with it, 2/8 on stock 1.3.1.

The ESPHome configs and components named below are local, uncommitted files in a
home-assistant-voice-pe checkout, as with `test/aec_measure`.

## Pieces

- **ESPHome config** `vpe-stop-test.local.yaml` in home-assistant-voice-pe. It sits on
  top of `vpe-stop-veto.local.yaml`, which is `vpe-stop-stock.local.yaml` (the committed
  `home-assistant-voice.yaml`) plus the stop-word veto. That is the stock pipeline: stage
  AGC on channel 0, NS on channel 1, wake words on channel 1. The test config adds:
  - the local `voice_kit`, which follows the DAC volume on XMOS 1.3.104 and later, and
    skips it on older firmware;
  - a plaintext API, and two buttons. "Start wake words" does what the voice
    assistant's `on_client_connected` does. "Arm stop word" runs the stock
    `activate_stop_word_once`, the script a TTS reply runs: it enables the stop model
    1 s into the announcement. A detection then stops the announcement through the stock
    `on_wake_word_detected`;
  - the XMOS image, chosen by substitution on the command line;
  - a "Stop word veto" switch (on at boot). Off, the pipeline acts as stock; `run.py
    --veto on|off` sets it after every connect;
  - `stop-test-components/micro_wake_word`: micro_wake_word as the base config pins it,
    plus a lock around TFLite `Invoke()`, which the veto needs (`findings-veto.md`).
- **The loopback gist's build**, `vpe-stop-test-loopback.local.yaml`: the same hooks on top
  of `vpe-stop-loopback.local.yaml`, the gist's yaml (balloobbot/home-assistant-voice-pe@7d30a83:
  a loopback microphone after the mixer and micro_wake_word `playback_rejection`). It has
  no veto switch: run it without `--veto`. `run.py` records its "Matched … in playback" and
  "Ignoring … from playback" lines like ours.
- **The veto** (`esphome/components/playback_wake_word` there): a pass-through speaker in
  the announcement chain. It runs its own instance of the stop model on what the device
  is about to say. A mic detection of "stop" within 1 s of the playback's last one is
  the device's own echo, and `on_wake_word_detected` ignores it.
- **This directory:**
  - `make_stimuli.py`: the announcements. `stop_a`, `stop_b` and `stop_c` say "stop"
    four times each, from about 2.5 s in. `cond_a` and `cond_b` say no "stop"; they let
    the echo canceller converge between tests. Sentence times go to `stimuli.json`.
    It synthesises with piper, or builds from sentence WAVs another TTS made;
  - `cloud_tts.py`: synthesises the sentences with Home Assistant Cloud TTS (Azure
    neural voices, default en-US JennyNeural), borrowing a logged-in Home Assistant
    config's cloud login. It copies the auth file to a temporary directory and calls
    only the voice API, so the account's own Home Assistant is never disturbed;
  - `check_model.py`: runs the device's stop model on the clean announcements;
  - `run.py`: the test driver (aioesphomeapi);
  - `report.py`: the summary tables, with a veto section for runs that have one;
  - `real_stop.py`: checks that a person's "stop" still works with the veto on. It plays
    "Stop." from this computer's speakers (pw-play) at set times during announcements:
    - in one that never says "stop" (should end);
    - 3 s after the device's own "stop" (should end);
    - right after it (should be ignored: the veto's blind spot).

## Voices

Piper's en_US-lessac-medium says "stop" so that it sounds like "top", and the stop model
agrees: its stops score 0.48 to 0.98 on clean audio. HA Cloud's JennyNeural
scores 1.00 on every one. So the HA Cloud set (`stimuli-cloud`) is the
main test, and Piper (`stimuli`) a side check. HA Cloud's audio is also about 4.5 dB
quieter (−21 against −16.7 dBFS RMS); it is played as it comes, as a VPE would.

```bash
~/.pyenv/versions/homeassistant/bin/python cloud_tts.py tts_cache/en-US-JennyNeural \
    --config ~/opt/homeassistant/config
~/.pyenv/versions/ir-capture/bin/python make_stimuli.py stimuli-cloud --wav-cache tts_cache/en-US-JennyNeural
```

## The stop model only fires on "stop" said on its own

Even on clean audio, "Stop by the pharmacy", "the rain should stop", "bus stop",
"Stop right there", "Stop here" and "Stop now" stay near 0. "Stop.", "Stop, please." and
"Stop. Stop." fire in every context tried. Level hardly matters, from 0 to −40 dB,
because the front end normalises it. So the announcements use those three, and 11 of
their 12 stops fire on clean audio:

```bash
PYTHONPATH=~/opt/pymicro-wakeword ~/opt/voice-incubator/.venv/bin/python check_model.py \
    --model <dir with the stop model's manifest.json and stop.tflite> --gain-db 0
```

The model is the one the ESPHome build downloaded, in
`home-assistant-voice-pe/.esphome/micro_wake_word/<hash>/`.

## Run

```bash
~/.pyenv/versions/ir-capture/bin/python make_stimuli.py stimuli \
    --piper ~/.pyenv/versions/piper1-gpl/bin/piper --voice ~/.local/share/piper/en_US-lessac-medium.onnx
```

For each firmware:
1. Serve the XMOS upgrade image as `ffva_v<version>_upgrade.bin` on 127.0.0.1:8765.
2. Flash the test build. From home-assistant-voice-pe:

   ```bash
   ~/.pyenv/versions/esphome/bin/esphome -s xmos_version <version> -s xmos_md5 <md5> \
       run --device /dev/ttyACM0 vpe-stop-test.local.yaml
   ```

   The ESP32 updates the XMOS on boot when the version differs.
3. Run the test:

   ```bash
   PYTHONPATH=<aioesphomeapi copy without .so files> ~/.pyenv/versions/esphome/bin/python \
       run.py --host <vpe ip> --firmware <label> --stimuli stimuli-cloud \
       --out runs/<date>/<label> [--veto on|off]
   ```

Then summarise:

```bash
PYTHONPATH=<aioesphomeapi copy> ~/.pyenv/versions/esphome/bin/python report.py \
    runs/<date>/<label 1> runs/<date>/<label 2> --out runs/<date>/summary.md
```

Each round runs five cases, each one test announcement:
- **cold**: the first announcement after a reboot;
- **steady**: at the same volume as the last announcement;
- **up**: right after the volume goes up 6 clicks (0.5 → 0.8) while idle;
- **down**: right after it comes back down;
- **max**: at max volume, after a conditioning announcement there.

A round takes about 3.5 minutes, so the default 6 rounds take about 20 minutes per
firmware. Each round plays at max volume for about 25 s. Keep the room quiet: anyone
saying "stop" nearby ends an announcement too.
