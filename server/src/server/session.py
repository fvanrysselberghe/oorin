"""Authoritative balloon state and fan-out to connected viewers."""

from __future__ import annotations

import asyncio
from dataclasses import dataclass, field

from . import protocol
from .protocol import Balloon, Speaker


@dataclass(slots=True, eq=False)
class Subscriber:
    """A viewer's dirty set.

    Balloon updates are coalesced: a slow viewer receives the latest complete
    text for each changed balloon instead of every intermediate revision. This
    bounds per-viewer state by the number of balloons, not by update rate.
    """

    dirty: dict[str, None] = field(default_factory=dict)
    ended: bool = False
    event: asyncio.Event = field(default_factory=asyncio.Event)

    def mark(self, balloon_id: str) -> None:
        self.dirty[balloon_id] = None
        self.event.set()


class Session:
    def __init__(self, session_id: str) -> None:
        self.id = session_id
        self.started_at = protocol.utc_now()
        self.ended_at: str | None = None
        self.balloons: dict[str, Balloon] = {}
        self._subscribers: set[Subscriber] = set()

    def open_balloon(
        self,
        balloon_id: str,
        speaker: Speaker,
        text: str,
        *,
        final: bool = False,
    ) -> Balloon:
        """Create a balloon once its first words are available."""

        if balloon_id in self.balloons:
            raise ValueError(f"balloon {balloon_id!r} already exists")
        if not text:
            raise ValueError("a balloon needs at least one word")
        value = Balloon(
            id=balloon_id,
            speaker=speaker,
            timestamp=protocol.utc_now(),
            text=text,
            final=final,
        )
        self.balloons[balloon_id] = value
        self._publish(balloon_id)
        return value

    def update_balloon(self, balloon_id: str, text: str, *, final: bool = False) -> Balloon:
        """Replace a balloon's text, extending it or correcting earlier words."""

        value = self.balloons[balloon_id]
        if value.final:
            raise ValueError(f"balloon {balloon_id!r} is already final")
        if not text:
            raise ValueError("a balloon needs at least one word")
        if text == value.text and final == value.final:
            return value
        value.text = text
        value.revision += 1
        value.final = final
        self._publish(balloon_id)
        return value

    def end(self) -> None:
        if self.ended_at is not None:
            return
        self.ended_at = protocol.utc_now()
        for subscriber in self._subscribers:
            subscriber.ended = True
            subscriber.event.set()

    def subscribe(self) -> tuple[Subscriber, dict]:
        """Register a viewer and capture the snapshot in the same event-loop tick.

        No update can interleave between snapshotting and registration because
        this method never awaits, so the viewer sees every change exactly once.
        """

        subscriber = Subscriber()
        if self.ended_at is not None:
            subscriber.ended = True
            subscriber.event.set()
        self._subscribers.add(subscriber)
        snapshot = protocol.hello(
            self.id,
            self.started_at,
            self.ended_at,
            list(self.balloons.values()),
        )
        return subscriber, snapshot

    def unsubscribe(self, subscriber: Subscriber) -> None:
        self._subscribers.discard(subscriber)

    def _publish(self, balloon_id: str) -> None:
        for subscriber in self._subscribers:
            subscriber.mark(balloon_id)
