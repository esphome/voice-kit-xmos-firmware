"""Runs the stop model on the announcements as clean audio: does each "stop" sentence fire it?

This is the case with no echo cancellation at all and a perfect microphone. A sentence
the model misses even here can't show anything on the device. Uses the stop model
the ESPHome build downloaded (manifest.json and stop.tflite), the same model the
device runs.

Run with pymicro-wakeword 2.x (see the README).
"""

from __future__ import annotations

import argparse
import json
import subprocess
from pathlib import Path

import numpy as np
from pymicro_wakeword import MicroWakeWord, MicroWakeWordFeatures

HERE = Path(__file__).parent


def decode_16k(path: Path) -> np.ndarray:
    raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", str(path), "-ac", "1", "-ar", "16000",
                          "-f", "s16le", "-"], check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768


def probabilities(model_json: Path, audio: np.ndarray) -> list[tuple[float, float]]:
    """(time in s, sliding-window probability) for every inference."""
    model = MicroWakeWord.from_config(model_json)
    features = MicroWakeWordFeatures()
    pcm = np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2").tobytes()
    out, n = [], 0
    for f in features.process_streaming(pcm):
        n += 1
        p = model.process_streaming_prob(f)
        if n % model.stride == 0:
            out.append((n * 0.010, float(p or 0.0)))
    return out


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--stimuli", type=Path, default=HERE / "stimuli")
    parser.add_argument("--model", type=Path, required=True, help="The stop model's manifest.json")
    parser.add_argument("--gain-db", type=float, nargs="+", default=[0.0, -20.0],
                        help="Levels to try, relative to the clip")
    args = parser.parse_args()
    meta = json.loads((args.stimuli / "stimuli.json").read_text())
    cutoff = json.loads(args.model.read_text())["micro"]["probability_cutoff"]

    for name, info in meta.items():
        if not name.startswith("stop_"):
            continue
        audio = decode_16k(args.stimuli / f"{name}.flac")
        for g in args.gain_db:
            probs = probabilities(args.model, audio * 10 ** (g / 20))
            cells = []
            for seg in info["segments"]:
                ps = [p for t, p in probs if seg["start"] <= t <= seg["end"] + 0.5]
                peak = max(ps, default=0.0)
                mark = "FIRES" if peak > cutoff else "-"
                if seg["stop"] or peak > cutoff:
                    cells.append(f"{seg['start']:.1f}s {'stop' if seg['stop'] else 'other'} {peak:.2f} {mark}")
            print(f"{name} {g:+.0f} dB: " + " | ".join(cells))


if __name__ == "__main__":
    main()
