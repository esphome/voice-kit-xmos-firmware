"""Plays announcements that say "stop" on a VPE and records whether its own voice stops them.

The device runs the stop-test build (vpe-stop-test.local.yaml in home-assistant-voice-pe):
the stock pipeline and stop-word handling, with a plaintext API and two buttons. For
each test announcement this script presses "Arm stop word", which runs the stock
activate_stop_word_once script (the one a TTS reply runs: it enables the stop model
1 s into the announcement), then sends the announcement. If the stop model hears the
device's own "stop" through the echo canceller, the stock on_wake_word_detected stops
the announcement. The device log says which word fired and when.

Each round runs these cases, each one test announcement:
- cold: the first announcement after a reboot. Stock firmware starts the echo
  canceller from zero; 1.3.106 loads the filter it saved.
- steady: after a conditioning announcement at the same volume.
- up: right after the volume goes up (--up-clicks, 0.05 each, about 2 dB) while idle.
- down: right after it comes back down, the canceller having adapted to the louder level.
- max: at max volume (1.0), after a conditioning announcement there.

Conditioning announcements say no "stop" and are played unarmed.

--warm-setup (XMOS 1.3.106+) first erases the saved filter, reboots, and plays
conditioning announcements until the XMOS saves a new one, so the cold cases load a
filter learnt in this session.

Writes <out>/trials.jsonl (one line per test announcement), <out>/device.log (every
device log line, stamped with seconds since the start), and <out>/meta.json.
"""

from __future__ import annotations

import argparse
import asyncio
import functools
import http.server
import itertools
import json
import re
import socket
import threading
import time
from pathlib import Path

from aioesphomeapi import (
    APIClient,
    BinarySensorState,
    LogLevel,
    MediaPlayerEntityState,
    MediaPlayerState,
    SensorState,
)

HERE = Path(__file__).parent
DETECTED = re.compile(r"Detected '([^']+)' with sliding average probability is ([\d.]+) and max probability is ([\d.]+)")
VAD_VETO = re.compile(r"Wake word model predicts '([^']+)', but VAD model doesn't")
# playback_wake_word (the stop-word veto): the playback said the word, and a detection it ignored
PLAYBACK_SAID = re.compile(r"Playback said '([^']+)' \(average ([\d.]+), max ([\d.]+)\)")
IGNORED = re.compile(r"Ignoring '([^']+)': the playback said it (\d+) ms ago")
# The loopback gist's micro_wake_word playback_rejection (balloobbot/esphome@7918735). A rejected
# detection never reaches the "Detected" line, so it is recorded as an ignored detection with no
# probability.
LOOPBACK_MATCHED = re.compile(r"Matched '([^']+)' in playback")
LOOPBACK_IGNORED = re.compile(r"Ignoring '([^']+)' from playback \((\d+) ms\)")
ANSI = re.compile(r"\x1b\[[0-9;]*m")
CASES = ["cold", "steady", "up", "down", "max"]


def local_ip_towards(host: str) -> str:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect((host, 6053))
        return s.getsockname()[0]


def serve(directory: Path, port: int) -> http.server.ThreadingHTTPServer:
    class Handler(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *args) -> None:
            pass

    class Server(http.server.ThreadingHTTPServer):
        def handle_error(self, request, client_address) -> None:
            pass  # the device closes connections early, and when an announcement is stopped

    server = Server(("0.0.0.0", port), functools.partial(Handler, directory=str(directory)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def attribute(t: float, segments: list[dict]) -> dict:
    """The sentence a detection t seconds into the announcement most likely came from.

    The model fires up to about a second after the word, so a detection belongs to the
    last "stop" sentence that ended less than 1.5 s before it."""
    for i, seg in reversed(list(enumerate(segments))):
        if seg["stop"] and seg["start"] <= t <= seg["end"] + 1.5:
            return {"segment": i, "stop": True, "text": seg["text"], "word_at": seg["start"]}
    for i, seg in enumerate(segments):
        if seg["start"] <= t <= seg["end"] + 0.35:
            return {"segment": i, "stop": False, "text": seg["text"], "word_at": seg["start"]}
    return {"segment": None, "stop": False, "text": None, "word_at": None}


class Device:
    def __init__(self, host: str, base_url: str, stimuli: dict, log_path: Path, veto: str | None = None) -> None:
        self.host = host
        self.veto = veto  # "on" or "off": set the "Stop word veto" switch after every connect
        self.base_url = base_url
        self.stimuli = stimuli
        self.client: APIClient | None = None
        self.keys: dict[str, int] = {}
        self.state = MediaPlayerState.NONE
        self.state_changed = asyncio.Event()
        self.stopped = asyncio.Event()
        self.detections: list[dict] = []
        self.vetoes: list[dict] = []  # the model fired but micro_wake_word's VAD vetoed it
        self.playback_said: list[dict] = []  # the playback listener heard the word in the announcement
        self.ignored: list[dict] = []  # a detection the stop-word veto ignored
        self.filter_saves = 0
        self.filter_loaded: bool | None = None
        self.t_origin = time.monotonic()
        self.log = log_path.open("a", buffering=1)

    def now(self) -> float:
        return time.monotonic() - self.t_origin

    async def connect(self, timeout: float = 120.0) -> None:
        deadline = time.monotonic() + timeout
        while True:
            try:
                self.stopped.clear()
                self.client = APIClient(self.host, 6053, None)
                await self.client.connect(on_stop=self._on_stop, login=True)
                break
            except Exception:
                if time.monotonic() > deadline:
                    raise
                await asyncio.sleep(2)
        entities, _ = await self.client.list_entities_services()
        want = {
            ("MediaPlayerInfo", None): "media_player",
            ("ButtonInfo", "restart"): "restart",
            ("ButtonInfo", "start_wake_words"): "start_wake_words",
            ("ButtonInfo", "arm_stop_word"): "arm_stop_word",
            ("ButtonInfo", "forget_aec_filter"): "forget_aec_filter",
            ("SensorInfo", "aec_filter_saves"): "aec_filter_saves",
            ("BinarySensorInfo", "aec_filter_loaded"): "aec_filter_loaded",
            ("SwitchInfo", "stop_word_veto"): "stop_word_veto",
        }
        for e in entities:
            kind = type(e).__name__
            name = want.get((kind, None)) or want.get((kind, e.object_id))
            if name:
                self.keys[name] = e.key
        missing = {"media_player", "restart", "start_wake_words", "arm_stop_word"} - set(self.keys)
        if missing:
            raise RuntimeError(f"The device lacks {sorted(missing)}: is it running vpe-stop-test.local.yaml?")
        self.filter_saves = 0
        self.filter_loaded = None
        self.client.subscribe_states(self._on_state)
        self.client.subscribe_logs(self._on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)
        if self.veto is not None:
            if "stop_word_veto" not in self.keys:
                raise RuntimeError("--veto given, but the device has no 'Stop word veto' switch")
            self.client.switch_command(self.keys["stop_word_veto"], self.veto == "on")
            self.note(f"stop word veto {self.veto}")

    async def _on_stop(self, expected: bool) -> None:
        self.stopped.set()

    def _on_state(self, state) -> None:
        if isinstance(state, MediaPlayerEntityState) and state.key == self.keys["media_player"]:
            self.state = state.state
            self.state_changed.set()
        elif isinstance(state, SensorState) and state.key == self.keys.get("aec_filter_saves") \
                and not state.missing_state:
            self.filter_saves = int(state.state)
        elif isinstance(state, BinarySensorState) and state.key == self.keys.get("aec_filter_loaded") \
                and not state.missing_state:
            self.filter_loaded = bool(state.state)

    def _on_log(self, msg) -> None:
        line = msg.message.decode(errors="replace") if isinstance(msg.message, bytes) else str(msg.message)
        line = ANSI.sub("", line).strip()
        t = self.now()
        self.log.write(f"{t:9.3f} {line}\n")
        if m := DETECTED.search(line):
            self.detections.append({"t": t, "word": m[1], "avg": float(m[2]), "max": float(m[3])})
            print(f"  ** detected {m[1]!r} (average {m[2]}, max {m[3]})")
        elif m := VAD_VETO.search(line):
            self.vetoes.append({"t": t, "word": m[1]})
            print(f"  ** {m[1]!r} vetoed by the VAD")
        elif m := PLAYBACK_SAID.search(line):
            self.playback_said.append({"t": t, "word": m[1], "avg": float(m[2]), "max": float(m[3])})
        elif m := IGNORED.search(line):
            self.ignored.append({"t": t, "word": m[1], "ago_ms": int(m[2])})
            print(f"  ** {m[1]!r} ignored: the playback said it {m[2]} ms ago")
        elif m := LOOPBACK_MATCHED.search(line):
            self.playback_said.append({"t": t, "word": m[1], "avg": None, "max": None})
        elif m := LOOPBACK_IGNORED.search(line):
            self.detections.append({"t": t, "word": m[1], "avg": None, "max": None})
            self.ignored.append({"t": t, "word": m[1], "ago_ms": int(m[2])})
            print(f"  ** {m[1]!r} ignored: the loopback matched it {m[2]} ms before")

    def note(self, text: str) -> None:
        self.log.write(f"{self.now():9.3f} ## {text}\n")
        print(f"  {text}")

    async def wait_state(self, predicate, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while not predicate(self.state):
            self.state_changed.clear()
            left = deadline - time.monotonic()
            if left <= 0:
                return False
            try:
                await asyncio.wait_for(self.state_changed.wait(), left)
            except asyncio.TimeoutError:
                return False
        return True

    def press(self, key: str) -> None:
        self.client.button_command(self.keys[key])  # synchronous in this aioesphomeapi

    async def start_wake_words(self) -> None:
        self.press("start_wake_words")
        self.note("start wake words")
        await asyncio.sleep(1.0)

    async def volume(self, value: float) -> None:
        self.client.media_player_command(self.keys["media_player"], volume=value)
        self.note(f"volume {value:.2f}")

    async def announce(self, name: str, arm: bool, on_start=None) -> dict:
        """Plays a stimulus as an announcement. on_start, if given, is a coroutine function run once it starts."""
        info = self.stimuli[name]
        first, first_veto = len(self.detections), len(self.vetoes)
        first_said, first_ignored = len(self.playback_said), len(self.ignored)
        if arm:
            # As a TTS reply does: the script waits for the announcement, then arms 1 s in
            self.press("arm_stop_word")
        t_cmd = self.now()
        self.client.media_player_command(self.keys["media_player"], media_url=f"{self.base_url}/{name}.flac",
                                         announcement=True)
        # Announcements are reported as PLAYING, not ANNOUNCING
        if not await self.wait_state(lambda s: s not in (MediaPlayerState.IDLE, MediaPlayerState.NONE), 10):
            raise RuntimeError(f"Announcement {name} did not start (see device.log)")
        t0 = self.now()
        side = asyncio.create_task(on_start()) if on_start is not None else None
        await self.wait_state(lambda s: s == MediaPlayerState.IDLE, info["duration"] + 10)
        if side is not None:
            await side
        t1 = self.now()
        await asyncio.sleep(0.5)  # a detection's log line can trail the state change
        played = t1 - t0
        dets = []
        for d in self.detections[first:]:
            if d["t"] >= t_cmd:
                rel = d["t"] - t0
                dets.append({**d, "t": round(rel, 3), **attribute(rel, info["segments"])})
        vetoes = [{**v, "t": round(v["t"] - t0, 3), **attribute(v["t"] - t0, info["segments"])}
                  for v in self.vetoes[first_veto:] if v["t"] >= t_cmd]
        said = [{**d, "t": round(d["t"] - t0, 3), **attribute(d["t"] - t0, info["segments"])}
                for d in self.playback_said[first_said:] if d["t"] >= t_cmd]
        ignored = [{**d, "t": round(d["t"] - t0, 3), **attribute(d["t"] - t0, info["segments"])}
                   for d in self.ignored[first_ignored:] if d["t"] >= t_cmd]
        stopped = played < info["duration"] - 0.7
        print(f"  {name}{' (armed)' if arm else ''}: played {played:.1f} of {info['duration']:.1f} s"
              + (", STOPPED" if stopped else ""))
        return {"clip": name, "armed": arm, "start": round(t0, 3), "played": round(played, 3),
                "duration": info["duration"], "stopped": stopped, "detections": dets, "vad_vetoes": vetoes,
                "playback_said": said, "ignored": ignored}

    async def restart(self) -> None:
        self.press("restart")
        self.note("restart")
        try:
            await asyncio.wait_for(self.stopped.wait(), 30)
        except asyncio.TimeoutError:
            pass
        try:
            await self.client.disconnect()
        except Exception:
            pass
        await asyncio.sleep(5)
        await self.connect()
        self.note("reconnected")

    async def wait_filter_saves(self, n: int, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while self.filter_saves < n:
            if time.monotonic() > deadline:
                return False
            await asyncio.sleep(0.5)
        return True

    async def filter_loaded_after_boot(self, timeout: float = 15.0) -> bool | None:
        """voice_kit polls the status every 5 s; 'not loaded' is only trusted after that."""
        deadline = time.monotonic() + timeout
        while self.filter_loaded is not True and time.monotonic() < deadline:
            await asyncio.sleep(0.5)
        return self.filter_loaded


async def run(args) -> None:
    stimuli = json.loads((args.stimuli / "stimuli.json").read_text())
    base_url = f"http://{local_ip_towards(args.host)}:{args.http_port}"
    server = serve(args.stimuli, args.http_port)
    args.out.mkdir(parents=True, exist_ok=True)
    dev = Device(args.host, base_url, stimuli, args.out / "device.log", veto=args.veto)
    trials = (args.out / "trials.jsonl").open("a", buffering=1)
    meta = {"firmware": args.firmware, "stimuli": args.stimuli.name, "veto": args.veto, "host": args.host,
            "rounds": args.rounds,
            "cases": args.cases,
            "base_volume": args.base_volume, "up_clicks": args.up_clicks,
            "started": time.strftime("%Y-%m-%d %H:%M:%S")}
    (args.out / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")
    clips = itertools.cycle(sorted(n for n in stimuli if n.startswith("stop_")))
    base = args.base_volume
    up = round(min(1.0, base + 0.05 * args.up_clicks), 2)

    async def boot() -> bool | None:
        await dev.restart()
        await asyncio.sleep(5)  # the XMOS boots, loads any saved filter, and gets its stages
        await dev.start_wake_words()
        await dev.volume(base)
        await asyncio.sleep(2)
        return await dev.filter_loaded_after_boot() if "aec_filter_loaded" in dev.keys and args.warm_setup else None

    def record(case: str, rnd: int, volume: float, result: dict, **extra) -> None:
        trials.write(json.dumps({"firmware": args.firmware, "veto": args.veto, "case": case, "round": rnd,
                                 "volume": volume,
                                 **extra, **result}) + "\n")

    try:
        await dev.connect()
        if args.warm_setup:
            print("warm setup: erase the saved filter, reboot, and play until the XMOS saves one")
            dev.press("forget_aec_filter")
            dev.note("forget AEC filter")
            await asyncio.sleep(3)
            await boot()
            for _ in range(6):
                if await dev.wait_filter_saves(1, 3):
                    break
                await dev.announce("cond_a", arm=False)
            if not await dev.wait_filter_saves(1, 10):
                raise RuntimeError("The XMOS never saved its AEC filter")
            dev.note(f"filter saved ({dev.filter_saves} this boot)")
        else:
            await dev.start_wake_words()

        for rnd in range(1, args.rounds + 1):
            print(f"--- round {rnd} ---")
            if "cold" in args.cases:
                loaded = await boot()
                record("cold", rnd, base, await dev.announce(next(clips), arm=True), filter_loaded=loaded)
            else:
                await dev.volume(base)
            await dev.announce("cond_a", arm=False)
            if "steady" in args.cases:
                record("steady", rnd, base, await dev.announce(next(clips), arm=True))
            if "up" in args.cases or "down" in args.cases:
                await dev.volume(up)  # while idle, as when someone turns the dial
                await asyncio.sleep(2)
                if "up" in args.cases:
                    record("up", rnd, up, await dev.announce(next(clips), arm=True))
                await dev.announce("cond_b", arm=False)
                await dev.volume(base)
                await asyncio.sleep(2)
                if "down" in args.cases:
                    record("down", rnd, base, await dev.announce(next(clips), arm=True))
                await dev.announce("cond_a", arm=False)
            if "max" in args.cases:
                await dev.volume(1.0)
                await asyncio.sleep(1)
                await dev.announce("cond_b", arm=False)
                record("max", rnd, 1.0, await dev.announce(next(clips), arm=True))
                await dev.volume(base)
                await asyncio.sleep(1)
                await dev.announce("cond_a", arm=False)
    finally:
        server.shutdown()
        trials.close()
        if dev.client is not None:
            try:
                await dev.client.disconnect()
            except Exception:
                pass


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--host", required=True, help="VPE address")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--firmware", required=True, help="Label for the XMOS firmware the device runs")
    parser.add_argument("--stimuli", type=Path, default=HERE / "stimuli")
    parser.add_argument("--rounds", type=int, default=6)
    parser.add_argument("--cases", nargs="+", default=CASES, choices=CASES)
    parser.add_argument("--base-volume", type=float, default=0.5)
    parser.add_argument("--up-clicks", type=int, default=6, help="Dial clicks for the up and down cases")
    parser.add_argument("--warm-setup", action="store_true",
                        help="XMOS 1.3.106+: erase the saved filter and let it learn a new one first")
    parser.add_argument("--http-port", type=int, default=8767)
    parser.add_argument("--veto", choices=["on", "off"],
                        help="Set the device's 'Stop word veto' switch (the playback_wake_word build)")
    args = parser.parse_args()
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
