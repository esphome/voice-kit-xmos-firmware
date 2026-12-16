"""Compares two run.py result sets case by case, e.g. AEC volume tracking off vs on.

Needs numpy and matplotlib. Writes <dir>/compare.png (ERLE against time for each
case, both settings overlaid) and <dir>/compare.md (median ERLE per span).
"""

from __future__ import annotations

import argparse
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

import analyze  # noqa: E402


def load(d: Path) -> dict[str, dict]:
    return {r["name"]: r for r in (analyze.analyze(p) for p in sorted(d.glob("*.packed.wav")))}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("dir", type=Path, help="Run directory holding the two result sets")
    parser.add_argument("--a", default="off")
    parser.add_argument("--b", default="on")
    args = parser.parse_args()

    a, b = load(args.dir / args.a), load(args.dir / args.b)
    names = [n for n in a if n in b]
    if not names:
        raise SystemExit("No cases in common")

    cols = 3
    rows = math.ceil(len(names) / cols)
    fig, axes = plt.subplots(rows, cols, figsize=(5 * cols, 2.8 * rows), sharey=True, squeeze=False)
    for ax, name in zip(axes.flat, names):
        for res, label, color in ((a[name], args.a, "tab:red"), (b[name], args.b, "tab:blue")):
            ax.plot(res["rel"], res["erle"], lw=0.9, color=color, label=label)
        ax.set_title(name, fontsize=9)
        ax.set_xlim(-0.5, max(12, float(a[name]["rel"][-1])) if name.startswith("music") else 12)
        ax.set_ylim(-10, 45)
        ax.grid(alpha=0.3)
        ax.axhline(0, color="k", lw=0.5)
    for ax in axes.flat[len(names):]:
        ax.axis("off")
    axes.flat[0].legend(fontsize=8, title="tracking", title_fontsize=8)
    for ax in axes[:, 0]:
        ax.set_ylabel("ERLE (dB)")
    for ax in axes[-1, :]:
        ax.set_xlabel("s from playback start")
    fig.tight_layout()
    fig.savefig(args.dir / "compare.png", dpi=100)
    plt.close(fig)

    spans = list(a[names[0]]["spans"])
    lines = [
        f"Median ERLE (dB) per span of seconds from playback start: {args.a} / {args.b}.",
        "",
        "| case | " + " | ".join(f"{k} s" for k in spans) + " | echo dBFS | noise dBFS |",
        "|---|" + "---|" * (len(spans) + 2),
    ]
    for n in names:
        cells = [f"{a[n]['spans'][k]:.1f} / {b[n]['spans'][k]:.1f}" for k in spans]
        lines.append(f"| {n} | " + " | ".join(cells) +
                     f" | {a[n]['echo_db']:.1f} / {b[n]['echo_db']:.1f} | {a[n]['noise_db']:.1f} / {b[n]['noise_db']:.1f} |")
    text = "\n".join(lines) + "\n"
    (args.dir / "compare.md").write_text(text)
    print(text)


if __name__ == "__main__":
    main()
