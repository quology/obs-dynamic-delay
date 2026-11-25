# Dynamic Delay for OBS Studio

Dynamic Delay is a Windows x64 OBS plugin for switching an RTMP or RTMPS stream between live and delayed playback. The streaming encoder continues to encode the OBS program once. The plugin starts retaining compressed packets when you enable the selected delay and releases the FIFO when you select **Return to Live**.

This build targets OBS Studio 33.0.3 on Windows 11 x64. Loopback coverage and unverified configurations are listed in [Validation](docs/VALIDATION.md).

## Install and stream

1. Quit OBS. Run the Windows installer or extract the ZIP so the file lands at `C:\ProgramData\obs-studio\plugins\obs-dynamic-delay\obs-dynamic-delay.dll`. Keep `data` alongside the DLL. For portable OBS, extract the same folder under `plugins` in the portable installation root. [OBS plugin locations](https://obsproject.com/kb/legacy-plugin-locations)
2. Open OBS and select **Docks → Dynamic Delay**. Configure the streaming service and H.264/AAC encoders in OBS Settings. Turn off built-in Stream Delay and Enhanced Broadcasting.
3. In the dock, choose a 15-, 30-, 60-, 120-, or 180-second preset, or set a delay from 1 through 300 seconds using the slider or numeric field.
4. In the Dynamic Delay dock, select **Options → Start Streaming with Dynamic Delay**. The plugin selects the output for that OBS streaming session and uses your current service and stream settings. OBS's main **Stop Streaming** button works for the session.
5. When the dock reports **Live**, click the Enable button for your selected duration, such as **Enable 30s Delay**. **Still live** means viewers keep seeing and hearing the current program. **Replay starts in** counts down to the switch, then **Behind live** shows the effective delay. For footage that must stay private immediately, turn off **Options → Keep Gameplay Live While Buffering** before enabling delay. That mode shows a silent holding screen, with an optional **Show countdown to viewers** overlay.
6. **Cancel Buffering** discards the queue. When gameplay is already live during the fill, it continues without a switch. **Return to Live** during delayed playback skips the queue and switches at the next eligible keyframe.
7. In **Settings → Hotkeys**, configure the Dynamic Delay actions for enable, return, toggle, or starting a plugin stream.

The standard **Start Streaming** button uses the output selected by your OBS service. Use the dock's Options command or the Dynamic Delay start hotkey to select the plugin for a new session. Open **Options → Dynamic Delay Diagnostics** for connection details, RAM usage, and errors. The plugin uses the tracks OBS attaches, including the Twitch VOD track when configured.

For ordinary use, a 1- or 2-second stream keyframe interval keeps switches responsive. While live, the dock warns when the selected target is estimated to use at least 80% of the RAM cap. The estimate uses the higher of configured bitrate and recent encoded packet rate, includes active audio tracks and packet overhead, and can change with bitrate. At 8 Mb/s aggregate video and audio, five minutes of compressed data occupies about 286 MiB before accounting for packet metadata and bitrate peaks. The RAM cap stops the stream if it is reached, and the diagnostics window displays the reason. New installations use a 512 MiB cap. The default holding screen is black, and existing saved RAM and holding media settings still apply.

## Build

Use an x64 Visual Studio 2026 developer shell with the Windows 11 SDK, CMake 3.28+, Ninja, Python 3.12, Git, and Inno Setup 6.7+ for the installer. Run:

```powershell
./scripts/build.ps1 -ObsRoot 'C:\Program Files\obs-studio'
```

The script checks out the matching OBS source, verifies dependency archive hashes, builds and runs CTest, and emits a DLL, ZIP, installer, and hashes under `dist`. Omit `-ObsRoot` to use the default installation or obtain the matching portable release. Use `-NoPackage` for compilation and unit tests without Inno Setup. The bundled installer is unsigned.

The [Windows x64 workflow](.github/workflows/windows.yml) builds, runs CTest, and uploads the Windows packages for each push and pull request. See [contributing](CONTRIBUTING.md) for the development and release process.

See [architecture](docs/ARCHITECTURE.md), [controlled testing and benchmarks](docs/VALIDATION.md), [troubleshooting](docs/TROUBLESHOOTING.md), [changelog](CHANGELOG.md), and [license information](THIRD-PARTY.md).
