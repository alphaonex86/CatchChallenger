#!/usr/bin/env python3
"""
testingsolobots.py — bots playing into the internal server of both clients.

The bots are asked as a player does, "/addbots 255" in the chat, through the
automation channel. For each client, alone and open to LAN, for PLAY_SECONDS:
every bot reaches the map, they keep walking/fighting/chatting, sessions end and
come back, one answers to the player, the client keeps drawing, and no bot nor
client nor server reports an error, a kick or a flood. Open to LAN, a second
process brings players over TCP, twice with the same accounts: the second time
only works if the server forgot the first ones.

Also: the Qt-free fleet against server-cli (regression of the fight started at a
teleporter destination, seen as "Try use skill when not in fight" kicks), the chat
flood kicked by the internal server, and the light clients built with CATCHCHALLENGER_BOTS=OFF.
"""
import sys
sys.dont_write_bytecode = True

import faulthandler
import json
import os
import re
import shutil
import signal
import subprocess
import threading
import time

import diagnostic
import wall_cap
wall_cap.arm()
import build_paths
import cleanup_helpers
import cmake_helpers
import datapack_stage
import failed_cases as _fc
import log_check
import phase_timer
import process_helpers
import solo_client
from cmd_helpers import clamp_local

build_paths.ensure_root()

DIAG = diagnostic.parse_diag_args()
SUFFIX = diagnostic.build_dir_suffix(DIAG)
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NPROC = str(os.cpu_count() or 1)
SCRIPT_NAME = os.path.basename(__file__)

faulthandler.enable()
faulthandler.dump_traceback_later(wall_cap.cap_for(SCRIPT_NAME) + 10, exit=False)
faulthandler.register(signal.SIGUSR1)

with open(os.path.join(os.path.expanduser("~"), ".config", "catchchallenger-testing",
                       "config.json"), encoding="utf-8") as _f:
    DATAPACK = json.load(_f)["paths"]["datapacks"][0]

BOTS = 255
PLAY_SECONDS = 300
SAMPLE_SECONDS = 10
ON_MAP_TIMEOUT = 90
LAN_BOTS = 8
LAN_SECONDS = 60
FLEET_BOTS = 500
FLEET_SECONDS = 90
SERVER_PORT = 42539
COMPILE_TIMEOUT = 900
NICE_PREFIX = ["nice", "-n", "19", "ionice", "-c", "3"]

CLIENTS = {
    "qtcpu800x600": ("client/qtcpu800x600/qtcpu800x600.pro", "catchchallenger",
                     "CATCHCHALLENGER_BUILD_QTCPU800X600_SINGLEPLAYER"),
    "qtopengl": ("client/catchchallenger.pro", "catchchallenger",
                 "CATCHCHALLENGER_BUILD_QTOPENGL_SINGLEPLAYER"),
}
# same build as testingbots, testingserver...: not ours to delete
SHARED_SERVER_BUILD = "server/cli/build/testing-filedb"
RUN_ROOT = build_paths.build_path("client/build/run-solobots" + SUFFIX)

C_GREEN = "\033[92m"; C_RED = "\033[91m"; C_CYAN = "\033[96m"; C_RESET = "\033[0m"
results = []
_lock = threading.Lock()


def log_info(msg):
    print(f"{phase_timer.t()} {C_CYAN}[INFO]{C_RESET} {msg}", flush=True)


def _log_result(name, ok, detail):
    with _lock:
        results.append((name, ok, detail))
        tag = f"{C_GREEN}[PASS]" if ok else f"{C_RED}[FAIL]"
        print(f"{phase_timer.t()} {tag}{C_RESET} {name}  {detail}", flush=True)
        phase_timer.record_event("pass" if ok else "fail", name, ok=ok, dt=0, detail=detail)


def log_pass(name, detail=""):
    _log_result(name, True, detail)


def log_fail(name, detail=""):
    _log_result(name, False, detail)


def check(name, problems, detail=""):
    if problems:
        log_fail(name, "; ".join(problems))
    else:
        log_pass(name, detail)


def ensure_dir(path):
    os.makedirs(path, exist_ok=True)


def run_cmd(args, cwd, timeout=COMPILE_TIMEOUT, env=None):
    diagnostic.record_cmd(NICE_PREFIX + list(args), cwd)
    try:
        p = subprocess.run(NICE_PREFIX + list(args), cwd=cwd, timeout=clamp_local(timeout),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, check=False)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return -1, f"TIMEOUT after {timeout}s"


def build(pro, binary, build_dir, label, defines=()):
    """Path of the binary, None if it does not compile."""
    path = build_paths.build_path(build_dir + SUFFIX)
    if path != build_paths.build_path(SHARED_SERVER_BUILD + SUFFIX):
        cleanup_helpers.register_build_dir(path)
    ok = cmake_helpers.build_project(
        os.path.join(ROOT, pro), path, label, root=ROOT, nproc=NPROC, log_info=log_info,
        log_pass=log_pass, log_fail=log_fail, ensure_dir=ensure_dir, run_cmd=run_cmd,
        diag=DIAG, diag_module=diagnostic, extra_defines=list(defines))
    return os.path.join(path, binary) if ok else None


def stop_client(client):
    """Clean quit of the client; the problems found."""
    code = client.stop()
    if code == 0:
        return []
    return [f"exit {code} instead of a clean quit, see {client.log_path}"]


def new_run_dir(name):
    path = os.path.join(RUN_ROOT, name)
    if os.path.isdir(path):
        shutil.rmtree(path)
    os.makedirs(path)
    return path


def play_line(output):
    """The counters of the final PLAY line of bot-bench, {} when it is missing."""
    lines = re.findall(r"^PLAY (.*)$", output, re.M)
    return {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", lines[-1])} if lines else {}


def run_fleet(bot_bin, port, bots, seconds, login, log_path, datapack=None):
    """bot-bench --play over TCP. Returns (problems, counters)."""
    args = diagnostic.runtime_wrapper(DIAG) + [
        bot_bin, "--host", "127.0.0.1", "--port", str(port), "--bots", str(bots),
        "--login", login, "--pass", login, "--datapack", datapack or datapack_stage.staged_local(DATAPACK),
        "--play", "--seconds", str(seconds)]
    diagnostic.record_cmd(args, os.path.dirname(bot_bin))
    with open(log_path, "wb") as log:
        try:
            code = subprocess.run(args, stdout=log, stderr=subprocess.STDOUT, check=False,
                                  timeout=clamp_local(seconds + 120),
                                  preexec_fn=process_helpers.setsid_and_pdeathsig).returncode
        except subprocess.TimeoutExpired:
            code = "timeout"
    with open(log_path, encoding="utf-8", errors="replace") as log:
        counters = play_line(log.read())
    problems = log_check.problems(log_path)
    if code != 0:
        problems.append(f"bot-bench exit {code} ({log_path})")
    if counters.get("on_map", 0) < bots:
        problems.append(f"{counters.get('on_map', 0)}/{bots} on the map")
    return problems, counters


def lan_players(client, bot_bin, run_dir, problems):
    """Players from another process, the same accounts twice."""
    port = client.lan_port()
    if port is None:
        problems.append("not listening after OPENTOLAN")
        return
    for turn in ("first", "second"):
        found, counters = run_fleet(bot_bin, port, LAN_BOTS, LAN_SECONDS, "lan",
                                    os.path.join(run_dir, f"lan-{turn}.log"))
        problems += [f"LAN {turn}: {p}" for p in found]
        log_info(f"LAN {turn}: {counters}")


def sample_bots(client, samples, problems, day_night):
    """Follow the bots for PLAY_SECONDS; the counters end into samples. day_night: change it
    at each sample, a player not in sync with the server is kicked at its next wild fight."""
    deadline = time.monotonic() + PLAY_SECONDS
    night = None
    while time.monotonic() < deadline and client.alive() and not problems:
        time.sleep(SAMPLE_SECONDS)
        if day_night:
            night = not night
            client.send_chat("/setevent day " + ("night" if night else "day"))
        status = client.bots_status()
        if status is None:
            problems.append("no answer to /addbots")
        else:
            status["fps"] = client.fps()
            samples.append(status)
            if status["errors"] > 0:
                problems.append(f"bot error: {status['last_error']}")
            if len(samples) > 1 and status["steps"] <= samples[-2]["steps"]:
                problems.append(f"the bots stand still at {status['steps']} steps")
            if not status["fps"]:
                problems.append("the client does not draw")


def wait_all_on_map(client):
    """Seconds needed by the fleet, None when it did not come."""
    start = time.monotonic()
    while time.monotonic() - start < diagnostic.scale_timeout(DIAG, ON_MAP_TIMEOUT):
        status = client.bots_status()
        if status is None:
            return None
        if status["on_map"] == BOTS:
            return time.monotonic() - start
        time.sleep(0.5)
    return None


def ask_a_bot(client):
    """The player says something, a bot has to answer with its rules. Each bot draws
    if it answers (one by message on average), so ask again."""
    client.get_chat()
    question = 0
    while question < 10:
        client.send_chat(f"are you a bot? {question}")
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            for line in client.get_chat():
                if re.search(r"Bot here|I am a bot|A bot, yes", line):
                    return line
            time.sleep(0.5)
        question += 1
    return None


def fights_at_night(log_text):
    night = re.findall(r"event 0 changed to 1\n(.*?)(?=event 0 changed to 0\n|\Z)", log_text, re.S)
    return sum(part.count("is in front of wild monster") for part in night)


def play_case(client_name, binary, lan, bot_bin):
    name = f"{client_name} {'open to LAN' if lan else 'solo'} {BOTS} bots {PLAY_SECONDS}s"
    run_dir = new_run_dir(f"{client_name}-{'lan' if lan else 'solo'}")
    client = solo_client.SoloClient(binary, run_dir, wrapper=diagnostic.runtime_wrapper(DIAG),
                                    env=diagnostic.runtime_env(DIAG))
    diagnostic.record_cmd(client.args, run_dir)
    problems = []
    samples = []
    detail = ""
    error = client.start(clamp_local(diagnostic.scale_timeout(DIAG, ON_MAP_TIMEOUT)))
    if error:
        problems.append(error)
    else:
        if lan and not client.command("OPENTOLAN", "OK OPENTOLAN"):
            problems.append("no answer to OPENTOLAN")
        client.send_chat(f"/addbots {BOTS}")
        on_map = wait_all_on_map(client)
        if on_map is None:
            problems.append(f"the {BOTS} bots did not reach the map: {client.bots_status()}")
        else:
            answer = ask_a_bot(client)
            if answer is None:
                problems.append("no bot answered to the player")
            lan_problems = []
            thread = threading.Thread(target=lan_players,
                                      args=(client, bot_bin, run_dir, lan_problems))
            if lan:
                thread.start()
            sample_bots(client, samples, problems, not lan)  # open to LAN: no more admin
            if lan:
                thread.join()
            problems += lan_problems
            detail = f"on map in {on_map:.0f}s, answer: {answer}"
    if samples and not problems:
        last = samples[-1]
        detail += (f", steps={last['steps']} fights={last['fights']} chats={last['chats']} "
                   f"reconnects={last['reconnects']} events={last['events']} fps={min(s['fps'] for s in samples)}")
        problems += [f"no {key} in {PLAY_SECONDS}s" for key in ("fights", "chats", "reconnects")
                     if last[key] == 0]
        with open(client.log_path, encoding="utf-8", errors="replace") as log:
            log_text = log.read()
        seen = log_text.count("event 0 changed to ")
        if not lan and fights_at_night(log_text) == 0:
            problems.append("no wild fight at night: the grass without night monsters has to keep the ones of the day")
        if not lan and (seen < len(samples) - 1 or last["events"] < seen * BOTS / 2):
            problems.append(f"day/night changed {len(samples)} times, seen {seen} times by the "
                            f"player, {last['events']} by the {BOTS} bots")
    if not client.alive():
        problems.append("the client died")
    problems += stop_client(client)
    problems += log_check.problems(client.log_path)
    check(name, problems, detail)


def fleet_case(server_bin, bot_bin, maincode, port):
    problems, counters, log_path = play_on_server(server_bin, bot_bin, maincode, port, "server-cli-" + maincode,
                                                  FLEET_BOTS, FLEET_SECONDS)
    if maincode == "test" and counters.get("fights", 0) == 0:
        problems.append("no fight: the regression was not exercised")
    if counters.get("events", 0) < FLEET_BOTS / 2:
        problems.append("the day/night change of each minute did not reach the bots")
    check(f"server-cli {maincode} {FLEET_BOTS} bots {FLEET_SECONDS}s", problems + log_check.problems(log_path),
          str(counters))


def play_on_server(server_bin, bot_bin, maincode, port, run_name, bots, seconds, datapack=None):
    """Bots playing on a new server. Returns (problems, counters, log of the server)."""
    datapack = datapack or datapack_stage.staged_local(DATAPACK)
    run_dir = new_run_dir(run_name)
    shutil.copy2(server_bin, run_dir)
    os.symlink(datapack, os.path.join(run_dir, "datapack"))
    with open(os.path.join(run_dir, "server-properties.xml"), "w", encoding="utf-8") as conf:
        conf.write('<?xml version="1.0"?>\n<configuration>\n'
                   f'    <server-port value="{port}"/>\n    <server-ip value=""/>\n'
                   '    <automatic_account_creation value="true"/>\n'
                   f'    <max-players value="{bots + 100}"/>\n'
                   f'    <content><mainDatapackCode value="{maincode}"/></content>\n'
                   '    <programmedEvent><day><day><cycle value="2"/></day><night><cycle value="2"/>'
                   '<offset value="1"/></night></day></programmedEvent>\n'
                   '</configuration>\n')
    log_path = os.path.join(run_dir, "server.log")
    problems = []
    counters = {}
    with open(log_path, "wb") as log:
        server = subprocess.Popen(diagnostic.runtime_wrapper(DIAG) +
                                  [os.path.join(run_dir, os.path.basename(server_bin))],
                                  cwd=run_dir, stdout=log, stderr=subprocess.STDOUT,
                                  preexec_fn=process_helpers.setsid_and_pdeathsig)
    bound = False
    deadline = time.monotonic() + clamp_local(diagnostic.scale_timeout(DIAG, 60))
    while not bound and time.monotonic() < deadline and server.poll() is None:
        with open(log_path, "rb") as log:
            bound = b"correctly bind" in log.read()
        time.sleep(0.2)
    if bound:
        problems, counters = run_fleet(bot_bin, port, bots, seconds, "fleet",
                                       os.path.join(run_dir, "bots.log"), datapack)
        if server.poll() is not None:
            problems.append(f"the server exited with {server.returncode}")
    else:
        problems.append(f"the server does not listen, see {log_path}")
    server.kill()
    server.wait()
    return problems, counters, log_path


def flood_case(client_name, binary):
    """The internal server kicks a chat flood as server-cli does: 10 messages, slower
    than the 20 ms at which its counters were once reset."""
    client = solo_client.SoloClient(binary, new_run_dir(client_name + "-flood"))
    problems = []
    error = client.start(clamp_local(ON_MAP_TIMEOUT))
    if error:
        problems.append(error)
    else:
        sent = 0
        kicked = False
        while sent < 10 and not kicked:
            client.send_chat(f"flood {sent}")
            time.sleep(0.15)
            sent += 1
            with open(client.log_path, encoding="utf-8", errors="replace") as log:
                kicked = "Too many chat in sort time" in log.read()
        if not kicked:
            problems.append("10 messages in 1.5s are not seen as a flood")
    problems += stop_client(client)
    check(f"{client_name} chat flood", problems)


def light_case(client_name, binary):
    """CATCHCHALLENGER_BOTS=OFF: nothing of the bots into the binary, solo still works."""
    problems = []
    with open(binary, "rb") as content:
        if b"/addbots" in content.read():
            problems.append("the bots are still compiled in")
    client = solo_client.SoloClient(binary, new_run_dir(client_name + "-light"))
    error = client.start(clamp_local(ON_MAP_TIMEOUT))
    if error:
        problems.append(error)
    problems += stop_client(client)
    check(f"{client_name} light client", problems)


def stage_datapack(binary):
    link = os.path.join(os.path.dirname(binary), "datapack", "internal")
    ensure_dir(os.path.dirname(link))
    if not os.path.islink(link):
        os.symlink(datapack_stage.staged_local(DATAPACK), link)


def main():
    print(f"\n{C_CYAN}CatchChallenger — solo bots{C_RESET}\n")
    failed_cases = _fc.load_names(SCRIPT_NAME)
    if failed_cases is not None and not failed_cases:
        log_info("all previously passed, skipping (delete failed.json for full re-run)")
        return
    bot_bin = build("tools/bot-bench/bot-bench.pro", "bot-bench", "tools/bot-bench/build/testing-solobots",
                    "bot-bench")
    server_bin = build("server/cli/catchchallenger-server-filedb.pro", "catchchallenger-server-cli",
                       SHARED_SERVER_BUILD, "server filedb")
    clients = {}
    for name, (pro, output, solo) in CLIENTS.items():
        for light in (False, True):
            defines = [solo, "CATCHCHALLENGER_NOAUDIO"] + (["CATCHCHALLENGER_BOTS=OFF"] if light else [])
            binary = build(pro, output, f"client/build/testing-solobots-{name}{'-light' if light else ''}",
                           f"{name}{' light' if light else ''}", defines)
            if binary:
                stage_datapack(binary)
                clients[(name, light)] = binary
    # one core each: the cases run side by side
    cases = []
    for (name, light), binary in clients.items():
        if light:
            cases.append((light_case, (name, binary)))
        else:
            cases.append((play_case, (name, binary, False, bot_bin)))
            cases.append((flood_case, (name, binary)))
            if bot_bin:
                cases.append((play_case, (name, binary, True, bot_bin)))
    if server_bin and bot_bin:
        cases.append((fleet_case, (server_bin, bot_bin, "test", SERVER_PORT)))
        cases.append((fleet_case, (server_bin, bot_bin, "generated", SERVER_PORT + 1)))
    threads = [threading.Thread(target=case, args=args) for case, args in cases]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()

    failed = [(name, _fc.make_detail(detail)) for name, ok, detail in results if not ok]
    _fc.save(SCRIPT_NAME, failed)
    print(f"\n  {len(results) - len(failed)} passed, {len(failed)} failed")
    # 6 builds, then the cases: a missing one is a failure, not a silence
    if failed or len(results) != 6 + 10:
        sys.exit(1)


if __name__ == "__main__":
    main()
