"""Makes the audio the measurement plays: TTS announcements and stereo music.

Needs numpy, ffmpeg, and a piper executable with a voice model for the announcements.

- music.wav is synthesised so that left and right differ. It is very tonal, so the
  AEC only converges at its harmonics: prefer real music.
- --music FILE[@START] (repeatable) cuts 40 s of real music from START seconds
  (default 60) into music_1.wav, music_2.wav, ...
- --fma-dir DIR strings 13 random 3 s clips together into music_fma.wav, a genre
  change every 3 s.
"""

from __future__ import annotations

import argparse
import subprocess
import wave
from pathlib import Path

import numpy as np

ANNOUNCEMENTS = {
    "ann_a": (
        "Good morning. It is seven fifteen, and the weather today will be partly cloudy, "
        "with a high of twelve degrees. Your first meeting starts at nine thirty, "
        "and the dishwasher has finished its cycle."
    ),
    "ann_b": (
        "Reminder: the front door has been unlocked for ten minutes. The living room "
        "lights are on, the thermostat is set to twenty one degrees, and there is one "
        "package waiting on the porch."
    ),
}


def write_wav(path: Path, audio: np.ndarray, rate: int) -> None:
    audio = np.atleast_2d(audio.T).T  # (frames, channels)
    pcm = np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(pcm.shape[1])
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.tobytes())


def make_music(seconds: float = 40.0, rate: int = 48000, seed: int = 1) -> np.ndarray:
    """Chords with different voicings and rhythms on left and right, plus a shared bass."""
    rng = np.random.default_rng(seed)
    n = int(seconds * rate)
    t = np.arange(n) / rate
    out = np.zeros((n, 2))
    roots = [57, 53, 60, 55]  # A3, F3, C4, G3 (MIDI)
    beat = 0.5
    for start in np.arange(0, seconds, beat):
        chord = roots[int(start // 2) % len(roots)]
        for ch, offsets in ((0, (0, 4, 7, 12)), (1, (7, 12, 16, 19))):
            if rng.random() < 0.25:
                continue  # rests, so the channels' envelopes differ too
            note = chord + offsets[rng.integers(len(offsets))]
            f0 = 440.0 * 2 ** ((note - 69) / 12)
            seg = (t >= start) & (t < start + beat * 0.95)
            tt = t[seg] - start
            env = np.exp(-tt * (3 if ch == 0 else 6))
            tone = sum(np.sin(2 * np.pi * f0 * k * tt) / k**1.3 for k in range(1, 9))
            out[seg, ch] += 0.25 * env * tone
    bass_f = np.array([440.0 * 2 ** ((roots[int(s // 2) % len(roots)] - 12 - 69) / 12) for s in t])
    bass = 0.2 * np.sin(2 * np.pi * np.cumsum(bass_f) / rate)
    out += bass[:, None]
    # A little decorrelated noise ("cymbals"), so both channels have broadband content
    hiss = rng.standard_normal((n, 2))
    hiss = np.diff(hiss, axis=0, prepend=0)  # tilt up
    out += 0.01 * hiss
    return 0.8 * out / np.abs(out).max()


def decode(path: str, start: float, seconds: float, rate: int = 48000) -> np.ndarray:
    """Any file ffmpeg reads, as float stereo (frames, 2)."""
    raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-ss", str(start), "-t", str(seconds), "-i", path,
                          "-f", "s16le", "-ac", "2", "-ar", str(rate), "-"], check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype="<i2").reshape(-1, 2) / 32768.0


def describe(name: str, audio: np.ndarray, rate: int) -> str:
    rms = 20 * np.log10(np.sqrt(np.mean(audio**2)) + 1e-12)
    corr = np.corrcoef(audio[:, 0], audio[:, 1])[0, 1]
    return f"{name}: {len(audio) / rate:.1f} s, {rms:.1f} dBFS RMS, L/R correlation {corr:.2f}"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("out", type=Path)
    parser.add_argument("--piper", default="piper")
    parser.add_argument("--voice", required=True, help="Piper .onnx voice")
    parser.add_argument("--music", action="append", default=[], metavar="FILE[@START]",
                        help="Real music to cut 40 s from (repeatable)")
    parser.add_argument("--fma-dir", type=Path, help="Directory of 3 s clips to string together")
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)

    for name, text in ANNOUNCEMENTS.items():
        path = args.out / f"{name}.wav"
        subprocess.run([args.piper, "-m", args.voice, "-f", str(path)], input=text.encode(), check=True,
                       stderr=subprocess.DEVNULL)
        with wave.open(str(path)) as w:
            print(f"{path}: {w.getnframes() / w.getframerate():.1f} s")

    names = [*ANNOUNCEMENTS, "music"]
    write_wav(args.out / "music.wav", make_music(), 48000)
    print(f"{args.out / 'music.wav'}: 40.0 s stereo (synthetic)")

    for i, spec in enumerate(args.music, 1):
        path, _, start = spec.partition("@")
        audio = decode(path, float(start or 60), 40)
        name = f"music_{i}"
        write_wav(args.out / f"{name}.wav", audio, 48000)
        names.append(name)
        print(describe(f"{name} ({Path(path).name})", audio, 48000))

    if args.fma_dir:
        rng = np.random.default_rng(args.seed)
        clips = sorted(args.fma_dir.glob("*.mp3"))
        parts = []
        fade = np.linspace(0, 1, 480)[:, None]  # 10 ms
        for clip in rng.choice(clips, 13, replace=False):
            a = decode(str(clip), 0, 3).copy()
            a[:480] *= fade
            a[-480:] *= fade[::-1]
            parts.append(a)
        audio = np.concatenate(parts)
        write_wav(args.out / "music_fma.wav", audio, 48000)
        names.append("music_fma")
        print(describe("music_fma", audio, 48000))

    # The device's decoder doesn't take WAV over HTTP; run.py serves these
    for name in names:
        wav, flac = args.out / f"{name}.wav", args.out / f"{name}.flac"
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", str(wav), "-ar", "48000",
                        "-sample_fmt", "s16", str(flac)], check=True)


if __name__ == "__main__":
    main()
