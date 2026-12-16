"""Receives the VPE's AEC measurement stream (ESPHome component aec_capture).

Standard library only, so it runs in the same interpreter as aioesphomeapi.

The device sends both raw I2S microphone channels (2 x int32 at 16 kHz) in UDP
datagrams; see aec_capture.h in home-assistant-voice-pe for the header. With the
XMOS measurement firmware (1.3.103) each 32-bit word holds two 16-bit signals,
which analyze.py unpacks. This module only places frames by index and writes the
packed stream as a 2-channel 32-bit WAV.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import struct
import time
import wave
from pathlib import Path

SAMPLE_RATE = 16000
HEADER = struct.Struct("<4sIIHH")
# A frame index this far behind the last one means the device restarted
RESTART_BACKSTEP = SAMPLE_RATE


class Recording:
    """One output file: frames placed by index, with events stamped by frame."""

    def __init__(self, path: Path, frame_bytes: int = 8) -> None:
        self.path = path
        self.frame_bytes = frame_bytes
        self.buf = bytearray()
        self.frames_received = 0
        self.base: int | None = None  # device frame index of recording frame 0
        self.last_index = -1  # last device frame index seen
        self.end = 0  # recording frames covered so far
        self.events: list[dict] = []
        self.restarts = 0
        self.started = time.time()

    def add(self, index: int, payload: bytes, frame_bytes: int) -> None:
        if frame_bytes != self.frame_bytes:
            raise ValueError(f"Expected {self.frame_bytes} bytes per frame, got {frame_bytes}")
        frames = len(payload) // frame_bytes
        if self.base is None:
            self.base = index
        elif index < self.last_index - RESTART_BACKSTEP:
            # Device restarted: its frame index begins again; continue after what we have
            self.base = index - self.end
            self.restarts += 1
            self.mark("stream_restart")
        self.last_index = max(self.last_index, index + frames)
        start = index - self.base
        if start < 0:
            return  # late datagram from before this recording began
        stop = start + frames
        need = stop * frame_bytes
        if len(self.buf) < need:
            self.buf.extend(b"\0" * (need - len(self.buf)))
        self.buf[start * frame_bytes : need] = payload
        self.frames_received += frames
        self.end = max(self.end, stop)

    def mark(self, name: str, **info) -> dict:
        event = {"name": name, "frame": self.end, "time": time.time() - self.started, **info}
        self.events.append(event)
        return event

    def save(self) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        with wave.open(str(self.path), "wb") as w:
            w.setnchannels(2)
            w.setsampwidth(4)
            w.setframerate(SAMPLE_RATE)
            w.writeframes(bytes(self.buf))
        lost = self.end - self.frames_received
        meta = {
            "sample_rate": SAMPLE_RATE,
            "frames": self.end,
            "frames_lost": lost,
            "restarts": self.restarts,
            "events": self.events,
        }
        self.path.with_suffix(".json").write_text(json.dumps(meta, indent=2))


class Capture(asyncio.DatagramProtocol):
    """Listens for the stream; frames go to the current Recording, if any."""

    def __init__(self) -> None:
        self.recording: Recording | None = None
        self.datagrams = 0
        self.last_datagram = 0.0
        self.last_index = -1
        self.bad = 0
        self.restarted = asyncio.Event()

    def datagram_received(self, data: bytes, addr) -> None:
        if len(data) < HEADER.size:
            self.bad += 1
            return
        magic, _seq, index, frame_bytes, frames = HEADER.unpack_from(data)
        payload = data[HEADER.size : HEADER.size + frames * frame_bytes]
        if magic != b"AECM" or len(payload) != frames * frame_bytes:
            self.bad += 1
            return
        if index < self.last_index - RESTART_BACKSTEP:
            self.restarted.set()
        self.last_index = index + frames
        self.datagrams += 1
        self.last_datagram = time.time()
        if self.recording is not None:
            self.recording.add(index, payload, frame_bytes)

    def streaming(self, within: float = 1.0) -> bool:
        return time.time() - self.last_datagram < within

    def start(self, path: Path) -> Recording:
        self.recording = Recording(path)
        return self.recording

    def stop(self) -> Recording:
        rec, self.recording = self.recording, None
        rec.save()
        return rec


async def listen(port: int = 7777) -> Capture:
    loop = asyncio.get_running_loop()
    _transport, capture = await loop.create_datagram_endpoint(Capture, local_addr=("0.0.0.0", port))
    return capture


async def _main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("out", type=Path, help="Output WAV (packed, 2 x int32)")
    parser.add_argument("--seconds", type=float, default=10.0)
    parser.add_argument("--port", type=int, default=7777)
    args = parser.parse_args()

    capture = await listen(args.port)
    rec = capture.start(args.out)
    await asyncio.sleep(args.seconds)
    capture.stop()
    print(f"{rec.end} frames ({rec.end / SAMPLE_RATE:.1f} s), {rec.end - rec.frames_received} lost, "
          f"{capture.bad} bad datagrams -> {args.out}")


if __name__ == "__main__":
    asyncio.run(_main())
