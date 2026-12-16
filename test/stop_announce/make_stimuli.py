"""Makes the announcements for the stop test: TTS that says "stop", at known times.

Each announcement is built from sentences synthesised one at a time with piper and
joined with short pauses, so the start and end of every sentence that says "stop" is
known. Those times go to stimuli.json, where run.py and report.py read them. The
conditioning announcements say no "stop"; they let the echo canceller converge
between test announcements.

The stock firmware arms the stop word 1 s after an announcement starts
(activate_stop_word_once), so no "stop" comes in the first 2 s.

Needs numpy, ffmpeg, and either a piper executable with a voice model, or a directory of
sentence WAVs made by another TTS (--wav-cache; cloud_tts.py makes one with Home
Assistant Cloud voices).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import tempfile
import wave
from pathlib import Path

import numpy as np

# (text, says_stop). The stop model fires on "stop" said on its own, not in passing: on
# clean piper audio "Stop by the pharmacy", "the rain should stop", "bus stop", "Stop right
# there", "Stop here" and "Stop now" all stay near 0. "Stop.", "Stop, please." and
# "Stop. Stop." fire in every context tried (check_model.py), so the announcements use
# those, four times each, about 4 s apart: the first one the device hears ends it.
STOP_ANNOUNCEMENTS = {
    "stop_a": [
        ("Here is your evening update from the house.", False),
        ("Stop, please.", True),
        ("The grocery order arrives tomorrow between nine and eleven.", False),
        ("Stop.", True),
        ("The back door is locked, and the garage is closed.", False),
        ("Stop. Stop.", True),
        ("Dinner will be ready in about twenty minutes.", False),
        ("Stop, please.", True),
    ],
    "stop_b": [
        ("Attention please, there is a message from the front door.", False),
        ("Stop.", True),
        ("They have a package that needs a signature.", False),
        ("Stop, please.", True),
        ("The living room lights are on, and the thermostat is set to twenty one degrees.", False),
        ("Stop. Stop.", True),
        ("That is all for now.", False),
        ("Stop.", True),
    ],
    "stop_c": [
        ("Good morning, it is seven thirty on Tuesday.", False),
        ("Stop, please.", True),
        ("Your first meeting is at nine, and traffic is light.", False),
        ("Stop.", True),
        ("The kids have soccer practice after school.", False),
        ("Stop, please.", True),
        ("Remember to take your umbrella today.", False),
        ("Stop. Stop.", True),
    ],
}

CONDITIONING = {
    "cond_a": [
        ("Good morning. It is seven fifteen, and the weather today will be partly cloudy, "
         "with a high of twelve degrees. Your first meeting starts at nine thirty, "
         "and the dishwasher has finished its cycle.", False),
    ],
    "cond_b": [
        ("Reminder: the front door has been unlocked for ten minutes. The living room "
         "lights are on, the thermostat is set to twenty one degrees, and there is one "
         "package waiting on the porch.", False),
    ],
}

PAUSE_S = 0.35
LEAD_S = 0.10


def cache_name(text: str) -> str:
    """File name of a sentence in a --wav-cache directory."""
    return hashlib.sha1(text.encode()).hexdigest()[:16] + ".wav"


def read_wav(path: Path) -> tuple[np.ndarray, int]:
    with wave.open(str(path)) as w:
        if w.getsampwidth() != 2:
            raise ValueError(f"{path}: expected 16-bit PCM")
        rate, channels = w.getframerate(), w.getnchannels()
        audio = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float32) / 32768
    return audio.reshape(-1, channels).mean(axis=1), rate


def piper_synth(piper: str, voice: str):
    def synth(text: str) -> tuple[np.ndarray, int]:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "s.wav"
            subprocess.run([piper, "-m", voice, "-f", str(path)], input=text.encode(), check=True,
                           stderr=subprocess.DEVNULL)
            return read_wav(path)
    return synth


def cache_synth(directory: Path):
    def synth(text: str) -> tuple[np.ndarray, int]:
        path = directory / cache_name(text)
        if not path.exists():
            raise FileNotFoundError(f"{path} ({text!r}) is missing: run cloud_tts.py first")
        return read_wav(path)
    return synth


def trim(audio: np.ndarray, rate: int, threshold_db: float = -45.0) -> np.ndarray:
    """Drops piper's leading and trailing silence, so sentence times are speech times."""
    frame = rate // 100
    n = len(audio) // frame
    level = 20 * np.log10(np.sqrt(np.mean(audio[: n * frame].reshape(n, frame) ** 2, axis=1)) + 1e-9)
    loud = np.flatnonzero(level > threshold_db)
    if len(loud) == 0:
        return audio
    return audio[max(0, (loud[0] - 2) * frame): min(len(audio), (loud[-1] + 3) * frame)]


def build(synth, sentences: list[tuple[str, bool]]) -> tuple[np.ndarray, int, list[dict]]:
    parts, segments, rate, t = [], [], None, LEAD_S
    for text, says_stop in sentences:
        audio, rate = synth(text)
        audio = trim(audio, rate)
        if not parts:
            parts.append(np.zeros(int(LEAD_S * rate), np.float32))
        segments.append({"text": text, "stop": says_stop, "start": round(t, 3),
                         "end": round(t + len(audio) / rate, 3)})
        parts += [audio, np.zeros(int(PAUSE_S * rate), np.float32)]
        t += len(audio) / rate + PAUSE_S
    return np.concatenate(parts), rate, segments


def write_wav(path: Path, audio: np.ndarray, rate: int) -> None:
    pcm = np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.tobytes())


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("out", type=Path)
    parser.add_argument("--piper", default="piper")
    parser.add_argument("--voice", help="Piper .onnx voice")
    parser.add_argument("--wav-cache", type=Path, help="Sentence WAVs from cloud_tts.py, instead of piper")
    args = parser.parse_args()
    if bool(args.voice) == bool(args.wav_cache):
        parser.error("give one of --voice (piper) or --wav-cache")
    synth = cache_synth(args.wav_cache) if args.wav_cache else piper_synth(args.piper, args.voice)
    args.out.mkdir(parents=True, exist_ok=True)

    meta = {}
    for name, sentences in {**STOP_ANNOUNCEMENTS, **CONDITIONING}.items():
        audio, rate, segments = build(synth, sentences)
        wav, flac = args.out / f"{name}.wav", args.out / f"{name}.flac"
        write_wav(wav, audio, rate)
        # The device's decoder doesn't take WAV over HTTP; run.py serves the FLAC
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", str(wav), "-ar", "48000",
                        "-sample_fmt", "s16", str(flac)], check=True)
        rms = 20 * np.log10(np.sqrt(np.mean(audio**2)) + 1e-12)
        meta[name] = {"duration": round(len(audio) / rate, 3), "rms_dbfs": round(float(rms), 1),
                      "segments": segments}
        stops = ", ".join(f"{s['start']:.1f}-{s['end']:.1f}" for s in segments if s["stop"])
        print(f"{name}: {len(audio) / rate:.1f} s, {rms:.1f} dBFS RMS" + (f"; stop at {stops} s" if stops else ""))

    (args.out / "stimuli.json").write_text(json.dumps(meta, indent=2) + "\n")


if __name__ == "__main__":
    main()
