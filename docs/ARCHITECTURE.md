# Architecture

```text
OBS capture → OBS H.264 and AAC encoders → libobs encoded output callback
                                            │
                                            ▼
                                      Delay controller
                                            │
                                            ▼
                                   OBS FLV mux and RTMP(S) → ingest
```

## Frontend and services

OBS 33.0.3 checks the selected service's preferred output ID before defaulting to the built-in RTMP output. The dock's start command or start hotkey installs a temporary private service object, asks the frontend to start streaming, and restores the original service selection immediately after synchronous setup. The private service delegates protocol, connection information, and encoder constraints to the original OBS service and stays alive through the stream and reconnects. This preserves the original profile's service configuration and keeps credentials out of plugin settings. The route requires the single-video frontend setup path. [OBS output selection source](https://github.com/obsproject/obs-studio/blob/33.0.3/frontend/utility/BasicOutputHandler.cpp)

The custom encoded output uses `obs_register_output`, `OBS_OUTPUT_SERVICE`, and `encoded_packet`. The output delegates network connection, TLS, server authentication, FLV metadata, and streaming statistics to the version-pinned OBS RTMP transport, with bounded transmission queue changes. The transport logs generic lifecycle events. The plugin suppresses librtmp diagnostic strings and avoids logging ingest URLs or publish credentials. [OBS Output API](https://docs.obsproject.com/reference-outputs) · [OBS Service API](https://docs.obsproject.com/reference-services)

The output uses the video and audio encoders selected by the OBS frontend. Attached OBS audio tracks pass through on their original indexes. Additional mixing tracks use the same AAC encoder type as the primary track and the matching OBS Advanced Output bitrate. Each added mix requires one AAC encoder. Recording and replay remain independent OBS outputs and can share their usual OBS stream video encoder.

## Packet lifetime and timing

| State | Encoded input | Network output |
| --- | --- | --- |
| LIVE | Forward immediately to the RTMP send queue | Current program |
| BUFFERING | Retain packets beginning at the first IDR captured after the request | Live program by default. In holding-screen mode or on reconnect, holding video and AAC silence. |
| DELAYED | Retain new packets and pop due packets | Original encoded program at its original cadence |
| RETURNING TO LIVE | Discard the FIFO immediately and wait for a newly captured IDR | Finish any available holding material, then splice to the current program |

The delay FIFO is created on demand. OBS packet references retain the existing audio and video payload allocations. Queue accounting includes the payload plus a per-packet bookkeeping charge. The controller uses a condition variable and a steady clock, maps the first IDR's arrival to its deadline, and advances subsequent deadlines using encoder DTS deltas. The network sender has a separate 32 MiB and 2,048-packet cap. Data already sent to the OS TCP stack or ingest can still arrive during a switch. The plugin does not write delay media files. Normal Windows process paging is governed by the operating system.

The dock estimates delay RAM from the larger of the configured video and audio rates with estimated packet overhead, or the most recent complete three-second sample of incoming payload and packet overhead. Sampling tracks byte totals and elapsed time. The dock presents the estimate only when the selected duration would approach the cap and the delay can be enabled.

At a splice, the controller maps the new decode timestamp after the largest scheduled output DTS or PTS and applies the same offset to every track. After live buffering, the original encoder configuration stays active and playback begins at the buffered IDR. Canceling during a live fill drops only its FIFO and continues on the same output timeline. At a codec configuration change for holding media, the FLV muxer emits an AVC sequence header with the first IDR of the new segment. Holding IDRs carry in-band parameter sets, and the sender prefixes the first gameplay IDR after holding with the original encoder's parameter sets. Gameplay packet payloads stay untouched in the FIFO. The native transport converts Annex B access units to RTMP/FLV format on egress. The original PTS-minus-DTS offset survives timestamp rebasing.

The plugin uses the native sender's normal TCP write path with one cancellable application queue. During delayed playback and handoffs the plugin protects packet order and stops on sustained transport saturation. Live gameplay uses the native frame-dropping and dynamic bitrate settings, including during a live fill.

## Holding media

A holding image or black frame is encoded once, then reused at up to 10 fps. When the countdown changes, the frame is refreshed. Custom video is decoded and encoded on the holding worker at up to 30 fps, scaled and letterboxed to the stream resolution. The local clip loops where its container provides a duration and seek support. The separate software x264 encoder runs only during the holding period. Custom video can be CPU-intensive alongside a game. AAC silence packets are generated once per distinct supported AAC configuration and reused on each active track.

Direct remuxing of arbitrary pre-encoded clips would require validating every clip's video configuration, dimensions, GOP boundaries, and timing against the active stream. A countdown also needs compositing. This build generates one compatible holding stream from the selected media and reuses compressed frames where the picture is static.

The holding path uses SDR H.264 with 8-bit 4:2:0, even dimensions between 16 and 4096 pixels, and AAC-LC mono or stereo at 44.1 or 48 kHz. An AVC sequence header marks each compatible codec configuration change. Midstream configuration-change acceptance is controlled by the ingest. Only local MP4, MOV, MKV and WebM video and common local image formats are offered.

## Recovery

On reconnect, an active delay flushes the interrupted session and refills from a fresh IDR while holding media plays. Encoder failures, missing keyframes, sustained packet loss, discontinuous timestamps during delay, exhausted RAM, and transmission backpressure stop the stream, show an error in the dock, and display the reason under Options → Dynamic Delay Diagnostics. A failure cannot automatically select live output. The foreground OBS and encoder threads hand packets to the transport and worker. Blocking socket I/O is in OBS's RTMP workers.
