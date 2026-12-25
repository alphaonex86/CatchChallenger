"""Drive one client in solo (internal server) from outside: shared by
test/testingsolobots.py and benchmark/benchmarkclientbots.py.

Isolated HOME/XDG/TMPDIR: the savegame, the settings and the automation socket
never touch those of the operator. Everything goes through the QLocalServer
automation channel (client/dev.md), the client has no test code."""
import os
import re
import socket
import subprocess
import time

import process_helpers

ON_MAP_MARKER = b"MapVisualiserPlayer::mapDisplayedSlot()"
CLOCK_TICKS = os.sysconf("SC_CLK_TCK")


class SoloClient:
    def __init__(self, binary, run_dir, maincode="test", wrapper=(), env=None):
        """run_dir must exist and be empty; the datapack is found next to the binary."""
        self.binary = binary
        self.run_dir = run_dir
        self.log_path = os.path.join(run_dir, "client.log")
        self.args = list(wrapper) + [binary, "--autosolo", "--main-datapack-code=" + maincode,
                                     "--remote-control"]
        home = os.path.join(run_dir, "home")
        os.makedirs(home)
        self.env = dict(os.environ)
        self.env.update(HOME=home, XDG_CONFIG_HOME=os.path.join(home, ".config"),
                        XDG_DATA_HOME=os.path.join(home, ".local", "share"),
                        TMPDIR=run_dir, QT_QPA_PLATFORM="offscreen", DISPLAY="")
        self.env.update(env or {})
        self.proc = None
        self.sock = None
        self.pending = b""

    def start(self, timeout):
        """Returns "" once on the map with the channel connected, else the error."""
        with open(self.log_path, "wb") as log:
            self.proc = subprocess.Popen(self.args, cwd=os.path.dirname(self.binary), env=self.env,
                                         stdout=log, stderr=subprocess.STDOUT,
                                         preexec_fn=process_helpers.setsid_and_pdeathsig)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                return "the client exited with %s before the map" % self.proc.returncode
            with open(self.log_path, "rb") as log:
                on_map = ON_MAP_MARKER in log.read()
            if on_map and self._connect():
                return ""
            time.sleep(0.3)
        return "the client never reached the map in %ds" % timeout

    def _connect(self):
        for name in os.listdir(self.run_dir):
            if name.startswith("CatchChallenger-Client-"):
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                try:
                    sock.connect(os.path.join(self.run_dir, name))
                    self.sock = sock
                    return self.command("GETSTATE", "STATE ") != []
                except OSError:
                    sock.close()
                    self.sock = None
        return False

    def command(self, line, last_prefix, timeout=30.0):
        """Reply lines up to the one starting with last_prefix (included), [] on timeout."""
        lines = []
        try:
            self.sock.sendall(line.encode() + b"\n")
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                if b"\n" in self.pending:
                    raw, self.pending = self.pending.split(b"\n", 1)
                    lines.append(raw.decode(errors="replace").strip())
                    if lines[-1].startswith(last_prefix):
                        return lines
                else:
                    self.sock.settimeout(max(0.1, deadline - time.monotonic()))
                    data = self.sock.recv(65536)
                    if not data:
                        return []
                    self.pending += data
        except OSError:
            pass
        return []

    def send_chat(self, text):
        return self.command("SENDCHAT local " + text, "OK SENDCHAT") != []

    def get_chat(self):
        return [l for l in self.command("GETCHAT", "OK GETCHAT") if l.startswith("CHATMSG ")]

    def bots_status(self):
        """Counters of "/addbots" without argument: on_map, total, reconnects... or None.
        "chat" holds the other messages received meanwhile, "last_error" its text."""
        other = self.get_chat()
        if not self.send_chat("/addbots"):
            return None
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            for line in self.get_chat():
                found = re.search(r"Bots: (\d+)/(\d+) playing", line)
                if found:
                    status = {key: int(value) for key, value in re.findall(r"(\w+)=(\d+)", line)}
                    status.update(on_map=int(found.group(1)), total=int(found.group(2)), chat=other,
                                  last_error=line.partition("last error: ")[2])
                    return status
                other.append(line)
            time.sleep(0.2)
        return None

    def fps(self):
        reply = self.command("GETFPS", "FPS ")
        return int(reply[-1].split()[1]) if reply else None

    def cpu_seconds(self):
        with open("/proc/%d/stat" % self.proc.pid, encoding="utf-8") as stat:
            fields = stat.read().rsplit(") ", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / CLOCK_TICKS

    def rss_mb(self):
        with open("/proc/%d/statm" % self.proc.pid, encoding="utf-8") as statm:
            return int(statm.read().split()[1]) * os.sysconf("SC_PAGE_SIZE") / 1048576

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def lan_port(self):
        """TCP port on which the client listens once open to LAN, None if closed."""
        inodes = set()
        fd_dir = "/proc/%d/fd" % self.proc.pid
        for fd in os.listdir(fd_dir):
            try:
                found = re.match(r"socket:\[(\d+)\]", os.readlink(os.path.join(fd_dir, fd)))
            except OSError:
                found = None
            if found:
                inodes.add(found.group(1))
        for table in ("tcp", "tcp6"):
            with open("/proc/net/" + table, encoding="utf-8") as lines:
                for line in lines:
                    fields = line.split()
                    if fields[3] == "0A" and fields[9] in inodes:
                        return int(fields[1].rsplit(":", 1)[1], 16)
        return None

    def stop(self):
        """Clean exit with "quit" on the channel; returns the exit code, None if it had to be killed."""
        if self.proc is None:
            return None
        killed = False
        if self.proc.poll() is None:
            try:
                if self.sock is not None:
                    self.sock.sendall(b"quit\n")
                self.proc.wait(timeout=60 if self.sock is not None else 1)
            except (OSError, subprocess.TimeoutExpired):
                self.proc.kill()
                self.proc.wait()
                killed = True
        if self.sock is not None:
            self.sock.close()
            self.sock = None
        return None if killed else self.proc.returncode
