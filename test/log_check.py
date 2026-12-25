"""Logs checked against the list of the normal messages: any other line is a problem.

normal_log_lines.txt: one message per line, %d is an integer, %x a pointer, %s any text.
"python3 log_check.py <log>..." prints the unknown messages in that format, with their count.
"""
import collections
import os
import re
import sys

NORMAL_LINES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "normal_log_lines.txt")
FIELDS = {"%d": r"-?\d+", "%x": r"0x[0-9a-f]+", "%s": r".*"}
MAX_REPORTED = 5


def load_normal():
    with open(NORMAL_LINES, encoding="utf-8") as listed:
        messages = [line.strip() for line in listed if line.strip() and not line.startswith("#")]
    patterns = []
    for message in messages:
        parts = re.split(r"(%[dxs])", message)
        patterns.append("".join(FIELDS.get(part) or re.escape(part) for part in parts))
    return re.compile("|".join(patterns))


def as_message(line):
    line = re.sub(r"\.{0,2}/[\w./@+-]{4,}", "%s", line)
    line = re.sub(r"0x[0-9a-f]+", "%x", line)
    return re.sub(r"-?\d+", "%d", line)


def unknown_lines(path):
    """{message: [count, first line]} of the lines which are not in the list."""
    normal = load_normal()
    found = collections.OrderedDict()
    with open(path, encoding="utf-8", errors="replace") as log:
        for line in log:
            line = line.strip()
            if line and not normal.fullmatch(line):
                found.setdefault(as_message(line), [0, line])[0] += 1
    return found


def problems(path):
    found = unknown_lines(path)
    result = [f"{count}x not a normal message: {line[:200]} ({path})"
              for count, line in list(found.values())[:MAX_REPORTED]]
    if len(found) > MAX_REPORTED:
        result.append(f"and {len(found) - MAX_REPORTED} other unknown messages ({path})")
    return result


if __name__ == "__main__":
    total = collections.Counter()
    for log_path in sys.argv[1:]:
        for text, (number, _) in unknown_lines(log_path).items():
            total[text] += number
    for text, number in total.most_common():
        print(f"{number}\t{text}")
    sys.exit(1 if total else 0)
