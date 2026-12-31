#!/usr/bin/env python3
"""Build the generator, make the world, check it, then put it in the datapack.

The datapack is the private paths.generated_datapack of
~/.config/catchchallenger-testing/config.json: without it nothing is written. A check
that fails leaves the datapack as it was, and so does a world that did not change.
  update-generated.py [--check]    --check: only say if the datapack is up to date"""
import sys
sys.dont_write_bytecode = True

import filecmp
import json
import os
import subprocess

import generated_label

HERE = os.path.dirname(os.path.abspath(__file__))
CONFIG = os.path.join(os.path.expanduser("~"), ".config", "catchchallenger-testing", "config.json")
TIMEOUT = 900


def paths():
    try:
        with open(CONFIG, encoding="utf-8") as f:
            return json.load(f)["paths"]
    except FileNotFoundError:
        return {}


def run(args, cwd=HERE):
    """Quiet when all is fine, the end of the output else."""
    done = subprocess.run(args, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                          errors="replace", timeout=TIMEOUT, check=False)
    if done.returncode != 0:
        print(f"{' '.join(args)}: rc={done.returncode}\n" + "\n".join(done.stdout.splitlines()[-20:]))
    return done.returncode == 0


def same(source, target):
    """all.tmx is the debug dump that install-generated.py skips"""
    compare = filecmp.dircmp(source, target, ignore=["all.tmx"])
    todo = [compare]
    while todo:
        folder = todo.pop()
        names = folder.common_files
        if folder.left_only or folder.right_only or folder.funny_files \
                or filecmp.cmpfiles(folder.left, folder.right, names, shallow=False)[0] != names:
            return False
        todo += folder.subdirs.values()
    return True


def main():
    config = paths()
    datapack = config.get("generated_datapack")
    if not datapack:
        print(f"no paths.generated_datapack in {CONFIG}: no datapack to update")
        return 0
    build = os.path.join(config["tmpfs_root"], "cc-build", "mapgen-update")
    dest = os.path.join(build, "dest")
    python = [sys.executable, "-B"]
    nice = ["nice", "-n", "19"]
    if not (run(python + ["template-check.py"])
            and run(nice + ["cmake", "-S", HERE, "-B", build])
            and run(nice + ["cmake", "--build", build, f"-j{os.cpu_count()}"])
            and run([os.path.join(build, "map-procedural-generation"), "--datapack", datapack], build)
            and run(python + ["check-generated.py", dest, "--datapack", datapack])):
        print(f"{datapack}: NOT touched")
        return 1
    label, source = generated_label.find(dest)
    if label is None:
        print(source)
        return 1
    target = os.path.join(datapack, "map", "main", label)
    if os.path.isdir(target) and same(source, target):
        print(f"{target}: up to date")
        return 0
    if "--check" in sys.argv[1:]:
        print(f"{target}: not what the generator makes")
        return 1
    if not run(python + ["install-generated.py", dest, "--datapack", datapack]):
        return 1
    print(f"{target}: updated, to commit in the datapack")
    return 0


if __name__ == "__main__":
    sys.exit(main())
