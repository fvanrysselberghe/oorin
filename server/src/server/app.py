"""WebSocket server and demo viewer for live transcript balloons."""

from __future__ import annotations

import argparse
import asyncio
import uuid
from collections.abc import Callable, Sequence
from dataclasses import dataclass
from pathlib import Path

from websockets.asyncio.server import Server, ServerConnection, serve
from websockets.datastructures import Headers
from websockets.exceptions import ConnectionClosed
from websockets.http11 import Request, Response

from . import protocol
from .script import SCRIPT, Utterance, play
from .session import Session, Subscriber

_STATIC = Path(__file__).with_name("static")


@dataclass(slots=True)
class RunningServer:
    server: Server
    session: Session
    feed: asyncio.Task[None]

    @property
    def port(self) -> int:
        return self.server.sockets[0].getsockname()[1]

    async def close(self) -> None:
        self.feed.cancel()
        await asyncio.gather(self.feed, return_exceptions=True)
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


async def start(
    host: str = "127.0.0.1",
    port: int = 8765,
    *,
    script: Sequence[Utterance] = SCRIPT,
    speed: float = 1.0,
    session_id: str | None = None,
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
    feed = asyncio.create_task(_run_script(session, script, speed), name="transcript-feed")
    return RunningServer(server=server, session=session, feed=feed)


async def _serve(args: argparse.Namespace) -> None:
    running = await start(args.host, args.port, speed=args.speed)
    print(f"viewer:    http://{args.host}:{running.port}/")
    print(f"websocket: ws://{args.host}:{running.port}/ws")
    try:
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
    args = parser.parse_args(argv)
    try:
        asyncio.run(_serve(args))
    except KeyboardInterrupt:
        pass
