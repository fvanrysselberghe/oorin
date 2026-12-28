# Live transcript balloons

A WebSocket protocol and demo server that push transcriptions to a viewer while
they are still being produced. The server sends a balloon as soon as its first
words are available, extends or corrects it as more context arrives, and opens a
new balloon when the speaker starts a new utterance.

A scripted feed stands in for a speech engine, so the whole thing runs without
audio or ML dependencies.

## Run

```sh
uv run server                 # http://127.0.0.1:8765/
uv run server --speed 2       # play the script twice as fast
uv run server --port 9000
uv run server --feed none --ingest-port 8766   # accept balloons from stt-engine
```

The browser page connects to `ws://<host>:<port>/ws` and renders balloons live.
Late viewers get a snapshot of everything produced so far, then continue with
live updates.

## Engine ingest

The STT engine publishes balloons over a second, loopback-only TCP listener.
It is newline-delimited JSON; every line is one object. The scripted demo feed
and the ingest can be enabled independently.

```sh
uv run server --feed none --ingest-port 8766
```

Messages:

```json
{"type":"session_start","session_id":"live-1a2b","started_at":"2026-12-25T12:00:00.000+00:00"}
{"type":"balloon","balloon":{"id":"alice-1","speaker":{"id":"mumble:42","name":"Alice"},"timestamp":"2026-12-25T12:00:01.234+00:00","revision":2,"text":"Hallo wereld.","final":false}}
{"type":"session_end","session_id":"live-1a2b","ended_at":"2026-12-25T12:05:00.000+00:00"}
```

Rules:

- `revision` is owned by the engine. The server applies a balloon only when its
  revision is greater than the stored one, so reconnects and repeated snapshots
  are safe.
- `text` is always the complete current balloon, never a delta.
- `final: true` freezes the balloon.
- `session_start` lets the engine adopt the session id while the session has no
  balloons. A later adoption is logged and ignored.
- The ingest handler maps messages onto `Session.apply_balloon`; it does not
  duplicate balloon state or viewer logic.

## Protocol: `transcript-balloons/1`

All frames are JSON text. The server only pushes; viewers do not send messages
(WebSocket ping frames handle liveness).

### `hello`

Sent once on connect, including a snapshot of every balloon so far.

```json
{
  "type": "hello",
  "protocol": "transcript-balloons/1",
  "session": {
    "id": "demo-1a2b3c4d",
    "started_at": "2026-12-14T15:00:00.000+00:00",
    "ended_at": null
  },
  "balloons": [
    {
      "id": "b1",
      "speaker": {"id": "alice", "name": "Alice"},
      "timestamp": "2026-12-14T15:00:01.234+00:00",
      "revision": 2,
      "text": "So the thing about real-time",
      "final": false
    }
  ]
}
```

### `balloon`

An upsert for one balloon: sent when the balloon first appears and again on
every change.

```json
{
  "type": "balloon",
  "session_id": "demo-1a2b3c4d",
  "balloon": {
    "id": "b1",
    "speaker": {"id": "alice", "name": "Alice"},
    "timestamp": "2026-12-14T15:00:01.234+00:00",
    "revision": 3,
    "text": "So the thing about real-time transcription is latency.",
    "final": false
  }
}
```

- `id` is stable for the balloon's whole lifetime; a new utterance gets a new
  `id`.
- `text` is always the complete current content, never a delta. It may grow or
  rewrite earlier words when the engine revises its hypothesis.
- `revision` starts at 1 and increases with every content change. A client
  applies a balloon only when `revision` is greater than the last applied one,
  so messages are idempotent and safe after reconnects.
- `final: true` means the balloon will never change again.
- `timestamp` is when the balloon's first words arrived.
- `speaker` identifies who is talking.

### `session_end`

```json
{
  "type": "session_end",
  "session": {"id": "demo-1a2b3c4d", "ended_at": "2026-12-14T15:00:20.000+00:00"}
}
```

No `balloon` messages follow it.

## Layout

| Path | Purpose |
| --- | --- |
| `src/server/protocol.py` | Wire model and message builders |
| `src/server/session.py` | Authoritative state, revisions, subscriber fan-out |
| `src/server/script.py` | Scripted engine: timed beats, including corrections |
| `src/server/app.py` | WebSocket + HTTP server, TCP JSONL ingest, and CLI |
| `src/server/static/index.html` | Browser visualization |

The fan-out coalesces updates per viewer: a slow client receives the latest
complete text for each changed balloon, not every intermediate revision. State
is bounded by the number of balloons rather than the update rate.

To replace the scripted feed with a real engine, either use the TCP ingest
(`--ingest-port`) or call `Session.apply_balloon()` when a segment starts and
whenever its hypothesis changes or becomes final. Everything downstream stays
the same.

## Test

```sh
uv run python -m unittest discover -s tests -v
```
