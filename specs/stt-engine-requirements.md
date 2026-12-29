# STT engine requirements

Status: **baseline for the first implementation**.  
Scope: the `stt-engine` service, the mumble-plugin transport it consumes, and the
balloon ingest interface it uses towards the conversation server.

The word **must** marks a requirement that the first release is expected to
satisfy. **Should** marks a quality target that may be tuned after measurements.

## 1. Purpose

The engine turns the live, per-speaker audio streams produced by the Mumble
plugin into transcript balloons. A balloon is a short, displayable fragment of
one speaker's speech. It is published as soon as it has content and is revised
while the speaker continues. The conversation server only stores and fans out
balloons; it does not run speech recognition.

The engine runs on the same machine as the Mumble client that hosts the plugin
and the conversation server. It is not exposed to the network in the first
release.

## 2. Definitions

| Term | Meaning |
| --- | --- |
| **Stream** | One continuous audio timeline for one speaker. A stream starts when the plugin activates that speaker and ends when it deactivates or disconnects. |
| **Fragment / chunk** | A block of interleaved PCM samples belonging to exactly one stream. |
| **Word** | One ASR output token with a start and end timestamp. |
| **Committed word** | A word the ASR will no longer revise. |
| **Provisional text** | A revisable, not-yet-committed transcript suffix. |
| **Balloon** | A displayable group of at most three sentences, belonging to one speaker. |
| **Group** | Synonym for balloon in the ordering rule. |
| **Conversation session** | The lifetime of one engine process; all balloons belong to one conversation session. |

## 3. Actors and boundaries

```mermaid
flowchart LR
    Mic[Per-speaker microphones] --> Mumble[Mumble client + Oorin plugin]
    Mumble -->|local framed audio| Engine[stt-engine]
    Engine -->|local JSON-lines balloons| Server[conversation-server]
    Server -->|WebSocket transcript-balloons/1| Viewer[Viewer]
```

- **Mumble plugin**: already captures per-user audio from Mumble. It owns the
  speaker identity (`mumble_userid_t`) and the audio format. It must deliver
  time-continuous fragments to the engine.
- **stt-engine**: owns pre-processing, ASR, balloonization, ordering and
  progressive publication.
- **conversation-server**: owns balloon state, revisions, fan-out and viewer
  transport. Its existing balloon concepts and viewer protocol remain valid.

## 4. Functional requirements

### R1 — Inbound audio API

The engine **must** accept a local, framed, bidirectional IPC stream from the
Mumble plugin. The API must carry:

1. A protocol handshake with a version.
2. A stream start message containing:
   - a stream identifier unique within the connection,
   - a stable speaker identifier,
   - a display name (may be empty),
   - sample rate, channel count and sample format,
   - the wall-clock time of the first sample.
3. Audio fragments containing:
   - the stream identifier,
   - the first sample index relative to stream start,
   - the number of frames,
   - interleaved samples,
   - no per-fragment copy on the audio thread of the plugin.
4. A stream end message.
5. Explicit error reporting for malformed or out-of-sequence input.

The transport **must** be usable on Windows and Linux. Loopback TCP with a
length-prefixed binary framing is the first implementation.

The engine **must** tolerate a plugin that reconnects. A disconnect ends all
streams owned by that connection and finalizes their open balloons.

### R2 — Time continuity

A stream is a continuous timeline. If a fragment is missing, the engine **must**
insert silence to preserve the relationship between sample index and wall-clock
time, up to a configurable maximum (default 10 s). A gap larger than that is a
stream error; the engine finalizes the stream and reports it.

The plugin **must** fill transport-level silence gaps before sending, so that
normal speech pauses are represented as samples, not as missing fragments.
The engine must not rely on arrival time for word timestamps.

### R3 — ASR backend

The engine **must** use audio.cpp in-process through its C++ runtime interface
(`engine_runtime`, `ILoadedVoiceModel`,
`IStreamingVoiceTaskSession`) with the `cohere_asr2` family.

- The model package is Cohere Transcribe 2.0 Nano.
- Speech recognition runs in streaming mode.
- Word timestamps are requested.
- Provisional snapshots are requested at a configurable interval.
- The recognition language is a configuration parameter. Default: `nl`.
- The backend (`cpu`, `cuda`, …), device and thread count are configuration
  parameters.
- The model path is a configuration parameter. The engine must fail fast with a
  clear error when the model cannot be loaded.
- The audio chunk window duration is a configuration parameter. It controls the
  latency/accuracy trade-off of committed text.
- The engine must support a scripted mock ASR backend for tests and for
  development without the model.

audio.cpp's `cohere_asr2` implementation supports `mode=streaming`, word
timestamps, and `streaming_partial_interval_sec`. This requirement is therefore
satisfiable without an offline-only workaround.

### R4 — Word model

The engine **must** associate every accepted ASR word with:

- text,
- absolute start and end wall-clock time,
- confidence (when provided),
- the speaker of its stream.

Absolute time is computed as `stream_start_time + sample_index / sample_rate`.
The engine must handle input sample rates other than 16 kHz; audio.cpp performs
the model-side resampling and reports timestamps on the input sample clock.

### R5 — Balloon formation

Balloons are formed independently per stream (and therefore per speaker).

1. **Start.** A balloon starts at the first committed word of the stream, or at
   the first committed word after the previous balloon was closed.
2. **Silence gap.** A gap of **more than 3 seconds** between the end of the
   previous word and the start of the next word closes the current balloon
   before that next word. A gap of exactly 3 seconds does not close it. The gap
   is measured on the same stream; speech by other speakers does not count as a
   gap and does not close the balloon.
3. **Sentence cap.** A balloon contains at most **3 sentences**. A sentence ends
   at a committed word whose trailing punctuation is one of `.`, `!`, `?`, `…`,
   `。`, `！`, `？`. When the third sentence-ending word is committed, the
   balloon closes after that word. The next word starts a new balloon even when
   the silence gap is small.
4. **Stream end.** The last balloon of a stream is finalized when the stream
   ends.
5. **Provisional text.** Provisional text may extend the text of the currently
   open balloon. It must not create a new balloon or move a balloon boundary.
   Provisional text is discarded when the stream is finalized.
6. **At most one open balloon per stream.** A speaker's next word starts a new
   balloon only after the previous one was closed by rules 2, 3 or 4.

The rules are intentionally simple and will be refined after experiments. They
must live in one component with unit tests, not be spread across the ASR
adapter.

### R6 — Balloon content and identity

A balloon **must** have:

- a stable identifier for its whole lifetime,
- the speaker id and display name,
- the wall-clock timestamp of its first word,
- the complete current text (not a delta),
- a strictly increasing revision, starting at 1,
- a `final` flag.

The engine **must** publish the balloon when its first committed word is
available, and republish it whenever its text or final flag changes. A final
balloon must never be updated afterwards.

The text is the visible concatenation of the balloon's committed words plus any
provisional suffix. Whitespace is normalized to single spaces between words;
languages written without spaces between words (`ja`, `zh`) may be joined
without a space. This is a display policy, not a model decision.

### R7 — Balloon ordering

The engine **must** emit balloon openings in the order defined by:

1. ascending timestamp of the balloon's first word;
2. on an exact tie, ascending silence gap between the end of the same speaker's
   previous balloon and the start of this balloon (shortest gap wins);
3. on a further tie, the stable balloon id.

A speaker's first balloon has no previous group; its tie-break gap is treated as
positive infinity.

The engine should resolve ties that occur within a short output-ordering window
(default 100 ms). Exact ties separated by more than that window are
best-effort; the first release does not change the viewer protocol to carry an
explicit order key.

### R8 — Progressive publication and revisions

The engine **must** support incomplete balloons and later updates. It **must**
send the complete current text, the current revision and the final flag on every
change. The conversation server applies the same upsert semantics as its
existing `balloon` message.

The engine **must** make publication idempotent across reconnects: re-sending a
balloon with the same or an older revision must not change the server state.

### R9 — Conversation-server interface

The engine **must** send balloons to the conversation server over a local
interface added for this purpose. The first implementation is a newline-delimited
JSON TCP ingest port, bound to loopback.

Messages:

- `session_start`: session id and start time.
- `balloon`: the full balloon object with id, speaker, timestamp, revision,
  text and final flag.
- `session_end`: session id and end time.

The conversation server's existing session logic, balloon state, revisions and
viewer protocol (`transcript-balloons/1`) remain the source of truth. The ingest
handler maps messages onto `Session` operations; it does not duplicate balloon
logic.

The engine **must** reconnect after a server restart and republish the current
state of all live balloons. A conversation-server outage must not stop
transcription.

### R10 — Conversation session lifecycle

One engine process is one conversation session.

- `session_start` is sent before the first balloon.
- On graceful shutdown, all open balloons are finalized and `session_end` is
  sent.
- On an ungraceful plugin disconnect, the affected streams are finalized; the
  conversation session remains open for reconnection.
- The session id is configurable; otherwise it is generated once at startup.

### R11 — Test layer (mock input and output)

A replay harness **must** allow a test to be defined as a collection of audio
files captured during a conversation.

- The harness reads each file, associates it with a speaker and a start offset,
  and streams it into the engine on the same timeline.
- The harness **must** support the real audio.cpp ASR backend when a model path
  is supplied.
- The harness **must** support a deterministic scripted ASR backend so the
  engine and balloon rules can be tested without a model.
- The mock output **must** write the complete engine output to a file as JSON
  lines (session start, balloon upserts, session end).
- The output **must** be deterministic for the scripted backend.

### R12 — Configuration

At minimum the following are configurable, by CLI flag and/or JSON config file:

| Setting | Default |
| --- | --- |
| recognition language | `nl` |
| listen host / port | `127.0.0.1:8767` |
| conversation server host / port | `127.0.0.1:8766` |
| conversation output enabled | on |
| JSON-lines output path | empty (disabled) |
| ASR backend | `auto` (real if model path given, else scripted) |
| model path | empty |
| model spec override | empty |
| compute backend / device / threads | `cpu` / 0 / 4 |
| committed audio window | 2.0 s |
| provisional snapshot interval | 0.5 s |
| max sentences per balloon | 3 |
| silence gap | 3000 ms |
| ordering hold | 100 ms |
| log level | `info` |

Invalid values must fail at startup with a message naming the setting.

### R13 — Privacy and local operation

- Audio is processed in memory. It must not be persisted by the engine.
- The test harness may read audio files explicitly supplied by the operator.
- Transcript output goes only to the configured local sinks.
- No listening socket binds to a non-loopback address unless explicitly
  configured. The first release warns when a non-loopback bind is requested.

## 5. Non-functional requirements

### N1 — Latency

- Provisional text should reach the conversation server within 1.5 s of the
  corresponding speech, excluding ASR compute.
- Committed text and balloon boundaries should reach it within the committed
  window plus ASR compute.
- The engine must not add a batching delay larger than the ordering hold plus
  one ASR event.

### N2 — Robustness

- A malformed frame, unknown stream, out-of-order fragment or ASR failure must
  be isolated to the affected connection or stream.
- The engine must never crash on plugin input.
- Bounded queues must apply backpressure or fail the stream explicitly; silent
  audio loss that corrupts timestamps is forbidden.

### N3 — Concurrency

- ASR for different speakers may run concurrently.
- A single stream's audio is processed in order.
- Sink calls must be serialized so revisions cannot be reordered.

### N4 — Build and portability

- C++20, CMake, GoogleTest.
- Windows and Linux.
- The real ASR backend is optional at build time; the engine and tests must
  build without audio.cpp for development and CI.
- The Mumble plugin must continue to build without the engine.

### N5 — Test coverage

- Unit tests for framing, WAV reading, balloon rules, ordering, configuration
  and JSON output.
- Integration tests for the TCP ingest, engine pipeline and conversation-server
  ingest.
- End-to-end replay test with generated audio and scripted ASR.
- Real-model replay is documented and run when a model is available.

## 6. Out of scope for the first release

- Speaker diarization (Mumble already provides per-user audio).
- Noise cancellation, beam-forming or audio enhancement.
- Persistence or replay of past conversations.
- Authentication/authorization of the local IPC. The engine binds to loopback.
- Multiple concurrent conversation sessions in one engine process.
- Dynamic model switching while a session is live.
- A WebSocket ingest client; the first ingest is JSON-lines over TCP.
- Protocol fields for explicit balloon ordering. Ordering is best-effort
  within the engine's output window.

## 7. Acceptance criteria

The first release is accepted when:

1. `cmake --build` builds the engine and tests without audio.cpp.
2. `ctest` passes all C++ tests.
3. `uv run python -m unittest discover -s tests` passes in
   `conversation-server`, including the new ingest tests.
4. `oorin-stt-replay` with a two-speaker manifest and a scripted ASR produces a
   deterministic JSON-lines file that satisfies R5–R9.
5. The Mumble plugin connects to a running engine, sends per-user audio and a
   speaker id, and the engine logs the stream lifecycle.
6. With `OOORIN_WITH_AUDIO_CPP=ON` and a Cohere Nano GGUF, the engine starts,
   loads the model, and transcribes live audio in streaming mode. (This is the
   acceptance item that requires the model package.)
