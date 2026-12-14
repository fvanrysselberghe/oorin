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

## Design

## Future

Over time, the Mumble plugin may get replaced by a specific client or even our own mumble-server implementation.
