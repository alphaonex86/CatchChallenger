#!/usr/bin/env python3
"""Datapack copies of the IN-SOURCE client builds (Qt Creator): list the stale files.

The tests link the source datapack, the operator plays on a copy made by hand in
client/build/<kit>/datapack/internal: old, it shows bugs that no test can see.
  build_datapacks.py             list what differs, exit 1 if something does
  build_datapacks.py --refresh   update the copies from the source, deletes nothing"""
import sys
sys.dont_write_bytecode = True

import json
import os
import subprocess

import datapack_stage

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLIENT_DIR = os.path.join(ROOT, "client")
CONFIG = os.path.join(os.path.expanduser("~"), ".config", "catchchallenger-testing", "config.json")
RSYNC_TIMEOUT = 300


def config_datapacks():
    with open(CONFIG, encoding="utf-8") as f:
        return json.load(f)["paths"]["datapacks"]


def source_datapack():
    return config_datapacks()[0]


def copies(client_dir=CLIENT_DIR):
    """Real copies only: a link is never stale, an empty folder is not a datapack."""
    found = []
    for path, dirs, _files in os.walk(client_dir):
        if os.path.basename(path) == "datapack" and "internal" in dirs:
            copy = os.path.join(path, "internal")
            if not os.path.islink(copy) and os.path.exists(os.path.join(copy, "informations.xml")):
                found.append(copy)
            dirs.remove("internal")
    return sorted(found)


def rsync(source, copy, options):
    """Changed files. A main datapack absent from the copy is a choice, not a stale file."""
    mains = os.path.join("map", "main")
    args = ["rsync", "-rtc", "--out-format=%n"] + options
    for code in sorted(os.listdir(os.path.join(source, mains))):
        if not os.path.exists(os.path.join(copy, mains, code)):
            args.append(f"--exclude=/{mains}/{code}")
    args += [arg for arg in datapack_stage.rsync_filter_args(False) if arg != "--delete-excluded"]
    done = subprocess.run(args + [source.rstrip("/") + "/", copy + "/"], capture_output=True,
                          text=True, timeout=RSYNC_TIMEOUT, check=True)
    return [line for line in done.stdout.splitlines() if not line.endswith("/")]


def stale_files(source, copy):
    changed = []
    for name in rsync(source, copy, ["--dry-run"]):
        old = os.path.join(copy, name)
        if not os.path.exists(old):
            changed.append(name)
        else:
            with open(old, "rb") as f_old, open(os.path.join(source, name), "rb") as f_new:
                if f_old.read() != f_new.read():
                    changed.append(name)
    return changed


def main():
    source = source_datapack()
    if "--refresh" in sys.argv[1:]:
        for copy in copies():
            print(f"{copy}: updated {rsync(source, copy, [])}")
    stale = False
    for copy in copies():
        files = stale_files(source, copy)
        stale = stale or bool(files)
        print(f"{copy}: {'stale ' + str(files) if files else 'up to date'}")
    sys.exit(1 if stale else 0)


if __name__ == "__main__":
    main()
