#!/usr/bin/env python3
# HEADLESS: yes -- QEMU and the simulation run without a display.
# Measures: nothing on its own. This is a PROFILER driver, not a benchmark: it emits a
# cycle-exact report of one server workload on a 386, no metric and no champion, so it
# feeds no decision matrix.
"""Where a 386 spends its cycles while the server works.

The machine is the z386 soft PC of retroDE_ao486 (a pure 80386 at 85 MHz, no
FPU, 64 MiB, Linux 2.6.32 + uClibc-ng), whose profiler counts every cycle by
CPU state and privilege, every opcode, I/O port and system call, and samples
EIP. The server is cross-built here with the Buildroot toolchain of that
machine's disk and checked for instructions a 386 lacks.

Such a machine is a server only (benchmark_helpers.check_light_server): the
datapack cache is made on the host, and the bots (tools/bot-bench) run on a
second machine, a QEMU PC on the other end of the 386's NE2000.

Target "sim" (the only one so far): the Verilator model of the whole PC, about
3 ms of PC time per second, so a run takes hours. Both disks are prepared in
QEMU and the whole run is rehearsed there, two QEMU PCs on one link; then the
simulation boots the server's disk. The guest marks the profiled window on
COM1: SPAM_SECONDS of PC time from the moment every bot is on the map.

    python3 profilez386.py [--sim-minutes 3]

Output: /mnt/data/perso/tmpfs/cc-bench-profile/z386-server-<stamp>/
(report.txt, the raw profile, the serial logs).
"""
import abc
import argparse
import functools
import http.server
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time

import benchmark_buildroot
import benchmark_helpers as bh
import benchmark_remote as br
import benchmarkbotactions as botactions
import benchmarkserversave as serversave

Z386_BUILD    = os.environ.get("CC_Z386_BUILD", "/mnt/data/perso/retro/am486/HDD-build-z386")
Z386_HDD      = os.environ.get("CC_Z386_HDD", "/mnt/data/perso/retro/am486/HDD")
Z386_CORE     = os.environ.get("CC_Z386_CORE", "/mnt/data/perso/FPGA/projects/retroDE_ao486")
Z386_FIRMWARE = os.environ.get("CC_Z386_FIRMWARE", "/mnt/data/perso/retro/retro-firmware")
Z386_PREFIX   = os.environ.get("CC_Z386_PREFIX", "/mnt/data/perso/progs/catchchallenger-z386")
OUT_ROOT      = "/mnt/data/perso/tmpfs/cc-bench-profile"
Z386_RAM_MB   = 64

TOOLCHAIN = benchmark_buildroot.Toolchain(
    os.path.join(Z386_BUILD, "output"), "i386-buildroot-linux-uclibc-",
    ["sh", os.path.join(Z386_HDD, "board", "am486", "check-486.sh")], Z386_PREFIX)
KERNEL_DIR = os.path.join(Z386_BUILD, "output", "build", "linux-custom")
GUEST_ROOT = os.path.join(Z386_BUILD, "output", "target")
BIN_NAME = serversave.BIN_NAME
BOT_BIN_NAME = botactions.BOT_BIN_NAME
WORK_DIR = "/root/cc-bench"
OPTIMIZED = {"CMAKE_BUILD_TYPE": "Release", "CMAKE_C_FLAGS_RELEASE": "-O3 -DNDEBUG",
             "CMAKE_CXX_FLAGS_RELEASE": "-O2 -DNDEBUG", "CATCHCHALLENGER_NO_STACK_PROTECTOR": "ON"}
# program -> (source, build directory, cmake definitions); benchmarkbotactions' recipe
SERVER = ("server/cli", "build-botactions-server", {**OPTIMIZED, **botactions.SERVER_RAM_DB_DEFS})
BOT_BENCH = ("tools/bot-bench", "build-botbench",
             {**OPTIMIZED, "CATCHCHALLENGER_BENCHMARK": "ON", "CMAKE_EXE_LINKER_FLAGS": ""})
BOTS = 2            # as the T2100's first cell
SPAM_SECONDS = 10   # of PC time: about 50 min of simulation
SERVER_IP, BOTS_IP = "10.9.0.1", "10.9.0.2"
SERVER_MAC, BOTS_MAC = "02:00:00:00:00:01", "52:54:00:cc:00:02"   # the first: software/ao486d.c's on a UDP link
# The two machines tell each other where they are (TCP, one line each): no clock is shared, the simulation is slow.
READY_PORT = 9997                   # on the bots' machine: the server listens
START_PORT = 9999                   # on the server's machine: every bot is on the map
BOT_PATIENCE_S = 12 * 3600          # of the bots' machine, real time: a simulated login takes minutes
REHEARSAL_TIMEOUT_S = 900
MOVE_FUNCTION = "CatchChallenger::Client::moveThePlayer("   # entered once per move packet: the report's second watch
PROFILE_START = "echo profile-start > /dev/kmsg"   # the mark sim/pc_sim.cpp starts the profile at


def server_script():
    """workload.sh of the 386: the server, the window marked on COM1; exit code = the window's."""
    return "\n".join([
        "#!/bin/sh", "# profilez386.py: the server under bots from the other machine", f"cd {WORK_DIR} || exit 1",
        f"./{BIN_NAME} > server.log 2>&1 &",
        "echo $! > server.pid",
        "until grep -q 'correctly bind:' server.log; do",
        "    kill -0 $(cat server.pid) || { cat server.log; exit 1; }",
        "    sleep 1",
        "done",
        f"until echo ready | nc {BOTS_IP} {READY_PORT}; do sleep 1; done",
        "(",
        f"    [ \"$(nc -l -p {START_PORT})\" = start ] || exit 1",
        f"    {PROFILE_START}",
        f"    sleep {SPAM_SECONDS}",
        ") > /tmp/run.log 2>&1",
        "code=$?",
        'echo "profile-stop (exit $code)" > /dev/kmsg',
        "kill $(cat server.pid); wait",   # it writes its counters: BENCH packets_in
        "tail -n 60 server.log >> /tmp/run.log",
        "exit $code", ""])


def bots_script():
    """bots.sh of the bots' machine: saturation until the server is stopped."""
    return "\n".join([
        "#!/bin/sh", "# profilez386.py: the bots of the server on the other machine", f"cd {WORK_DIR} || exit 1",
        f"nc -l -p {READY_PORT} > /dev/null || exit 1",
        f"./{BOT_BIN_NAME} --host {SERVER_IP} --port {serversave.SERVERSAVE_PORT} --bots {BOTS}"
        f" --login {botactions.BOT_LOGIN} --pass {botactions.BOT_PASS} --datapack ./datapack"
        f" --timeout {BOT_PATIENCE_S * 1000} --spam --seconds {BOT_PATIENCE_S} 2>&1 | {{",
        "    state=login",
        "    while read -r line; do",
        "        echo \"$line\"",
        "        case \"$state:$line\" in",
        f"        \"login:ON_MAP {BOTS}/{BOTS}\") echo start | nc {SERVER_IP} {START_PORT}; state=spam;;",
        "        esac",
        "    done",
        f"    [ $state != login ] || echo failed | nc {SERVER_IP} {START_PORT}",
        "}", ""])


def boot_script(lines):
    """The last boot script of a disk."""
    return "\n".join(["#!/bin/sh", "# profilez386.py", '[ "$1" = start ] || exit 0', *lines, ""])


SERVER_BOOT = boot_script([
    "echo 0 > /proc/sys/kernel/randomize_va_space",
    f"sh {WORK_DIR}/workload.sh",
    "while read -r line; do echo \"run: $line\" > /dev/kmsg; done < /tmp/run.log",
    "echo pc_sim-quit > /dev/kmsg"])   # the mark sim/pc_sim.cpp ends at
BOTS_BOOT = boot_script([f"sh {WORK_DIR}/bots.sh > /dev/console 2>&1 &"])
SAMPLE_PERIOD = 9973   # cycles between two EIP samples: a prime, 8500 samples per second of PC time


class Guest:
    """A root shell on the guest's telnetd (no password on the z386 disk)."""

    def __init__(self, host, port, timeout=300):
        deadline = time.monotonic() + timeout
        self.pending = b""
        while True:
            try:
                self.sock = socket.create_connection((host, port), timeout=10)
                self._read_until(b"login: ", 30)
                break
            except OSError as error:   # not booted yet, or QEMU's forward answered before telnetd
                if time.monotonic() > deadline:
                    raise RuntimeError(f"no telnet login on {host}:{port}: {error}")
                time.sleep(2)
        self.sock.sendall(b"root\n")
        self._read_until(b"# ", 60)

    def _read_until(self, marker, timeout):
        """Bytes up to and with `marker`, telnet options refused on the way."""
        data = self.pending
        self.sock.settimeout(timeout)
        while marker not in data:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise OSError("telnet connection closed")
            data += chunk
            while True:   # IAC DO/WILL x -> IAC WONT/DONT x
                option = re.search(rb"\xff([\xfb-\xfe])(.)", data, re.S)
                if not option:
                    break
                verb = option.group(1)[0]
                if verb in (0xFB, 0xFD):
                    self.sock.sendall(bytes([0xFF, 0xFE if verb == 0xFB else 0xFC]) + option.group(2))
                data = data[:option.start()] + data[option.end():]
        end = data.index(marker) + len(marker)
        self.pending = data[end:]
        return data[:end]

    def run(self, command, timeout=120):
        """(exit code, output) of one shell command."""
        self.sock.sendall(f"{command}; echo \"RC=$?=$((6*7))\"\n".encode())
        text = self._read_until(b"=42", timeout).decode(errors="replace")
        self._read_until(b"# ", 30)
        body, _, code = text.rpartition("RC=")
        return int(code.split("=")[0]), body.split("\n", 1)[-1].replace("\r", "")

    def must(self, command, timeout=120):
        """Output of a command that has to succeed."""
        code, output = self.run(command, timeout)
        if code != 0:
            raise RuntimeError(f"guest: {command!r} failed ({code}):\n{output[-2000:]}")
        return output


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *_):
        pass


class Target(abc.ABC):
    """A z386 PC that runs the server under its profiler, and the machine of its bots."""

    @abc.abstractmethod
    def stage(self, server_payload, bots_payload):
        """Put each payload in its machine's WORK_DIR and try the run;
        returns the load address of each ELF file of the server: {guest path: address}."""

    @abc.abstractmethod
    def profile(self, out_dir):
        """Run the server under the profiler; returns the profile files."""

    @abc.abstractmethod
    def cleanup(self):
        """Remove what only a run needs."""


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def qemu_pc(disk, options):
    return subprocess.Popen(
        [os.path.join(Z386_FIRMWARE, "boards", "ao486", "run_qemu.sh"), disk,
         os.path.join(Z386_CORE, "bios", "boot1_opensource.rom"), "-display", "none", "-monitor", "none", *options],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")


def linked_pc(disk, local_port, peer_port, mac, serial, snapshot):
    """A QEMU PC whose NE2000 is one end of a UDP link on the loopback (the other: a QEMU PC or the simulation)."""
    return qemu_pc(disk, [
        "-serial", serial, "-netdev", f"socket,id=n0,udp=127.0.0.1:{peer_port},localaddr=127.0.0.1:{local_port}",
        "-device", f"ne2k_isa,netdev=n0,iobase=0x300,irq=11,mac={mac}", *(["-snapshot"] if snapshot else [])])


def stop(process):
    process.terminate()
    return process.communicate()[0]


class SimTarget(Target):
    """The Verilator PC of retroDE_ao486 (sim/run_pc.sh); its bots on a QEMU PC; both disks prepared in QEMU."""

    def __init__(self, out_dir, sim_minutes):
        self.out_dir = out_dir
        self.disk = os.path.join(out_dir, "disk.img")
        self.bots_disk = os.path.join(out_dir, "bots-disk.img")
        self.sim_ms = sim_minutes * 60000
        image = os.path.join(Z386_BUILD, "output", "images", "disk.img")
        for path in (image, os.path.join(Z386_FIRMWARE, "out", "ao486.rom"), os.path.join(Z386_CORE, "sim", "run_pc.sh")):
            if not os.path.exists(path):
                raise RuntimeError(f"missing {path}")
        for disk in (self.disk, self.bots_disk):
            subprocess.run(["cp", "--sparse=always", image, disk], check=True)

    def install(self, disk, payload_dir, boot, address, traced=()):
        """In QEMU: `payload_dir` in the disk's WORK_DIR, `boot` as its last boot script, `address` as eth0's from the
        next boot on (the disk's /sbin/net-up: no DHCP then), COM1 as the console;
        returns the dynamic loader's trace of each `traced` program."""
        tar = os.path.join(self.out_dir, "payload.tar")
        subprocess.run(["tar", "-C", payload_dir, "-cf", tar, "."], check=True)
        handler = functools.partial(QuietHandler, directory=self.out_dir)
        web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=web.serve_forever, daemon=True).start()
        telnet_port = free_port(socket.SOCK_STREAM)
        qemu = qemu_pc(disk, ["-serial", "null", "-netdev", f"user,id=n0,hostfwd=tcp:127.0.0.1:{telnet_port}-:23",
                              "-device", "ne2k_isa,netdev=n0,iobase=0x300,irq=11"])
        try:
            guest = Guest("127.0.0.1", telnet_port)
            guest.must(f"mkdir -p {WORK_DIR} && cd {WORK_DIR} && "
                       f"wget -q -O - http://10.0.2.2:{web.server_address[1]}/payload.tar | tar -xf -", 600)
            guest.must("echo 0 > /proc/sys/kernel/randomize_va_space")
            # where the dynamic loader maps the libraries: the same in every run without randomization
            loaded = {name: guest.must(f"cd {WORK_DIR} && LD_TRACE_LOADED_OBJECTS=1 ./{name}") for name in traced}
            guest.must(f"cat > /etc/init.d/S99ccprofile << 'END_OF_SCRIPT'\n{boot}END_OF_SCRIPT\n"
                       "chmod +x /etc/init.d/S99ccprofile")
            guest.must(f"echo 'eth0 {address}/24' > /tmp/net-static && cat /etc/net-static >> /tmp/net-static && "
                       "cp /tmp/net-static /etc/net-static")
            # the kernel's messages and the marks on COM1; no wait at the LILO prompt
            guest.must("sed -i -e 's/console=tty0/console=tty0 console=ttyS0,115200 earlyprintk=serial,ttyS0,115200/' -e 's/^timeout=.*/timeout=1/' "
                       "/etc/lilo.conf && lilo && umount /boot && sync && mount -o remount,ro / && sync", 300)
        finally:
            web.shutdown()
            errors = stop(qemu)
            os.remove(tar)
        if "terminating on signal" not in errors and errors.strip():
            print(f"[z386] QEMU: {errors.strip()[-500:]}")
        return loaded

    def rehearse(self):
        """The whole run on two QEMU PCs, their disks untouched: what fails here would fail after hours of simulation."""
        server_port, bots_port = free_port(socket.SOCK_DGRAM), free_port(socket.SOCK_DGRAM)
        bots_log = os.path.join(self.out_dir, "rehearsal-bots.log")
        bots = linked_pc(self.bots_disk, bots_port, server_port, BOTS_MAC, f"file:{bots_log}", snapshot=True)
        server = linked_pc(self.disk, server_port, bots_port, SERVER_MAC, "stdio", snapshot=True)
        watchdog = threading.Timer(REHEARSAL_TIMEOUT_S, server.kill)
        watchdog.start()
        lines = []
        try:
            for line in server.stdout:
                lines.append(line)
                if "pc_sim-quit" in line:
                    break
        finally:
            watchdog.cancel()
            stop(server)
            stop(bots)
        text = "".join(lines)
        with open(os.path.join(self.out_dir, "rehearsal-server.log"), "w") as log:
            log.write(text)
        if "profile-stop (exit 0)" not in text:
            with open(bots_log, errors="replace") as log:
                raise RuntimeError(f"the run fails in QEMU: not simulated\n--- server:\n{text[-2500:]}\n--- bots:\n{log.read()[-2500:]}")

    def stage(self, server_payload, bots_payload):
        self.install(self.bots_disk, bots_payload, BOTS_BOOT, BOTS_IP)
        loaded = self.install(self.disk, server_payload, SERVER_BOOT, SERVER_IP, [BIN_NAME])
        self.rehearse()
        libraries = {m.group(1): int(m.group(2), 16) for m in re.finditer(r"=> (/\S+) \(0x([0-9a-f]+)\)", loaded[BIN_NAME])}
        if not libraries:
            raise RuntimeError(f"no library address in the loader's trace of {BIN_NAME}:\n{loaded[BIN_NAME]}")
        return {f"{WORK_DIR}/{BIN_NAME}": 0, **libraries}

    def profile(self, out_dir):
        profile = os.path.join(out_dir, "profile.txt")
        serial = os.path.join(out_dir, "serial.log")
        bots_log = os.path.join(out_dir, "bots.log")
        server_port, bots_port = free_port(socket.SOCK_DGRAM), free_port(socket.SOCK_DGRAM)
        print(f"[z386] simulation started, up to {self.sim_ms // 60000} min of PC time (hours): tail -f {serial}", flush=True)
        bots = linked_pc(self.bots_disk, bots_port, server_port, BOTS_MAC, f"file:{bots_log}", snapshot=False)
        try:
            with open(serial, "w") as log:
                code = subprocess.run(
                    [os.path.join(Z386_CORE, "sim", "run_pc.sh"), "z386", os.path.join(Z386_FIRMWARE, "out", "ao486.rom"),
                     self.disk, str(self.sim_ms), profile, str(SAMPLE_PERIOD), f"{kernel_symbol('system_call'):x}", f"{server_symbol(MOVE_FUNCTION):x}"],
                    env={**os.environ, "PC_SIM_NETWORK": f"udp:{server_port}:{bots_port}"},
                    stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT).returncode
        finally:
            stop(bots)
        with open(serial, errors="replace") as log:
            text = log.read()
        if code != 0 or "profile-stop (exit 0)" not in text:
            raise RuntimeError(f"simulation: exit {code}, window not finished in {self.sim_ms // 60000} min "
                               f"of PC time or failed; see {serial} and {bots_log}:\n{text[-1500:]}")
        return [profile]

    def cleanup(self):
        for disk in (self.disk, self.bots_disk):   # 800 MB of the tmpfs each; a failed run is studied from its logs
            os.remove(disk)


def server_symbol(prefix):
    """Address of the server's function whose demangled name starts with `prefix`."""
    binary = os.path.join(Z386_PREFIX, SERVER[1], BIN_NAME)
    names = subprocess.run([TOOLCHAIN.tool_prefix + "nm", "-C", binary], check=True, capture_output=True, text=True).stdout
    found = [line.split(" ", 2) for line in names.splitlines() if line.split(" ", 2)[-1].startswith(prefix)]
    if len(found) != 1:
        raise RuntimeError(f"{len(found)} symbols {prefix}* in {binary}")
    return int(found[0][0], 16)


def kernel_symbol(name):
    with open(os.path.join(KERNEL_DIR, "System.map")) as symbols:
        for line in symbols:
            address, _, symbol = line.split()
            if symbol == name:
                return int(address, 16)
    raise RuntimeError(f"no {name} in the kernel's System.map")


KEPT_RUNS = 3
REPORT_ROWS = 300   # per table: a complete profile, not a top 30


def remove_old_runs():
    """Keeps the last runs only: the tmpfs is shared and each run leaves logs and payloads."""
    if not os.path.isdir(OUT_ROOT):
        return
    name = re.compile(r"z386-server-\d{8}-\d{6}")
    runs = sorted(d for d in os.listdir(OUT_ROOT) if name.fullmatch(d))
    for old in runs[:-KEPT_RUNS]:
        print(f"[z386] removing the old run {old}", flush=True)
        shutil.rmtree(os.path.join(OUT_ROOT, old))


def payload(out_dir, name, program, script_name, script):
    """A machine's WORK_DIR as a local directory: one program, its script, the datapack."""
    directory = os.path.join(out_dir, name)
    os.makedirs(os.path.join(directory, "datapack"))
    source, build_name, definitions = program[1]
    built, error = TOOLCHAIN.cross_build(source, build_name, program[0], definitions, "z386", check_cpu=["386"])
    if built is None:
        raise RuntimeError(f"{program[0]} build failed: {error}")
    shutil.copy2(built, directory)
    with open(os.path.join(directory, script_name), "w") as out:
        out.write(script)
    maincode = serversave._detect_maincode(serversave.DATAPACK_PATH)
    subprocess.run(["rsync", "-rt", f"--include=/map/main/{maincode}/", "--exclude=/map/main/*",
                    *br.server_datapack_excludes(keep_skins=True), serversave.DATAPACK_PATH.rstrip("/") + "/",   # a bot's character needs a skin
                    os.path.join(directory, "datapack") + "/"], check=True)
    return directory, maincode


def make_payloads(out_dir):
    """(the server's, the bots'): the 386's holds the server and its datapack cache, made here."""
    script = server_script()
    bh.check_light_server("z386", Z386_RAM_MB, {BIN_NAME: os.path.join(bh.REPO_ROOT, SERVER[0])}, script, BIN_NAME)
    server_dir, maincode = payload(out_dir, "payload-server", (BIN_NAME, SERVER), "workload.sh", script)
    with open(os.path.join(server_dir, "server-properties.xml"), "w") as properties:
        properties.write(br._server_properties_xml(maincode, serversave.SERVERSAVE_PORT))
    with open(os.path.join(out_dir, "save.log"), "w") as log:   # the guest's own binary, on the host's CPU
        saved = subprocess.run(["qemu-i386", "-L", GUEST_ROOT, "-E", "LD_LIBRARY_PATH=/usr/lib", f"./{BIN_NAME}", "save"],
                               cwd=server_dir, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    if saved.returncode != 0 or not os.path.exists(os.path.join(server_dir, "datapack-cache.bin")):
        raise RuntimeError(f"no datapack cache (exit {saved.returncode}): see {log.name}")
    bots_dir, _ = payload(out_dir, "payload-bots", (BOT_BIN_NAME, BOT_BENCH), "bots.sh", bots_script())
    return server_dir, bots_dir


def report(profiles, loaded, out_dir):
    """scripts/profile_report.py of retroDE_ao486, with the kernel's and the mapped files' symbols."""
    elves = []
    for guest_path, address in sorted(loaded.items()):
        local = (os.path.join(Z386_PREFIX, SERVER[1], BIN_NAME) if os.path.basename(guest_path) == BIN_NAME
                 else os.path.join(TOOLCHAIN.staging, guest_path.lstrip("/")))
        if not os.path.exists(local):
            raise RuntimeError(f"no local copy of the guest's {guest_path} ({local})")
        with open(local, "rb") as elf:
            relocated = elf.read(18)[16:18] == b"\x03\x00"   # ET_DYN: its symbols are offsets
        elves += ["--elf", f"{local}@{address:x}" if relocated else local]
    path = os.path.join(out_dir, "report.txt")
    with open(path, "w") as out:
        subprocess.run([sys.executable, os.path.join(Z386_CORE, "scripts", "profile_report.py"), *profiles,
                        "--map", os.path.join(KERNEL_DIR, "System.map"), *elves,
                        "--unistd", os.path.join(TOOLCHAIN.staging, "usr", "include", "asm", "unistd_32.h"),
                        "--nm", TOOLCHAIN.tool_prefix + "nm", "--top", str(REPORT_ROWS)], stdout=out, check=True)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--sim-minutes", type=int, default=3, help="PC time after which the simulation gives up")
    arguments = parser.parse_args()
    remove_old_runs()
    out_dir = os.path.join(OUT_ROOT, f"z386-server-{time.strftime('%Y%m%d-%H%M%S')}")
    os.makedirs(out_dir)
    server_payload, bots_payload = make_payloads(out_dir)
    target = SimTarget(out_dir, arguments.sim_minutes)
    try:
        loaded = target.stage(server_payload, bots_payload)
        print(f"[z386] staged; mapped: {', '.join(f'{p}@{a:x}' for p, a in sorted(loaded.items()))}", flush=True)
        profiles = target.profile(out_dir)
    finally:
        target.cleanup()
    print(f"[z386] report: {report(profiles, loaded, out_dir)}")


if __name__ == "__main__":
    main()
