"""Verify that invalid holding media stops an active stream before new gameplay can be sent."""
import argparse
from pathlib import Path
import subprocess
import time
import uuid

from integration import OBS, color_runs


def exercise(args):
    obs = OBS(args.websocket_port, args.password)
    service = obs.request("GetStreamServiceSettings")
    endpoint = f"rtmp://127.0.0.1:{args.rtmp_port}/ingest"
    if service["streamServiceType"] != "rtmp_custom" or service["streamServiceSettings"]["server"] != endpoint:
        raise RuntimeError("Use only an isolated RTMP loopback test profile.")
    scene = obs.request("GetCurrentProgramScene")["currentProgramSceneName"]
    name = f"Fail-closed fixture {uuid.uuid4().hex[:8]}"
    obs.request("CreateInput", sceneName=scene, inputName=name, inputKind="color_source_v3",
                inputSettings={"color": 0xFF0000FF, "width": 640, "height": 360}, sceneItemEnabled=True)
    sink = subprocess.Popen(["ffmpeg", "-y", "-hide_banner", "-loglevel", "quiet", "-listen", "1",
                             "-i", f"{endpoint}/controlled-test-key", "-map", "0", "-c", "copy", str(args.capture)],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(0.4)
        obs.hotkey("start_stream")
        obs.await_stream()
        time.sleep(3)
        obs.hotkey("enable")
        time.sleep(0.3)
        obs.request("SetInputSettings", inputName=name, inputSettings={"color": 0xFF00FF00}, overlay=True)
        obs.await_stream(False)
        sink.wait(timeout=10)
        groups = color_runs(args.capture)
        if not groups or any(color == "green" for color, _ in groups):
            raise AssertionError(f"Unexpected program leakage after invalid holding media: {groups}")
        print(f"Invalid media stopped the stream without forwarding the new program: {groups}")
    finally:
        if obs.stream_active():
            obs.request("StopStream")
        if sink.poll() is None:
            sink.terminate()
            sink.wait(timeout=10)
        obs.request("RemoveInput", inputName=name)
        obs.connection.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--websocket-port", type=int, default=24455)
    parser.add_argument("--rtmp-port", type=int, default=21935)
    parser.add_argument("--password", default="isolated-obs-test")
    exercise(parser.parse_args())
