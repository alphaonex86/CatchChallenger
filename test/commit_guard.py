#!/usr/bin/env python3
"""Git guard of this repository and of the datapacks: no commit while a quick test fails.

Called by test/githooks/pre-commit, once per clone:
  git config core.hooksPath <this repository>/test/githooks
Only what the staged files can break is run, the full run stays test/all.sh."""
import sys
sys.dont_write_bytecode = True

import os
import subprocess

import build_datapacks

ROOT = build_datapacks.ROOT
TEST_DIR = os.path.join(ROOT, "test")
GENERATOR = os.path.join("tools", "map-procedural-generation")
ENGINE_PATHS = ("general/", "server/base/", "server/fight/", "client/libcatchchallenger/",
                "client/libqtcatchchallenger/")
ENGINE_TESTS = ("testingpathfinding.py", "testingfight.py", "testingmapmanagement.py")
TIMEOUT = 1800


def git(*args):
    return subprocess.run(["git"] + list(args), capture_output=True, text=True, check=True).stdout


def clean_env():
    """The variables git sets for its hooks would send every git of a test to this repository."""
    return {key: value for key, value in os.environ.items() if not key.startswith("GIT_")}


def passes(args, cwd=TEST_DIR):
    done = subprocess.run([sys.executable, "-B"] + args, cwd=cwd, env=clean_env(), stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace", timeout=TIMEOUT, check=False)
    ok = done.returncode == 0
    print(f"[commit guard] {'PASS' if ok else 'FAIL'} {' '.join(args)}", flush=True)
    if not ok:
        print("\n".join(done.stdout.splitlines()[-25:]), flush=True)
    return ok


def forget_result(script):
    """A script that passed the last time would skip itself, see test/CLAUDE.md."""
    import failed_cases
    failed_cases.forget(script)


def check_code(staged):
    ok = True
    if any(name.startswith(GENERATOR) for name in staged):
        ok = passes([os.path.join(ROOT, GENERATOR, "update-generated.py")])
    if any(name.startswith(ENGINE_PATHS) for name in staged):
        for script in ENGINE_TESTS:
            forget_result(script)
            ok = passes([script]) and ok
    return ok


def check_datapack(datapack):
    ok = passes(["datapack_start.py", datapack])
    if os.path.isdir(os.path.join(datapack, "map", "main", "generated")):
        ok = passes(["check-generated.py", datapack, "--label", "generated", "--datapack", datapack],
                    os.path.join(ROOT, GENERATOR)) and ok
    return ok


def main():
    repository = os.path.realpath(git("rev-parse", "--show-toplevel").strip())
    staged = git("diff", "--cached", "--name-only").splitlines()
    if repository == os.path.realpath(ROOT):
        ok = check_code(staged)
    else:
        ok = check_datapack(repository)
    ok = passes(["build_datapacks.py", "--refresh"]) and ok
    ok = passes(["datapack_start.py"]) and ok
    if not ok:
        print("[commit guard] commit refused")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
