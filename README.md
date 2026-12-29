# Oorin - Subtitling real-life
Subtitle live conversations 

## Setup
Our users aren't experts. They want a simple system that just works.
The users therefore interact with the system using tools they already know.
Their browser acts as the gateway to the system.

In the backend, a server is running that hosts the system. This server handles the voice capture and processing. 

In the first phase we'll rely on Mumble to capture the sound. Mumble itself does a great job at facilitating group calls. 
Furthermore, the different Mumble apps allow us to focus on the processing, rather than connecting and capturing audio. 

``` mermaid
flowchart TB
    Browser --> Server
    Mumble -->|audio.cpp transcription| STT[stt-engine]
    STT -->|balloons| Server

    Phone --> Mumble
```

## Components

| Directory | Responsibility |
| --- | --- |
| `mumble-plugin/` | Captures per-user audio in a Mumble client and sends it to the STT engine |
| `stt-engine/` | C++20 streaming transcription, balloonization and balloon publication |
| `conversation-server/` | Balloon state, revisions and WebSocket fan-out to viewers |
| `frontend/`, `mumble-client/` | Viewer and client work in progress |

See [`stt-engine/README.md`](stt-engine/README.md) for build, run and replay
instructions, and the [STT requirements](specs/stt-engine-requirements.md) and
[design](specs/stt-engine-design.md) for the contracts.



