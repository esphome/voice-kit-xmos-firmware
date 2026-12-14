"""Drives a VPE running the AEC measurement build and records each test case.

Needs aioesphomeapi (see README.md for the stale-extension workaround) and nothing
else outside the standard library. Each case is saved as <out>/<case>.packed.wav
plus <case>.json with events (volume changes, playback start and end) stamped by
frame. analyze.py turns them into echo-removal curves.

Volumes are the media player's own 0-1 scale; one dial click is 0.05, about 2 dB
at the DAC.

--tracking off on runs every case twice, into <out>/off and <out>/on, with the
"AEC volume tracking" switch (XMOS 1.3.104+, voice_kit audio_dac) off and then on.
compare.py puts the two side by side.

--cases warmstart (XMOS 1.3.106+) measures the AEC warm start. Each of --reps rounds
erases the saved filter and reboots ("cold_N": the first announcement from a zero
filter), plays announcements until the XMOS reports a save, then reboots again
("restored_N": the first announcement with the filter loaded from flash).
"""

from __future__ import annotations

import argparse
import asyncio
import functools
import http.server
import socket
import threading
import time
import wave
from pathlib import Path

from aioesphomeapi import (
    APIClient,
    BinarySensorState,
    MediaPlayerCommand,
    MediaPlayerEntityState,
    MediaPlayerState,
    SensorState,
)

import capture

HERE = Path(__file__).parent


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
            pass  # the device closes connections early; that's fine

    server = Server(("0.0.0.0", port), functools.partial(Handler, directory=str(directory)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def duration(path: Path) -> float:
    with wave.open(str(path)) as w:
        return w.getnframes() / w.getframerate()


class Device:
    def __init__(self, host: str, cap: capture.Capture, base_url: str, stimuli: Path) -> None:
        self.host = host
        self.cap = cap
        self.base_url = base_url
        self.stimuli = stimuli
        self.client: APIClient | None = None
        self.mp_key = 0
        self.restart_key = 0
        self.tracking_key = 0
        self.forget_key = 0
        self.saves_key = 0
        self.loaded_key = 0
        self.filter_saves = 0
        self.filter_loaded: bool | None = None
        self.state = MediaPlayerState.NONE
        self.state_changed = asyncio.Event()

    async def connect(self, timeout: float = 60.0) -> None:
        deadline = time.time() + timeout
        while True:
            try:
                self.client = APIClient(self.host, 6053, None)
                await self.client.connect(login=True)
                break
            except Exception:
                if time.time() > deadline:
                    raise
                await asyncio.sleep(2)
        entities, _ = await self.client.list_entities_services()
        for e in entities:
            if type(e).__name__ == "MediaPlayerInfo":
                self.mp_key = e.key
            elif type(e).__name__ == "ButtonInfo" and e.object_id == "restart":
                self.restart_key = e.key
            elif type(e).__name__ == "SwitchInfo" and e.object_id == "aec_volume_tracking":
                self.tracking_key = e.key
            elif type(e).__name__ == "ButtonInfo" and e.object_id == "forget_aec_filter":
                self.forget_key = e.key
            elif type(e).__name__ == "SensorInfo" and e.object_id == "aec_filter_saves":
                self.saves_key = e.key
            elif type(e).__name__ == "BinarySensorInfo" and e.object_id == "aec_filter_loaded":
                self.loaded_key = e.key
        self.filter_saves = 0
        self.filter_loaded = None
        self.client.subscribe_states(self._on_state)

    def _on_state(self, state) -> None:
        if isinstance(state, MediaPlayerEntityState) and state.key == self.mp_key:
            self.state = state.state
            self.state_changed.set()
        elif isinstance(state, SensorState) and state.key == self.saves_key and not state.missing_state:
            self.filter_saves = int(state.state)
        elif isinstance(state, BinarySensorState) and state.key == self.loaded_key and not state.missing_state:
            self.filter_loaded = bool(state.state)

    async def wait_state(self, predicate, timeout: float) -> bool:
        deadline = time.time() + timeout
        while not predicate(self.state):
            self.state_changed.clear()
            left = deadline - time.time()
            if left <= 0:
                return False
            try:
                await asyncio.wait_for(self.state_changed.wait(), left)
            except asyncio.TimeoutError:
                return False
        return True

    def mark(self, name: str, **info) -> None:
        if self.cap.recording is not None:
            self.cap.recording.mark(name, **info)
        print(f"  {name} {info if info else ''}")

    async def volume(self, value: float) -> None:
        self.client.media_player_command(self.mp_key, volume=value)
        self.mark("volume", value=value)

    async def announce(self, name: str, over_music: bool = False) -> None:
        """Plays an announcement and returns once it has finished.

        The VPE reports announcements as PLAYING, not ANNOUNCING. Over music the state
        doesn't change at all, so then the clip's length decides.
        """
        length = duration(self.stimuli / f"{name}.wav")  # the device's decoder takes the FLAC copy
        self.client.media_player_command(self.mp_key, media_url=f"{self.base_url}/{name}.flac", announcement=True)
        self.mark("announce", file=name)
        if over_music:
            await asyncio.sleep(length + 1.5)
        else:
            if not await self.wait_state(lambda s: s not in (MediaPlayerState.IDLE, MediaPlayerState.NONE), 10):
                raise RuntimeError(f"Announcement {name} did not start (see the device log)")
            self.mark("announcing")
            await self.wait_state(lambda s: s == MediaPlayerState.IDLE, length + 10)
        self.mark("announce_end")

    async def play_music(self, name: str = "music") -> None:
        self.client.media_player_command(self.mp_key, media_url=f"{self.base_url}/{name}.flac")
        self.mark("music", file=name)
        if not await self.wait_state(lambda s: s == MediaPlayerState.PLAYING, 10):
            raise RuntimeError(f"Media {name} did not start (see the device log)")
        self.mark("playing")

    async def tracking(self, on: bool) -> None:
        if not self.tracking_key:
            raise RuntimeError("The device has no 'AEC volume tracking' switch")
        self.client.switch_command(self.tracking_key, on)
        self.mark("tracking", value=on)
        await asyncio.sleep(0.5)

    async def forget_filter(self) -> None:
        if not self.forget_key:
            raise RuntimeError("The device has no 'Forget AEC filter' button")
        self.client.button_command(self.forget_key)
        self.mark("forget_filter")
        await asyncio.sleep(3)  # the XMOS erases it within its 1 s poll

    async def wait_filter_saves(self, n: int, timeout: float) -> bool:
        deadline = time.time() + timeout
        while self.filter_saves < n:
            if time.time() > deadline:
                return False
            await asyncio.sleep(0.5)
        return True

    async def wait_filter_loaded_known(self, timeout: float = 15) -> bool | None:
        """The XMOS loads at boot + 1 s; voice_kit polls every 5 s and logs changes only,
        so 'not loaded' (the initial value) can only be trusted after a poll or two."""
        deadline = time.time() + timeout
        while self.filter_loaded is not True and time.time() < deadline:
            await asyncio.sleep(0.5)
        return self.filter_loaded

    async def stop(self) -> None:
        self.client.media_player_command(self.mp_key, command=MediaPlayerCommand.STOP)
        self.mark("stop")

    async def restart(self) -> None:
        self.cap.restarted.clear()
        self.client.button_command(self.restart_key)
        self.mark("restart")
        await asyncio.sleep(3)
        try:
            await self.client.disconnect()
        except Exception:
            pass
        await asyncio.wait_for(self.cap.restarted.wait(), 90)
        await self.connect()
        # Let the XMOS and the speaker path settle before measuring
        await asyncio.sleep(5)


async def wait_stream(cap: capture.Capture, timeout: float = 30) -> None:
    deadline = time.time() + timeout
    while not cap.streaming():
        if time.time() > deadline:
            raise RuntimeError("No audio stream from the device: is aec_capture sending to this PC?")
        await asyncio.sleep(0.2)


class Session:
    def __init__(self, dev: Device, out: Path, idle: float) -> None:
        self.dev = dev
        self.out = out
        self.idle = idle

    async def record(self, name: str, body) -> None:
        print(name)
        await wait_stream(self.dev.cap)
        rec = self.dev.cap.start(self.out / f"{name}.packed.wav")
        await asyncio.sleep(self.idle)  # idle lead-in: noise floor, and the AEC input with no echo
        await body()
        await asyncio.sleep(self.idle)
        self.dev.cap.stop()
        lost = rec.end - rec.frames_received
        print(f"  saved {rec.end / capture.SAMPLE_RATE:.1f} s, {lost} frames lost")


async def run_cases(args, dev: Device, s: Session, tracking: bool | None) -> None:
    cap = dev.cap
    base = args.base_volume
    cases = set(args.cases)

    async def set_tracking():
        if tracking is not None:
            await dev.tracking(tracking)

    if "smoke" in cases:
        await set_tracking()
        await dev.volume(base)
        await s.record("smoke", lambda: dev.announce("ann_b"))

    if "cold" in cases:
        # First announcement after a reboot: the AEC starts from zero
        print("restarting the device")
        await dev.restart()
        await wait_stream(cap)
        await set_tracking()  # the switch comes back on after a restart
        await dev.volume(base)
        await asyncio.sleep(2)
        await s.record("cold", lambda: dev.announce("ann_a"))
        await s.record(f"warm_{base:.2f}", lambda: dev.announce("ann_a"))
    else:
        # Switching tracking changes what the converged filter means: re-converge first
        await set_tracking()
        await dev.volume(base)
        await dev.announce("ann_b")

    if "volume" in cases:
        for k in args.steps:
            up = round(min(1.0, base + 0.05 * k), 2)

            async def change_then_announce(v):
                await dev.volume(v)  # while idle, as when someone turns the dial
                await asyncio.sleep(2)
                await dev.announce("ann_a")

            await dev.volume(base)
            await s.record(f"base_for_{k}", lambda: dev.announce("ann_b"))
            await s.record(f"up_{k}", functools.partial(change_then_announce, up))
            await s.record(f"down_{k}", functools.partial(change_then_announce, base))

    if "max" in cases:
        await dev.volume(1.0)
        await s.record("max_first", lambda: dev.announce("ann_b"))
        await s.record("max_steady", lambda: dev.announce("ann_a"))
        await dev.volume(base)

    if "warmstart" in cases:
        async def reboot():
            await dev.restart()
            await wait_stream(cap)
            await set_tracking()
            await dev.volume(base)

        for r in range(1, args.reps + 1):
            print(f"--- warm start round {r} ---")
            await dev.forget_filter()
            await reboot()
            loaded = await dev.wait_filter_loaded_known(12)
            print(f"  filter loaded at boot: {loaded} (expected False)")
            await s.record(f"cold_{r}", lambda: dev.announce("ann_a"))

            for _ in range(4):
                if await dev.wait_filter_saves(1, 6):
                    break
                await dev.announce("ann_b")
            if not await dev.wait_filter_saves(1, 10):
                raise RuntimeError("The XMOS never saved its AEC filter")
            print(f"  filter saved ({dev.filter_saves} this boot)")

            await reboot()
            loaded = await dev.wait_filter_loaded_known(15)
            print(f"  filter loaded at boot: {loaded} (expected True)")
            await s.record(f"restored_{r}", lambda: dev.announce("ann_a"))

    if "music" in cases:
        async def music_then_announcement(name):
            await dev.play_music(name)
            await asyncio.sleep(10)  # the AEC adapts to the music
            await dev.announce("ann_a", over_music=True)  # media is ducked 20 dB meanwhile
            await asyncio.sleep(5)
            await dev.stop()

        await dev.volume(base)
        for name in args.music:
            await s.record(name, functools.partial(music_then_announcement, name))


async def run(args) -> None:
    cap = await capture.listen(args.udp_port)
    base_url = f"http://{local_ip_towards(args.host)}:{args.http_port}"
    server = serve(args.stimuli, args.http_port)
    dev = Device(args.host, cap, base_url, args.stimuli)
    await dev.connect()
    await wait_stream(cap)

    try:
        if not args.tracking:
            await run_cases(args, dev, Session(dev, args.out, args.idle), None)
        for mode in args.tracking:
            print(f"=== AEC volume tracking {mode} ===")
            out = args.out / mode
            out.mkdir(parents=True, exist_ok=True)
            await run_cases(args, dev, Session(dev, out, args.idle), mode == "on")
    finally:
        server.shutdown()
        if cap.recording is not None:
            cap.stop()
        await dev.client.disconnect()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--host", required=True, help="VPE address")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--stimuli", type=Path, default=HERE / "stimuli")
    parser.add_argument("--cases", nargs="+", default=["cold", "volume", "max", "music"],
                        choices=["smoke", "cold", "volume", "max", "music", "warmstart"])
    parser.add_argument("--reps", type=int, default=3, help="Rounds of the warmstart case")
    parser.add_argument("--base-volume", type=float, default=0.5)
    parser.add_argument("--steps", type=int, nargs="+", default=[1, 3, 6], help="Dial clicks per volume step")
    parser.add_argument("--music", nargs="+", default=["music"], help="Music stimuli for the music case")
    parser.add_argument("--tracking", nargs="*", default=[], choices=["off", "on"],
                        help="Run the cases once per AEC volume tracking setting, in this order")
    parser.add_argument("--idle", type=float, default=2.0, help="Seconds of idle before and after each case")
    parser.add_argument("--udp-port", type=int, default=7777)
    parser.add_argument("--http-port", type=int, default=8766)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
