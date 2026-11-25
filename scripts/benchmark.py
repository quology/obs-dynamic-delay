"""Benchmark built-in and Dynamic Delay streaming against the same loopback receiver."""
import argparse
import csv
import json
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from integration import OBS

MODES = ("stock", "plugin_live", "plugin_delayed")


def gpu_sample():
    if not shutil.which("nvidia-smi"):
        return [None, None, None]
    command = ["nvidia-smi", "--query-gpu=utilization.gpu,utilization.encoder,memory.used",
               "--format=csv,noheader,nounits"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=4)
    if result.returncode or not result.stdout.strip():
        return [None, None, None]
    fields = result.stdout.splitlines()[0].split(",")
    return [float(field) if field.strip().isdigit() else None for field in fields]


def measure(obs, receiver, seconds, delay, mode, trial):
    sink = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-listen", "1",
                             "-i", receiver, "-map", "0", "-c", "copy", "-f", "null", "-"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(0.4)
        if mode == "stock":
            obs.request("StartStream")
        else:
            obs.hotkey("start_stream")
        obs.await_stream()
        if mode == "plugin_delayed":
            obs.hotkey("enable")
            time.sleep(delay + 3)
        else:
            time.sleep(3)
        records = []
        start = time.monotonic()
        run_until = start + seconds
        while time.monotonic() < run_until:
            stamp = time.monotonic()
            stats = obs.request("GetStats")
            stream = obs.request("GetStreamStatus")
            if not stream["outputActive"] or sink.poll() is not None:
                raise RuntimeError(f"{mode} stream ended during the benchmark")
            gpu, encoder, vram = gpu_sample()
            records.append({"mode": mode, "trial": trial, "elapsedSeconds": stamp - start,
                            "obsFps": stats["activeFps"], "renderMs": stats["averageFrameRenderTime"],
                            "cpuPercent": stats["cpuUsage"], "obsRssMiB": stats["memoryUsage"],
                            "gpuPercent": gpu, "encoderPercent": encoder, "gpuMemoryMiB": vram,
                            "renderSkipped": stats["renderSkippedFrames"],
                            "encodeSkipped": stats["outputSkippedFrames"],
                            "networkDropped": stream["outputSkippedFrames"], "networkBytes": stream["outputBytes"],
                            "networkCongestion": stream["outputCongestion"],
                            "networkReconnecting": stream["outputReconnecting"]})
            time.sleep(max(0, stamp + 1 - time.monotonic()))
        return records
    finally:
        if obs.stream_active():
            obs.request("StopStream")
            obs.await_stream(False)
        if sink.poll() is None:
            sink.terminate()
        sink.wait(timeout=10)


def game_frames(filename, process):
    samples = []
    with filename.open(encoding="utf-8-sig", newline="") as source:
        for row in csv.DictReader(source):
            if process and row.get("Application", "").casefold() != process.casefold():
                continue
            field = row.get("MsBetweenPresents", row.get("CPUFrameTime", ""))
            if field and field not in {"NA", "N/A"} and float(field) > 0:
                samples.append(float(field))
    if len(samples) < 100:
        raise ValueError(f"{filename} has fewer than 100 matching frame-time samples")
    worst = sorted(samples, reverse=True)[:max(1, len(samples) // 100)]
    return {"gameFrames": len(samples), "gameAverageFps": 1000 / statistics.mean(samples),
            "gameOnePercentLowFps": 1000 / statistics.mean(worst), "gameMeanFrameMs": statistics.mean(samples),
            "gameP99FrameMs": statistics.quantiles(samples, n=100)[98]}


def summarize(records, csv_files, game_process):
    means = ("obsFps", "renderMs", "cpuPercent", "obsRssMiB", "gpuPercent",
             "encoderPercent", "gpuMemoryMiB", "networkCongestion")
    differences = ("renderSkipped", "encodeSkipped", "networkDropped", "networkBytes")
    summary = {}
    for mode in MODES:
        rows = [row for row in records if row["mode"] == mode]
        trials = sorted({row["trial"] for row in rows})
        entry = {}
        for metric in means:
            values = [row[metric] for row in rows if row[metric] is not None]
            entry[metric] = round(statistics.mean(values), 3) if values else None
        for metric in differences:
            entry[metric] = sum(
                group[-1][metric] - group[0][metric] for group in
                ([row for row in rows if row["trial"] == trial] for trial in trials)
            )
        entry["networkReconnectingSamples"] = sum(row["networkReconnecting"] for row in rows)
        if mode in csv_files:
            entry.update(game_frames(csv_files[mode], game_process))
        summary[mode] = entry
    return summary


def benchmark(args):
    args.output.mkdir(parents=True, exist_ok=True)
    obs = OBS(args.websocket_port, args.password)
    stream = obs.request("GetStreamServiceSettings")
    base = f"rtmp://127.0.0.1:{args.rtmp_port}/ingest"
    if stream["streamServiceType"] != "rtmp_custom" or stream["streamServiceSettings"]["server"] != base:
        raise RuntimeError("Use an isolated OBS profile with the loopback RTMP test endpoint.")
    if obs.stream_active():
        raise RuntimeError("Stop the test profile's existing stream before starting the benchmark.")
    records = []
    try:
        for trial in range(args.trials):
            for index in range(len(MODES)):
                mode = MODES[(index + trial) % len(MODES)]
                print(f"Trial {trial + 1}: {mode}", flush=True)
                records.extend(measure(obs, f"{base}/controlled-test-key", args.seconds, args.delay, mode, trial))
    finally:
        obs.connection.close()
    with (args.output / "samples.csv").open("w", newline="", encoding="utf-8") as destination:
        writer = csv.DictWriter(destination, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    files = {mode: filename for mode in MODES if (filename := getattr(args, mode)) is not None}
    report = summarize(records, files, args.game_process)
    (args.output / "summary.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--seconds", type=int, default=30)
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--delay", type=int, default=3, help="The target already configured in the OBS dock.")
    parser.add_argument("--websocket-port", type=int, default=24455)
    parser.add_argument("--rtmp-port", type=int, default=21935)
    parser.add_argument("--password", default="isolated-obs-test")
    parser.add_argument("--game-process")
    for mode in MODES:
        parser.add_argument(f"--{mode.replace('_', '-')}", type=Path, help="PresentMon CSV for this condition")
    args = parser.parse_args()
    if args.seconds < 2 or args.trials < 1 or args.delay < 1:
        parser.error("Use at least two seconds, one trial, and a positive delay.")
    benchmark(args)
