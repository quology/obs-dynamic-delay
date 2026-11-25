"""Exercise the real OBS dock hotkeys and native RTMP output against a loopback receiver."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import time
import uuid

from websockets.sync.client import connect


def auth(password, salt, challenge):
    secret = base64.b64encode(hashlib.sha256((password + salt).encode()).digest())
    return base64.b64encode(hashlib.sha256(secret + challenge.encode()).digest()).decode()


class OBS:
    def __init__(self, port, password):
        self.connection = connect(f"ws://127.0.0.1:{port}", open_timeout=5)
        self.serial = 0
        hello = json.loads(self.connection.recv(timeout=5))
        options = {"rpcVersion": 1, "eventSubscriptions": 0}
        if authentication := hello["d"].get("authentication"):
            options["authentication"] = auth(password, **authentication)
        self.connection.send(json.dumps({"op": 1, "d": options}))
        if json.loads(self.connection.recv(timeout=5))["op"] != 2:
            raise RuntimeError("OBS WebSocket refused the handshake.")

    def request(self, name, **options):
        self.serial += 1
        self.connection.send(json.dumps({"op": 6, "d": {
            "requestType": name, "requestId": str(self.serial), "requestData": options
        }}))
        response = json.loads(self.connection.recv(timeout=10))["d"]
        if not response["requestStatus"]["result"]:
            raise RuntimeError(f"{name}: {response['requestStatus']}")
        return response.get("responseData", {})

    def hotkey(self, name):
        self.request("TriggerHotkeyByName", hotkeyName=f"dynamic_delay.{name}")

    def stream_active(self):
        return self.request("GetStreamStatus")["outputActive"]

    def await_stream(self, active=True):
        self.await_output("GetStreamStatus", active)

    def await_output(self, request, active=True):
        end = time.monotonic() + 10
        while self.request(request)["outputActive"] != active:
            if time.monotonic() >= end:
                raise RuntimeError(f"{request} timed out waiting for active={active}")
            time.sleep(0.15)


def tool(command, **options):
    return subprocess.run(command, check=True, capture_output=True, **options).stdout


def probe(capture):
    return json.loads(tool(["ffprobe", "-v", "error", "-show_streams", "-show_packets",
                            "-of", "json", str(capture)]))


def verify_timestamps(capture, audio_tracks, max_gap=None):
    information = probe(capture)
    tracks = information["streams"]
    if [s["codec_name"] for s in tracks].count("h264") != 1:
        raise AssertionError("Expected one H.264 stream")
    if [s["codec_name"] for s in tracks].count("aac") != audio_tracks:
        raise AssertionError(f"Expected {audio_tracks} AAC tracks")
    last = {}
    ranges = {}
    for packet in information["packets"]:
        if int(packet["size"]) == 0:
            continue
        stream = packet["stream_index"]
        dts = int(packet["dts"])
        if dts < last.get(stream, dts):
            raise AssertionError(f"DTS regression on stream {stream}: {dts} after {last[stream]}")
        timestamp = float(packet["dts_time"])
        if stream not in ranges:
            ranges[stream] = [timestamp, None]
        previous = ranges[stream][1]
        if max_gap is not None and previous is not None and timestamp - previous > max_gap:
            raise AssertionError(f"Gap of {timestamp - previous:.3f}s on stream {stream}")
        ranges[stream][1] = timestamp
        last[stream] = dts
    if len(ranges) != audio_tracks + 1:
        raise AssertionError("A track did not deliver packets")
    ends = [end for _, end in ranges.values()]
    if max(ends) - min(ends) > 0.5:
        raise AssertionError(f"Track endpoints are too far apart: {ranges}")
    print(f"Monotonic DTS and synchronized track endpoints: {ranges}", flush=True)


def color_runs(capture):
    rgb = tool(["ffmpeg", "-v", "error", "-xerror", "-i", str(capture), "-an",
                "-vf", "fps=10,scale=1:1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"])
    palette = {"red": (255, 0, 0), "green": (0, 255, 0), "blue": (0, 0, 255),
               "black": (0, 0, 0), "yellow": (255, 255, 0), "white": (255, 255, 255)}
    groups = []
    for index in range(0, len(rgb), 3):
        color = min(palette, key=lambda key: sum((a - b) ** 2 for a, b in zip(palette[key], rgb[index:index+3])))
        if not groups or groups[-1][0] != color:
            groups.append([color, 0])
        groups[-1][1] += 1
    return groups


def verify_picture(capture, holding, seconds, verify_seek=False, live_while_buffering=False):
    groups = color_runs(capture)
    print(f"Decoded color runs at 10 samples/s: {groups}", flush=True)
    meaningful = [(name, count) for name, count in groups if count >= 4]
    sequence = [name for name, _ in meaningful]
    expected = (["red", "yellow", "green", "blue", "green", "blue", "white"] if live_while_buffering
                else ["red", holding, "green", "blue", "white"])
    if sequence != expected:
        raise AssertionError(f"Expected {expected}, received {sequence}")
    if live_while_buffering:
        replay_delay = (meaningful[3][1] + meaningful[4][1]) / 10
        if abs(replay_delay - seconds) > 0.3:
            raise AssertionError(f"Blue gameplay replayed after {replay_delay:.1f}s, expected {seconds}s")
        if any(color == "black" for color, _ in groups):
            raise AssertionError("A holding frame appeared during live buffering.")
        print(f"Gameplay continued through the fill and replayed {replay_delay:.1f}s later.", flush=True)
        return
    holding_samples = meaningful[1][1]
    if not (seconds - 0.3) * 10 <= holding_samples <= (seconds + 2) * 10:
        raise AssertionError(f"Unexpected holding duration: {holding_samples / 10:.1f}s")
    if verify_seek:
        seek = (meaningful[0][1] + min(5, holding_samples // 3)) / 10
        tool(["ffmpeg", "-v", "error", "-xerror", "-ss", str(seek), "-i", str(capture),
              "-an", "-t", "0.5", "-f", "null", "-"])
        print("The holding stream also decoded when starting at a mid-hold seek point.", flush=True)


def exercise(args):
    args.capture.parent.mkdir(parents=True, exist_ok=True)
    obs = OBS(args.websocket_port, args.password)
    service = obs.request("GetStreamServiceSettings")
    expected_server = f"rtmp://127.0.0.1:{args.rtmp_port}/ingest"
    service_settings = service["streamServiceSettings"]
    local_service = service["streamServiceType"] == "rtmp_custom" or (
        service["streamServiceType"] == "rtmp_common" and service_settings.get("service") == "Twitch")
    if not local_service or service_settings["server"] != expected_server:
        raise RuntimeError("Integration tests require an OBS profile connected only to the loopback test receiver.")
    scene = obs.request("GetCurrentProgramScene")["currentProgramSceneName"]
    name = f"Dynamic Delay fixture {uuid.uuid4().hex[:8]}"
    obs.request("CreateInput", sceneName=scene, inputName=name, inputKind="color_source_v3",
                inputSettings={"color": 0xFF0000FF, "width": 640, "height": 360}, sceneItemEnabled=True)

    def color(value):
        obs.request("SetInputSettings", inputName=name, inputSettings={"color": value}, overlay=True)

    with args.capture.with_suffix(".receiver.log").open("wb") as log:
        sink = subprocess.Popen(["ffmpeg", "-y", "-hide_banner", "-loglevel", "warning", "-listen", "1",
                                 "-i", f"{expected_server}/controlled-test-key", "-map", "0",
                                 "-c", "copy", "-f", "flv", str(args.capture)], stdout=log, stderr=log)
        try:
            time.sleep(0.4)
            obs.hotkey("start_stream")
            obs.await_stream()
            print("Native output connected", flush=True)
            if args.recording_replay:
                obs.request("StartRecord")
                obs.request("StartReplayBuffer")
            time.sleep(2)
            if args.live_while_buffering:
                # Cancel one fill, then show green and blue live before playing them again.
                obs.hotkey("enable")
                color(0xFF00FFFF)
                time.sleep(1.4)
                obs.hotkey("live")
                time.sleep(0.7)
                color(0xFF00FF00)
                time.sleep(0.25)
                obs.hotkey("enable")
                time.sleep(args.seconds - 0.85)
                color(0xFFFF0000)
            else:
                obs.hotkey("enable")
                time.sleep(0.25)
                color(0xFF00FF00)
                time.sleep(args.seconds + 2.5)
                color(0xFFFF0000)
            time.sleep(args.seconds + 2)
            if args.recording_replay:
                for status in ("GetRecordStatus", "GetReplayBufferStatus"):
                    if not obs.request(status)["outputActive"]:
                        raise AssertionError(f"{status} ended during delayed streaming")
            obs.hotkey("live")
            time.sleep(0.15)
            color(0xFFFFFFFF)
            time.sleep(2)
            obs.request("StopStream")
            obs.await_stream(False)
            if args.recording_replay:
                obs.request("StopReplayBuffer")
                obs.await_output("GetReplayBufferStatus", False)
                recording = Path(obs.request("StopRecord")["outputPath"])
                obs.await_output("GetRecordStatus", False)
                colors = [color for color, count in color_runs(recording) if count >= 4]
                expected = ["red", "green", "blue", "white"]
                if args.live_while_buffering:
                    expected.insert(1, "yellow")
                if colors != expected:
                    raise AssertionError(f"Recording did not independently retain live program: {colors}")
            result = sink.wait(timeout=10)
            if result and not args.capture.exists():
                raise RuntimeError(f"Receiver failed, see {args.capture.with_suffix('.receiver.log')}")
        finally:
            if obs.stream_active():
                obs.request("StopStream")
            if args.recording_replay:
                for status, stop in (("GetRecordStatus", "StopRecord"), ("GetReplayBufferStatus", "StopReplayBuffer")):
                    if obs.request(status)["outputActive"]:
                        obs.request(stop)
            if sink.poll() is None:
                sink.terminate()
                sink.wait(timeout=10)
            obs.request("RemoveInput", inputName=name)
            obs.connection.close()
    verify_timestamps(args.capture, args.audio_tracks, max_gap=0.3 if args.live_while_buffering else None)
    verify_picture(args.capture, args.holding_color, args.seconds, args.verify_seek, args.live_while_buffering)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--websocket-port", type=int, default=24455)
    parser.add_argument("--rtmp-port", type=int, default=21935)
    parser.add_argument("--password", default="isolated-obs-test")
    parser.add_argument("--seconds", type=int, default=3)
    parser.add_argument("--holding-color", choices=("black", "yellow"), default="black")
    parser.add_argument("--audio-tracks", type=int, default=1)
    parser.add_argument("--recording-replay", action="store_true")
    parser.add_argument("--verify-seek", action="store_true")
    parser.add_argument("--live-while-buffering", action="store_true")
    args = parser.parse_args()
    if args.live_while_buffering and args.seconds < 2:
        parser.error("The live-buffering fixture needs at least two seconds of delay.")
    exercise(args)
