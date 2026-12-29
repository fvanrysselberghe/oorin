# STT engine design

Status: **first implementation**.  
Companion to [`stt-engine-requirements.md`](stt-engine-requirements.md).

## 1. Decisions

| Topic | Decision |
| --- | --- |
| Model | Cohere Transcribe 2.0 Nano through audio.cpp family `cohere_asr2` |
| audio.cpp interface | Direct C++ runtime (`engine_runtime`), not the C ABI |
| ASR mode | streaming, word timestamps, provisional snapshots |
| Plugin → engine IPC | loopback TCP, length-prefixed binary frames |
| Engine → conversation server | loopback TCP, newline-delimited JSON |
| Speaker changes | do not close a balloon |
| Balloon cap | 3 sentences; >3 s same-speaker silence |
| Ordering | engine-side ordering window; no viewer protocol field |
| Test layer | WAV replay + scripted ASR or real ASR + JSONL sink |

The C++ runtime is chosen over the C ABI because the C ABI maps
`StreamEvent::partial_text` onto `text_output` and drops
`partial_text_snapshot`. The provisional snapshot is the mechanism that gives
sub-second visible text while committed windows keep word timestamps. The
engine therefore includes audio.cpp headers and links `engine_runtime`.

## 2. Components

```mermaid
flowchart LR
    P[mumble-plugin<br/>audio ring + sender] -->|TCP frames<br/>ORST/1| I[IngestServer]
    I --> E[Engine]
    E --> S1[StreamProcessor<br/>speaker A]
    E --> S2[StreamProcessor<br/>speaker B]
    S1 --> A1[audio.cpp<br/>streaming session]
    S2 --> A2[audio.cpp<br/>streaming session]
    A1 --> B1[Balloonizer A]
    A2 --> B2[Balloonizer B]
    B1 --> O[OrderedOutput]
    B2 --> O
    O --> J[JsonlSink]
    O --> C[ConversationSink]
    C -->|TCP JSONL| V[conversation-server]
```

### 2.1 Components and responsibilities

| Component | Responsibility | Does not |
| --- | --- | --- |
| `protocol` | frame encoding/decoding, message parsing | know about ASR |
| `IngestServer` | accept connections, read frames, dispatch stream lifecycle | run ASR |
| `StreamProcessor` | ordered per-stream audio queue and ASR lifecycle | decide balloon boundaries |
| `AudioCppTranscriber` | load the model, create streaming sessions, map `StreamEvent` to `AsrUpdate` | sentence rules |
| `ScriptedTranscriber` | deterministic words for tests | touch the model |
| `Balloonizer` | word timeline → balloons, revisions, final flags, provisional suffix | transport |
| `OrderedOutput` | serialize sink calls, order balloon openings | mutate balloons |
| `JsonlSink` | write the complete event stream to a file | connect to a server |
| `ConversationSink` | reliable JSONL publication with reconnect | own balloon state |
| `Engine` | wire everything, manage the session | parse frames |

## 3. Inbound protocol (`ORST/1`)

Transport: TCP, loopback only, one connection per Mumble plugin instance.

Every frame:

```text
offset size field
0      4    magic "ORST"
4      2    version uint16 LE = 1
6      1    type uint8
7      1    flags uint8 (reserved, 0)
8      4    payload length uint32 LE
12     N    payload
```

Maximum payload: 4 MiB. A frame that exceeds it closes the connection with an
error. The reader is incremental: a partial header or payload is buffered.

### 3.1 Message types

| Type | Direction | Payload |
| --- | --- | --- |
| 1 `hello` | plugin → engine | UTF-8 JSON |
| 2 `stream_start` | plugin → engine | UTF-8 JSON |
| 3 `audio` | plugin → engine | binary |
| 4 `stream_end` | plugin → engine | UTF-8 JSON |
| 5 `bye` | both | UTF-8 JSON |
| 6 `ack` | engine → plugin | UTF-8 JSON |
| 7 `error` | engine → plugin | UTF-8 JSON |

`hello`:

```json
{"type":"hello","protocol":"orst/1","client":"mumble-plugin","client_version":"0.1.0"}
```

`stream_start`:

```json
{
  "type": "stream_start",
  "stream_id": 1,
  "speaker": {"id": "mumble:42", "name": "Alice"},
  "format": {"sample_rate": 48000, "channels": 1, "sample_format": "f32"},
  "start_time_ms": 1766050000123
}
```

`start_time_ms` is Unix epoch milliseconds of the first sample. `sample_format`
is `f32` in the first release; `s16` is reserved.

`audio` payload:

```text
uint32  stream_id
uint64  first_frame      // frames since stream start
uint32  frame_count      // per channel
float32 samples[frame_count * channels]   // interleaved
```

All integers little-endian. The engine validates:

- `stream_id` exists and is open;
- `frame_count > 0` and `frame_count * channels * 4` matches the payload size;
- `first_frame` is the next expected frame; a forward gap is filled with
  silence up to 10 s, a backward or too-large gap fails the stream.

`stream_end` / `bye`:

```json
{"type":"stream_end","stream_id":1,"end_time_ms":1766050012345}
{"type":"bye"}
```

The engine replies with `ack` after `hello` and after `stream_end`, and with
`error` on a recoverable protocol error. Errors are informational; the engine
also logs them.

### 3.2 Plugin-side continuity

Mumble calls `mumble_onAudioSourceFetched` only when it fetches an audio packet.
Silence between packets leaves holes in the sample count.

The plugin sender keeps, per user:

- `last_arrival` (steady clock);
- `next_frame` (frames already sent).

On a packet it computes the wall-clock gap since the previous packet. If the gap
is more than one packet duration plus a 100 ms tolerance, it sends silence
frames for `gap - packet_duration`. The new packet follows. This makes speech
pauses visible to the ASR and keeps sample time aligned with wall clock. The
plugin caps inserted silence at 30 s; the engine has its own 10 s limit.

The plugin does not hold the audio thread: the callback copies samples into a
fixed-size single-producer/single-consumer ring. A sender thread owns the socket
and the gap filling.

## 4. ASR adapter

### 4.1 Model lifetime

`AudioCppTranscriber` owns:

- `engine::runtime::ModelRegistry` (or just the loaded model);
- `std::unique_ptr<engine::runtime::ILoadedVoiceModel>`;
- `engine::runtime::SessionOptions` for every stream;
- a mutex around `create_task_session`.

The model is loaded once at startup from `ModelLoadRequest`:

```cpp
request.model_path = config.model_path;
request.family_hint = "cohere_asr2";
request.model_spec_override = config.model_spec_override; // optional
auto model = engine::runtime::make_default_registry().load(request);
```

The audio.cpp build is configured with `AUDIOCPP_MODEL_SET=custom` and
`AUDIOCPP_MODELS=cohere_asr2`, so only this family and the framework core are
compiled. `AUDIOCPP_DEPLOYMENT_BUILD=ON` embeds the model specs, so the engine
does not depend on a `model_specs/` directory at runtime.

### 4.2 Per-stream session

```cpp
auto session = model->create_task_session(
    {engine::runtime::VoiceTaskKind::Asr,
     engine::runtime::RunMode::Streaming},
    session_options);
```

The session is an `IVoiceTaskSession`. The adapter dynamic-casts to
`IStreamingVoiceTaskSession` and configures a synchronous sink:

```cpp
streaming->set_stream_event_sink([this](const StreamEvent & event) {
    map_event(event);
});
```

Request options:

| Option | Value |
| --- | --- |
| `language` | configured language, default `nl` |
| `audio_chunk_mode` | `fixed` |
| `audio_chunk_duration_sec` | configured window, default 2.0 |
| `streaming_partial_interval_sec` | configured, default 0.5 |
| `return_timestamps` | `true` |
| `transcript_mode` | `verbatim` |

`fixed` avoids loading the optional Silero VAD. `quiet_energy` can be selected
later; it trades latency for a better cut point.

### 4.3 Event mapping

The adapter keeps the full committed state:

```cpp
std::string committed_text;
std::vector<engine::runtime::WordTimestamp> committed_words;
```

For each `StreamEvent`:

1. Apply `word_timestamps` according to `word_timestamps_update`:
   - `Replace` / `ReplaceFinal`: replace `committed_words`;
   - `Append`: append.
2. If `partial_text` is present, append it to `committed_text`. (It is the
   incremental committed transcript.)
3. If `partial_text_snapshot` is present, store it as the current provisional
   full transcript.
4. Convert every committed word's sample span to absolute time:
   `start_time_ms + span.start_sample * 1000 / sample_rate`.
5. Emit one `AsrUpdate` with the full committed word list, committed text,
   provisional text and `is_final`.
6. On `finish_stream()`, emit the final result's remaining words and set
   `final=true`.

`StreamEvent::is_final` is not treated as stream end by itself; the engine owns
stream lifecycle and calls `finish_stream()` on `stream_end`.

The adapter validates that `audio.cpp` keeps the sample rate and channel count
constant within a stream. A change is a stream error.

### 4.4 Failure handling

- Model load failure: startup error, exit code 2.
- `start_stream` failure: stream error; no bubbles; plugin gets an `error`
  frame.
- `process_audio_chunk` exception: log, close the stream, finalize balloons.
- Session destruction: call `reset()` when available, then free.

## 5. Balloonizer

### 5.1 State

```cpp
struct BalloonizerState {
  Speaker speaker;
  std::string id_prefix;          // unique per stream, e.g. "alice-1"
  std::vector<Word> words;        // all committed words of the stream
  std::string committed_text;     // full committed transcript
  std::optional<std::string> provisional_text;
  std::map<std::string, Emitted> emitted; // id -> last text/revision/final
};
```

The balloonizer is single-threaded: it runs on the stream's worker thread.

### 5.2 Recompute

Every `AsrUpdate` replaces the full committed word list. The balloonizer
recomputes the complete balloon list from that list. This is O(words) per ASR
event, which is negligible for a conversation and avoids delta bugs.

```text
start = 0
sentences = 0
for i in 0..words.size()-1:
    if i > start and gap(words[i-1].end, words[i].start) > 3s:
        close(start, i-1, final=true)
        start = i
        sentences = 0
    sentences += trailing_sentence_marks(words[i].text)
    if sentences >= 3:
        close(start, i, final=true)
        start = i + 1
        sentences = 0
if start < words.size():
    close(start, words.size()-1, final=stream_final)
```

`close(first, last, final)` builds a balloon:

- `id = id_prefix + "-" + (first_word_index + 1)`. Because committed words are
  append-only, existing boundaries do not move and ids stay stable. The first
  word index is also deterministic for the scripted backend and replay.
- `first_word = words[first].start`;
- `last_word_end = words[last].end`;
- `silence_before_ms`:
  - first balloon of the stream: infinity (not serialized);
  - otherwise `first_word - previous_balloon.last_word_end`;
- `text = join(words[first..last])` with language-aware spacing;
- `final` as computed.

### 5.3 Provisional suffix

The provisional snapshot is a full transcript of the stream so far, produced by
audio.cpp on the buffered audio. It has no word timestamps.

The balloonizer applies it only to the **last open balloon**:

1. Normalize the committed text and the snapshot (trim, collapse whitespace).
2. If the normalized snapshot starts with the normalized committed text, the
   suffix is the remainder.
3. Append the suffix to the last balloon's committed text, separated by one
   space.
4. If the prefix does not match, ignore the snapshot. A mismatching snapshot is
   a correction that cannot be mapped to a balloon boundary; the committed
   path remains authoritative.

Provisional text never starts or closes a balloon. A balloon closed by the
sentence cap or a confirmed silence gap is final and receives no suffix.

### 5.4 Sentence detection

A word contributes one sentence end when its text ends with a run of terminal
marks (`.`, `!`, `?`, `…`, `。`, `！`, `？`). Internal marks do not count. A word
that is exactly a mark counts. This is deliberately simple; it is the first cut
of the rule and is unit-tested so it can be refined.

### 5.5 Revisions and emission

For each recomputed balloon, compare with the last emitted state:

- not emitted before → revision 1, emit open;
- text or final changed → revision + 1, emit update;
- unchanged → nothing.

A balloon that was emitted final is never emitted again. The engine treats an
update to a final balloon as a bug and logs it.

## 6. Ordering

The `OrderedOutput` sits between balloonizers and sinks.

- `on_balloon(balloon)` receives full state from any stream.
- A balloon id seen for the first time is a **pending open**. Its latest state
  is stored, not sent.
- Updates to an already-open balloon are sent immediately.
- A background flusher sends every pending opening every `order_hold_ms`
  (default 100 ms), sorted by:
  1. `first_word` ascending;
  2. `silence_before_ms` ascending (infinity last);
  3. id ascending.
- After the openings, the flusher sends the coalesced latest state of each
  pending balloon. This keeps revision 1 on the wire while still allowing an
  update that arrived during the hold to be published in the same tick.
- `flush()` is exposed for tests and for `session_end`.
- In inline execution (tests/replay), the caller drives `flush()`; the replay
  harness groups openings in 500 ms windows (`--flush-ms`) so ties are
  deterministic.

The ordering window is a latency/ordering trade-off. It only delays a balloon's
first appearance, never its later updates. Exact ties outside the window remain
arrival-ordered; this is the documented first-release limitation.

## 7. Conversation-server ingest

### 7.1 Transport

A new loopback TCP listener in `conversation-server`, separate from the viewer
WebSocket port. Each line is one JSON object, UTF-8, newline-terminated. The
server replies nothing; errors are logged and the connection may be closed.

Disabled unless `--ingest-port` is given. The production port is `8766`; `0`
picks an ephemeral port for tests.

### 7.2 Messages

`session_start`:

```json
{"type":"session_start","session_id":"live-1a2b","started_at":"2026-12-25T12:00:00.000+00:00"}
```

`balloon`:

```json
{"type":"balloon","balloon":{
  "id":"alice-1",
  "speaker":{"id":"mumble:42","name":"Alice"},
  "timestamp":"2026-12-25T12:00:01.234+00:00",
  "revision":2,
  "text":"Hallo allemaal",
  "final":false
}}
```

`session_end`:

```json
{"type":"session_end","session_id":"live-1a2b","ended_at":"2026-12-25T12:05:00.000+00:00"}
```

### 7.3 Server-side mapping

`Session` gains one idempotent operation:

```python
session.apply_balloon(balloon_id, speaker, text, revision, *, timestamp=None, final=False)
```

- Unknown id: create the balloon with the supplied revision (minimum 1) and
  timestamp.
- Known id: apply only when `revision > current.revision`; set text, final,
  speaker and timestamp. Older or equal revisions are ignored.
- Empty text is rejected.

The existing `open_balloon`/`update_balloon` methods remain for the scripted
feed and their tests. The ingest handler is a thin adapter around
`apply_balloon`; it does not duplicate state.

On `session_start`, if the current session has no balloons and has not ended,
the server adopts the supplied session id. This lets the engine name the
session. A mismatch after balloons exist is logged and ignored.

## 8. Engine orchestration

### 8.1 Execution modes

| Mode | Used by | Behavior |
| --- | --- | --- |
| `inline` | tests, replay | `push_audio` calls the ASR session on the caller thread; deterministic |
| `threaded` | live engine | one worker thread per stream with a bounded queue |

Both modes use the same `StreamProcessor` logic. The mode only changes who
drains the queue.

### 8.2 Stream lifecycle

```mermaid
stateDiagram-v2
    [*] --> Open: stream_start
    Open --> Running: first audio
    Running --> Running: audio
    Running --> Finishing: stream_end / disconnect
    Finishing --> Closed: ASR finish + balloons final
    Open --> Closed: stream_end without audio
    Closed --> [*]
```

- `stream_start` validates format and creates a `StreamProcessor`.
- Audio frames are queued in order.
- `stream_end` enqueues a finish marker. The worker drains all audio, calls
  `finish_stream()`, emits the final `AsrUpdate`, and closes the processor.
- Connection close finishes every stream owned by that connection.
- Duplicate `stream_start` for an open stream is an error.

### 8.3 Backpressure

The queue holds at most 30 seconds of audio (by frames). If it is full:

- the engine logs an error and closes the stream;
- it does not drop individual chunks, because dropping corrupts the timeline.

The TCP receive buffer provides natural backpressure to the plugin. The plugin's
ring buffer drops newest chunks when full and counts the drops; it logs a
warning. This is a visible degradation, not a silent timestamp corruption.

### 8.4 Sink serialization

All sink calls go through `OrderedOutput`'s mutex. Revisions are assigned by the
balloonizer before the call; the ordered output never reorders updates to the
same balloon. This keeps revisions monotonic on the wire.

### 8.5 Shutdown

1. Stop accepting connections.
2. Finish all open streams.
3. Flush pending opens.
4. Finalize every open balloon (`final=true`).
5. Send `session_end`.
6. Join threads.

A forced shutdown waits at most 5 s for ASR workers; streams that do not finish
are logged and their balloons finalized without waiting for more words.

## 9. Conversation sink reliability

`ConversationSink` keeps:

- the session id/start time;
- the latest full JSON for every balloon, in first-open order;
- a bounded outbound queue.

A sender thread owns the TCP connection. On `session_start` or reconnect it
sends `session_start` and a snapshot of every balloon. On every update it sends
the latest balloon. On disconnect it retries with 1 s, 2 s, 4 s … backoff capped
at 30 s. The latest state is retained, so a reconnect catches up without a
replay log of every intermediate revision.

`JsonlSink` is independent and synchronous; it never blocks the engine on a
network peer.

## 10. Conversation-server ingest implementation

Python, `asyncio.start_server`, newline-delimited JSON. A single ingest
connection is expected; multiple are accepted and serialized on the event loop.

The handler:

1. Parses one line; malformed JSON or unknown type → log and close.
2. `session_start` → adopt id if possible.
3. `balloon` → validate fields, call `apply_balloon`.
4. `session_end` → `session.end()`.
5. EOF → log; do not end the session implicitly.

CLI:

```text
uv run server --feed none --ingest-port 8766
```

`--feed script` remains the default for the demo. `--feed none` disables the
scripted feed. Ingest and script can run together for experiments, but the
production configuration uses `none`. The ingest listener is off unless
`--ingest-port` is supplied.

## 11. Mumble plugin sender

New file `mumble-plugin/src/stt_client.{h,cpp}`.

- Configuration from environment:
  - `OORIN_STT_ENDPOINT` (default `127.0.0.1:8767`);
  - `OORIN_STT_ENABLED` (default `1`).
- A fixed ring of `AudioPacket` (max 8192 interleaved floats, 256 slots).
- `mumble_onAudioSourceFetched`:
  - skip `!isSpeech`;
  - copy into the ring with `try_lock`; drop on contention and count it;
  - never allocate or block.
- Sender thread:
  - connects/reconnects;
  - sends `hello`;
  - on the first packet for a user, sends `stream_start` with
    `start_time_ms = now - packet_duration` and the cached user name;
  - fills silence gaps;
  - sends `audio` frames;
  - on shutdown sends `stream_end` and `bye`.
- User names:
  - `mumble_onServerConnected` records the active connection;
  - `mumble_onUserTalkingStateChanged` resolves and caches the user name with
    `getUserName`/`freeMemory`;
  - the sender falls back to `User <id>`.
- The per-packet `logMessage` in `mumble_onAudioSourceFetched` is removed; it
  floods Mumble's log on every audio callback.

## 12. Replay / test harness

`oorin-stt-replay` runs the engine in `inline` mode with a `JsonlSink`.

Manifest:

```json
{
  "language": "nl",
  "base_time_ms": 1766050000000,
  "streams": [
    {
      "file": "alice.wav",
      "speaker": {"id": "alice", "name": "Alice"},
      "start_ms": 0,
      "script": [
        {"text": "Hallo", "start_ms": 200, "end_ms": 600},
        {"text": "allemaal.", "start_ms": 650, "end_ms": 1100}
      ]
    },
    {
      "file": "bob.wav",
      "speaker": {"id": "bob", "name": "Bob"},
      "start_ms": 500
    }
  ]
}
```

- The WAV reader supports PCM16 and IEEE float32, mono or multi-channel.
- Audio is split into 20 ms chunks.
- The runner builds a min-heap of `(absolute_time, stream_index, offset)` so
  overlapping streams interleave by timeline.
- Balloon openings are flushed in 500 ms windows by default. This makes the
  first-word tie order reproducible without a wall-clock ordering thread.
- `script` is used by the scripted ASR. Each word is emitted when the stream's
  fed sample position reaches `end_ms`. The scripted session emits the full
  committed word list, matching the real adapter's contract.
- Without `script`, the stream uses the real backend.
- The output JSONL is the same shape as the conversation ingest.

A generated-audio end-to-end test creates two short WAVs (sine or silence plus
a marker), a manifest and a script, runs the replay in-process, and asserts the
balloon sequence, final flags and ordering. No external audio is required.

## 13. Build integration

```text
stt-engine/
  CMakeLists.txt
  src/*.cpp
  src/*.h
  src/engine/stt_engine_main.cpp
  src/engine/stt_replay_main.cpp
  tests/*.cpp
```

Options:

| Option | Default | Meaning |
| --- | --- | --- |
| `OOORIN_BUILD_TESTS` | ON | build GoogleTest targets |
| `OOORIN_WITH_AUDIO_CPP` | ON if checkout found | build the real ASR adapter |
| `OOORIN_AUDIO_CPP_DIR` | `../../audio.cpp` | audio.cpp source root |
| `OOORIN_AUDIO_CPP_DEPLOYMENT` | ON | embed model specs in audio.cpp |

On MSVC 2019, audio.cpp's RMVPE pitch extractor does not compile because of a
lambda/capture conformance issue. The module is not used by Cohere ASR; the
engine's CMake warns and the README documents the one-line compatibility patch
for the audio.cpp checkout. MSVC 2022+ does not need it.

When audio.cpp is enabled:

```cmake
set(AUDIOCPP_MODEL_SET custom CACHE STRING "" FORCE)
set(AUDIOCPP_MODELS cohere_asr2 CACHE STRING "" FORCE)
set(AUDIOCPP_DEPLOYMENT_BUILD ON CACHE BOOL "" FORCE)
set(AUDIOCPP_BUILD_C_API OFF CACHE BOOL "" FORCE)
set(ENGINE_ENABLE_CUDA OFF CACHE BOOL "" FORCE)
# ...
add_subdirectory(${OOORIN_AUDIO_CPP_DIR} ${CMAKE_BINARY_DIR}/_audio_cpp EXCLUDE_FROM_ALL)
target_link_libraries(oorin_stt_audio_cpp PRIVATE engine_runtime)
```

The engine and tests build with `-DOOORIN_WITH_AUDIO_CPP=OFF`; the executable
then reports a clear error when started with `--asr audio_cpp`.

## 14. Test matrix

| Layer | Tests |
| --- | --- |
| protocol | header round-trip, incremental reads, split frames, oversized payload, bad magic/version, audio payload validation |
| WAV | PCM16/float32, mono/stereo, odd data length, missing chunks, short reads |
| balloonizer | opening, extension, 3 s boundary (exact and over), sentence cap, speaker interjection, provisional suffix, final, stable ids, revisions |
| ordering | timestamp order, exact tie → shortest gap, id tie-break, hold window, flush |
| config | defaults, CLI precedence, invalid values |
| sink | JSON escaping, full-state updates, reconnect snapshot |
| engine | inline two-speaker scenario, out-of-order frame, gap padding, disconnect finalization |
| ingest server | start/audio/end over loopback, malformed frame, unknown stream |
| conversation ingest | open/update/final, stale revision ignored, session end, snapshot after ingest |
| replay | generated two-speaker WAV + script → deterministic JSONL |
| audio.cpp (manual) | real model start, load, transcribe a WAV, word timestamps present |

## 15. Risks and open points

- **Provisional snapshots lack word timestamps.** The balloon boundaries can
  only move when committed words arrive. The committed window is therefore the
  latency floor for a new balloon, not the provisional interval. Tune
  `audio_chunk_duration_sec` after measuring.
- **Fixed windows can split speech.** `quiet_energy` is an alternative; it
  needs more audio buffered before cutting and can increase latency.
- **Model concurrency.** Separate audio.cpp sessions may share GPU memory and
  compute. The first release allows one session per active speaker. If GPU
  contention causes dropouts, add a semaphore or a single-worker ASR queue.
- **Ordering ties outside the 100 ms window** are not reordered. The rule is
  implemented and tested inside the window; a protocol order field is the
  clean fix if experiments show it matters.
- **Language-aware text joining** is limited to Dutch/Latin punctuation in the
  first release. Chinese/Japanese word segmentation and spacing need their own
  tests before those languages are enabled by default.
- **Mumble audio timestamps** are estimated from packet arrival plus sample
  counts. The plugin fills silence; if Mumble's playback jitter buffer changes
  packet timing, the absolute offset shifts but the relative word timing within
  a packet does not. Calibrate against a known recording if needed.
