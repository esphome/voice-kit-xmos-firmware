"""Echo removal over time, from recordings made by run.py.

Needs numpy and matplotlib. For each <case>.packed.wav it:
- unpacks the four signals into <case>.wav (int16: mic 0 into the AEC, mic 0 out of
  the AEC, reference L, reference R), for listening;
- finds where playback starts (from the reference);
- computes ERLE, 10*log10(mic energy / AEC output energy), in short windows
  where the reference is active, along with the most that the room's noise floor
  lets us measure;
- plots each case, overlays all cases, and writes summary.md.

ERLE is only meaningful while nobody near the device is talking.
"""

from __future__ import annotations

import argparse
import json
import wave
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402

RATE = 16000
HOP = 256  # 16 ms
WIN_HOPS = 8  # 128 ms ERLE window
# Playback counts as active where the reference is within this many dB of its own loud
# parts (99th percentile). Relative, so a reference scaled by the AEC reference gain
# (volume tracking) is judged over the same stretches as an unscaled one.
REF_ACTIVE_BELOW_PEAK_DB = 45.0
SPANS = [(0, 0.5), (0.5, 1), (1, 2), (2, 4), (4, 1e9)]


def unpack(path: Path) -> dict[str, np.ndarray]:
    with wave.open(str(path)) as w:
        raw = np.frombuffer(w.readframes(w.getnframes()), dtype="<i4").reshape(-1, 2)

    def hi(v):
        return (v >> 16).astype(np.int16)

    def lo(v):
        return (v & 0xFFFF).astype(np.uint16).view(np.int16)

    return {"mic_in": hi(raw[:, 0]), "aec_out": hi(raw[:, 1]), "ref_l": lo(raw[:, 0]), "ref_r": lo(raw[:, 1])}


def hop_energy(x: np.ndarray) -> np.ndarray:
    n = len(x) // HOP
    f = x[: n * HOP].astype(np.float64).reshape(n, HOP) / 32768.0
    return np.mean(f**2, axis=1)


def db(p) -> np.ndarray:
    return 10 * np.log10(np.maximum(p, 1e-14))


def smooth(p: np.ndarray, hops: int) -> np.ndarray:
    return np.convolve(p, np.ones(hops) / hops, mode="same")


def analyze(path: Path) -> dict:
    name = path.name.removesuffix(".packed.wav")
    sig = unpack(path)
    meta_path = path.with_suffix(".json")  # <case>.packed.json, from capture.py
    meta = json.loads(meta_path.read_text()) if meta_path.exists() else {"events": []}

    with wave.open(str(path.with_name(f"{name}.wav")), "wb") as w:
        w.setnchannels(4)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(np.stack([sig["mic_in"], sig["aec_out"], sig["ref_l"], sig["ref_r"]], 1).tobytes())

    y = hop_energy(sig["mic_in"])
    e = hop_energy(sig["aec_out"])
    xl, xr = hop_energy(sig["ref_l"]), hop_energy(sig["ref_r"])
    x = np.maximum(xl, xr)
    t = np.arange(len(y)) * HOP / RATE

    ref_on = db(x) > (db(np.percentile(x, 99)) - REF_ACTIVE_BELOW_PEAK_DB) if np.any(x > 0) else np.zeros(len(x), bool)
    active = smooth(ref_on.astype(float), WIN_HOPS) > 0.99
    onset_hop = int(np.argmax(ref_on)) if np.any(ref_on) else 0
    idle = slice(0, max(onset_hop - 4, 1))
    noise = float(np.median(e[idle])) if onset_hop > 8 else float(np.percentile(e, 5))

    ys, es = smooth(y, WIN_HOPS), smooth(e, WIN_HOPS)
    erle = db(ys) - db(es)
    ceiling = db(ys) - db(noise)  # ERLE if the AEC removed all echo, leaving room noise
    erle[~active] = np.nan
    ceiling[~active] = np.nan

    t0 = onset_hop * HOP / RATE
    rel = t - t0
    spans = {}
    for a, b in SPANS:
        m = active & (rel >= a) & (rel < b)
        spans[f"{a}-{b if b < 1e9 else 'end'}"] = float(np.nanmedian(erle[m])) if m.any() else float("nan")

    both = active & (xl > 0) & (xr > 0)
    if both.any():
        lr_db = float(np.median(db(xl[both]) - db(xr[both])))
        corr = float(np.corrcoef(sig["ref_l"].astype(float), sig["ref_r"].astype(float))[0, 1])
    else:
        lr_db, corr = float("nan"), float("nan")

    fig, (a1, a2) = plt.subplots(2, 1, figsize=(10, 6), sharex=True)
    a1.plot(rel, db(y), lw=0.8, label="mic 0 into AEC")
    a1.plot(rel, db(e), lw=0.8, label="mic 0 out of AEC")
    a1.plot(rel, db(x), lw=0.8, alpha=0.6, label="reference (max of L, R)")
    a1.axhline(db(noise), color="grey", ls=":", lw=0.8, label="room noise")
    a1.set_ylabel("level (dBFS)")
    a1.set_ylim(-110, 0)
    a1.legend(loc="upper right", fontsize=8)
    a2.plot(rel, erle, lw=1.0, label="ERLE")
    a2.plot(rel, ceiling, lw=0.8, ls="--", color="grey", label="most measurable (noise floor)")
    a2.set_ylabel("ERLE (dB)")
    a2.set_xlabel("seconds from playback start")
    a2.set_ylim(-5, 60)
    a2.grid(alpha=0.3)
    a2.legend(loc="upper right", fontsize=8)
    for ev in meta["events"]:
        te = ev["frame"] / RATE - t0
        if ev["name"] in ("volume", "announce", "music", "stop", "stream_restart"):
            label = ev["name"] + (f" {ev['value']}" if "value" in ev else "")
            for ax in (a1, a2):
                ax.axvline(te, color="k", lw=0.5, alpha=0.4)
            a1.text(te, -105, label, fontsize=7, rotation=90, va="bottom")
    fig.suptitle(name)
    fig.tight_layout()
    fig.savefig(path.with_name(f"{name}.png"), dpi=110)
    plt.close(fig)

    return {
        "name": name,
        "rel": rel,
        "erle": erle,
        "spans": spans,
        "noise_db": float(db(noise)),
        "echo_db": float(np.nanmedian(db(ys)[active])) if active.any() else float("nan"),
        "lr_db": lr_db,
        "lr_corr": corr,
        "lost": meta.get("frames_lost", 0),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("dir", type=Path)
    args = parser.parse_args()

    results = [analyze(p) for p in sorted(args.dir.glob("*.packed.wav"))]
    if not results:
        raise SystemExit(f"No *.packed.wav in {args.dir}")

    fig, ax = plt.subplots(figsize=(10, 5))
    for r in results:
        ax.plot(r["rel"], r["erle"], lw=1.0, label=r["name"])
    ax.set_xlim(-0.5, 12)
    ax.set_ylim(-5, 60)
    ax.set_xlabel("seconds from playback start")
    ax.set_ylabel("ERLE (dB)")
    ax.grid(alpha=0.3)
    ax.legend(fontsize=7, ncol=2)
    fig.tight_layout()
    fig.savefig(args.dir / "erle_all.png", dpi=110)
    plt.close(fig)

    keys = list(results[0]["spans"])
    lines = [
        "Median ERLE (dB) in each span of seconds from playback start, while the reference is active.",
        "",
        "| case | " + " | ".join(f"{k} s" for k in keys) + " | echo dBFS | noise dBFS | L-R dB | L/R corr | lost |",
        "|---|" + "---|" * (len(keys) + 5),
    ]
    for r in results:
        cells = [f"{r['spans'][k]:.1f}" for k in keys]
        lines.append(f"| {r['name']} | " + " | ".join(cells) +
                     f" | {r['echo_db']:.1f} | {r['noise_db']:.1f} | {r['lr_db']:.1f} | {r['lr_corr']:.2f} | {r['lost']} |")
    text = "\n".join(lines) + "\n"
    (args.dir / "summary.md").write_text(text)
    print(text)


if __name__ == "__main__":
    main()
