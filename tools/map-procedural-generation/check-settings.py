#!/usr/bin/env python3
"""Check how the generator merges its settings files. No world is generated: every
case makes it stop before.

    python3 -B check-settings.py <build dir>
"""

import os
import subprocess
import sys
import tempfile


def run(build_dir, arguments):
    completed = subprocess.run([os.path.join(build_dir, "map-procedural-generation"),
                                "-platform", "offscreen"] + arguments, cwd=build_dir,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    return completed.returncode, completed.stdout.decode("utf-8", "replace")


def write(path, text):
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    build_dir = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory() as folder:
        missing = os.path.join(folder, "missing.ini")
        twice = os.path.join(folder, "twice")
        os.mkdir(twice)
        write(os.path.join(twice, "a.ini"), "[General]\nseed=1\n")
        write(os.path.join(twice, "b.ini"), "[General]\nseed=2\n")
        good = os.path.join(folder, "good.ini")
        write(good, "[road]\nledge\\minLength=9\n")
        typo = os.path.join(folder, "typo.ini")
        write(typo, "[road]\nledge\\minLenght=9\n")
        # the missing file last: it stops the run once the others were read
        cases = [
            ("a missing settings folder stops", ["--config", missing], "No settings at", ""),
            ("the same key in two files stops", ["--config", twice], "already set by another file", ""),
            ("a misspelt override is reported", ["--override", typo, "--override", missing],
             "is a new key", ""),
            ("a known override is silent", ["--override", good, "--override", missing],
             "No settings at", "is a new key"),
        ]
        failed = 0
        for name, arguments, expected, forbidden in cases:
            code, output = run(build_dir, arguments)
            passed = code == 1 and expected in output and not (forbidden and forbidden in output)
            print("[%s] %s" % ("PASS" if passed else "FAIL", name))
            if not passed:
                print("exit %d\n%s" % (code, output[-2000:]))
                failed += 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
