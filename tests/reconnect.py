"""Verify that autonomous RTMP reconnection rebuilds an active delay."""
import argparse
import subprocess
import time
import uuid
from pathlib import Path

from integration import OBS, color_runs, verify_timestamps


def exercise(args):
    obs = OBS(args.websocket_port, args.password)
    service = obs.request("GetStreamServiceSettings")
    server = f"rtmp://127.0.0.1:{args.rtmp_port}/ingest"
    if service["streamServiceType"] != "rtmp_custom" or service["streamServiceSettings"]["server"] != server:
        raise RuntimeError("Use the isolated RTMP loopback lab profile.")
    if obs.stream_active():
        raise RuntimeError("Stop the test profile's existing stream before running the test.")
    name = f"Reconnect fixture {uuid.uuid4().hex[:8]}"
    scene = obs.request("GetCurrentProgramScene")["currentProgramSceneName"]
    obs.request("CreateInput", sceneName=scene, inputName=name, inputKind="color_source_v3",
                inputSettings={"color": 0xFF0000FF, "width": 640, "height": 360}, sceneItemEnabled=True)
    args.capture.parent.mkdir(parents=True, exist_ok=True)

    def listen(destination):
        return subprocess.Popen(["ffmpeg", "-y", "-hide_banner", "-loglevel", "quiet", "-listen", "1",
                                 "-i", f"{server}/controlled-test-key", "-map", "0", "-c", "copy", str(destination)],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    sinks = []
    try:
        first = listen(args.capture.with_stem(args.capture.stem + "-interrupted"))
        sinks.append(first)
        time.sleep(0.4)
        obs.hotkey("start_stream")
        obs.await_stream()
        time.sleep(1.5)
        obs.hotkey("enable")
        time.sleep(args.seconds + 3)
        if not obs.stream_active():
            raise RuntimeError("The initial delayed stream stopped before the disconnect.")
        first.terminate()
        first.wait(timeout=10)
        obs.request("SetInputSettings", inputName=name, inputSettings={"color": 0xFFFF0000}, overlay=True)
        second = listen(args.capture)
        sinks.append(second)
        time.sleep(args.seconds + 7)
        if not obs.stream_active() or obs.request("GetStreamStatus")["outputReconnecting"]:
            raise RuntimeError("OBS did not reconnect to the loopback receiver.")
        obs.request("StopStream")
        obs.await_stream(False)
        second.wait(timeout=10)
    finally:
        if obs.stream_active():
            obs.request("StopStream")
        for sink in sinks:
            if sink.poll() is None:
                sink.terminate()
                sink.wait(timeout=10)
        obs.request("RemoveInput", inputName=name)
        obs.connection.close()

    verify_timestamps(args.capture, 1)
    groups = color_runs(args.capture)
    colors = [color for color, count in groups if count >= 4]
    if colors != ["black", "blue"] or groups[0][1] < (args.seconds - 0.5) * 10:
        raise AssertionError(f"Gameplay reached the new session before the delay refilled: {groups}")
    print(f"Reconnect kept gameplay behind the holding screen: {groups}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--websocket-port", type=int, default=24455)
    parser.add_argument("--rtmp-port", type=int, default=21935)
    parser.add_argument("--password", default="isolated-obs-test")
    parser.add_argument("--seconds", type=int, default=3)
    exercise(parser.parse_args())
