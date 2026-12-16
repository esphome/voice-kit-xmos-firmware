"""Checks that a person's "stop" still ends an announcement on the stop-word veto build.

Stands in for the person with this computer's speakers: plays "Stop." (the cloud voice's
clip from the TTS cache) with pw-play at a set time into an announcement on the VPE. Put
the computer's speakers a normal talking distance from the VPE, at about speaking level.

Cases (each --repeats times, the stop model armed as for a TTS reply):
- plain: cond_a, which says no "stop"; the person says it 4 s in. The veto has nothing
  to go on, so the announcement should end.
- after: stop_a; the person says it 6 s in, about 3 s after the device's own first
  "stop" and before its second. Outside the veto's 2 s window: it should end.
- inside: stop_b; the person says it 4.0 s in, right after the device's own "Stop."
  (3.3 to 3.8 s). Inside playback_wake_word's 1 s window, so that veto ignores it: the
  cost of the veto. A shorter window (the loopback gist's 250 ms) may let it through.

Writes <out>/trials.jsonl and <out>/device.log, and prints a table.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import time
from pathlib import Path

from run import HERE, Device, local_ip_towards, serve

CASES = {
    # case: (clip, seconds into the announcement, should it end?)
    "plain": ("cond_a", 4.0, True),
    "after": ("stop_a", 6.0, True),
    "inside": ("stop_b", 4.0, False),
}


async def run(args) -> None:
    stimuli = json.loads((args.stimuli / "stimuli.json").read_text())
    base_url = f"http://{local_ip_towards(args.host)}:{args.http_port}"
    server = serve(args.stimuli, args.http_port)
    args.out.mkdir(parents=True, exist_ok=True)
    dev = Device(args.host, base_url, stimuli, args.out / "device.log", veto=args.veto)
    trials = (args.out / "trials.jsonl").open("a", buffering=1)
    results: list[dict] = []
    try:
        await dev.connect()
        await dev.start_wake_words()
        await dev.volume(args.volume)
        await asyncio.sleep(1)
        await dev.announce("cond_a", arm=False)  # the AEC settles at this volume
        for rnd in range(1, args.repeats + 1):
            for case in args.cases:
                clip, at, expect_end = CASES[case]

                async def person(at=at) -> None:
                    await asyncio.sleep(at)
                    dev.note(f"person says stop ({args.voice.name})")
                    proc = await asyncio.create_subprocess_exec("pw-play", str(args.voice))
                    await proc.wait()

                print(f"--- {case} {rnd} ---")
                result = await dev.announce(clip, arm=True, on_start=person)
                # cond_a has no stop sentences, so its duration test is the only one that applies
                result.update({"case": case, "round": rnd, "person_at": at, "expect_end": expect_end,
                               "veto": args.veto, "volume": args.volume})
                trials.write(json.dumps(result) + "\n")
                results.append(result)
                await asyncio.sleep(2)
    finally:
        server.shutdown()
        trials.close()
        if dev.client is not None:
            try:
                await dev.client.disconnect()
            except Exception:
                pass

    print()
    print("| case | expected with a 1 s window | ended | ignored detections |")
    print("|---|---|---|---|")
    for case in args.cases:
        rs = [r for r in results if r["case"] == case]
        ended = sum(r["stopped"] for r in rs)
        ign = sum(len(r["ignored"]) for r in rs)
        print(f"| {case} | {'ends' if CASES[case][2] else 'plays on'} | {ended}/{len(rs)} | {ign} |")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--host", required=True, help="VPE address")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--stimuli", type=Path, default=HERE / "stimuli-cloud")
    parser.add_argument("--voice", type=Path, default=HERE / "tts_cache" / "en-US-JennyNeural" / "74a906222ff8cb1a.wav",
                        help='WAV the computer plays as the person (default: the cloud voice\'s "Stop.")')
    parser.add_argument("--volume", type=float, default=0.5, help="VPE volume")
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--cases", nargs="+", default=list(CASES), choices=list(CASES))
    parser.add_argument("--veto", choices=["on", "off"],
                        help="Set the 'Stop word veto' switch (playback_wake_word build); leave out for other builds")
    parser.add_argument("--http-port", type=int, default=8768)
    args = parser.parse_args()
    started = time.strftime("%Y-%m-%d %H:%M:%S")
    args.out.mkdir(parents=True, exist_ok=True)
    def show(v):
        # Paths under this folder are stored relative to it, so runs don't record a home directory.
        if isinstance(v, Path) and v.resolve().is_relative_to(HERE.resolve()):
            return str(v.resolve().relative_to(HERE.resolve()))
        return str(v)

    (args.out / "meta.json").write_text(json.dumps({**{k: show(v) for k, v in vars(args).items()},
                                                    "started": started}, indent=2) + "\n")
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
