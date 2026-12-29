# Architecture

## High-level overview

Before building or perfecting something ourselves, we rely on the work done by others.
The system therefore consists of different components. Many of these are originally build by others.

The system consists of three main components:
- Audio capture
- Speech to text (or Automatic Speech Recognition) engine
- Conversation server

### Audio capture

For audio capture we rely on [Mumble](https://github.com/mumble-voip). Each microphone acts as a mumble client. The client automatically joins the conversation channel on activation and leaves
on deactivation. Instead of building the microphones ourselves, we rely on the mumble client that is available on Android and IOS devices.

Capture is done by a plugin in an extra "transcription"-client which runs on a (local) machine. While not required, the server may also run on that machine. 

Next to a high-quality voice signal, mumble provides per use audio packets. The latter reduces the need for diarization later. 

### Speech to text (STT) engine

Audio capture sends the annotated audio packets to the speech to text engine (STT-engine). The engine transcribes the stream as it comes in. The transcription is annotated with word timestamps for later processing. 

Transcription can happen locally in this server process, or delegate the work to a dedicated transcription service. 

Transcription uses the ['cohere transcribe 2.0 nano'-model](https://cohere.com/blog/transcribe-2). Processing is done on CPU or consumer grade GPU (Geforce GTX). Hence, we use gglm rather than vLLM). We rely on [audio.cpp](https://github.com/0xShug0/audio.cpp) for the actual transcription for now. 

The speech to text server is responsible for the required pre- and post-processing. Pre-processing may for example consist of splitting a large stream into smaller chuncks to limit the context window. Post-processing on the other hand creates text-bullet sized packages and creates the interleaving based on the timestamps.

For details see:
- [`stt-engine-requirements.md`](stt-engine-requirements.md) – functional and
  non-functional requirements, interfaces and acceptance criteria.
- [`stt-engine-design.md`](stt-engine-design.md) – components, wire protocols,
  balloon state machine, ordering, threading, build integration and tests.

### Conversation server

The conversation server hosts the conversation. It allows a client to connect to a conversation and follow its progress. The server itself needs little processing. It's logic is limited to updating text bullets as additional data comes in. 


## Programming Languages

We use the best language for the job and prefer languages we have experience with. 
Hence, following programming languages are used:
- Python
- C++
- C#
- Typescript
- Bash
- Powershell

This list can be extended to other languages when there is a clear benefit. For example, when a functional programming language would be beneficial, OCaml, Elixir or Haskell could be considered.

## Frameworks



