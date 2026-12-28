"""WebSocket server and demo viewer for live transcript balloons."""

from __future__ import annotations

import argparse
import asyncio
import json
import logging
import uuid
from collections.abc import Callable, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from websockets.asyncio.server import Server, ServerConnection, serve
from websockets.datastructures import Headers
from websockets.exceptions import ConnectionClosed
from websockets.http11 import Request, Response

from . import protocol
from .script import SCRIPT, Utterance, play
from .session import Session, Subscriber

_STATIC = Path(__file__).with_name("static")

logger = logging.getLogger(__name__)


@dataclass(slots=True)
class RunningServer:
    server: Server
    session: Session
    feed: asyncio.Task[None] | None
    ingest: asyncio.AbstractServer | None = None
    ingest_port: int | None = None

    @property
    def port(self) -> int:
        return self.server.sockets[0].getsockname()[1]

    async def close(self) -> None:
        if self.feed is not None:
            self.feed.cancel()
            await asyncio.gather(self.feed, return_exceptions=True)
        if self.ingest is not None:
            self.ingest.close()
            await self.ingest.wait_closed()
        self.server.close()
        await self.server.wait_closed()


def _response(status: int, reason: str, body: bytes, content_type: str) -> Response:
    headers = Headers()
    headers["Content-Type"] = content_type
    headers["Content-Length"] = str(len(body))
    headers["Cache-Control"] = "no-store"
    return Response(status, reason, headers, body)


def _make_http_handler(page: bytes) -> Callable[[ServerConnection, Request], Response | None]:
    def process_request(connection: ServerConnection, request: Request) -> Response | None:
        path = request.path.partition("?")[0]
        if path == "/ws":
            return None
        if path in ("/", "/index.html"):
            return _response(200, "OK", page, "text/html; charset=utf-8")
        return _response(404, "Not Found", b"Not found\n", "text/plain; charset=utf-8")

    return process_request


async def _pump(
    websocket: ServerConnection,
    session: Session,
    subscriber: Subscriber,
) -> None:
    """Send coalesced balloon updates until the session ends."""

    while True:
        await subscriber.event.wait()
        subscriber.event.clear()
        pending = list(subscriber.dirty)
        subscriber.dirty.clear()

        for balloon_id in pending:
            value = session.balloons.get(balloon_id)
            if value is not None:
                await websocket.send(protocol.dumps(protocol.balloon(session.id, value)))

        if subscriber.ended and not subscriber.dirty:
            assert session.ended_at is not None
            await websocket.send(
                protocol.dumps(protocol.session_end(session.id, session.ended_at))
            )
            return


async def _handle(websocket: ServerConnection, session: Session) -> None:
    subscriber, hello = session.subscribe()
    try:
        await websocket.send(protocol.dumps(hello))
        await _pump(websocket, session, subscriber)
        await websocket.wait_closed()
    except ConnectionClosed:
        pass
    finally:
        session.unsubscribe(subscriber)


async def _run_script(
    session: Session,
    script: Sequence[Utterance],
    speed: float,
) -> None:
    await play(session, script, speed=speed)
    session.end()


def _require_string(value: Any, field: str) -> str:
    if not isinstance(value, str) or not value:
        raise ValueError(f"{field} must be a non-empty string")
    return value


def _apply_ingest_balloon(session: Session, raw: Any) -> None:
    if not isinstance(raw, dict):
        raise ValueError("balloon must be an object")
    balloon_id = _require_string(raw.get("id"), "balloon.id")
    text = _require_string(raw.get("text"), "balloon.text")
    speaker_raw = raw.get("speaker")
    if not isinstance(speaker_raw, dict):
        raise ValueError("balloon.speaker must be an object")
    speaker = protocol.Speaker(
        _require_string(speaker_raw.get("id"), "balloon.speaker.id"),
        _require_string(speaker_raw.get("name"), "balloon.speaker.name"),
    )
    revision = raw.get("revision", 1)
    if isinstance(revision, bool) or not isinstance(revision, int) or revision < 1:
        raise ValueError("balloon.revision must be an integer >= 1")
    final = raw.get("final", False)
    if not isinstance(final, bool):
        raise ValueError("balloon.final must be a boolean")
    timestamp = raw.get("timestamp")
    if timestamp is not None and not isinstance(timestamp, str):
        raise ValueError("balloon.timestamp must be a string")
    session.apply_balloon(
        balloon_id,
        speaker,
        text,
        revision,
        timestamp=timestamp,
        final=final,
    )


async def _handle_ingest(
    reader: asyncio.StreamReader,
    writer: asyncio.StreamWriter,
    session: Session,
) -> None:
    peer = writer.get_extra_info("peername")
    logger.info("ingest connected: %s", peer)
    try:
        while True:
            line = await reader.readline()
            if not line:
                break
            try:
                message = json.loads(line)
            except json.JSONDecodeError as exception:
                raise ValueError(f"invalid JSON: {exception}") from exception
            if not isinstance(message, dict):
                raise ValueError("ingest message must be a JSON object")
            kind = message.get("type")
            if kind == "session_start":
                session_id = _require_string(
                    message.get("session_id"), "session_start.session_id"
                )
                started_at = message.get("started_at")
                if started_at is not None and not isinstance(started_at, str):
                    raise ValueError("session_start.started_at must be a string")
                if not session.adopt_session_id(session_id, started_at=started_at):
                    logger.warning(
                        "ingest cannot adopt session id %r; session already has state",
                        session_id,
                    )
            elif kind == "balloon":
                _apply_ingest_balloon(session, message.get("balloon"))
            elif kind == "session_end":
                ended_at = message.get("ended_at")
                if ended_at is not None and not isinstance(ended_at, str):
                    raise ValueError("session_end.ended_at must be a string")
                session.end(ended_at)
            else:
                raise ValueError(f"unknown ingest message type {kind!r}")
    except Exception as exception:  # noqa: BLE001 - the ingest peer is untrusted
        logger.warning("ingest %s closed: %s", peer, exception)
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except ConnectionError:
            pass


async def start(
    host: str = "127.0.0.1",
    port: int = 8765,
    *,
    script: Sequence[Utterance] = SCRIPT,
    speed: float = 1.0,
    session_id: str | None = None,
    ingest_port: int | None = None,
    feed: bool = True,
) -> RunningServer:
    page = (_STATIC / "index.html").read_bytes()
    session = Session(session_id or f"demo-{uuid.uuid4().hex[:8]}")

    async def handler(websocket: ServerConnection) -> None:
        await _handle(websocket, session)

    server = await serve(
        handler,
        host,
        port,
        process_request=_make_http_handler(page),
    )

    ingest = None
    actual_ingest_port = None
    if ingest_port is not None:
        ingest = await asyncio.start_server(
            lambda reader, writer: _handle_ingest(reader, writer, session),
            host,
            ingest_port,
        )
        actual_ingest_port = ingest.sockets[0].getsockname()[1]

    feed_task = (
        asyncio.create_task(_run_script(session, script, speed), name="transcript-feed")
        if feed
        else None
    )
    return RunningServer(
        server=server,
        session=session,
        feed=feed_task,
        ingest=ingest,
        ingest_port=actual_ingest_port,
    )


async def _serve(args: argparse.Namespace) -> None:
    running = await start(
        args.host,
        args.port,
        speed=args.speed,
        ingest_port=args.ingest_port,
        feed=args.feed == "script",
    )
    print(f"viewer:    http://{args.host}:{running.port}/")
    print(f"websocket: ws://{args.host}:{running.port}/ws")
    if running.ingest_port is not None:
        print(f"ingest:    tcp://{args.host}:{running.ingest_port}")
    try:
        if running.feed is not None:
            await running.feed
        await asyncio.Event().wait()
    finally:
        await running.close()


def main(argv: Sequence[str] | None = None) -> None:
    parser = argparse.ArgumentParser(description="Serve a scripted live transcript.")
    parser.add_argument("--host", default="127.0.0.1", help="interface to bind")
    parser.add_argument("--port", type=int, default=8765, help="port to bind")
    parser.add_argument(
        "--speed",
        type=float,
        default=1.0,
        help="playback speed multiplier for the scripted transcription",
    )
    parser.add_argument(
        "--feed",
        choices=("script", "none"),
        default="script",
        help="scripted demo feed or no feed",
    )
    parser.add_argument(
        "--ingest-port",
        type=int,
        default=None,
        help="TCP JSON-lines balloon ingest port (0 picks an ephemeral port)",
    )
    args = parser.parse_args(argv)
    try:
        asyncio.run(_serve(args))
    except KeyboardInterrupt:
        pass
