# Dynamic Delay for OBS Studio

Switch an active OBS stream between live and delayed playback from a native dock. Set a delay from **1 to 300 seconds** using the slider, numeric input, or 15-, 30-, 60-, 120-, and 180-second presets.

**Windows 11 x64 · OBS Studio 33.0.3 · H.264/AAC · RTMP/RTMPS**

**[Download a Windows build](https://github.com/quology/obs-dynamic-delay/actions/workflows/windows.yml)** · [Quick start](#quick-start) · [What viewers see](#what-viewers-see) · [Compatibility](#compatibility)

<p>
  <img src="docs/images/dynamic-delay-dock.png" width="300" alt="Dynamic Delay dock with its delay slider, presets, and Options button">
  <img src="docs/images/dynamic-delay-options.png" width="271" align="top" alt="Options menu with stream startup, live buffering, and diagnostics commands">
</p>

## Install

1. Sign in to GitHub and open the latest successful **main** run under **Windows x64**. Download the **obs-dynamic-delay-windows-x64** artifact from the run's **Artifacts** section. [Windows builds](https://github.com/quology/obs-dynamic-delay/actions/workflows/windows.yml)
2. Extract the artifact and close OBS. Run the included Windows setup executable or use the installable Windows x64 ZIP inside the artifact. The setup executable is unsigned.
3. For ZIP installation, extract the `obs-dynamic-delay` folder into `C:\ProgramData\obs-studio\plugins`. Keep the `data` folder beside `obs-dynamic-delay.dll`. For portable OBS, use the `plugins` folder under the portable installation root. [OBS plugin locations](https://obsproject.com/kb/legacy-plugin-locations)

## Quick start

1. Open **Docks → Dynamic Delay**. In OBS Settings, configure an RTMP or RTMPS streaming service with one H.264 video encoder and AAC audio. Turn off OBS Stream Delay and Enhanced Broadcasting.
2. In the dock, choose **Options → Start Streaming with Dynamic Delay**. This selects the plugin for the session and uses your OBS service and encoder settings. Use the main OBS **Stop Streaming** button to end the stream.
3. Set your target delay. When the dock shows **Live**, click the enable button for that duration, such as **Enable 30s Delay**. **Behind live** shows the effective delay once buffered playback begins.
4. Use **Cancel Buffering** during the fill or **Return to Live** during playback. Both discard the queued footage. Returning from delayed playback switches to the current program at the next compatible keyframe.

Find the start, enable, return, and toggle shortcuts in **Settings → Hotkeys**. Use **Options → Dynamic Delay Diagnostics** for connection details, RAM usage, and errors. [Troubleshooting](docs/TROUBLESHOOTING.md)

## What viewers see

| Buffering mode | While a 30-second buffer fills | When the delay begins |
| --- | --- | --- |
| **Keep Gameplay Live While Buffering** on by default | Viewers keep seeing and hearing the live program. The dock shows **Still live** and counts down to the replay. | The stream jumps back and plays the buffered program at normal speed. Viewers see the first stretch twice. |
| **Keep Gameplay Live While Buffering** off | Viewers see a silent holding screen. Turn on **Show countdown to viewers** to show the seconds remaining. | The buffered program starts playing at normal speed. |

Turn off **Keep Gameplay Live While Buffering** in **Options** before enabling delay if you want to hide gameplay during the fill. The plugin sends through the same stream connection. OBS encodes gameplay once, and the plugin keeps the compressed audio and video in RAM only while delay is enabled. The platform's usual playback latency still applies.

While live, the dock warns when the selected target is estimated to use at least **80%** of the RAM cap. It accounts for active audio tracks, packet overhead, and the higher of configured and recent encoded rates. The cap defaults to **512 MiB**. If the buffer reaches the cap, the stream stops and diagnostics show the reason. A one- or two-second keyframe interval helps the switches respond quickly. [How buffering works](docs/ARCHITECTURE.md)

## Compatibility

- **Verified on a local RTMP endpoint** with x264 and NVIDIA NVENC H.264, AAC, multiple audio tracks, recording and replay, and Twitch VOD track routing.
- **Production validation is pending** for Twitch, YouTube, Kick, RTMPS ingest, Twitch VOD ingest, AMD AMF, and Intel Quick Sync.
- **This build targets** OBS Studio 33.0.3 on Windows 11 x64 with one H.264 video stream and AAC audio. Use that configuration with Enhanced Broadcasting turned off.

See the [test coverage and measured benchmarks](docs/VALIDATION.md).

## Build

Use an x64 Visual Studio 2026 developer shell with the Windows 11 SDK, CMake 3.28+, Ninja, Python 3.12, Git, and Inno Setup 6.7+ for the installer. From that shell, run the build script.

```powershell
./scripts/build.ps1 -ObsRoot 'C:\Program Files\obs-studio'
```

The script checks out the matching OBS source, verifies dependency archive hashes, runs CTest, and creates the DLL, ZIP, installer, and hashes under `dist`. Omit `-ObsRoot` to use the default installation or obtain the matching portable release. Use `-NoPackage` to compile and run unit tests without Inno Setup.

The [Windows x64 workflow](.github/workflows/windows.yml) builds, tests, and uploads packages for pushes and pull requests. [Contributing](CONTRIBUTING.md) · [Changelog](CHANGELOG.md) · [Third-party licenses](THIRD-PARTY.md)
