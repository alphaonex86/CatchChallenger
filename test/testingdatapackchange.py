#!/usr/bin/env python3
"""
testingdatapackchange.py — a character saved with another datapack still plays.

Regression: a savegame whose start profile was no longer into the datapack was kicked
at each login ("profile index: 255 out of range"). For both clients in solo (SQLite)
and for server-cli (FILE_DB): play once, turn every name of the dictionaries (profile,
skin, map) and the content of the character into something the datapack does not have,
play again: the character must reach the start point, never a kick nor an abort.
"""
import sys
sys.dont_write_bytecode = True

import faulthandler
import glob
import json
import os
import shutil
import signal
import sqlite3
import subprocess
import xml.etree.ElementTree as ET

import diagnostic
import wall_cap
wall_cap.arm()
import _protoharness
import build_paths
import cleanup_helpers
import cmake_helpers
import datapack_stage
import failed_cases as _fc
import phase_timer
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

ON_MAP_TIMEOUT = 90
COMPILE_TIMEOUT = 900
NICE_PREFIX = ["nice", "-n", "19", "ionice", "-c", "3"]
CLIENTS = {
    "qtcpu800x600": ("client/qtcpu800x600/qtcpu800x600.pro",
                     "CATCHCHALLENGER_BUILD_QTCPU800X600_SINGLEPLAYER"),
    "qtopengl": ("client/catchchallenger.pro", "CATCHCHALLENGER_BUILD_QTOPENGL_SINGLEPLAYER"),
}
RUN_ROOT = build_paths.build_path("client/build/run-datapackchange" + SUFFIX)
UNKNOWN_ID = 60000
UNKNOWN_PROFILE = 200

C_GREEN = "\033[92m"; C_RED = "\033[91m"; C_CYAN = "\033[96m"; C_RESET = "\033[0m"
results = []


def log_info(msg):
    print(f"{phase_timer.t()} {C_CYAN}[INFO]{C_RESET} {msg}", flush=True)


def _log_result(name, ok, detail):
    results.append((name, ok, detail))
    tag = f"{C_GREEN}[PASS]" if ok else f"{C_RED}[FAIL]"
    print(f"{phase_timer.t()} {tag}{C_RESET} {name}  {detail}", flush=True)
    phase_timer.record_event("pass" if ok else "fail", name, ok=ok, dt=0, detail=detail)


def log_pass(name, detail=""):
    _log_result(name, True, detail)


def log_fail(name, detail=""):
    _log_result(name, False, detail)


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
    path = build_paths.build_path(build_dir + SUFFIX)
    cleanup_helpers.register_build_dir(path)
    ok = cmake_helpers.build_project(
        os.path.join(ROOT, pro), path, label, root=ROOT, nproc=NPROC, log_info=log_info,
        log_pass=log_pass, log_fail=log_fail, ensure_dir=ensure_dir, run_cmd=run_cmd,
        diag=DIAG, diag_module=diagnostic, extra_defines=list(defines))
    return os.path.join(path, binary) if ok else None


def new_run_dir(name):
    path = os.path.join(RUN_ROOT, name)
    if os.path.isdir(path):
        shutil.rmtree(path)
    os.makedirs(path)
    return path


def solo_position(client):
    reply = client.command("GETSTATE", "STATE ")
    return reply[-1] if reply else None


def solo_case(client_name, binary):
    name = f"{client_name} solo savegame of another datapack"
    run_dir = new_run_dir(client_name)
    client = solo_client.SoloClient(binary, run_dir, wrapper=diagnostic.runtime_wrapper(DIAG),
                                    env=diagnostic.runtime_env(DIAG))
    timeout = clamp_local(diagnostic.scale_timeout(DIAG, ON_MAP_TIMEOUT))
    error = client.start(timeout)
    start = None if error else solo_position(client)
    client.stop()
    if error:
        log_fail(name, "first run: " + error)
        return
    # each client has its own data folder
    databases = glob.glob(os.path.join(run_dir, "home", "**", "catchchallenger.db.sqlite"),
                          recursive=True, include_hidden=True)
    if len(databases) != 1:
        log_fail(name, f"one savegame expected after the first run: {databases}")
        return
    with sqlite3.connect(databases[0]) as savegame:
        for table, column in (("dictionary_starter", "starter"), ("dictionary_skin", "skin"),
                              ("dictionary_map", "map"), ("dictionary_reputation", "reputation")):
            savegame.execute(f"UPDATE {table} SET {column}='other-'||{column}")
    savegame.close()
    error = client.start(timeout)
    position = None if error else solo_position(client)
    client.stop()
    with open(client.log_path, encoding="utf-8", errors="replace") as log:
        kicks = [line.strip() for line in log if "Kicked by" in line]
    if error or kicks:
        log_fail(name, f"{error} {kicks} ({client.log_path})")
    elif position != start:
        log_fail(name, f"not at the start point: {position} instead of {start}")
    else:
        log_pass(name, position)


def convert(converter, command, path):
    code, output = run_cmd([converter, command, path], os.path.dirname(converter), 60)
    if code != 0:
        raise RuntimeError(f"filedb-converter {command} {path}: {output[-500:]}")


def character_of_another_datapack(converter, database, pseudo):
    """Unknown profile, map, item and monster into the character and the server part of it."""
    hexa = pseudo.encode().hex().upper()
    common = os.path.join(database, "common", "characters", hexa)
    server = os.path.join(database, "server", "characters", hexa)
    convert(converter, "b2x", common)
    tree = ET.parse(common + ".xml")
    root = tree.getroot()
    root.find("profileIndex").text = str(UNKNOWN_PROFILE)
    first = root.find(".//monsters")[0]
    first.set("monster", str(UNKNOWN_ID))
    for position in root.find("position"):
        position.set("db_id", str(UNKNOWN_ID))
    ET.SubElement(root.find("items"), "item", id=str(UNKNOWN_ID), quantity="1")
    tree.write(common + ".xml")
    convert(converter, "x2b", common + ".xml")
    convert(converter, "b2x", server)
    tree = ET.parse(server + ".xml")
    ET.SubElement(tree.getroot().find("mapData"), "map", db_id=str(UNKNOWN_ID))
    tree.write(server + ".xml")
    convert(converter, "x2b", server + ".xml")
    for path in (common, server):
        os.remove(path + ".xml")


def filedb_case(server_bin, converter):
    name = "server-cli file-db character of another datapack"
    login, password = b"datapackchange", b"password"
    server = _protoharness.Server(server_bin, new_run_dir("filedb-1"))
    try:
        session = _protoharness.Session(server, login=login, passh=password, pseudo="Change")
        pseudo = session.pseudo
        session.close()
        start = _protoharness.reload_state(server, login, password)
    finally:
        server.stop()
    database = os.path.join(RUN_ROOT, "filedb-database")
    if os.path.isdir(database):
        shutil.rmtree(database)
    shutil.copytree(os.path.join(server.run_dir, "database"), database)
    character_of_another_datapack(converter, database, pseudo)
    server = _protoharness.Server(server_bin, new_run_dir("filedb-2"), database=database)
    try:
        state = _protoharness.reload_state(server, login, password)
        crash = server.crash_report()
        alive = server.alive()
    finally:
        server.stop()
    place = [state[key] for key in ("mapIndex", "x", "y")]
    if crash or not alive:
        log_fail(name, f"the server died: {crash}")
    elif place != [start[key] for key in ("mapIndex", "x", "y")]:
        log_fail(name, f"not at the start point: {state} instead of {start} ({server.log_path})")
    elif UNKNOWN_ID in (state["items"] or {}):
        log_fail(name, f"the unknown item is still there: {state['items']}")
    else:
        log_pass(name, str(place))


def main():
    print(f"\n{C_CYAN}CatchChallenger — datapack changed under a savegame{C_RESET}\n")
    failed_cases = _fc.load_names(SCRIPT_NAME)
    if failed_cases is not None and not failed_cases:
        log_info("all previously passed, skipping (delete failed.json for full re-run)")
        return
    server_bin = build("server/cli/catchchallenger-server-filedb.pro", "catchchallenger-server-cli",
                       "server/cli/build/testing-datapackchange", "server filedb")
    converter = build("server/cli/filedb-converter/filedb-converter.pro", "filedb-converter",
                      "server/cli/filedb-converter/build/testing-datapackchange", "filedb-converter")
    if server_bin and converter:
        filedb_case(server_bin, converter)
    for client_name, (pro, solo) in CLIENTS.items():
        binary = build(pro, "catchchallenger", f"client/build/testing-datapackchange-{client_name}",
                       client_name, [solo, "CATCHCHALLENGER_NOAUDIO"])
        if binary:
            link = os.path.join(os.path.dirname(binary), "datapack", "internal")
            ensure_dir(os.path.dirname(link))
            if not os.path.islink(link):
                os.symlink(datapack_stage.staged_local(DATAPACK), link)
            solo_case(client_name, binary)
    failed = [(name, _fc.make_detail(detail)) for name, ok, detail in results if not ok]
    _fc.save(SCRIPT_NAME, failed)
    print(f"\n  {len(results) - len(failed)} passed, {len(failed)} failed")
    # 4 builds and 3 cases: a missing one is a failure, not a silence
    if failed or len(results) != 4 + 3:
        sys.exit(1)


if __name__ == "__main__":
    main()
