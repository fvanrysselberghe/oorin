# Guiding notes and questions during implementation

## Design

- Start with a simple audio engine that has clients on different platforms
  - mumble seems to fit the bill
  - what is the mumble architecture?
      - Uses 
        - TCP for framework & messaging
          - protocol buffers (protobuf) messages
        - UDP for real-time audio
        - Opus codec for (voice) audio (de)compression
      - [libmumble](https://github.com/mumble-voip/libmumble) is a library which serves as foundation to mumble clients and server applications
        - what is the relationship with the application? Using the library?
          - https://deepwiki.com/mumble-voip/libmumble
      - [mumble](https://github.com/mumble-voip/mumble) is the mumble application: client and server
        - src/murmur/server.cpp handles the UDP audio thread
        - **client** has a [plugin system](https://github.com/mumble-voip/mumble/tree/master/docs/dev/plugins) for extending mumble with custom functionality
          - Plugin adheres to mumble/plugins/MumblePlugin.
            - plugin can receive and alter audio (in the client). See for example: 
              - mumble_onAudioInput() - no user reference
              - mumble_onAudioSourceFetched() - user reference
          - mumble/plugins/src/client/API_v* lists the API functions which can be used by plugins
          - src/client/pluginmanager.cpp plugins within mumble
      - [pymumble](https://github.com/azlux/pymumble)
        - python library (for client?)
        - dead
          - refers to mumblelibrary as alternative (in progress)
      - mumble offers more than audio alone e.g., channels and text
      - How do we add the transcription logic ?
        - [x] Plugin in a standard client
            - Lowest barrier of entry
        - [] Custom client (using lib)
        - [] Custom server (using lib) 
        - [] Extending the server
            - Adds a responsibility to the server 
              - requires our own instance to compile = extra complexity for the Start
              - makes the server more complex
            - Least amount of latency
- Server is single shared state using websockets
  - websockets allows high troughput and low latency, while supporting many clients including browser.
    - move to gRPC streaming when key delay
  - clients request past and follow along in real-time
    - full snapshot protocol = each update contains updated content for messages in flight
      - consider extending with word level data to highlight corrections. 
- WebSockets towards clients

## Models

Input ranking (collected on 14/12) to pick (first) set of transcription models:

| Rank | Open | Model | Dutch Avg | Fleurs | MCV | MLS |
|------|------|-------|-----------|--------|-----|-----|
1||[](https://learn.microsoft.com/en-us/azure/ai-services/speech-service/llm-speech?tabs=new-foundry%2Cmacos%2Cwindows&pivots=programming-language-rest)microsoft/azure-speech-09-2026|2.9 🥇|2.85|1.67 🥇|4.19
2|+|[](https://huggingface.co/ai-sage/GigaAM-Multilingual-v2)ai-sage/GigaAM-Multilingual-v2|3.22 🥈|3.53|2.39|3.74
3||[](https://elevenlabs.io/speech-to-text)elevenlabs/scribe_v2|3.26 🥉|2.5 🥇 |2.36|4.92
4||[](https://eesi.ai/)eesi-ai/nur-v1|3.28|2.77 🥉 |1.93 🥈|5.14
5||[](https://www.assemblyai.com/blog/universal-3-5-pro-async)assemblyai/universal-3-5-pro|3.38|3.42|2.71|4
6|+|[](https://huggingface.co/CohereLabs/cohere-transcribe-2.0)CohereLabs/cohere-transcribe-2.0|3.58|2.88|2.59|5.28
7||[](https://spero.patientdesk.ai/docs/transcriptions)SperoAI/odesa-1-pro|4.04|2.73 🥈|2.11|7.29
8|+|[](https://huggingface.co/mistralai/Voxtral-Small-24B-2507)mistralai/Voxtral-Small-24B-2507|4.04|3.24|3.25|5.62
9||[](https://yoob.com/speech-to-text/)yoob/yoob-asr-pro-v1|4.09|3.19|2.84|6.24
10||[](https://huggingface.co/TheStageAI/thewhisper-large-v3-turbo)TheStageAI/thewhisper-large-v3-turbo|4.11|4.43|3.87|4.02
11|+|[](https://huggingface.co/CohereLabs/cohere-transcribe-03-2026)CohereLabs/cohere-transcribe-03-2026</a> |4.17|4.91|4.1|3.5 🥈
12||[](https://docs.modulate.ai/api-reference/stt/batch-multilingual-vfast)modulate/multilingual|4.2|5.04|4.09|3.47 🥇
13||[](https://www.reson8.dev/blog/rumble-2)reson8/rumble-2|4.29|3.25|2.4|7.23
14||[](https://platform.openai.com/docs/guides/speech-to-text)openai/gpt-transcribe|4.32|3.15|2.51|7.3
15|+|[](https://huggingface.co/hf-audio/omniasr-llm-7b-v2)hf-audio/omniasr-llm-7b-v2</a> |4.38|4.4|5.17|3.57 🥉
16|+|[](https://huggingface.co/openai/whisper-large-v3)openai/whisper-large-v3</a> |4.43|4.36|4.11|4.82
17|+|[](https://huggingface.co/CohereLabs/cohere-transcribe-2.0-nano)CohereLabs/cohere-transcribe-2.0-nano|5|4.12|4.9|5.98
18||[](https://soniox.com/blog/soniox-v5-async)soniox/stt-async-v5|5.19|3.69|3.9|7.98
19|+|[](https://huggingface.co/OpenLLM-France/Luciole-8B-Audio-1.0)OpenLLM-France/Luciole-8B-Audio-1.0</a> |5.23|5.35|4.49|5.85
20|+|[](https://huggingface.co/BuzzASR/dutch)BuzzASR/dutch|5.23|5.22|2.67|7.8
21||[](https://docs.speechmatics.com/speech-to-text/batch/quickstart)speechmatics/enhanced|5.3|5.07|2.02 🥉|8.81
22|+|[](https://huggingface.co/hf-audio/omniasr-llm-3b-v2)hf-audio/omniasr-llm-3b-v2</a> |5.37|5.63|6.06|4.41
23|+|[](https://huggingface.co/openai/whisper-large-v3-turbo)openai/whisper-large-v3-turbo</a> |5.69|4.95|7.11|5.02
24|+|[](https://huggingface.co/hf-audio/omniasr-llm-1b-v2)hf-audio/omniasr-llm-1b-v2</a> |5.72|6.15|6.59|4.41
25|+|[](https://huggingface.co/nvidia/NVIDIA-Nemotron-3.5-Transcribe-30B-A4B)nvidia/NVIDIA-Nemotron-3.5-Transcribe-30B-A4B</a> |5.88|3.86|5.37|8.41
26|+|[](https://huggingface.co/nvidia/NVIDIA-Nemotron-3.5-Transcribe-30B-A4B-FP8)nvidia/NVIDIA-Nemotron-3.5-Transcribe-30B-A4B-FP8</a> |6.07|4|5.81|8.41
27|+|[](https://huggingface.co/mistralai/Voxtral-Mini-3B-2507)mistralai/Voxtral-Mini-3B-2507</a> |6.21|5.07|5.53|8.04
28||[](https://sprag.ai/models/symphony)sprag/symphony|6.34|3.87|6.33|8.82
29||[](https://developer.meta.com/ai/models/muse-voice-transcribe/)meta/muse-voice-transcribe|6.37|5.65|5.53|7.94
30|+|[](https://huggingface.co/moondream/parakeet-ultra)moondream/parakeet-ultra</a> |6.69|5.6|5.11|9.36
31|+|[](https://huggingface.co/nvidia/canary-1b-v2)nvidia/canary-1b-v2</a> |6.72|5.26|5.57|9.33
32|+|[](https://huggingface.co/Reson8/Rumble-2-Flash)Reson8/Rumble-2-Flash</a> |6.78|6.05|4.92|9.38
33|+|[](https://huggingface.co/FluidVoice-Labs/fluid-speech-pro)FluidVoice-Labs/fluid-speech-pro|6.82|5.54|5.55|9.36
34|+|[](https://huggingface.co/qvac/TranscribePsy-250M-EU-sub)qvac/TranscribePsy-250M-EU-sub|7.08|9.11|7.11|5.02
35|+|[](https://huggingface.co/hf-audio/omniasr-ctc-7b-v2)hf-audio/omniasr-ctc-7b-v2</a> |7.32|6.59|10.23|5.14
36|+|[](https://github.com/SoundsGoodAI/fast-gpu-asr)nvidia/parakeet-tdt-0.6b-v3 (fast-gpu-asr)</a> |7.45|6.33|5.27|10.75
37|+|[](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3)nvidia/parakeet-tdt-0.6b-v3</a> |7.53|6.38|5.42|10.78
38|+|[](https://huggingface.co/hf-audio/omniasr-ctc-3b-v2)hf-audio/omniasr-ctc-3b-v2</a> |7.53|7|9.14|6.45
39|+|[](https://huggingface.co/salesforce-sovereign-intelligence/SOV-Transcribe-1)salesforce-sovereign-intelligence/SOV-Transcribe-1</a> |7.69|4.39|10.37|8.3
40|+|[](https://huggingface.co/Qwen/Qwen3-ASR-1.7B-hf)Qwen/Qwen3-ASR-1.7B-hf</a> |7.89|6.42|5.46|11.79
41|+|[](https://huggingface.co/FermionResearch/Phonon-2.5)FermionResearch/Phonon-2.5|8.42|7.54|7.24|10.47
42|+|[](https://huggingface.co/hf-audio/omniasr-llm-300m-v2)hf-audio/omniasr-llm-300m-v2</a> |8.92|9.95|10.17|6.64
43|+|[](https://huggingface.co/mistralai/Voxtral-Mini-4B-Realtime-2602)mistralai/Voxtral-Mini-4B-Realtime-2602</a> |9.18|7.59|10.88|9.06
44|+|[](https://huggingface.co/hf-audio/omniasr-ctc-1b-v2)hf-audio/omniasr-ctc-1b-v2</a> |9.78|10.11|11.56|7.68
45|+|[](https://huggingface.co/google/gemma-4-E4B-it)google/gemma-4-E4B-it</a> |11.36|8.94|11.32|13.81
46|+|[](https://huggingface.co/Qwen/Qwen3-ASR-0.6B-hf)Qwen/Qwen3-ASR-0.6B-hf</a> |13.5|12.79|11.86|15.84
47|+|[](https://huggingface.co/nvidia/nemotron-3.5-asr-streaming-0.6b)nvidia/nemotron-3.5-asr-streaming-0.6b</a> |14.43|11.84|15.56|15.9
48|+|[](https://huggingface.co/OpenMOSS-Team/MOSS-Transcribe-Diarize)OpenMOSS-Team/MOSS-Transcribe-Diarize</a> |14.52|12.5|17.3|13.76
49|+|[](https://huggingface.co/microsoft/VibeVoice-ASR-HF)microsoft/VibeVoice-ASR-HF</a> |16.37|10.69|27.15|11.27
50|+|[](https://huggingface.co/hf-audio/omniasr-ctc-300m-v2)hf-audio/omniasr-ctc-300m-v2</a> |18.29|20.83|21.67|12.38