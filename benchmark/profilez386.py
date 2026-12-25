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

Target "sim" (the only one so far): the Verilator model of the whole PC, about
4 ms of PC time per second, so a run takes hours. The disk is prepared in QEMU
(the payload fetched and tried there, the workload installed as the last boot
script), then the simulation boots it; the guest marks the workload on COM1 and
the profile covers exactly that.

    python3 profilez386.py [--workload save] [--sim-minutes 10]

Output: /mnt/data/perso/tmpfs/cc-bench-profile/z386-<workload>-<stamp>/
(report.txt, the raw profile, the serial log).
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

TOOLCHAIN = benchmark_buildroot.Toolchain(
    os.path.join(Z386_BUILD, "output"), "i386-buildroot-linux-uclibc-",
    ["sh", os.path.join(Z386_HDD, "board", "am486", "check-486.sh")], Z386_PREFIX)
KERNEL_DIR = os.path.join(Z386_BUILD, "output", "build", "linux-custom")
BIN_NAME = serversave.BIN_NAME
WORK_DIR = "/root/cc-bench"
# As the T2100 row of serversave (-O2, RAM DB, HPS cache, no DDoS filter), so the two 32-bit retro rows compare.
OPTIMIZED = {"CMAKE_BUILD_TYPE": "Release", "CMAKE_C_FLAGS_RELEASE": "-O3 -DNDEBUG",
             "CMAKE_CXX_FLAGS_RELEASE": "-O2 -DNDEBUG", "CATCHCHALLENGER_NO_STACK_PROTECTOR": "ON"}
SERVER_DEFS = {**OPTIMIZED, "CATCHCHALLENGER_DB_INTERNAL_VARS": "ON", "CATCHCHALLENGER_CACHE_HPS": "ON",
               "CATCHCHALLENGER_BENCHMARK": "ON"}
BOT_BIN_NAME = botactions.BOT_BIN_NAME
BOTS = 2            # as the T2100's first cell
SPAM_SECONDS = 10   # of PC time: 40 min of simulation
PROFILE_START = "echo profile-start > /dev/kmsg"   # the mark sim/pc_sim.cpp starts the profile at
# workload -> programs: {name: (source, build directory, cmake definitions)}, and three pieces of shell run in WORK_DIR:
# "setup" before the profile, "profiled" (it writes PROFILE_START itself; the profile ends with it), "teardown".
WORKLOADS = {
    "save": {
        "programs": {BIN_NAME: ("server/cli", "build-serversave", SERVER_DEFS)},
        "setup": "rm -f datapack-cache.bin.tmp datapack-cache.bin",
        "profiled": f"{PROFILE_START}; ./{BIN_NAME} save",
        "teardown": "true", "skins": False},
    # The running server under bot-bench's saturation, both on the 386 (benchmarkbotactions' recipe): the profile
    # starts when every bot is on the map. bot-bench is linked elsewhere so that no address belongs to two programs.
    "bots": {
        "programs": {
            BIN_NAME: ("server/cli", "build-botactions-server", {**OPTIMIZED, **botactions.SERVER_RAM_DB_DEFS}),
            BOT_BIN_NAME: ("tools/bot-bench", "build-botbench",
                           {**OPTIMIZED, "CATCHCHALLENGER_BENCHMARK": "ON",
                            "CMAKE_EXE_LINKER_FLAGS": "-Wl,-Ttext-segment=0x10000000"})},
        "setup": "\n".join([
            f"[ -f datapack-cache.bin ] || ./{BIN_NAME} save > save.log 2>&1 || {{ cat save.log; exit 1; }}",
            f"./{BIN_NAME} > server.log 2>&1 &",
            "echo $! > server.pid",
            "until grep -q 'correctly bind:' server.log; do",
            "    kill -0 $(cat server.pid) || { cat server.log; exit 1; }",
            "    sleep 1",
            "done"]),
        "profiled": "\n".join([
            f"{{ ./{BOT_BIN_NAME} --host 127.0.0.1 --port {serversave.SERVERSAVE_PORT} --bots {BOTS}"
            f" --login {botactions.BOT_LOGIN} --pass {botactions.BOT_PASS} --datapack ./datapack"
            f" --timeout {botactions.BOT_ONBOARD_TIMEOUT_S * 1000} --spam --seconds {SPAM_SECONDS} 2>&1;"
            " echo $? > bots.exit; } | while read -r line; do",
            f"    case \"$line\" in \"ON_MAP {BOTS}/{BOTS}\") {PROFILE_START};; esac",
            "    echo \"$line\"",
            "done",
            "exit $(cat bots.exit)"]),
        "teardown": "kill $(cat server.pid); wait", "skins": True}}   # a bot's character needs a skin


def workload_script(workload):
    """workload.sh of the guest's WORK_DIR: its output in /tmp/run.log, its exit code = the profiled part's."""
    parts = WORKLOADS[workload]
    return "\n".join([
        "#!/bin/sh", f"# profilez386.py, workload {workload}", f"cd {WORK_DIR} || exit 1",
        parts["setup"],
        "(", parts["profiled"], ") > /tmp/run.log 2>&1",
        "code=$?",
        'echo "profile-stop (exit $code)" > /dev/kmsg',
        parts["teardown"],
        "exit $code", ""])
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
    """A z386 PC that can run a workload under its profiler."""

    @abc.abstractmethod
    def stage(self, payload_dir, workload):
        """Put `payload_dir` in the guest's WORK_DIR, try the workload there;
        returns the load address of each ELF file of the server: {guest path: address}."""

    @abc.abstractmethod
    def profile(self, workload, out_dir):
        """Run the workload under the profiler; returns the profile files."""


class SimTarget(Target):
    """The Verilator PC of retroDE_ao486 (sim/run_pc.sh), its disk prepared in QEMU."""

    def __init__(self, out_dir, sim_minutes):
        self.disk = os.path.join(out_dir, "disk.img")
        self.sim_ms = sim_minutes * 60000
        image = os.path.join(Z386_BUILD, "output", "images", "disk.img")
        for path in (image, os.path.join(Z386_FIRMWARE, "out", "ao486.rom"), os.path.join(Z386_CORE, "sim", "run_pc.sh")):
            if not os.path.exists(path):
                raise RuntimeError(f"missing {path}")
        subprocess.run(["cp", "--sparse=always", image, self.disk], check=True)

    def stage(self, payload_dir, workload):
        programs = WORKLOADS[workload]["programs"]
        tar = os.path.join(os.path.dirname(self.disk), "payload.tar")
        subprocess.run(["tar", "-C", payload_dir, "-cf", tar, "."], check=True)
        handler = functools.partial(QuietHandler, directory=os.path.dirname(tar))
        web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=web.serve_forever, daemon=True).start()
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            telnet_port = probe.getsockname()[1]
        qemu = subprocess.Popen(
            [os.path.join(Z386_FIRMWARE, "boards", "ao486", "run_qemu.sh"), self.disk,
             os.path.join(Z386_CORE, "bios", "boot1_opensource.rom"), "-display", "none", "-serial", "null",
             "-monitor", "none", "-netdev", f"user,id=n0,hostfwd=tcp:127.0.0.1:{telnet_port}-:23",
             "-device", "ne2k_isa,netdev=n0,iobase=0x300,irq=11"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        try:
            guest = Guest("127.0.0.1", telnet_port)
            guest.must(f"mkdir -p {WORK_DIR} && cd {WORK_DIR} && "
                       f"wget -q -O - http://10.0.2.2:{web.server_address[1]}/payload.tar | tar -xf -", 600)
            guest.must("echo 0 > /proc/sys/kernel/randomize_va_space")
            code, output = guest.run(f"time sh {WORK_DIR}/workload.sh; code=$?; tail -n 40 /tmp/run.log; (exit $code)", 3600)
            print(output[-3000:])
            if code != 0:
                raise RuntimeError(f"the workload fails in QEMU (exit {code}): not simulated")
            # where the dynamic loader maps the libraries: the same in every run without randomization
            loaded = {name: guest.must(f"cd {WORK_DIR} && LD_TRACE_LOADED_OBJECTS=1 ./{name}") for name in programs}
            boot_script = "\n".join([
                "#!/bin/sh",
                "# profilez386.py: the workload, then its output and the end mark sim/pc_sim.cpp reads on COM1",
                '[ "$1" = start ] || exit 0',
                "echo 0 > /proc/sys/kernel/randomize_va_space",
                f"sh {WORK_DIR}/workload.sh",
                "while read -r line; do echo \"run: $line\" > /dev/kmsg; done < /tmp/run.log",
                "echo pc_sim-quit > /dev/kmsg", ""])
            guest.must(f"cat > /etc/init.d/S99ccprofile << 'END_OF_SCRIPT'\n{boot_script}END_OF_SCRIPT\n"
                       "chmod +x /etc/init.d/S99ccprofile")
            # the kernel's messages and the marks on COM1; no wait at the LILO prompt
            guest.must("sed -i -e 's/console=tty0/console=tty0 console=ttyS0,115200 earlyprintk=serial,ttyS0,115200/' -e 's/^timeout=.*/timeout=1/' "
                       "/etc/lilo.conf && lilo && umount /boot && sync && mount -o remount,ro / && sync", 300)
        finally:
            web.shutdown()
            qemu.terminate()
            errors = qemu.communicate()[1]
        if "terminating on signal" not in errors and errors.strip():
            print(f"[z386] QEMU: {errors.strip()[-500:]}")
        libraries = {}
        for name, trace in loaded.items():
            mapped = {m.group(1): int(m.group(2), 16) for m in re.finditer(r"=> (/\S+) \(0x([0-9a-f]+)\)", trace)}
            if not mapped:
                raise RuntimeError(f"no library address in the loader's trace of {name}:\n{trace}")
            for path, address in mapped.items():
                # the samples carry no process: an address must mean the same code in every program
                if libraries.setdefault(path, address) != address:
                    raise RuntimeError(f"{path} is mapped at {address:x} in {name} and at {libraries[path]:x} in another program")
        return {**{f"{WORK_DIR}/{name}": 0 for name in programs}, **libraries}

    def profile(self, workload, out_dir):
        profile = os.path.join(out_dir, "profile.txt")
        serial = os.path.join(out_dir, "serial.log")
        print(f"[z386] simulation started, up to {self.sim_ms // 60000} min of PC time (hours): tail -f {serial}", flush=True)
        with open(serial, "w") as log:
            code = subprocess.run(
                [os.path.join(Z386_CORE, "sim", "run_pc.sh"), "z386", os.path.join(Z386_FIRMWARE, "out", "ao486.rom"),
                 self.disk, str(self.sim_ms), profile, str(SAMPLE_PERIOD), f"{kernel_symbol('system_call'):x}"],
                stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT).returncode
        os.remove(self.disk)   # 800 MB of the tmpfs each run; a failed run is studied from its logs
        with open(serial, errors="replace") as log:
            text = log.read()
        if code != 0 or "profile-stop (exit 0)" not in text:
            raise RuntimeError(f"simulation: exit {code}, workload not finished in {self.sim_ms // 60000} min "
                               f"of PC time or failed; see {serial}:\n{text[-1500:]}")
        return [profile]


def kernel_symbol(name):
    with open(os.path.join(KERNEL_DIR, "System.map")) as symbols:
        for line in symbols:
            address, _, symbol = line.split()
            if symbol == name:
                return int(address, 16)
    raise RuntimeError(f"no {name} in the kernel's System.map")


KEPT_RUNS = 3
REPORT_ROWS = 300   # per table: a complete profile, not a top 30


def remove_old_runs(workload):
    """Keeps the last runs of this workload only: the tmpfs is shared and each run leaves logs and a payload."""
    if not os.path.isdir(OUT_ROOT):
        return
    name = re.compile(rf"z386-{re.escape(workload)}-\d{{8}}-\d{{6}}")
    runs = sorted(d for d in os.listdir(OUT_ROOT) if name.fullmatch(d))
    for old in runs[:-KEPT_RUNS]:
        print(f"[z386] removing the old run {old}", flush=True)
        shutil.rmtree(os.path.join(OUT_ROOT, old))


def make_payload(out_dir, workload):
    """The guest's WORK_DIR as a local directory: programs, workload.sh, properties, datapack."""
    payload = os.path.join(out_dir, "payload")
    os.makedirs(os.path.join(payload, "datapack"))
    for name, (source, build_name, definitions) in WORKLOADS[workload]["programs"].items():
        program, error = TOOLCHAIN.cross_build(source, build_name, name, definitions, "z386", check_cpu=["386"])
        if program is None:
            raise RuntimeError(f"{name} build failed: {error}")
        shutil.copy2(program, payload)
    with open(os.path.join(payload, "workload.sh"), "w") as script:
        script.write(workload_script(workload))
    maincode = serversave._detect_maincode(serversave.DATAPACK_PATH)
    with open(os.path.join(payload, "server-properties.xml"), "w") as properties:
        properties.write(br._server_properties_xml(maincode, serversave.SERVERSAVE_PORT))
    subprocess.run(["rsync", "-rt", f"--include=/map/main/{maincode}/", "--exclude=/map/main/*",
                    *br.server_datapack_excludes(keep_skins=WORKLOADS[workload]["skins"]), serversave.DATAPACK_PATH.rstrip("/") + "/",
                    os.path.join(payload, "datapack") + "/"], check=True)
    return payload


def report(profiles, loaded, out_dir, workload):
    """scripts/profile_report.py of retroDE_ao486, with the kernel's and the mapped files' symbols."""
    elves = []
    for guest_path, address in sorted(loaded.items()):
        program = WORKLOADS[workload]["programs"].get(os.path.basename(guest_path))
        local = (os.path.join(Z386_PREFIX, program[1], os.path.basename(guest_path)) if program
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
    parser.add_argument("--workload", choices=sorted(WORKLOADS), default="save")
    parser.add_argument("--sim-minutes", type=int, default=10, help="PC time after which the simulation gives up")
    arguments = parser.parse_args()
    remove_old_runs(arguments.workload)
    out_dir = os.path.join(OUT_ROOT, f"z386-{arguments.workload}-{time.strftime('%Y%m%d-%H%M%S')}")
    os.makedirs(out_dir)
    payload = make_payload(out_dir, arguments.workload)
    target = SimTarget(out_dir, arguments.sim_minutes)
    try:
        loaded = target.stage(payload, arguments.workload)
    except BaseException:
        os.remove(target.disk)   # as after the simulation: nothing to study on it
        raise
    print(f"[z386] staged; mapped: {', '.join(f'{p}@{a:x}' for p, a in sorted(loaded.items()))}", flush=True)
    profiles = target.profile(arguments.workload, out_dir)
    print(f"[z386] report: {report(profiles, loaded, out_dir, arguments.workload)}")


if __name__ == "__main__":
    main()
