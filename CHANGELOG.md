# Changelog

## 1.0.0

Dynamic Delay 1.0 packages the plugin from 0.2.8 with no changes to streaming behavior. It targets OBS Studio 33.0.3 on Windows 11 x64 with H.264 video and AAC audio.

- Set delays from 1 to 300 seconds from the OBS dock. Keep the live program visible while buffering or use a holding screen with an optional countdown.
- Buffered audio and video stay in RAM. The dock warns about high estimated RAM usage and suggests a shorter delay when one is available.
- A four-second unlisted YouTube RTMPS test on 0.2.8 verified that video continued during buffering, replayed at normal speed, and jumped forward on return to live. OBS reported zero network-dropped frames during the transitions. Viewer audio-video sync was unmeasured.

Close OBS before installing. Start through **Docks → Dynamic Delay → Options → Start Streaming with Dynamic Delay**.

## 0.2.8

This release targets OBS Studio 33.0.3 on Windows 11 x64 with H.264 video and AAC audio. Close OBS before installing. To start a stream with the plugin, open the Dynamic Delay dock and select **Options → Start Streaming with Dynamic Delay**.

- The RAM warning suggests a shorter delay based on the current stream bitrate and RAM cap.
- Added a short OBS demo showing the delay and return-to-live transitions.
- Updated the GitHub README with dock screenshots, Windows downloads, a quick start, and a comparison of the two buffering modes.
- Added delay buffer RAM estimates by duration and combined stream bitrate.

## 0.2.7

- Added a native Options dropdown to the dock for plugin stream startup, the live-buffering setting, and diagnostics.

## 0.2.6

- Show when viewers are still live, when replay starts, and how far playback is behind live.
- Warn before enabling a delay estimated to use at least 80% of the RAM limit.

## 0.2.5

- Keep gameplay and audio live while the buffer fills, then replay the buffered program at normal speed. Canceling the fill keeps the live picture continuous.
- Added a Tools menu toggle for the holding-screen mode and its viewer countdown. An automatic reconnect still fills behind a holding screen.
- Added GitHub-hosted Windows x64 builds, test and package artifacts, and manual versioned releases.
- Added contribution and synchronization instructions. Package names now use the configured CMake project version.

## 0.2.4

- Added a native slider synchronized with the target field and presets. The dock accepts delays from 1 through 300 seconds in one-second steps.
- Locked the slider during buffering, delayed playback, and return to live.

## 0.2.3

- Flattened the dock and combined stream status with the effective delay readout.
- Restored rectangular OBS buttons, the standard checkbox, and OBS accent highlighting. The Enable button displays the selected duration.

## 0.2.2

- Blended the rounded controls with the active OBS palette and limited panel width in wide docks.

## 0.2.1

- Styled the dock as a rounded panel with a stepper-free target input and pill-shaped presets and action button.
- Adapted the reference styling to the active OBS light or dark theme.

## 0.2.0

- Rebuilt the dock as a compact native layout with a state indicator, an effective delay countdown, and one context-sensitive delay action.
- Added 15-, 30-, 60-, 120-, and 180-second presets. Target controls lock during an active delay.
- Moved stream startup and diagnostics to the OBS Tools menu.

## 0.1.3

- Redesigned the dock with an at-a-glance status panel and RAM meter, selected presets, and highlighted streaming actions.

## 0.1.2

- Removed the Extra audio mixes checkboxes from the dock. Existing saved mixes still apply.

## 0.1.1

- Added 15-, 20-, 30-, and 180-second delay presets alongside custom durations.
- Removed the RAM limit, holding screen, and media file controls from the dock. Existing saved values still apply.

## 0.1.0

- Registered a native H.264/AAC RTMP and RTMPS output using the OBS 33.0.3 sender.
- Added live, buffering, delayed, and keyframe-gated return-to-live operation with a bounded, reference-counted RAM FIFO.
- Added black, image, and video holding media with optional countdown and silence on each active AAC track.
- Added a native dock, OBS hotkeys, route selection, optional additional audio mixes, and reconnect handling.
- Added Windows CMake builds, automated tests, benchmark collection, ZIP packaging, and an Inno Setup installer.
