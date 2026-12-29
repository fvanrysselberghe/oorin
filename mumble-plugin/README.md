# Listening to your voice

A [Mumble plugin ](https://www.mumble.info/documentation/developer/positional-audio/create-plugin/guide/) allows a mumble client to extend the functionality. Oorin plugs in live transcriptions. It is the easiest approach to stand on the shoulders of Mumble: Mumble handles voice, clients, etc. which we extend with captioning.

## Setup

Requires CMake >= 3.21 and a C++20 compiler. The Mumble plugin API headers are
expected in `external/mumble/plugins` (override with
`-DOOORIN_MUMBLE_PLUGIN_INCLUDE_DIR=<path>`).

```sh
cmake -S . -B build
cmake --build build --config Release
```

The plugin is written to `build/plugins/Release/oorin_plugin.dll` on Windows.
Single-config generators such as Ninja write it to `build/plugins/` directly.
Copy it into Mumble's plugin directory and restart the client.

## STT transport

When the plugin is loaded, `mumble_onAudioSourceFetched` copies each speech
packet into a fixed single-producer ring. A sender thread connects to the STT
engine and writes `ORST/1` frames. The audio callback never blocks or allocates.

Environment:

| Variable | Default | Meaning |
| --- | --- | --- |
| `OORIN_STT_ENDPOINT` | `127.0.0.1:8767` | STT engine ingest endpoint |
| `OORIN_STT_ENABLED` | `1` | Set `0` to disable the sender |

The sender:

- uses `mumble:<userid>` as the stable speaker id and resolves the display name
  through `getUserName`;
- starts a stream on the first packet of each speaker;
- fills speech pauses with silence based on packet arrival time, capped at 30 s;
- reconnects to the engine and starts fresh streams after a disconnect.

The engine ends the affected streams when the TCP connection closes.

## Design

## Future

Over time, the Mumble plugin may get replaced by a specific client or even our own mumble-server implementation.
