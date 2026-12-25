"""Wire protocol for live transcription balloons.

The server pushes JSON text frames to every connected viewer. A viewer never
needs to send anything; WebSocket ping frames handle liveness.

Messages
--------
``hello`` -- sent once, immediately after connecting. Contains the protocol
version, session metadata and a snapshot of every balloon produced so far, so
a late viewer can render the transcript without replaying history::

    {"type": "hello",
     "protocol": "transcript-balloons/1",
     "session": {"id": "demo-1a2b3c4d",
                 "started_at": "2026-12-14T15:00:00.000+00:00",
                 "ended_at": null},
     "balloons": [<balloon>, ...]}

``balloon`` -- an upsert for one balloon. Sent as soon as any part of the
balloon is available and again whenever its content changes::

    {"type": "balloon",
     "session_id": "demo-1a2b3c4d",
     "balloon": <balloon>}

``session_end`` -- the transcription session is over. No further ``balloon``
messages follow::

    {"type": "session_end",
     "session": {"id": "...", "started_at": "...", "ended_at": "..."}}

A balloon is::

    {"id": "b1",                    # stable for the balloon's whole lifetime
     "speaker": {"id": "alice", "name": "Alice"},
     "timestamp": "2026-12-14T15:00:01.234+00:00",
     "revision": 3,                 # strictly increasing per balloon, starts at 1
     "text": "So the thing about real-time transcription",
     "final": false}

``text`` is always the complete current content of the balloon, not a delta.
The engine may extend it or rewrite earlier words when a better hypothesis
arrives. Clients hold the balloon's latest applied ``revision`` and ignore any
message whose revision isn't greater, making updates idempotent and safe to
apply after a reconnect. ``final: true`` means the balloon will never change
again.
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from datetime import UTC, datetime
from typing import Any

PROTOCOL = "transcript-balloons/1"


def utc_now() -> str:
    """Current UTC time as an ISO 8601 string with millisecond precision."""

    return datetime.now(UTC).isoformat(timespec="milliseconds")


@dataclass(frozen=True, slots=True)
class Speaker:
    id: str
    name: str

    def to_json(self) -> dict[str, str]:
        return {"id": self.id, "name": self.name}


@dataclass(slots=True)
class Balloon:
    id: str
    speaker: Speaker
    timestamp: str
    text: str
    revision: int = 1
    final: bool = False

    def to_json(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "speaker": self.speaker.to_json(),
            "timestamp": self.timestamp,
            "revision": self.revision,
            "text": self.text,
            "final": self.final,
        }


def hello(
    session_id: str,
    started_at: str,
    ended_at: str | None,
    balloons: list[Balloon],
) -> dict[str, Any]:
    return {
        "type": "hello",
        "protocol": PROTOCOL,
        "session": {
            "id": session_id,
            "started_at": started_at,
            "ended_at": ended_at,
        },
        "balloons": [balloon.to_json() for balloon in balloons],
    }


def balloon(session_id: str, value: Balloon) -> dict[str, Any]:
    return {"type": "balloon", "session_id": session_id, "balloon": value.to_json()}


def session_end(session_id: str, ended_at: str) -> dict[str, Any]:
    return {"type": "session_end", "session": {"id": session_id, "ended_at": ended_at}}


def dumps(message: dict[str, Any]) -> str:
    return json.dumps(message, ensure_ascii=False, separators=(",", ":"))
