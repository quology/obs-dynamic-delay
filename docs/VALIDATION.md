# Validation and benchmarks

## Controlled endpoint

The unit target exercises packet ownership, FIFO order, exact memory limits, overflow rejection, a 600-second schedule, B-frame composition offsets, and common audio/video rebasing.

The integration scripts use the actual OBS frontend and output. A temporary FFmpeg receiver listens on loopback. The receiver captures FLV files for analysis. The plugin does not record them. The scripts exercise the dock hotkeys, decode the received video with FFmpeg, and verify color order, track presence, monotonic DTS, and aligned audio/video endpoints.

Install FFmpeg and Python's WebSocket client, then build and start a new portable lab.

~~~powershell
python -m pip install websockets==15.0.1
./scripts/build.ps1 -NoPackage
./tests/prepare-lab.ps1 -ObsRoot 'C:\Program Files\obs-studio' -BuildDirectory build -LabDirectory "$env:TEMP\obs-delay-lab"
python tests/integration.py "$env:TEMP\obs-delay-black.flv"
~~~

Use a separate lab directory and distinct port arguments for concurrent tests. For a yellow PNG or video fixture, run the lab with -Holding Image or -Holding Video and -MediaPath pointing to that fixture, then run the test with --holding-color yellow. Set -ExtraAudioMixes 2 and pass --audio-tracks 2 to exercise the sender's additional audio-track path. Use -TwitchVod and --audio-tracks 2 for Twitch VOD routing against the loopback receiver. Set -Encoder nvenc for an RTX hardware test. Add --recording-replay to exercise recording and replay with the test profile. Run the reconnect test against a lab started with -Reconnect. Use tests/fail_closed.py with a lab configured to play an invalid local video file.

Use `-LiveWhileBuffering` when preparing the lab and `--live-while-buffering` with `tests/integration.py` to verify the default live-fill mode. The capture must play through a canceled fill, show two fixture colors live, replay those colors at the configured delay, and return to live with continuous timestamps.

~~~powershell
python tests/reconnect.py "$env:TEMP\obs-delay-reconnect.flv"
~~~

### Coverage on this Windows 11 x64 host

| Area | Evidence |
| --- | --- |
| OBS 33.0.3 | DLL loaded in isolated portable OBS instances. The dock registered its controls and hotkeys. Built-in and plugin streaming took turns using the same profile. |
| Compact dock | OBS Yami Default and Light rendered the native slider at a 300 px dock width. At 300, 400, and 560 px widths, all five 26 px preset buttons fit their labels. The slider, numeric field, and presets stayed synchronized, and the slider locked during buffering and delayed playback. Loopback tests exercised buffering countdown, cancel, delayed playback, and return to live in both themes. |
| Dock Options | The dropdown fit alongside the countdown checkbox at 300 and 480 px in OBS Yami Default and Light. The popup started a loopback stream, saved the live-buffering preference, and opened diagnostics. The test also verified that the three commands were removed from the OBS Tools menu. |
| Delay status and RAM warning | At 300 px wide in OBS Yami Default and Light, the warning appeared for targets near or above the lab's 64 MiB cap and cleared for shorter targets. The live-fill and holding-screen readouts matched their modes, then switched to the effective delay after buffering. A 300-second target in the 64 MiB lab suggested 185 seconds, and selecting that duration cleared the warning. |
| Windows artifacts | The installer and uninstaller ran against a temporary directory. The installer, extracted ZIP, and standalone DLL matched by SHA-256. |
| x264 and AAC | Direct RTMP tests passed for black, a still image, and a looping video with countdown enabled. A mid-hold seek decoded using the repeated H.264 parameter sets. |
| Live buffering | x264 and NVENC continued to show gameplay during the fill, repeated the expected footage after about three seconds, and decoded without black frames. In the x264 run, two AAC tracks stayed aligned and recording and replay stayed active. Canceling the first fill kept the live sequence continuous. |
| Additional AAC track | Two AAC tracks and H.264 decoded after both splices. The endpoint DTS values differed by at most 21 ms in that run. |
| Reconnect | A disconnected receiver was replaced during a three-second delay. The new stream decoded 3.1 seconds of holding video before the new gameplay segment appeared. |
| Invalid holding media | OBS stopped the stream and the loopback receiver received no frames of the newly selected program. |
| NVENC, recording and replay | The RTX 4070 streamed through the black hold and both splices. Recording and replay stayed active through the delay. The recording decoded as the live program throughout. |
| Twitch VOD routing | OBS attached its native archive encoder in a Twitch service profile pointed at loopback. Both AAC tracks reached the receiver through the holding screen and both splices. |
| YouTube RTMPS | An unlisted pre-release test of the streaming code in v1.0 used a synthetic program clock and tone. With a four-second target, the replay showed that the clock advanced during buffering, jumped back about four seconds when delay started, and moved forward when OBS returned to live. OBS reported zero network-dropped frames and no reconnects during the transitions. Viewer audio-video sync was unmeasured. |
| Other providers and encoders | Twitch, Kick, Twitch VOD ingest, AMF and Quick Sync require separate validation. Enhanced Broadcasting and additional codecs are outside this build. |

## Measured loopback benchmark

Two 12-second measurements per condition used the same 640×360, 30-fps x264/AAC OBS scene and loopback receiver. The delayed condition used a three-second target and was sampled after holding media. The original desktop OBS process and normal desktop workloads were present. GPU and encoder measurements come from NVIDIA's aggregate device counters. Their variability makes them unsuitable for attributing GPU overhead to the plugin.

| Metric | Stock OBS | Plugin live | Plugin delayed |
| --- | ---: | ---: | ---: |
| OBS output FPS | 30.0 | 30.0 | 30.0 |
| Mean OBS render time, ms | 0.134 | 0.129 | 0.130 |
| Mean OBS CPU, % | 0.327 | 0.301 | 0.313 |
| Mean OBS resident memory, MiB | 181.882 | 181.993 | 182.088 |
| Mean device GPU utilization, % | 66.542 | 80.542 | 93.417 |
| Mean device encoder utilization, % | 19.833 | 19.250 | 19.083 |
| Render lag frames | 0 | 0 | 0 |
| Encoding lag frames | 0 | 0 | 0 |
| Network dropped frames | 0 | 0 | 0 |
| Reconnecting samples | 0 | 0 | 0 |

[Raw samples](benchmarks/samples.csv) · [Machine-readable summary](benchmarks/summary.json)

This run did not launch a game. Game FPS, 1% lows, and game frame-time percentiles are unmeasured. To collect them, capture a repeatable scene with PresentMon for each condition and pass the three CSV paths to the benchmark. Use the same OBS profile, gameplay workload, encoder, bitrate, and target delay for all three conditions. Align the PresentMon windows with the stable measurement periods.

~~~powershell
python scripts/benchmark.py results --seconds 60 --trials 3 --delay 3 --stock stock-game.csv --plugin-live plugin-live-game.csv --plugin-delayed plugin-delayed-game.csv --game-process game.exe
~~~
