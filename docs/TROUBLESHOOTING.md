# Troubleshooting

| Symptom | What to check |
| --- | --- |
| No dock after restart | Use OBS 33.0.3 x64 and place the complete plugin folder under the correct OBS 33 plugin path. Check Help → Log Files → View Current Log for `[Dynamic Delay] Native RTMP output registered`. OBS Safe Mode disables third-party modules. |
| Enable Delay stays disabled | In the dock, select **Options → Start Streaming with Dynamic Delay** and wait for **Live**. A stream already running through the normal OBS output must be stopped before starting a plugin stream. |
| OBS rejects the selected output | Use one H.264 streaming video encoder with AAC audio and an RTMP or RTMPS service. Disable built-in Stream Delay and Enhanced Broadcasting. |
| Waiting for a keyframe | Configure a 1- or 2-second keyframe interval in the OBS encoder. Delay pacing begins when a newly captured IDR arrives. |
| Viewers see the same gameplay twice | **Keep Gameplay Live While Buffering** plays the live program through the fill and then jumps back to the first buffered keyframe. Turn off this setting under Options to use the holding screen and optional viewer countdown. |
| RAM cap stops a stream | Reduce the target or bitrate. Include active AAC track bitrates and margin for bitrate peaks. |
| RAM warning before enabling | The estimated queue size is at least 80% of the cap. The suggested shorter delay targets 70% at the current bitrate. Recent bitrate and future scene complexity can change the final size. |
| Holding media fails | If you previously configured a custom image or video, verify that the saved path still points to a readable local file. The holding path requires supported AAC-LC settings and even SDR video dimensions. |
| Custom video increases CPU use | The holding worker decodes, scales and encodes the clip during buffering. A black or still-image hold uses cached compressed frames. |
| Playback stalls on a platform | Try the same encoder, service and track combination against the controlled endpoint first. Some ingests handle midstream AVC sequence headers or extra audio tracks differently. |
| Delay re-enters BUFFERING | After reconnect, the delay is rebuilt before gameplay resumes. Use **Return to Live** if you want to switch explicitly. |
| Credentials or account linking changes | Make those changes in normal OBS Stream settings. If a provider requires you to configure a broadcast, finish the provider setup through OBS and then start from the dock's Options menu. |

On interruption, open **Options → Dynamic Delay Diagnostics** in the dock to see whether the stream is reconnecting or has stopped. OBS's current log contains connection and encoder diagnostics. Redact network addresses and profile-specific details from any log you share.
