#!/usr/bin/env python3
"""Compare the cost of both clients with many bots playing on the screen.

Each client runs its internal server in solo; the bots are asked with
"/addbots N" in the chat (test/solo_client.py), more at each step. For each
quantity of bots, once they are all on the map:

  cpu     CPU seconds per second, whole process
  +bots   part of cpu added by the bots: cpu minus the one without bots
  fps     repaints per second as the client counts them. Not the same thing in
          both: qtcpu800x600 also counts its partial repaints, so never divide
          cpu by fps to compare them; read it to check that nothing starves
  rss     memory

The bots and the internal server are the same code in both clients, so the
difference is the front-end. Offscreen, so every frame is really painted and it
measures the CPU side, not the GPU driver (see benchmarkclientcpu.py). The
clients run one after the other, the median of --repeat runs is kept.

Local only, Release build. Start it on an idle machine.
"""
import argparse
import os
import shutil
import statistics
import subprocess
import sys
import time

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "test"))

import benchmark_helpers
import build_paths
import datapack_stage
import solo_client

BOTS = (0, 50, 100, 255)
DATAPACK = os.path.join(os.path.dirname(ROOT), "CatchChallenger-datapack")
NICE_PREFIX = ["nice", "-n", "19", "ionice", "-c", "3"]
CLIENTS = {
    "qtcpu800x600": ("client/qtcpu800x600", "CATCHCHALLENGER_BUILD_QTCPU800X600_SINGLEPLAYER"),
    "qtopengl": ("client", "CATCHCHALLENGER_BUILD_QTOPENGL_SINGLEPLAYER"),
}


def build(name):
    """Path of the Release binary with its datapack staged beside it."""
    source, solo = CLIENTS[name]
    path = build_paths.build_path("client/build/benchmark-bots-" + name)
    os.makedirs(path, exist_ok=True)
    for command in (["cmake", "-S", os.path.join(ROOT, source), "-B", path, "-DCMAKE_BUILD_TYPE=Release",
                     f"-D{solo}=ON", "-DCATCHCHALLENGER_NOAUDIO=ON"],
                    ["cmake", "--build", path, "-j", str(os.cpu_count() or 1)]):
        done = subprocess.run(NICE_PREFIX + command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        if done.returncode != 0:
            print(done.stdout.decode(errors="replace")[-3000:])
            raise SystemExit(f"{name} does not compile")
    link = os.path.join(path, "datapack", "internal")
    os.makedirs(os.path.dirname(link), exist_ok=True)
    if not os.path.islink(link):
        os.symlink(datapack_stage.staged_local(DATAPACK), link)
    return os.path.join(path, "catchchallenger")


def wait_bots(client, bots):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status = client.bots_status()
        if status is None:
            raise SystemExit("no answer to /addbots")
        if status["on_map"] == bots:
            return
        time.sleep(1)
    raise SystemExit(f"{bots} bots never reached the map: {status}")


def measure(client, seconds):
    fps = []
    start = time.monotonic()
    cpu = client.cpu_seconds()
    while time.monotonic() - start < seconds:
        time.sleep(1)
        fps.append(client.fps())
    if not client.alive() or None in fps:
        raise SystemExit("the client stopped answering")
    used = (client.cpu_seconds() - cpu) / (time.monotonic() - start)
    frames = statistics.mean(fps)
    return {"cpu": used, "fps": frames, "rss_mb": client.rss_mb()}


def run_client(name, binary, seconds):
    """{quantity of bots: metrics}"""
    run_dir = build_paths.build_path("client/build/run-benchmark-bots-" + name)
    if os.path.isdir(run_dir):
        shutil.rmtree(run_dir)
    os.makedirs(run_dir)
    client = solo_client.SoloClient(binary, run_dir)
    found = {}
    try:
        error = client.start(120)
        if error:
            raise SystemExit(f"{name}: {error}, see {client.log_path}")
        current = 0
        for bots in BOTS:
            if bots > current:
                client.send_chat(f"/addbots {bots - current}")
                current = bots
                wait_bots(client, bots)
            time.sleep(5)
            found[bots] = measure(client, seconds)
        errors = client.bots_status()["errors"]
        if errors:
            raise SystemExit(f"{name}: {errors} bot errors, the numbers are not usable")
    finally:
        client.stop()
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--comment", default="", help="stored verbatim with the results")
    parser.add_argument("--seconds", type=int, default=20, help="measured window for each quantity of bots")
    parser.add_argument("--repeat", type=int, default=3)
    arguments = parser.parse_args()

    binaries = {name: build(name) for name in CLIENTS}
    runs = {name: [] for name in CLIENTS}
    turn = 0
    while turn < arguments.repeat:
        for name, binary in binaries.items():
            runs[name].append(run_client(name, binary, arguments.seconds))
            print(f"run {turn + 1}/{arguments.repeat} {name} done", flush=True)
        turn += 1

    results = {name: {bots: {key: statistics.median(run[bots][key] for run in runs[name])
                             for key in runs[name][0][bots]} for bots in BOTS} for name in CLIENTS}
    print(f"\n{'client':<14}{'bots':>6}{'cpu s/s':>10}{'+bots':>8}{'fps':>8}{'rss MB':>8}")
    for name, by_bots in results.items():
        for bots, row in by_bots.items():
            print(f"{name:<14}{bots:>6}{row['cpu']:>10.3f}{row['cpu'] - by_bots[0]['cpu']:>8.3f}{row['fps']:>8.1f}{row['rss_mb']:>8.0f}")
    most = BOTS[-1]
    ratio = results["qtopengl"][most]["cpu"] / results["qtcpu800x600"][most]["cpu"]
    print(f"\n{most} bots: qtopengl uses {ratio:.2f}x the CPU of qtcpu800x600")

    path = os.path.join(ROOT, "benchmark", "results", "benchmarkclientbots", time.strftime("%Y%m%d-%H%M%S") + ".json")
    benchmark_helpers.write_record(path, {"comment": arguments.comment, "git": benchmark_helpers.git_sha(),
                                          "seconds": arguments.seconds, "repeat": arguments.repeat,
                                          "results": results})
    print("saved " + path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
