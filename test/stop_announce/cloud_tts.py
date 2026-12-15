"""Synthesises the stop test's sentences with Home Assistant Cloud TTS (Azure neural voices).

Writes one WAV per sentence into a cache directory, for make_stimuli.py --wav-cache.

It borrows the login of an existing Home Assistant config without touching it:
- It copies <config>/.cloud/production_auth.json into a temporary directory. A token
  refresh is written there, and the directory is deleted on exit.
- Only the voice API is called. The cloud connection (remote UI, Alexa, Google) is never
  started, so the account's own Home Assistant instance isn't disturbed.

Run with the Python of a Home Assistant install (it needs hass_nabucasa), e.g.
~/.pyenv/versions/homeassistant/bin/python.
"""

from __future__ import annotations

import argparse
import asyncio
import shutil
import sys
import tempfile
from pathlib import Path
from typing import Any

import aiohttp
from hass_nabucasa import Cloud
from hass_nabucasa.client import CloudClient
from hass_nabucasa.voice import AudioOutput

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
from make_stimuli import CONDITIONING, STOP_ANNOUNCEMENTS, cache_name  # noqa: E402


class Client(CloudClient):
    """The least a Cloud needs for TTS; everything else is a no-op."""

    def __init__(self, base: Path, session: aiohttp.ClientSession) -> None:
        self._base = base
        self._session = session

    @property
    def base_path(self) -> Path:
        return self._base

    @property
    def loop(self) -> asyncio.AbstractEventLoop:
        return asyncio.get_running_loop()

    @property
    def websession(self) -> aiohttp.ClientSession:
        return self._session

    @property
    def client_name(self) -> str:
        return "voice-kit-stop-test"

    @property
    def aiohttp_runner(self) -> None:
        return None

    @property
    def cloudhooks(self) -> dict:
        return {}

    @property
    def remote_autostart(self) -> bool:
        return False

    async def cloud_connected(self) -> None: ...
    async def cloud_disconnected(self) -> None: ...
    async def cloud_started(self) -> None: ...
    async def cloud_stopped(self) -> None: ...
    async def logout_cleanups(self) -> None: ...
    async def async_cloud_connect_update(self, connect: bool) -> None: ...
    async def async_cloud_connection_info(self, payload: dict[str, Any]) -> dict[str, Any]:
        return {}
    async def async_alexa_message(self, payload: dict[str, Any]) -> dict[str, Any]:
        return {}
    async def async_system_message(self, payload: dict[str, Any]) -> None: ...
    async def async_google_message(self, payload: dict[str, Any]) -> dict[str, Any]:
        return {}
    async def async_webhook_message(self, payload: dict[str, Any]) -> dict[str, Any]:
        return {}
    async def async_cloudhooks_update(self, data: dict[str, dict[str, str | bool]]) -> None: ...
    def dispatcher_message(self, identifier: str, data: Any = None) -> None: ...

    def user_message(self, identifier: str, title: str, message: str) -> None:
        print(f"cloud: {title}: {message}", file=sys.stderr)

    async def async_create_repair_issue(self, *args: Any, **kwargs: Any) -> None: ...
    async def async_delete_repair_issue(self, identifier: str) -> None: ...


async def run(args) -> None:
    import json

    texts = sorted({t for sentences in {**STOP_ANNOUNCEMENTS, **CONDITIONING}.values() for t, _ in sentences})
    args.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        (base / ".cloud").mkdir()
        shutil.copy(args.config / ".cloud" / "production_auth.json", base / ".cloud" / "production_auth.json")
        info = json.loads((base / ".cloud" / "production_auth.json").read_text())
        async with aiohttp.ClientSession() as session:
            cloud = Cloud(Client(base, session), "production")
            cloud.id_token = info["id_token"]
            cloud.access_token = info["access_token"]
            cloud.refresh_token = info["refresh_token"]
            for text in texts:
                path = args.out / cache_name(text)
                if path.exists():
                    continue
                audio = await cloud.voice.process_tts(text=text, language=args.language, voice=args.voice,
                                                      output=AudioOutput.WAV)
                path.write_bytes(audio)
                print(f"{path.name}: {text}")
    print(f"{len(texts)} sentences in {args.out}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("out", type=Path, help="Cache directory for the sentence WAVs")
    parser.add_argument("--config", type=Path, required=True, help="A Home Assistant config logged in to the cloud")
    parser.add_argument("--language", default="en-US")
    parser.add_argument("--voice", default="JennyNeural")
    args = parser.parse_args()
    asyncio.run(run(args))


if __name__ == "__main__":
    main()
