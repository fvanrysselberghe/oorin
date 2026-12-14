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
    Mumble --> Server

    Phone --> Mumble
```



