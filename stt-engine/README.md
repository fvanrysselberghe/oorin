# Transcription engine

`stt-engine` turns the per-speaker audio streams produced by the Oorin Mumble
plugin into progressive transcript balloons and sends them to the conversation
server.

The engine runs on the same machine as the Mumble client and the conversation
server. It contains no network-facing UI: the ingest and conversation sockets
bind to loopback by default.

```mermaid
flowchart LR
    Mic[Per-speaker microphones] --> Mumble[Mumble client<br/>Oorin plugin]
    Mumble -->|ORST/1 over TCP<br/>PCM + speaker id| Engine[stt-engine]
    Engine -->|audio.cpp<br/>cohere_asr2 streaming| ASR[Cohere Transcribe 2 Nano]
    ASR --> Engine
    Engine -->|JSON lines over TCP| Server[conversation-server]
    Server -->|transcript-balloons/1| Viewer[Browser / TV / glasses]
```

## What it does

- Receives time-continuous audio fragments per speaker from the Mumble plugin.
- Transcribes them with audio.cpp's `cohere_asr2` family in streaming mode.
- Uses word timestamps and provisional snapshots.
- Groups words into balloons:
  - at most 3 sentences,
  - a same-speaker gap of more than 3 seconds closes the balloon,
  - a speaker change does **not** close the balloon.
- Publishes complete balloon text with a monotonic revision and a `final` flag.
- Orders balloon openings by first-word timestamp; exact ties use the shortest
  gap to the speaker's previous balloon.
- Writes the same events to JSON lines for replay and end-to-end tests.

The detailed specification is in
[`specs/stt-engine-requirements.md`](../specs/stt-engine-requirements.md) and
[`specs/stt-engine-design.md`](../specs/stt-engine-design.md).

## Build

Requirements: CMake 3.21+, a C++20 compiler, and network access for the
GoogleTest/nlohmann/json FetchContent dependencies on the first configure.

### Engine and tests without audio.cpp

This is the development and CI configuration. It builds every component except
the real ASR adapter.

```sh
cmake -S . -B build -DOOORIN_WITH_AUDIO_CPP=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Engine with the real ASR backend

Point `OOORIN_AUDIO_CPP_DIR` at an audio.cpp checkout. The default is
`../../audio.cpp`, i.e. a sibling checkout.

```sh
cmake -S . -B build-audio \
  -DOOORIN_WITH_AUDIO_CPP=ON \
  -DOOORIN_AUDIO_CPP_DIR=/path/to/audio.cpp
cmake --build build-audio --config Release
```

The build configures audio.cpp with:

- `AUDIOCPP_MODEL_SET=custom`
- `AUDIOCPP_MODELS=cohere_asr2`
- `AUDIOCPP_DEPLOYMENT_BUILD=ON` (embeds the model specs)
- the C ABI and every non-CPU backend disabled

That keeps the build to the framework core and the Cohere family. CUDA/Vulkan
can be enabled later by overriding the corresponding `ENGINE_ENABLE_*` cache
variables.

### MSVC 2019 note

The audio.cpp checkout used during development (commit `20d2a8fe`) has one
MSVC 2019 conformance bug in an unused module:
`src/framework/modules/pitch_extractors/rmvpe_pitch_extractor.cpp` references
function-local `constexpr` values from an empty-capture lambda (C3493). Cohere
ASR does not use that module. Either build with MSVC 2022+, or apply the
compatibility patch:

```diff
+constexpr int64_t kRmvpeSampleRate = 16000;
+constexpr int64_t kRmvpeNfft = 1024;
+
 static const RmvpeMelFilterbank mel_filter = [] {
-    constexpr int64_t freq_bins = kNfft / 2 + 1;
+    constexpr int64_t freq_bins = kRmvpeNfft / 2 + 1;
...
-        const double hz = static_cast<double>(kSampleRate) * 0.5 *
+        const double hz = static_cast<double>(kRmvpeSampleRate) * 0.5 *
```

CMake warns when it sees MSVC 2019 and the real backend is enabled. The patch is
in the audio.cpp checkout, not in this repository.

The model package is not downloaded by the engine. Download
`cohere-transcribe-2.0-nano-q8_0.gguf` from the audio.cpp model packages, for
example:

```text
D:/models/Cohere-Transcribe-2-GGUF/cohere-transcribe-2.0-nano-q8_0.gguf
```

## Run

```sh
# Conversation server: viewer on :8765, balloon ingest on :8766
cd ../conversation-server
uv run server --feed none --ingest-port 8766

# Engine
./build-audio/bin/Release/oorin-stt-engine \
  --language nl \
  --model D:/models/Cohere-Transcribe-2-GGUF/cohere-transcribe-2.0-nano-q8_0.gguf \
  --listen-port 8767 \
  --conversation-port 8766
```

The Mumble plugin defaults to `127.0.0.1:8767`. Set
`OORIN_STT_ENDPOINT=host:port` to change it or `OORIN_STT_ENABLED=0` to disable
the sender.

### Configuration

Every setting can be given on the command line. `--config <json>` loads a JSON
object first; command-line flags override it.

| Flag | Default | Meaning |
| --- | --- | --- |
| `--language` | `nl` | Recognition language |
| `--listen-host` / `--listen-port` | `127.0.0.1` / `8767` | Plugin ingest |
| `--conversation` / `--no-conversation` | on | Enable conversation output |
| `--conversation-host` / `--conversation-port` | `127.0.0.1` / `8766` | Balloon ingest |
| `--jsonl` | empty | Also write JSON lines to this file |
| `--session-id` | generated | Conversation session id |
| `--asr` | `auto` | `auto`, `audio_cpp`, `scripted` |
| `--model` | empty | Cohere GGUF path, or a directory containing exactly one `.gguf` |
| `--model-spec` | empty | audio.cpp model spec override |
| `--backend` | `cpu` | `cpu`, `cuda`, `hip`, `vulkan`, `metal`, `webgpu`, `sycl`, `best` |
| `--device` / `--threads` | `0` / `4` | Backend device and threads |
| `--chunk-seconds` | `2.0` | Committed audio window; latency/accuracy trade-off |
| `--partial-seconds` | `0.5` | Provisional snapshot interval; `0` disables |
| `--max-sentences` | `3` | Balloon sentence cap |
| `--silence-gap-ms` | `3000` | Same-speaker gap that closes a balloon |
| `--order-hold-ms` | `100` | Balloon opening ordering window |
| `--log-level` | `info` | `debug`, `info`, `warn`, `error` |
| `--inline` | off | Process audio on the caller thread (tests) |

`auto` chooses `audio_cpp` when `--model` is set and `scripted` otherwise. The
scripted backend is useful for transport tests; it produces no text for live
audio.

Config file example:

```json
{
  "language": "nl",
  "listen_port": 8767,
  "conversation_port": 8766,
  "asr": "audio_cpp",
  "model": "D:/models/Cohere-Transcribe-2-GGUF/cohere-transcribe-2.0-nano-q8_0.gguf",
  "backend": "cpu",
  "threads": 8,
  "chunk_seconds": 2.0,
  "partial_seconds": 0.5
}
```

Unknown keys are rejected so a typo cannot silently fall back to a default.

## Inbound protocol (`ORST/1`)

The plugin talks to the engine over loopback TCP. Details are in the design
document; the essentials:

- 12-byte frame header: `ORST`, version, type, flags, payload length.
- Control messages are UTF-8 JSON (`hello`, `stream_start`, `stream_end`,
  `bye`, `ack`, `error`).
- `audio` frames are binary: stream id, first frame, frame count, interleaved
  `float32` PCM.
- Sample format is `f32`; the plugin converts Mumble's float buffer directly.
- The plugin fills speech pauses with silence so sample time stays aligned with
  wall clock.

## Conversation server ingest

The engine writes newline-delimited JSON to the conversation server:

```json
{"type":"session_start","session_id":"live-...","started_at":"..."}
{"type":"balloon","balloon":{"id":"alice-1","speaker":{"id":"mumble:42","name":"Alice"},"timestamp":"...","revision":1,"text":"Hallo","final":false}}
{"type":"session_end","session_id":"live-...","ended_at":"..."}
```

The server applies balloons idempotently by revision. Its existing
`transcript-balloons/1` viewer protocol is unchanged. See
[`conversation-server/README.md`](../conversation-server/README.md).

## Replay and end-to-end tests

`oorin-stt-replay` runs the same engine in inline mode, reads WAV files, and
writes the complete event stream to a file.

Manifest:

```json
{
  "language": "nl",
  "base_time_ms": 1767225600000,
  "streams": [
    {
      "file": "alice.wav",
      "speaker": {"id": "alice", "name": "Alice"},
      "start_ms": 0,
      "script": [
        {"text": "Hallo", "start_ms": 100, "end_ms": 300},
        {"text": "wereld.", "start_ms": 400, "end_ms": 700}
      ]
    },
    {
      "file": "bob.wav",
      "speaker": {"id": "bob", "name": "Bob"},
      "start_ms": 0
    }
  ]
}
```

Run with the scripted ASR (no model):

```sh
./build/bin/Release/oorin-stt-replay \
  --manifest conversation.json \
  --output conversation.jsonl \
  --asr scripted
```

Run with the real ASR:

```sh
./build-audio/bin/Release/oorin-stt-replay \
  --manifest conversation.json \
  --output conversation.jsonl \
  --asr audio_cpp \
  --model D:/models/Cohere-Transcribe-2-GGUF/cohere-transcribe-2.0-nano-q8_0.gguf
```

The scripted words are emitted when the stream reaches each word's end time.
This lets the balloon rules, ordering, revisions and final flags be verified
without a model. The replay groups balloon openings into 500 ms windows
(`--flush-ms`) so ties are resolved deterministically; the live engine uses
`--order-hold-ms` instead. The WAV reader accepts PCM16, PCM24, PCM32 and float32, mono or
multi-channel.

## Tests

```sh
ctest --test-dir build -C Release --output-on-failure
```

The suite covers framing, WAV parsing, balloon rules, ordering, configuration,
JSONL output, TCP publication, the ingest server, the inline engine, and the
replay harness. The audio.cpp adapter is compiled in the `build-audio`
configuration; a model-backed smoke test runs when `OORIN_TEST_MODEL` points at
a GGUF.

## Latency notes

- Provisional text can appear after `--partial-seconds`, but balloon boundaries
  only move when committed words arrive. `--chunk-seconds` is therefore the
  latency floor for a new balloon.
- Smaller committed windows reduce latency but increase the chance of splitting
  speech. `fixed` chunking is the first default because it avoids loading a VAD
  model; `quiet_energy` is available in audio.cpp and can be exposed as a
  setting after measurement.
- The ordering hold only delays a balloon's first appearance, never its later
  updates. Exact ties separated by more than the hold are best-effort.

## Privacy

- Audio is processed in memory and never persisted by the engine.
- The replay harness reads only the files named in its manifest.
- Transcripts go only to the configured local sinks.
- Ingest and conversation sockets bind to `127.0.0.1` by default.

## Legacy code

`src/transcriber.py` predates this engine and is not part of the C++ build. It is
left untouched; the new implementation lives under `include/`, `src/`, `apps/`
and `tests/`.
