"""Summarises stop-test runs: how often the device's own "stop" ended an announcement.

Give it run directories made by run.py (one per firmware), in the order the columns
should appear. Writes summary.md next to them (or to --out) and prints it.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from run import CASES

HERE = Path(__file__).parent

CASE_TEXT = {
    "cold": "first announcement after a reboot",
    "steady": "same volume as the last announcement",
    "up": "right after the volume went up",
    "down": "right after the volume came back down",
    "max": "at max volume, after a conditioning announcement there",
}


def load(run: Path) -> tuple[dict, list[dict]]:
    meta = json.loads((run / "meta.json").read_text())
    trials = [json.loads(line) for line in (run / "trials.jsonl").read_text().splitlines() if line.strip()]
    return meta, trials


def first_stop(t: dict) -> dict | None:
    return next((d for d in t["detections"] if d["word"].lower() == "stop"), None)


def ignored(t: dict, d: dict) -> bool:
    """The stop-word veto ignored this detection (its log line follows the detection's)."""
    return any(abs(i["t"] - d["t"]) < 0.5 for i in t.get("ignored", []))


def which_stop(t: dict, d: dict) -> str:
    """'1st' .. '4th' stop sentence of the announcement, or 'other'."""
    if not d.get("stop"):
        return "other"
    n = 1 + sum(1 for seg_i in range(d["segment"]) if t["segments_stop"][seg_i])
    return {1: "1st", 2: "2nd", 3: "3rd"}.get(n, f"{n}th")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("runs", type=Path, nargs="+")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()

    runs = []
    for r in args.runs:
        meta, trials = load(r)
        # run.py records the stimulus directory; runs from before that used "stimuli"
        stimuli = json.loads((HERE / meta.get("stimuli", "stimuli") / "stimuli.json").read_text())
        for t in trials:
            t["segments_stop"] = [s["stop"] for s in stimuli[t["clip"]]["segments"]]
            t["segment_starts"] = [s["start"] for s in stimuli[t["clip"]]["segments"]]
        runs.append((meta, trials))

    fws = [m["firmware"] for m, _ in runs]
    lines = ["# Stop during an announcement: summary", ""]
    lines.append("Each cell: announcements the device's own \"stop\" ended, out of those played. Every "
                 "announcement says \"stop\" four times, the first about 2.5 s in; the stop model is armed "
                 "1 s in, as for a TTS reply.")
    lines.append("")
    lines.append("| case | " + " | ".join(fws) + " |")
    lines.append("|---|" + "---|" * len(fws))
    for case in CASES:
        cells = []
        for _, trials in runs:
            ts = [t for t in trials if t["case"] == case]
            if not ts:
                cells.append("-")
                continue
            n_stop = sum(1 for t in ts if t["stopped"])
            cells.append(f"{n_stop}/{len(ts)}")
        if any(c != "-" for c in cells):
            lines.append(f"| {case}: {CASE_TEXT[case]} | " + " | ".join(cells) + " |")
    totals = []
    for _, trials in runs:
        totals.append(f"**{sum(1 for t in trials if t['stopped'])}/{len(trials)}**")
    lines.append("| all | " + " | ".join(totals) + " |")
    lines.append("")

    lines.append("## When the stop model fired")
    lines.append("")
    lines.append("Each cell: the first stop that fired in each announcement (1st to 4th), and how many "
                 "announcements it never fired in. A fire on the 4th stop comes too late to cut anything "
                 "short, and a fire the VAD vetoed (v) or the stop-word veto ignored (i) ends nothing; all "
                 "still mean the echo got through the AEC.")
    lines.append("")
    lines.append("| case | " + " | ".join(fws) + " |")
    lines.append("|---|" + "---|" * len(fws))
    for case in CASES:
        cells = []
        for _, trials in runs:
            ts = [t for t in trials if t["case"] == case]
            if not ts:
                cells.append("-")
                continue
            counts: dict[str, int] = {}
            for t in ts:
                fires = sorted([(d["t"], which_stop(t, d), " i" if ignored(t, d) else "") for d in t["detections"]]
                               + [(v["t"], which_stop(t, v), " v") for v in t.get("vad_vetoes", [])])
                key = (fires[0][1] + fires[0][2]) if fires else "never"
                counts[key] = counts.get(key, 0) + 1
            order = [f"{n}{m}" for n in ("1st", "2nd", "3rd", "4th", "other") for m in ("", " v", " i")] + ["never"]
            cells.append(", ".join(f"{k} ×{counts[k]}" for k in order if k in counts))
        if any(c != "-" for c in cells):
            lines.append(f"| {case} | " + " | ".join(cells) + " |")
    lines.append("")

    veto_runs = [(m, ts) for m, ts in runs if any("playback_said" in t for t in ts)]
    if veto_runs:
        lines.append("## The stop-word veto")
        lines.append("")
        lines.append("Each veto runs a second stop model on what the device plays, and ignores a mic detection "
                     "that comes within its window of the playback's last detection. playback_wake_word listens "
                     "before the mixer and times by the clock (window 2 s in its 8-round run). The loopback gist "
                     "listens after the mixer and times by the DAC (window 250 ms); it doesn't log the probability "
                     "of a detection it rejects. *Heard*: the stop sentences the playback copy detected, out of "
                     "those played. *Lead*: from the playback copy's first detection of a sentence to the mic's "
                     "detection of it, as logged.")
        lines.append("")
        lines.append("| run | heard | mic fires | ignored | let through | lead (min / median / max) |")
        lines.append("|---|---|---|---|---|---|")
        for meta, ts in veto_runs:
            heard = played = fires = n_ign = 0
            leads = []
            for t in ts:
                said = t.get("playback_said", [])
                for i, seg in enumerate(t["segments_stop"]):
                    if not seg:
                        continue
                    # played: the sentence started before the announcement ended
                    if t["segment_starts"][i] < t["played"]:
                        played += 1
                        heard += any(d.get("segment") == i for d in said)
                for d in t["detections"]:
                    fires += 1
                    n_ign += ignored(t, d)
                    firsts = [x["t"] for x in said if x.get("segment") == d.get("segment") and x["t"] <= d["t"]]
                    if d.get("stop") and firsts:
                        leads.append(d["t"] - min(firsts))
            leads.sort()
            lead = (f"{leads[0]:.2f} / {leads[len(leads) // 2]:.2f} / {leads[-1]:.2f} s" if leads else "-")
            lines.append(f"| {meta['firmware']} | {heard}/{played} | {fires} | {n_ign} | {fires - n_ign} | {lead} |")
        lines.append("")

    lines.append("## Every test announcement")
    lines.append("")
    lines.append("Which stop fired: the 1st to 4th \"stop\" in the announcement, with the time from the "
                 "announcement's start and the model's sliding-average probability.")
    lines.append("")
    for (meta, trials) in runs:
        lines.append(f"### {meta['firmware']}")
        lines.append("")
        lines.append("| round | case | volume | clip | played | stop model fired (mic) | filter loaded |")
        lines.append("|---|---|---|---|---|---|---|")
        for t in sorted(trials, key=lambda t: (t["round"], CASES.index(t["case"]))):
            dets = t["detections"]
            if dets:
                ended = "; ".join(f"{d['word']} ({which_stop(t, d)}, {d['t']:.1f} s"
                                  + (f", p {d['avg']:.2f}" if d.get("avg") is not None else "")
                                  + (", ignored)" if ignored(t, d) else ")") for d in dets)
            else:
                ended = "-"
            loaded = {True: "yes", False: "no", None: ""}[t.get("filter_loaded")]
            lines.append(f"| {t['round']} | {t['case']} | {t['volume']:.2f} | {t['clip']} | "
                         f"{t['played']:.1f} / {t['duration']:.1f} s | {ended} | {loaded} |")
        lines.append("")

    text = "\n".join(lines)
    out = args.out or args.runs[0].parent / "summary.md"
    out.write_text(text + "\n")
    print(text)


if __name__ == "__main__":
    main()
