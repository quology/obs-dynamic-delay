# Dynamic Delay for OBS Studio

Switch an active OBS stream between live and delayed playback from a native dock. Set a delay from **1 to 300 seconds** using the slider, numeric input, or 15-, 30-, 60-, 120-, and 180-second presets.

**Windows 11 x64 · OBS Studio 33.0.3 · H.264/AAC · RTMP/RTMPS**

**[Download the latest release](https://github.com/quology/obs-dynamic-delay/releases/latest)** · [Demo](#demo) · [Quick start](#quick-start) · [What viewers see](#what-viewers-see) · [RAM estimates](#ram-estimates) · [Compatibility](#compatibility)

<p>
  <img src="docs/images/dynamic-delay-dock.png" width="300" alt="Dynamic Delay dock with its delay slider, presets, and Options button">
  <img src="docs/images/dynamic-delay-options.png" width="271" align="top" alt="Options menu with stream startup, live buffering, and diagnostics commands">
</p>

## Demo

The v1.0 demo pairs the OBS dock with the video received by a local RTMP viewer. The program clock keeps moving during buffering, jumps back four seconds when delayed playback begins, then jumps forward when the streamer returns to live.

![Dynamic Delay v1.0 demo showing the OBS dock and viewer feed through live buffering, delayed playback, and return to live](docs/images/dynamic-delay-demo.gif)

### Unlisted YouTube test

The published v1.0 build ran two four-second delay cycles over YouTube RTMPS using a test clock and tone. [Full unlisted replay](https://www.youtube.com/watch?v=7dpn_yKjfGg)

- **Live buffering.** The clock kept moving while the buffer filled. The feed then replayed about four seconds of footage and jumped forward on return to live. [Watch from 0:13](https://www.youtube.com/watch?v=7dpn_yKjfGg&t=13s)
- **Holding-screen mode.** Viewers saw the countdown on the black holding screen. The delayed feed then started and later returned to live. [Watch from 0:57](https://www.youtube.com/watch?v=7dpn_yKjfGg&t=57s)

OBS reported zero network-dropped frames and no reconnects in either cycle. The YouTube replay verified the video transitions. Audio-video timestamps were checked in the local loopback tests. [Validation guide](docs/VALIDATION.md#controlled-endpoint)

## Install

1. Sign in to GitHub and download the Windows x64 installer or ZIP from the release's **Assets** section. The same page includes the release notes and SHA-256 checksums. [Latest release](https://github.com/quology/obs-dynamic-delay/releases/latest)
2. Close OBS before installing. Use the setup executable or the manual ZIP steps below. The setup executable is unsigned.
3. For ZIP installation, extract the `obs-dynamic-delay` folder into `C:\ProgramData\obs-studio\plugins`. Keep the `data` folder beside `obs-dynamic-delay.dll`. For portable OBS, use the `plugins` folder under the portable installation root. [OBS plugin locations](https://obsproject.com/kb/legacy-plugin-locations)

## Quick start

1. Open **Docks → Dynamic Delay**. In OBS Settings, configure an RTMP or RTMPS streaming service with one H.264 video encoder and AAC audio. Turn off OBS Stream Delay and Enhanced Broadcasting.
2. In the dock, choose **Options → Start Streaming with Dynamic Delay**. This selects the plugin for the session and uses your OBS service and encoder settings. Use the main OBS **Stop Streaming** button to end the stream.
3. Set your target delay. When the dock shows **Live**, click the enable button for that duration, such as **Enable 30s Delay**. **Behind live** shows the effective delay once buffered playback begins.
4. Use **Cancel Buffering** during the fill or **Return to Live** during playback. Both discard the queued footage. Returning from delayed playback switches to the current program at the next compatible keyframe.

Find the start, enable, return, and toggle shortcuts in **Settings → Hotkeys**. Use **Options → Dynamic Delay Diagnostics** for connection details, RAM usage, and errors. A one- or two-second keyframe interval helps the switches respond quickly. [Troubleshooting](docs/TROUBLESHOOTING.md)

## What viewers see

**Viewers can see a countdown only in holding-screen mode.** The OBS dock shows a separate countdown for you in either mode.

Before enabling delay, open **Options** in the Dynamic Delay dock and set **Keep Gameplay Live While Buffering**.

- **On (default).** Viewers keep seeing and hearing the live stream while the buffer fills. When the delay starts, the stream jumps back and replays the buffered stretch at normal speed. With a 30-second target, viewers see about 30 seconds of gameplay twice.
- **Off (holding screen).** Viewers see a silent holding screen while the buffer fills. Check **Show countdown to viewers** to add a timer to that screen. Once the buffer is ready, gameplay starts playing at normal speed with the delay applied.

Both modes use the same streaming connection during normal switching. OBS encodes gameplay once, and the plugin stores compressed audio and video in RAM during buffering and delayed playback. Your platform's usual playback latency still applies.

## RAM estimates

The table shows how much RAM the compressed video and audio take up at each target delay. Use the **combined bitrate** of video and all streamed audio tracks. Values are rounded to the nearest MiB. Packet metadata and bitrate spikes can increase actual usage.

| Target delay | 4 Mb/s total | 6 Mb/s total | 8 Mb/s total | 12 Mb/s total |
| --- | ---: | ---: | ---: | ---: |
| 15 s | 7 MiB | 11 MiB | 14 MiB | 21 MiB |
| 30 s | 14 MiB | 21 MiB | 29 MiB | 43 MiB |
| 60 s | 29 MiB | 43 MiB | 57 MiB | 86 MiB |
| 120 s | 57 MiB | 86 MiB | 114 MiB | 172 MiB |
| 180 s | 86 MiB | 129 MiB | 172 MiB | 257 MiB |
| 300 s (5 min) | 143 MiB | 215 MiB | 286 MiB | 429 MiB |

For other combinations, multiply the total bitrate in Mb/s by the delay in seconds and by **0.1192** to estimate the payload in MiB. For example, 6,000 kb/s video plus two 160 kb/s audio tracks totals 6.32 Mb/s, or about **23 MiB** for a 30-second delay.

The default cap is **512 MiB**. While live, the dock warns when its estimate reaches **80%** of the cap, about **410 MiB** with the default. It suggests a shorter delay targeting **70%** of the cap at the current rate. The estimate includes packet metadata and uses the higher of the configured and recent encoded rates. Check the current buffer size in **Options → Dynamic Delay Diagnostics**. If the buffer reaches the cap, the stream stops and diagnostics show the reason. [How buffering works](docs/ARCHITECTURE.md)

## Compatibility

- **Verified on a local RTMP endpoint** with x264 and NVIDIA NVENC H.264, AAC, multiple audio tracks, recording and replay, and Twitch VOD track routing.
- **Verified on YouTube RTMPS** in both buffering modes. [Test results and replay](#unlisted-youtube-test)
- **Further validation is pending** for Twitch, Kick, Twitch VOD ingest, AMD AMF, and Intel Quick Sync.
- **This build targets** OBS Studio 33.0.3 on Windows 11 x64 with one H.264 video stream and AAC audio. Use that configuration with Enhanced Broadcasting turned off.

See the [test coverage and measured benchmarks](docs/VALIDATION.md).

## Build

Use an x64 Visual Studio 2026 developer shell with the Windows 11 SDK, CMake 3.28+, Ninja, Python 3.12, Git, and Inno Setup 6.7+ for the installer. From that shell, run the build script.

```powershell
./scripts/build.ps1 -ObsRoot 'C:\Program Files\obs-studio'
```

The script checks out the matching OBS source, verifies dependency archive hashes, runs CTest, and creates the DLL, ZIP, installer, and hashes under `dist`. Omit `-ObsRoot` to use the default installation or obtain the matching portable release. Use `-NoPackage` to compile and run unit tests without Inno Setup.

The [Windows x64 workflow](.github/workflows/windows.yml) builds, tests, and uploads packages for pushes and pull requests. [Contributing](CONTRIBUTING.md) · [Changelog](CHANGELOG.md) · [Third-party licenses](THIRD-PARTY.md)
