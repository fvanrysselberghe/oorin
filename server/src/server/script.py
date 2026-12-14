"""Scripted stand-in for a speech engine.

Every ``Beat`` carries the *complete* balloon text at that moment. Rewriting
earlier words is therefore just another beat, which exercises the protocol's
correction path the same way a real engine would.
"""

from __future__ import annotations

import asyncio
from collections.abc import Sequence
from dataclasses import dataclass

from .protocol import Speaker
from .session import Session

ALICE = Speaker("alice", "Alice")
BOB = Speaker("bob", "Bob")


@dataclass(frozen=True, slots=True)
class Beat:
    delay: float
    text: str


@dataclass(frozen=True, slots=True)
class Utterance:
    speaker: Speaker
    beats: tuple[Beat, ...]


SCRIPT: tuple[Utterance, ...] = (
    Utterance(
        ALICE,
        (
            Beat(0.8, "So the thing about"),
            Beat(0.7, "So the thing about real-time"),
            Beat(0.9, "So the thing about real time transcription"),
            Beat(0.5, "So the thing about real-time transcription is latency."),
        ),
    ),
    Utterance(
        BOB,
        (
            Beat(1.0, "Right. If the balloon"),
            Beat(0.8, "Right. If the balloons lag behind the speaker,"),
            Beat(0.7, "Right. If the balloons lag behind the speaker, the conversation feels broken."),
        ),
    ),
    Utterance(
        ALICE,
        (
            Beat(1.0, "Exactly. That's why we stream partial results"),
            Beat(0.8, "Exactly. That's why we stream partial results instead of waiting for the whole sentence."),
        ),
    ),
    Utterance(
        BOB,
        (
            Beat(1.2, "And when a later hypothesis rewrites"),
            Beat(1.0, "And when a later hypothesis rewrites earlier words, the client just replaces the balloon."),
        ),
    ),
    Utterance(
        ALICE,
        (
            Beat(0.9, "Same balloon ID, higher revision."),
        ),
    ),
)


async def play(
    session: Session,
    script: Sequence[Utterance] = SCRIPT,
    *,
    speed: float = 1.0,
) -> None:
    """Feed the script into ``session``, one beat at a time."""

    if speed <= 0:
        raise ValueError("speed must be positive")

    for number, utterance in enumerate(script, start=1):
        balloon_id = f"b{number}"
        last = len(utterance.beats) - 1
        for index, beat in enumerate(utterance.beats):
            await asyncio.sleep(beat.delay / speed)
            if index == 0:
                session.open_balloon(
                    balloon_id,
                    utterance.speaker,
                    beat.text,
                    final=index == last,
                )
            else:
                session.update_balloon(balloon_id, beat.text, final=index == last)
