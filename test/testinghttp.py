#!/usr/bin/env python3
"""
testinghttp.py — CatchChallenger HTTP mirror testing.

Steps:
  1. Check automatic_account_creation is true in server-properties.xml
  2. Update symlink  datapack -> server build's datapack/
  3. Run datapack-archive.sh   (cwd = WWW_ROOT)
  4. Run mirror-json-generator.php  (cwd = official-server/)
  5. Build & start server-filedb, wait for "correctly bind:"
  6. Build & run qtcpu800x600 client connecting via --host/--port
"""

# Drop the .pyc cache for this process so import diagnostic / build_paths /
# remote_build never lands a __pycache__/ dir in the source tree.  Set
# before the first LOCAL import; stdlib bytecode is unaffected.
import sys
import process_helpers
import wall_cap
wall_cap.arm()
import cleanup_helpers
sys.dont_write_bytecode = True


import os, sys, signal, subprocess, threading, multiprocessing, json, shutil, re, time
import io, tarfile, tempfile, functools, http.server
import diagnostic
import build_paths
from cmd_helpers import (clamp_local, assert_port_or_fail,
                         assert_port_or_fail_with_remotes)
from remote_build import all_enabled_exec_nodes


def _host_port_from_args(args):
    """Extract --host / --port from a flat client-arg list. Defaults
    ("localhost", 61917) match the qtcpu800x600 default, so callers can
    omit the explicit flags without breaking the TCP-reachability probe
    that runs before each client launch."""
    host = "localhost"
    port = 61917
    idx = 0
    while idx < len(args) - 1:
        if args[idx] == "--host":
            host = args[idx + 1]
        elif args[idx] == "--port":
            try:
                port = int(args[idx + 1])
            except (ValueError, TypeError):
                pass
        idx += 1
    return host, port

build_paths.ensure_root()

DIAG = diagnostic.parse_diag_args()
_DIAG_SUFFIX = diagnostic.build_dir_suffix(DIAG)

# ── config ─────────────────────────────────────────────────────────────────
_CONFIG_PATH = os.path.join(os.path.expanduser("~"), ".config", "catchchallenger-testing", "config.json")
with open(_CONFIG_PATH, "r") as _f:
    _config = json.load(_f)

# ── paths ───────────────────────────────────────────────────────────────────
ROOT       = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QMAKE      = _config["qmake"]
NPROC      = str(multiprocessing.cpu_count())
HTTP_DATAPACK_MIRROR = _config["httpDatapackMirror"]
SERVER_HOST = _config["server_host"]
SERVER_PORT = _config["server_port"]

SERVER_FILEDB_PRO  = os.path.join(ROOT, "server/cli/catchchallenger-server-filedb.pro")
# Diagnostic builds use their own dir so they don't share .o files with the
# regular reference build (which stays the source of server-properties.xml).
# After the qmake -> CMake migration the reference dir produced by
# testingserver.py is now `testing-filedb` (see testingserver.py:1256);
# match that so the symlink + server-properties.xml lookups land on the
# already-populated build tree.
_SERVER_REF_BUILD  = build_paths.build_path("server/cli/build/testing-filedb")
SERVER_BUILD       = _SERVER_REF_BUILD if not _DIAG_SUFFIX else _SERVER_REF_BUILD + _DIAG_SUFFIX
SERVER_BIN_NAME    = "catchchallenger-server-cli"

CLIENT_CPU_PRO     = os.path.join(ROOT, "client/qtcpu800x600/qtcpu800x600.pro")
# build dir is suffixed below once DIAG is parsed so diagnostic runs do not
# collide with the regular build's object files.
CLIENT_CPU_BUILD   = build_paths.build_path("client/qtcpu800x600/build/testing-cpu" + _DIAG_SUFFIX)
CLIENT_CPU_BIN     = "catchchallenger"

# gateway between the client and the server, syncing its own datapack from the mirror
GATEWAY_PRO        = os.path.join(ROOT, "server/gateway/gateway.pro")
GATEWAY_BUILD      = build_paths.build_path("server/gateway/build/testing-http-gateway" + _DIAG_SUFFIX)
GATEWAY_BIN        = "catchchallenger-gateway"
GATEWAY_PORT       = 61923
GATEWAY_DATAPACK   = os.path.join(GATEWAY_BUILD, "datapack")
cleanup_helpers.register_build_dir(GATEWAY_BUILD)

# Neither SERVER_BUILD (= testing-filedb) nor CLIENT_CPU_BUILD
# (= testing-cpu) is registered for atexit cleanup — both are
# shared with the other testing*.py scripts that run before/after
# this one. The all.sh post-success sweep takes care of wiping them.

CLIENT_DATAPACK_CACHE = os.path.expanduser(_config["paths"]["client_datapack_cache"])
CLIENT_CACHE_DIR      = os.path.join(CLIENT_DATAPACK_CACHE, f"argument-{_config['server_host']}-{_config['server_port']}")
CLIENT_CACHE_BIN      = CLIENT_CACHE_DIR + "-cache"
CLIENT_SETTINGS       = os.path.expanduser("~/.config/CatchChallenger/client-qtcpu800x600.conf")

WWW_ROOT           = _config["paths"]["www_root"]
DATAPACK_SYMLINK   = os.path.join(WWW_ROOT, "datapack")
DATAPACK_TARGET    = os.path.join(SERVER_BUILD, "datapack")
OFFICIAL_SERVER    = os.path.join(WWW_ROOT, "official-server")
SERVER_PROPS       = os.path.join(SERVER_BUILD, "server-properties.xml")

COMPILE_TIMEOUT      = 600
SERVER_READY_TIMEOUT = 60
CLIENT_TIMEOUT       = 60

NICE_PREFIX = ["nice", "-n", "19", "ionice", "-c", "3"]

# ── colours ─────────────────────────────────────────────────────────────────
C_GREEN  = "\033[92m"
C_RED    = "\033[91m"
C_YELLOW = "\033[93m"
C_CYAN   = "\033[96m"
C_RESET  = "\033[0m"

results = []
_last_log_time = [time.monotonic()]
total_expected = [0]
server_proc = None

SCRIPT_NAME = os.path.basename(__file__)
from test_config import FAILED_JSON


import failed_cases as _fc
import phase_timer


def load_failed_cases():
    """Load failed cases for this script.  See failed_cases.load_names()."""
    return _fc.load_names(SCRIPT_NAME)


def should_run(test_name, failed_cases):
    if failed_cases is None:
        return True
    return test_name in failed_cases


def save_failed_cases():
    """Persist failures (with detail strings) under SCRIPT_NAME."""
    failed = []
    for name, ok, detail, _elapsed in results:
        if not ok:
            d = _fc.make_detail(detail)
            d.update(_fc.pop_extras(name))
            failed.append((name, d))
    _fc.save(SCRIPT_NAME, failed)


def log_info(msg):
    print(f"{phase_timer.t()} {C_CYAN}[INFO]{C_RESET} {msg}")
def log_pass(name, detail=""):
    now = time.monotonic()
    elapsed = now - _last_log_time[0]
    _last_log_time[0] = now
    results.append((name, True, detail, elapsed))
    if len(results) > total_expected[0]:
        total_expected[0] = len(results)
    print(f"{phase_timer.t()} {C_GREEN}[PASS]{C_RESET} {len(results)}/{total_expected[0]} {name}  {detail}  ({elapsed:.1f}s)")
    phase_timer.record_event("pass", name, ok=True, dt=elapsed, detail=detail)
def log_fail(name, detail=""):
    now = time.monotonic()
    elapsed = now - _last_log_time[0]
    _last_log_time[0] = now
    results.append((name, False, detail, elapsed))
    if len(results) > total_expected[0]:
        total_expected[0] = len(results)
    print(f"{phase_timer.t()} {C_RED}[FAIL]{C_RESET} {len(results)}/{total_expected[0]} {name}  {detail}  ({elapsed:.1f}s)")
    phase_timer.record_event("fail", name, ok=False, dt=elapsed, detail=detail)
    li = 0
    _ctx = diagnostic.last_cmd_lines()
    while li < len(_ctx):
        print(_ctx[li])
        li += 1


# ── helpers ─────────────────────────────────────────────────────────────────
def ensure_dir(path):
    os.makedirs(path, exist_ok=True)

def clean_build_artifacts(build_dir):
    if not os.path.isdir(build_dir):
        return
    import glob as _glob
    for pattern in ("*.o", "moc_*.cpp", "qrc_*.cpp", "ui_*.h", "Makefile"):
        for f in _glob.glob(os.path.join(build_dir, pattern)):
            os.remove(f)

def set_map_visibility_minimize(build_dir, value):
    xml_path = os.path.join(build_dir, "server-properties.xml")
    if not os.path.exists(xml_path):
        return
    if os.path.islink(xml_path):
        target = os.path.realpath(xml_path)
        os.remove(xml_path)
        shutil.copy2(target, xml_path)
    with open(xml_path, "r") as f:
        content = f.read()
    content = re.sub(r'<minimize\s+value="[^"]*"',
                     f'<minimize value="{value}"', content)
    with open(xml_path, "w") as f:
        f.write(content)
    log_info(f'server-properties.xml minimize="{value}"')

def set_http_datapack_mirror(build_dir, value):
    xml_path = os.path.join(build_dir, "server-properties.xml")
    if not os.path.exists(xml_path):
        return
    if os.path.islink(xml_path):
        target = os.path.realpath(xml_path)
        os.remove(xml_path)
        shutil.copy2(target, xml_path)
    with open(xml_path, "r") as f:
        content = f.read()
    if re.search(r'httpDatapackMirror\s+value="[^"]*"', content):
        content = re.sub(r'httpDatapackMirror\s+value="[^"]*"',
                         f'httpDatapackMirror value="{value}"', content)
    else:
        # The server reads httpDatapackMirror at TOP LEVEL (main-unix2.cpp:133,
        # after endGroup). A freshly-seeded server-properties.xml (self-bootstrap)
        # has NO such entry, so a bare re.sub would be a NO-OP and the server
        # would start with an EMPTY mirror -> the char-list reply carries no
        # mirror -> an empty-cache client falls back to the internal protocol
        # instead of HTTP (the flaky case3). Insert it as a direct child of
        # <configuration> so the mirror is ALWAYS present and deterministic.
        content = content.replace(
            "<configuration>",
            f'<configuration>\n    <httpDatapackMirror value="{value}"/>', 1)
    with open(xml_path, "w") as f:
        f.write(content)
    log_info(f'server-properties.xml httpDatapackMirror="{value}"')

def get_allowed_extensions():
    hpp = os.path.join(ROOT, "general", "base", "GeneralVariable.hpp")
    with open(hpp, "r") as f:
        content = f.read()
    m = re.search(r'CATCHCHALLENGER_EXTENSION_ALLOWED\s+"([^"]+)"', content)
    if not m:
        return set()
    return set(m.group(1).split(";"))

DATAPACK_FILE_RE = re.compile(r'^[0-9a-z_./-]*[0-9a-z]\.[a-z]{2,4}$')

def datapack_checksum(directory, allowed_ext):
    """Compute a checksum of all allowed files in directory, excluding map/main/."""
    import hashlib
    h = hashlib.sha256()
    files = []
    for dirpath, _dirs, filenames in os.walk(directory):
        rel_dir = os.path.relpath(dirpath, directory)
        if rel_dir.startswith("map" + os.sep + "main") or rel_dir.startswith("map/main"):
            continue
        for fn in filenames:
            ext = fn.rsplit(".", 1)[-1] if "." in fn else ""
            rel_path = os.path.relpath(os.path.join(dirpath, fn), directory)
            if ext in allowed_ext and DATAPACK_FILE_RE.match(rel_path):
                files.append(os.path.join(dirpath, fn))
    files.sort()
    idx = 0
    while idx < len(files):
        with open(files[idx], "rb") as f:
            h.update(f.read())
        idx += 1
    return h.hexdigest()

def dir_checksum(directory, allowed_ext):
    """Compute checksum of all allowed files in directory recursively."""
    import hashlib
    h = hashlib.sha256()
    files = []
    for dirpath, _dirs, filenames in os.walk(directory):
        for fn in filenames:
            ext = fn.rsplit(".", 1)[-1] if "." in fn else ""
            if ext in allowed_ext:
                files.append(os.path.join(dirpath, fn))
    files.sort()
    idx = 0
    while idx < len(files):
        with open(files[idx], "rb") as f:
            h.update(f.read())
        idx += 1
    return h.hexdigest()

def check_datapack_match(label, server_datapack, client_cache_dir):
    allowed = get_allowed_extensions()
    if not os.path.isdir(client_cache_dir):
        log_fail(f"{label}: datapack match", "client cache dir not found")
        return
    server_hash = datapack_checksum(server_datapack, allowed)
    client_hash = datapack_checksum(client_cache_dir, allowed)
    if server_hash == client_hash:
        log_pass(f"{label}: datapack base match", f"checksums equal ({server_hash[:16]}...)")
    else:
        log_fail(f"{label}: datapack base match",
                 f"server={server_hash[:16]}... client={client_hash[:16]}...")

def dir_checksum_exclude_sub(directory, allowed_ext):
    """Compute checksum excluding sub/ subdirectories."""
    import hashlib
    h = hashlib.sha256()
    files = []
    for dirpath, _dirs, filenames in os.walk(directory):
        rel_dir = os.path.relpath(dirpath, directory)
        if rel_dir.startswith("sub" + os.sep) or rel_dir.startswith("sub/") or rel_dir == "sub":
            continue
        for fn in filenames:
            ext = fn.rsplit(".", 1)[-1] if "." in fn else ""
            rel_path = os.path.relpath(os.path.join(dirpath, fn), directory)
            if ext in allowed_ext and DATAPACK_FILE_RE.match(rel_path):
                files.append(os.path.join(dirpath, fn))
    files.sort()
    idx = 0
    while idx < len(files):
        with open(files[idx], "rb") as f:
            h.update(f.read())
        idx += 1
    return h.hexdigest()

def check_datapack_main_match(label, server_datapack, client_cache_dir, maincode):
    allowed = get_allowed_extensions()
    server_main = os.path.join(server_datapack, "map", "main", maincode)
    client_main = os.path.join(client_cache_dir, "map", "main", maincode)
    if not os.path.isdir(server_main):
        log_fail(f"{label}: datapack main match", f"server map/main/{maincode} not found")
        return
    if not os.path.isdir(client_main):
        log_fail(f"{label}: datapack main match", f"client map/main/{maincode} not found")
        return
    server_hash = dir_checksum_exclude_sub(server_main, allowed)
    client_hash = dir_checksum_exclude_sub(client_main, allowed)
    if server_hash == client_hash:
        log_pass(f"{label}: datapack main match", f"map/main/{maincode} checksums equal ({server_hash[:16]}...)")
    else:
        log_fail(f"{label}: datapack main match",
                 f"map/main/{maincode} server={server_hash[:16]}... client={client_hash[:16]}...")

def path_to_settings_key(path):
    return path.lstrip('/').rstrip('/').replace('/', '\\')

def set_client_hashes_random():
    if not os.path.isfile(CLIENT_SETTINGS):
        return
    key_prefix = path_to_settings_key(CLIENT_CACHE_DIR)
    random_hash = os.urandom(32).hex()
    with open(CLIENT_SETTINGS, 'r') as f:
        lines = f.readlines()
    new_lines = []
    for line in lines:
        if key_prefix in line and '=' in line:
            key = line.split('=', 1)[0]
            new_lines.append(f"{key}={random_hash}\n")
        else:
            new_lines.append(line)
    with open(CLIENT_SETTINGS, 'w') as f:
        f.writelines(new_lines)
    log_info("client settings: all hashes set to random")

def setup_client_cache_partial(server_datapack):
    if os.path.exists(CLIENT_CACHE_DIR):
        shutil.rmtree(CLIENT_CACHE_DIR)
    shutil.copytree(server_datapack, CLIENT_CACHE_DIR,
                    ignore=shutil.ignore_patterns(".git"))
    all_files = []
    for dirpath, _dirs, files in os.walk(CLIENT_CACHE_DIR):
        for f in files:
            all_files.append(os.path.join(dirpath, f))
    kept = all_files[0] if all_files else None
    idx = 1
    while idx < len(all_files):
        os.remove(all_files[idx])
        idx += 1
    for dirpath, _dirs, _files in os.walk(CLIENT_CACHE_DIR, topdown=False):
        if not os.listdir(dirpath) and dirpath != CLIENT_CACHE_DIR:
            os.rmdir(dirpath)
    with open(os.path.join(CLIENT_CACHE_DIR, "toremove.xml"), 'w') as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n<test>toremove</test>\n')
    if kept:
        log_info(f"client cache: kept {os.path.relpath(kept, CLIENT_CACHE_DIR)} + toremove.xml")

def setup_client_cache_empty():
    if os.path.exists(CLIENT_CACHE_DIR):
        shutil.rmtree(CLIENT_CACHE_DIR)
    os.makedirs(CLIENT_CACHE_DIR, exist_ok=True)
    log_info("client cache: emptied")

def clear_client_bin_cache():
    if os.path.isdir(CLIENT_CACHE_BIN):
        shutil.rmtree(CLIENT_CACHE_BIN)
        log_info(f"cleared client binary cache: {CLIENT_CACHE_BIN}")

def forge_mirror_base_archive(archive):
    """Replace the mirror's base archive by a VALID one holding one altered
    file, as a compromised mirror would serve it. Returns the original bytes
    (to write back), or None when the archive could not be forged."""
    with open(archive, "rb") as f:
        original = f.read()
    with tempfile.TemporaryDirectory() as tmp:
        plain = os.path.join(tmp, "orig.tar")
        forged = os.path.join(tmp, "forged.tar")
        rc, out = run_cmd(["zstd", "-d", "-f", "-o", plain, archive], tmp, timeout=120)
        if rc != 0:
            log_info(f"forge: zstd -d failed rc={rc}: {out.strip()[-200:]}")
            return None
        altered = None
        with tarfile.open(plain) as src, \
                tarfile.open(forged, "w", format=tarfile.USTAR_FORMAT) as dst:
            for member in src:
                data = None
                if member.isfile():
                    data = src.extractfile(member).read()
                    if altered is None and member.name.endswith("informations.xml"):
                        data += b"\n<!-- altered by the mirror -->\n"
                        member.size = len(data)
                        altered = member.name
                dst.addfile(member, io.BytesIO(data) if data is not None else None)
        if altered is None:
            log_info("forge: informations.xml not found in the base archive")
            return None
        # zstd from a real file: the frame carries the content size TarDecode needs
        rc, out = run_cmd(["zstd", "-f", "-o", archive, forged], tmp, timeout=120)
        if rc != 0:
            log_info(f"forge: zstd failed rc={rc}: {out.strip()[-200:]}")
            with open(archive, "wb") as f:
                f.write(original)
            return None
    log_info(f"mirror base archive forged: {altered} altered")
    return original

def run_cmd_raw(args, cwd, timeout=COMPILE_TIMEOUT):
    """Run command and return (returncode, raw bytes)."""
    timeout = clamp_local(timeout)
    diagnostic.record_cmd(NICE_PREFIX + list(args), cwd)
    try:
        p = subprocess.run(NICE_PREFIX + list(args), cwd=cwd, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return p.returncode, p.stdout
    except subprocess.TimeoutExpired:
        return -1, b""

def generate_datapack_lists(www_root):
    """Generate base.txt and main-*/sub-* using datapack-list.php."""
    datapack_list_php = os.path.join(www_root, "datapack-list.php")
    if not os.path.isfile(datapack_list_php):
        log_fail("generate datapack lists", f"not found: {datapack_list_php}")
        return
    datapack_list_dir = os.path.join(www_root, "datapack-list")
    ensure_dir(datapack_list_dir)
    # base
    rc, raw = run_cmd_raw(["php", datapack_list_php], www_root, timeout=120)
    if rc != 0:
        log_fail("generate base.txt", f"rc={rc}")
        return
    with open(os.path.join(datapack_list_dir, "base.txt"), "wb") as f:
        f.write(raw)
    log_info("generated base.txt")
    # main-* and sub-*
    map_main = os.path.join(www_root, "datapack", "map", "main")
    if os.path.isdir(map_main):
        for mc in sorted(os.listdir(map_main)):
            if not os.path.isdir(os.path.join(map_main, mc)):
                continue
            rc, raw = run_cmd_raw(["php", datapack_list_php, f"main={mc}"], www_root, timeout=120)
            if rc == 0:
                with open(os.path.join(datapack_list_dir, f"main-{mc}.txt"), "wb") as f:
                    f.write(raw)
                log_info(f"generated main-{mc}.txt")
            sub_dir = os.path.join(map_main, mc, "sub")
            if os.path.isdir(sub_dir):
                for sc in sorted(os.listdir(sub_dir)):
                    if not os.path.isdir(os.path.join(sub_dir, sc)):
                        continue
                    rc, raw = run_cmd_raw(["php", datapack_list_php, f"main={mc}", f"sub={sc}"], www_root, timeout=120)
                    if rc == 0:
                        with open(os.path.join(datapack_list_dir, f"sub-{mc}-{sc}.txt"), "wb") as f:
                            f.write(raw)
                        log_info(f"generated sub-{mc}-{sc}.txt")

def run_cmd(args, cwd, timeout=COMPILE_TIMEOUT, env=None):
    timeout = clamp_local(timeout)
    diagnostic.record_cmd(NICE_PREFIX + list(args), cwd)
    try:
        p = subprocess.run(NICE_PREFIX + list(args), cwd=cwd, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           env=env or os.environ)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return -1, f"TIMEOUT after {timeout}s"

def build_project(pro_file, build_dir, label):
    """Phase 5 (qmake -> CMake) port via cmake_helpers."""
    import cmake_helpers as _ch
    return _ch.build_project(
        pro_file, build_dir, label,
        root=ROOT, nproc=NPROC,
        log_info=log_info, log_pass=log_pass, log_fail=log_fail,
        ensure_dir=ensure_dir, run_cmd=run_cmd,
        diag=DIAG, diag_module=diagnostic,
    )

_TEST_SERVER_PROPERTIES_SEED = """<?xml version="1.0"?>
<configuration>
    <server-port value="{port}"/>
    <automatic_account_creation value="true"/>
    <master>
        <external-server-port value="{port}"/>
    </master>
</configuration>
"""


def _force_test_server_settings(build_dir):
    """Flip server-properties.xml so the http test's autologin clients
    can connect:
      * automatic_account_creation=true (default false rejects autologin).
      * server-port pinned to SERVER_PORT (server otherwise picks a
        RANDOM port on first init, defeating the TCP probe + clients).
    Seeds the file when it doesn't exist yet (fresh build dir)."""
    xml = os.path.join(build_dir, "server-properties.xml")
    if not os.path.exists(xml):
        os.makedirs(build_dir, exist_ok=True)
        with open(xml, "w") as f:
            f.write(_TEST_SERVER_PROPERTIES_SEED.format(port=SERVER_PORT))
        return
    if os.path.islink(xml):
        target = os.path.realpath(xml)
        os.remove(xml)
        shutil.copy2(target, xml)
    with open(xml, "r") as f:
        content = f.read()
    content = re.sub(r'automatic_account_creation\s+value="[^"]*"',
                     'automatic_account_creation value="true"', content)
    content = re.sub(r'(?<!external-)server-port\s+value="[^"]*"',
                     f'server-port value="{SERVER_PORT}"', content)
    content = re.sub(r'external-server-port\s+value="[^"]*"',
                     f'external-server-port value="{SERVER_PORT}"', content)
    with open(xml, "w") as f:
        f.write(content)


def _set_main_datapack_code(build_dir, maincode):
    """Set <content><mainDatapackCode value="..."/></content> in
    server-properties.xml so the served maincode is deterministic.

    The server reads mainDatapackCode INSIDE the <content> group
    (server/cli/main-unix2.cpp: settings->beginGroup("content")). A top-level
    entry is IGNORED — the server then defaults to the first map/main/* folder
    (alphabetically "generated", the tileset-tagger's incomplete output) and
    writes THAT back into <content>. So strip every stray mainDatapackCode
    (top-level or duplicate) and write exactly one inside <content>."""
    xml = os.path.join(build_dir, "server-properties.xml")
    if not os.path.isfile(xml):
        return
    with open(xml, "r") as f:
        content = f.read()
    # drop every existing mainDatapackCode element, wherever it sits
    content = re.sub(r'[ \t]*<mainDatapackCode\s+value="[^"]*"\s*/>\s*\n?', '', content)
    entry = f'<mainDatapackCode value="{maincode}"/>'
    if re.search(r'<content\s*>', content):
        content = re.sub(r'(<content\s*>)', r'\1\n        ' + entry, content, count=1)
    else:
        content = content.replace(
            "<configuration>",
            f'<configuration>\n    <content>\n        {entry}\n    </content>', 1)
    with open(xml, "w") as f:
        f.write(content)


def _ensure_reference_build():
    """Self-bootstrap SERVER_BUILD (testing-filedb) so the setup checks below
    have a real server-properties.xml + datapack to validate.

    testinghttp historically REUSED testingserver.py's testing-filedb build as
    "the source of server-properties.xml". But testingserver tears that dir down
    on cleanup (rmtree datapack + remove_cache), and testinghttp can also run
    first or standalone, so the reused dir may be absent — the setup checks then
    fail instantly with "server-properties.xml not found" / "datapack dir not
    found". Build + stage our own instead; a test must not depend on another
    test's leftover state. Idempotent: build_project is a ccache no-op when
    current, and we only (re)stage / seed when missing. Returns True on success."""
    if not build_project(SERVER_FILEDB_PRO, SERVER_BUILD, "server-filedb"):
        return False
    # stage the primary datapack (symlink to the shared staged cache), mirroring
    # testingserver.setup_server_datapack — an instant ln -s, not a copytree.
    dst = os.path.join(SERVER_BUILD, "datapack")
    maincode = "test"
    if not os.path.isdir(dst):
        import datapack_stage as _ds
        dp_src = _config["paths"]["datapacks"][0]
        staged = _ds.staged_local(dp_src)
        if os.path.islink(dst) or os.path.isfile(dst):
            os.remove(dst)
        os.makedirs(SERVER_BUILD, exist_ok=True)
        os.symlink(staged, dst)
        log_info(f"self-bootstrap: datapack {dst} -> {staged}")
    # drop any stale HPS cache + file-db state a prior run (or testingserver)
    # left behind: both are maincode-specific and would make the server keep
    # serving the previous maincode ("generated") regardless of the corrected
    # server-properties.xml below.
    _stale_cache = os.path.join(SERVER_BUILD, "datapack-cache.bin")
    if os.path.isfile(_stale_cache):
        os.remove(_stale_cache)
    _stale_db = os.path.join(SERVER_BUILD, "database")
    if os.path.isdir(_stale_db):
        shutil.rmtree(_stale_db, ignore_errors=True)
    # pick a COMPLETE mainDatapackCode present in the staged datapack. Prefer
    # the canonical harness maincode "test" (small + complete), then "generated"
    # (the full game world, map-procedural-generation's output — it replaced
    # "official", which was dropped from the datapack).
    map_main = os.path.join(dst, "map", "main")
    if os.path.isdir(map_main):
        codes = sorted(d for d in os.listdir(map_main)
                       if os.path.isdir(os.path.join(map_main, d)))
        if "test" in codes:
            maincode = "test"
        elif "generated" in codes:
            maincode = "generated"
        elif codes:
            maincode = codes[0]
    # ensure server-properties.xml exists (seed if missing) then FORCE the
    # chosen maincode + automatic_account_creation + pinned port. Forcing the
    # maincode every run (not just seed-when-missing) makes the served datapack
    # deterministic even when a stale file from a prior run / testingserver
    # pinned an incomplete maincode.
    if not os.path.isfile(SERVER_PROPS):
        os.makedirs(SERVER_BUILD, exist_ok=True)
        with open(SERVER_PROPS, "w") as f:
            f.write(_TEST_SERVER_PROPERTIES_SEED.format(port=SERVER_PORT))
        log_info("self-bootstrap: seeded server-properties.xml")
    _set_main_datapack_code(SERVER_BUILD, maincode)
    _force_test_server_settings(SERVER_BUILD)
    log_info(f"self-bootstrap: server-properties.xml maincode={maincode}")
    return True


def _spawn_and_wait_bind(binary, build_dir):
    """Start a server binary and wait for its "correctly bind:" line.
    Returns (proc, output_lines, reader_thread, ready)."""
    env = os.environ.copy()
    for k, v in diagnostic.runtime_env(DIAG).items():
        env[k] = v
    wrapper = diagnostic.runtime_wrapper(DIAG)
    srv_args = NICE_PREFIX + wrapper + [binary]
    diagnostic.record_cmd(srv_args, build_dir)
    proc = subprocess.Popen(
        srv_args, cwd=build_dir,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
        preexec_fn=process_helpers.setsid_and_pdeathsig)
    ready = threading.Event()
    output_lines = []
    def reader():
        for raw in iter(proc.stdout.readline, b""):
            line = raw.decode(errors="replace").rstrip("\n")
            output_lines.append(line)
            if "correctly bind:" in line:
                ready.set()
    t = threading.Thread(target=reader, daemon=True)
    t.start()
    is_ready = ready.wait(timeout=diagnostic.scale_timeout(DIAG, SERVER_READY_TIMEOUT))
    return proc, output_lines, t, is_ready

def _terminate(proc):
    try: os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
    except ProcessLookupError: pass
    try: proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        try: os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
        except ProcessLookupError: pass
        proc.wait(timeout=5)

def start_server(build_dir, bin_name=SERVER_BIN_NAME):
    global server_proc
    binary = os.path.join(build_dir, bin_name)
    if not os.path.isfile(binary):
        log_fail("start server", f"binary not found: {binary}")
        return None
    _force_test_server_settings(build_dir)
    log_info(f"starting server: {binary}")
    server_proc, output_lines, _reader, is_ready = _spawn_and_wait_bind(binary, build_dir)
    if is_ready:
        log_pass("server start", "correctly bind: detected")
        return server_proc
    else:
        log_fail("server start", "timeout waiting for 'correctly bind:'")
        for l in output_lines[-30:]:
            print(f"  | {l}")
        stop_server()
        return None

def stop_server():
    global server_proc
    if server_proc is None:
        return
    log_info("stopping server")
    _terminate(server_proc)
    server_proc = None

# ── gateway ─────────────────────────────────────────────────────────────────
gateway_proc = None
gateway_output = []
gateway_reader = None

def write_gateway_settings():
    """gateway.xml next to the binary: relay to the test server, no mirror
    rewrite (the client gets the datapack from the gateway over the protocol)."""
    ensure_dir(GATEWAY_BUILD)
    with open(os.path.join(GATEWAY_BUILD, "gateway.xml"), "w") as f:
        f.write('<?xml version="1.0"?>\n'
                '<configuration>\n'
                '    <ip value=""/>\n'
                f'    <port value="{GATEWAY_PORT}"/>\n'
                f'    <destination_ip value="{SERVER_HOST}"/>\n'
                f'    <destination_port value="{SERVER_PORT}"/>\n'
                '    <destination_proxy_ip value=""/>\n'
                '    <destination_proxy_port value="1"/>\n'
                '    <httpDatapackMirrorRewriteBase value=""/>\n'
                '    <httpDatapackMirrorRewriteMainAndSub value=""/>\n'
                '    <commandUpdateDatapack>\n'
                '        <base value=""/>\n'
                '        <main value=""/>\n'
                '        <sub value=""/>\n'
                '    </commandUpdateDatapack>\n'
                '</configuration>\n')

def empty_gateway_datapack():
    """The gateway owns a writable datapack copy; empty = all to get from the mirror."""
    if os.path.islink(GATEWAY_DATAPACK):
        os.remove(GATEWAY_DATAPACK)
    elif os.path.isdir(GATEWAY_DATAPACK):
        shutil.rmtree(GATEWAY_DATAPACK)
    os.makedirs(GATEWAY_DATAPACK)
    log_info("gateway datapack: emptied")

class _QuietMirrorHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *_args):
        pass

def start_local_mirror():
    """Serve the mirror directory on 127.0.0.1, returns (httpd, url).
    The gateway (libcurl) resolves the mirror host NAME to ::1 first, where the
    host web server has no vhost for it; an IPv4 literal has no such ambiguity."""
    handler = functools.partial(_QuietMirrorHandler,
                                directory=os.path.join(WWW_ROOT, "mirror"))
    httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    return httpd, f"http://127.0.0.1:{httpd.server_address[1]}/"

def start_gateway():
    global gateway_proc, gateway_output, gateway_reader
    binary = os.path.join(GATEWAY_BUILD, GATEWAY_BIN)
    if not os.path.isfile(binary):
        log_fail("gateway start", f"binary not found: {binary}")
        return False
    write_gateway_settings()
    gateway_proc, gateway_output, gateway_reader, is_ready = _spawn_and_wait_bind(binary, GATEWAY_BUILD)
    if is_ready:
        log_pass("gateway start", "correctly bind: detected")
        return True
    log_fail("gateway start", "timeout waiting for 'correctly bind:'")
    for l in gateway_output[-30:]:
        print(f"  | {l}")
    stop_gateway()
    return False

def stop_gateway():
    """Stop the gateway, return all it printed."""
    global gateway_proc
    if gateway_proc is None:
        return ""
    log_info("stopping gateway")
    _terminate(gateway_proc)
    gateway_reader.join(timeout=5)
    gateway_proc = None
    return "\n".join(gateway_output)

def run_client(build_dir, bin_name, args, label, timeout=CLIENT_TIMEOUT,
               success_marker=None, fail_marker=None, expect_drop=False):
    binary = os.path.join(build_dir, bin_name)
    if not os.path.isfile(binary):
        log_fail(label, f"binary not found")
        return False, ""
    # Local-only probe — see CLAUDE.md "Network …": the firewall
    # blocks NEW connections from exec_nodes back to the test box, so
    # remote probes would always FAIL by design when the server runs here.
    host, port = _host_port_from_args(args)
    if not assert_port_or_fail(host, port, log_fail, label):
        return False, ""
    log_info(f"running: {bin_name} {' '.join(args)}")
    env = os.environ.copy()
    env["QT_QPA_PLATFORM"] = "offscreen"
    for k, v in diagnostic.runtime_env(DIAG).items():
        env[k] = v
    timeout = diagnostic.scale_timeout(DIAG, timeout)
    wrapper = diagnostic.runtime_wrapper(DIAG)
    if wrapper:
        # gdb + valgrind don't compose well — run the binary under valgrind
        # directly when in valgrind mode.
        gdb_args = wrapper + [binary] + args
    elif shutil.which("gdb") is not None:
        gdb_args = ["gdb", "-batch",
                    "-ex", "set breakpoint pending on",
                    "-ex", "handle SIGPIPE nostop noprint pass",
                    "-ex", "break __throw_out_of_range",
                    "-ex", "run", "-ex", "bt", "-ex", "quit",
                    "--args", binary] + args
    else:
        gdb_args = [binary] + args
    timeout = clamp_local(timeout)
    diagnostic.record_cmd(NICE_PREFIX + gdb_args, build_dir)
    # Continuous reader so a refused connection or stateChanged(0)-after-(1)
    # transition kills the client immediately instead of waiting out
    # the timeout. Same logic as testingserver.py's run_client.
    proc = subprocess.Popen(
        NICE_PREFIX + gdb_args, cwd=build_dir,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
        preexec_fn=process_helpers.setsid_and_pdeathsig)
    output_lines = []
    done = threading.Event()
    outcome = [None]
    seen_state1 = [False]

    def reader():
        for raw in iter(proc.stdout.readline, b""):
            line = raw.decode(errors="replace").rstrip("\n")
            output_lines.append(line)
            if success_marker and success_marker in line:
                outcome[0] = ("pass", success_marker)
                done.set()
                return
            if fail_marker and fail_marker in line:
                outcome[0] = ("fail", f"must not happen: {fail_marker}")
                done.set()
                return
            if "Connection refused by the server" in line:
                outcome[0] = ("fail", "Connection refused by the server")
                done.set()
                return
            if "stateChanged(1)" in line:
                seen_state1[0] = True
            elif seen_state1[0] and "stateChanged(0)" in line:
                if expect_drop:
                    outcome[0] = ("pass", "client dropped before the map")
                else:
                    outcome[0] = (
                        "fail",
                        "stateChanged(0) after stateChanged(1) — "
                        "client connected then dropped before map")
                done.set()
                return
        done.set()

    t = threading.Thread(target=reader, daemon=True)
    t.start()
    triggered = done.wait(timeout=timeout)
    out = "\n".join(output_lines)

    def _kill():
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
        except ProcessLookupError:
            return
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            try:
                os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            except ProcessLookupError:
                pass
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass

    if not triggered:
        _kill()
        log_fail(label, f"timeout after {timeout}s")
        for line in output_lines[-20:]:
            print(f"  | {line}")
        return False, out

    if outcome[0] is not None:
        kind, detail = outcome[0]
        _kill()
        if kind == "pass":
            log_pass(label, f"early pass ({detail})")
            return True, out
        log_fail(label, detail)
        for line in output_lines[-20:]:
            print(f"  | {line}")
        return False, out

    # gdb ran the client under `break __throw_out_of_range`. If the client threw
    # std::out_of_range (or hit a fatal signal) BEFORE the map, gdb stopped,
    # printed the backtrace and quit 0 — no outcome marker fired, so the rc==0
    # path below would otherwise log a FALSE PASS for the very crash the
    # breakpoint exists to catch. Detect a real stop: a breakpoint FIRE prints
    # "Breakpoint 1, <frame>" (comma), distinct from the setup echo
    # "Breakpoint 1 at ..."; a fatal signal prints "received signal SIG...".
    # (cf. testingmulti.py run_client, which guards the same gdb wrapper.)
    if wrapper is None and shutil.which("gdb") is not None and (
            "Breakpoint 1, " in out
            or "received signal SIGSEGV" in out
            or "received signal SIGABRT" in out):
        _kill()
        log_fail(label, "client crashed under gdb (std::out_of_range / signal) "
                        "before reaching the map")
        for line in output_lines[-40:]:
            print(f"  | {line}")
        return False, out

    rc = proc.wait()
    if rc == 0:
        log_pass(label, "exit code 0")
        return True, out
    log_fail(label, f"exit code {rc}")
    for line in output_lines[-40:]:
        print(f"  | {line}")
    return False, out


# ── cleanup ─────────────────────────────────────────────────────────────────
def cleanup(*_args):
    stop_gateway()
    stop_server()
    sys.exit(1)

signal.signal(signal.SIGINT, cleanup)
signal.signal(signal.SIGTERM, cleanup)


# ── main ────────────────────────────────────────────────────────────────────
def main():
    print(f"\n{C_CYAN}{'='*60}")
    print("  CatchChallenger — HTTP Mirror Testing")
    print(f"{'='*60}{C_RESET}\n")

    failed_cases = load_failed_cases()
    if failed_cases is not None and len(failed_cases) == 0:
        log_info("all previously passed, skipping (delete test/failed.json for full re-run)")
        return

    # clean all testing build dirs upfront
    for d in (SERVER_BUILD, CLIENT_CPU_BUILD):
        clean_build_artifacts(d)

    # Self-bootstrap the server build + datapack + server-properties.xml BEFORE
    # the setup checks read them (they used to rely on testingserver.py leaving
    # testing-filedb populated — a cross-script coupling that fails whenever
    # testingserver cleaned up or testinghttp runs first/standalone).
    if not _ensure_reference_build():
        summary()
        return

    SETUP_CHECKS = ["automatic_account_creation", "http_symlink",
                     "datapack_archive", "mirror_json_generator"]
    COMPILES = ["server", "client", "gateway"]
    CACHE_CASES = ["empty", "partial", "same"]
    checks_per_case = ["server_start", "client",
                       "mirror_base", "mirror_server",
                       "datapack_base_match", "datapack_main_match"]
    extra_same_case = ["initial_populate", "mainsub_notified_once",
                       "checksum_computed", "checksum_not_computed"]
    forged_mirror_case = ["server_start", "refused", "resync", "datapack_base_match"]
    gateway_case = ["server_start", "gateway_start", "client", "datapack_base_match",
                    "datapack_main_match", "gateway_start", "client_dropped", "refused"]
    total_expected[0] = (len(SETUP_CHECKS) + len(COMPILES)
                         + len(CACHE_CASES) * len(checks_per_case)
                         + len(extra_same_case) + len(forged_mirror_case)
                         + len(gateway_case))

    # ── 1. check automatic_account_creation ─────────────────────────
    if os.path.isfile(SERVER_PROPS):
        with open(SERVER_PROPS, "r") as f:
            content = f.read()
        if 'automatic_account_creation' in content and 'value="true"' in content:
            log_pass("automatic_account_creation", "is true")
        else:
            log_fail("automatic_account_creation",
                     "not set to true in server-properties.xml")
    else:
        log_fail("automatic_account_creation",
                 f"server-properties.xml not found: {SERVER_PROPS}")

    # ── 2. update symlink ───────────────────────────────────────────
    log_info(f"symlink: {DATAPACK_SYMLINK} -> {DATAPACK_TARGET}")
    if os.path.islink(DATAPACK_SYMLINK):
        os.remove(DATAPACK_SYMLINK)
    elif os.path.exists(DATAPACK_SYMLINK):
        log_fail("http symlink",
                 f"{DATAPACK_SYMLINK} exists but is not a symlink")
        summary()
        return

    if os.path.isdir(DATAPACK_TARGET):
        os.symlink(DATAPACK_TARGET, DATAPACK_SYMLINK)
        log_pass("http symlink", f"-> {DATAPACK_TARGET}")
    else:
        log_fail("http symlink", f"datapack dir not found: {DATAPACK_TARGET}")
        summary()
        return

    # ── 3. datapack-archive.sh (cwd = WWW_ROOT) ────────────────────
    archive_sh = os.path.join(WWW_ROOT, "datapack-archive.sh")
    if os.path.isfile(archive_sh):
        log_info(f"running datapack-archive.sh  (cwd={WWW_ROOT})")
        rc, out = run_cmd(["bash", archive_sh], WWW_ROOT, timeout=300)
        if rc == 0:
            log_pass("datapack-archive.sh")
            # restore read permissions after datapack-archive.sh sets 600/700
            run_cmd(["chmod", "-R", "a+rX", DATAPACK_SYMLINK], WWW_ROOT, timeout=30)
            log_info("restored read permissions on datapack")
            # copy generated tar files from /tmp/ to pack/
            pack_dir = os.path.join(WWW_ROOT, "pack")
            ensure_dir(pack_dir)
            import glob as _glob
            copied = 0
            for tar in _glob.glob("/tmp/datapack*.tar.zst"):
                dst = os.path.join(pack_dir, os.path.basename(tar))
                shutil.copy2(tar, dst)
                copied += 1
            log_info(f"copied {copied} tar.zst file(s) to pack/")
            # create mirror/ directory with symlinks to datapack files + pack + datapack-list
            mirror_dir = os.path.join(WWW_ROOT, "mirror")
            if os.path.exists(mirror_dir):
                shutil.rmtree(mirror_dir)
            os.makedirs(mirror_dir)
            for entry in os.listdir(DATAPACK_TARGET):
                os.symlink(os.path.join(DATAPACK_TARGET, entry),
                           os.path.join(mirror_dir, entry))
            for name in ("pack", "datapack-list"):
                src = os.path.join(WWW_ROOT, name)
                if os.path.isdir(src):
                    os.symlink(src, os.path.join(mirror_dir, name))
            log_info(f"created mirror/ directory for HTTP file serving")
            # regenerate datapack-list/ from current datapack
            generate_datapack_lists(WWW_ROOT)
        else:
            log_fail("datapack-archive.sh", f"rc={rc}")
            if out.strip():
                for line in out.splitlines()[-20:]:
                    print(f"  | {line}")
    else:
        log_fail("datapack-archive.sh", f"not found: {archive_sh}")

    # ── 4. mirror-json-generator.php (cwd = official-server/) ──────
    mirror_php = os.path.join(OFFICIAL_SERVER, "mirror-json-generator.php")
    if os.path.isfile(mirror_php):
        log_info(f"running mirror-json-generator.php  (cwd={OFFICIAL_SERVER})")
        rc, out = run_cmd(["php", mirror_php, "all", "--no-mirror"],
                          OFFICIAL_SERVER, timeout=60)
        if rc == 0:
            log_pass("mirror-json-generator.php")
        else:
            log_fail("mirror-json-generator.php", f"rc={rc}")
            if out.strip():
                for line in out.splitlines()[-20:]:
                    print(f"  | {line}")
    else:
        log_fail("mirror-json-generator.php", f"not found: {mirror_php}")

    # ── 5. build client (server-filedb already built in _ensure_reference_build) ──
    if not build_project(CLIENT_CPU_PRO, CLIENT_CPU_BUILD, "qtcpu800x600"):
        summary()
        return
    if not build_project(GATEWAY_PRO, GATEWAY_BUILD, "gateway"):
        summary()
        return

    client_args = ["--host", _config["server_host"],
                   "--port", str(_config["server_port"]),
                   "--autologin", "--character", "Player",
                   "--closewhenonmap"]
    server_datapack = os.path.join(SERVER_BUILD, "datapack")
    mirror_base_empty = "CommonSettingsCommon::commonSettingsCommon.httpDatapackMirrorBase is now: \n"
    mirror_server_empty = "CommonSettingsServer::commonSettingsServer.httpDatapackMirrorServer is now: \n"

    def check_mainsub_notified_once(label, client_out):
        """The UI must be told ONCE that the main/sub datapack is parsed, and only
        when the loader has finished: told earlier it loads the player on a map
        list still empty and never reaches the map (seen with a big datapack)."""
        lines = client_out.splitlines()
        logged = [i for i, l in enumerate(lines) if "is logged, cash:" in l]
        parsed = [i for i, l in enumerate(lines) if "parseDatapackMainSub took" in l]
        name = f"{label}: main/sub parsed notified once, after the parse"
        if len(parsed) != 1 or len(logged) != 1:
            log_fail(name, f"{len(parsed)} parse end, {len(logged)} notification(s)")
        elif logged[0] < parsed[0]:
            log_fail(name, "notified before the end of the parse")
        else:
            log_pass(name)

    checksum_marker = "DatapackChecksum::do"   # doChecksum*() and doFullSyncChecksum()

    def check_checksum_computed(label, client_out, expected):
        """expected=True: a datapack came from the mirror, it must be hashed.
        expected=False: reconnect to an unchanged server, the stored hash (written
        only once verified) equals the server one, nothing may be hashed again."""
        computed = checksum_marker in client_out
        name = f"{label}: datapack checksum " + ("computed" if expected else "not computed")
        if computed == expected:
            log_pass(name)
        else:
            log_fail(name, "computed" if computed else "never computed")

    def check_http_markers(label, client_out):
        if mirror_base_empty in client_out:
            log_fail(f"{label}: mirror base",
                     "httpDatapackMirrorBase is empty, expected URL")
            for line in client_out.splitlines()[-30:]:
                print(f"  | {line}")
        else:
            log_pass(f"{label}: mirror base", "httpDatapackMirrorBase is not empty")
        if mirror_server_empty in client_out:
            log_fail(f"{label}: mirror server",
                     "httpDatapackMirrorServer is empty, expected URL")
            for line in client_out.splitlines()[-30:]:
                print(f"  | {line}")
        else:
            log_pass(f"{label}: mirror server", "httpDatapackMirrorServer is not empty")

    # detect datapack name and maincode from server build
    dp_name = os.path.basename(os.path.realpath(server_datapack))
    with open(os.path.join(SERVER_BUILD, "server-properties.xml"), "r") as f:
        sp_content = f.read()
    mc_match = re.search(r'mainDatapackCode\s+value="([^"]*)"', sp_content)
    mc_name = mc_match.group(1) if mc_match else "unknown"
    log_info(f"server datapack: {dp_name}, maincode: {mc_name}")

    # ── 6. case 3: empty client cache (full download) ──────────────
    print(f"\n{C_CYAN}--- Case 3: empty client cache ({dp_name} {mc_name}) ---{C_RESET}\n")
    cache_file = os.path.join(SERVER_BUILD, "datapack-cache.bin")
    if os.path.exists(cache_file):
        os.remove(cache_file)
        log_info("removed datapack-cache.bin")
    db_dir = os.path.join(SERVER_BUILD, "database")
    if os.path.isdir(db_dir):
        shutil.rmtree(db_dir)
        log_info("cleared database/")
    set_http_datapack_mirror(SERVER_BUILD, HTTP_DATAPACK_MIRROR)
    set_map_visibility_minimize(SERVER_BUILD, "network")
    srv = start_server(SERVER_BUILD)
    if srv is None:
        summary()
        return

    setup_client_cache_empty()
    clear_client_bin_cache()
    set_client_hashes_random()
    ok, client_out = run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, client_args,
                                "case3: empty cache",
                                success_marker="MapVisualiserPlayer::mapDisplayedSlot()")
    check_http_markers("case3", client_out)
    check_mainsub_notified_once("case3", client_out)
    check_checksum_computed("case3", client_out, True)
    check_datapack_match("case3", server_datapack, CLIENT_CACHE_DIR)
    check_datapack_main_match("case3", server_datapack, CLIENT_CACHE_DIR, mc_name)
    stop_server()

    # ── 7. case 2: partial client cache (diff download) ────────────
    print(f"\n{C_CYAN}--- Case 2: partial client cache ({dp_name} {mc_name}) ---{C_RESET}\n")
    if os.path.exists(cache_file):
        os.remove(cache_file)
        log_info("removed datapack-cache.bin")
    db_dir = os.path.join(SERVER_BUILD, "database")
    if os.path.isdir(db_dir):
        shutil.rmtree(db_dir)
        log_info("cleared database/")
    set_http_datapack_mirror(SERVER_BUILD, HTTP_DATAPACK_MIRROR)
    srv = start_server(SERVER_BUILD)
    if srv is None:
        summary()
        return

    setup_client_cache_partial(server_datapack)
    clear_client_bin_cache()
    set_client_hashes_random()
    ok, client_out = run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, client_args,
                                "case2: partial cache",
                                success_marker="MapVisualiserPlayer::mapDisplayedSlot()")
    check_http_markers("case2", client_out)
    check_datapack_match("case2", server_datapack, CLIENT_CACHE_DIR)
    check_datapack_main_match("case2", server_datapack, CLIENT_CACHE_DIR, mc_name)
    stop_server()

    # ── 8. case 1: same datapack (hash match, no download) ─────────
    #  run initial connect to populate cache + correct hash, then test
    print(f"\n{C_CYAN}--- Case 1: same datapack ({dp_name} {mc_name}) ---{C_RESET}\n")
    db_dir = os.path.join(SERVER_BUILD, "database")
    if os.path.isdir(db_dir):
        shutil.rmtree(db_dir)
        log_info("cleared database/")
    set_http_datapack_mirror(SERVER_BUILD, HTTP_DATAPACK_MIRROR)
    srv = start_server(SERVER_BUILD)
    if srv is None:
        summary()
        return

    # the cache + hash are already correct from case 3 or case 2
    # but they set random hashes, so re-populate with a fresh connect first
    setup_client_cache_empty()
    clear_client_bin_cache()
    ok, _ = run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, client_args,
                       "case1: initial populate",
                       success_marker="MapVisualiserPlayer::mapDisplayedSlot()")
    # now cache + hash match the server; connect again
    ok, client_out = run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, client_args,
                                "case1: same datapack",
                                success_marker="MapVisualiserPlayer::mapDisplayedSlot()")
    check_http_markers("case1", client_out)
    check_checksum_computed("case1", client_out, False)
    check_datapack_match("case1", server_datapack, CLIENT_CACHE_DIR)
    check_datapack_main_match("case1", server_datapack, CLIENT_CACHE_DIR, mc_name)
    stop_server()

    # ── 9. case 4: forged mirror archive (hash != the server's) ────
    #  the mirror is not trusted: a downloaded datapack whose hash is not the
    #  one announced by the server must be refused and never remembered as valid
    print(f"\n{C_CYAN}--- Case 4: forged mirror archive ({dp_name} {mc_name}) ---{C_RESET}\n")
    db_dir = os.path.join(SERVER_BUILD, "database")
    if os.path.isdir(db_dir):
        shutil.rmtree(db_dir)
        log_info("cleared database/")
    set_http_datapack_mirror(SERVER_BUILD, HTTP_DATAPACK_MIRROR)
    srv = start_server(SERVER_BUILD)
    if srv is None:
        summary()
        return
    base_archive = os.path.join(WWW_ROOT, "pack", "datapack.tar.zst")
    original_archive = forge_mirror_base_archive(base_archive)
    if original_archive is None:
        log_fail("case4: forged mirror refused", "unable to forge the mirror base archive")
    else:
        try:
            setup_client_cache_empty()
            clear_client_bin_cache()
            set_client_hashes_random()
            run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, client_args,
                       "case4: forged mirror refused",
                       success_marker="Datapack on mirror is corrupted",
                       fail_marker="MapVisualiserPlayer::mapDisplayedSlot()")
        finally:
            with open(base_archive, "wb") as f:
                f.write(original_archive)
            log_info("mirror base archive restored")
        # mirror repaired, client cache untouched: the refused datapack must
        # be re-synced, not trusted through a stored hash
        run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, client_args,
                   "case4: resync after repair",
                   success_marker="MapVisualiserPlayer::mapDisplayedSlot()")
        check_datapack_match("case4", server_datapack, CLIENT_CACHE_DIR)
    stop_server()

    # ── 10. case 5: gateway syncing its datapack from the mirror ───
    #  the gateway serves again what it downloaded: an honest mirror must be
    #  accepted, a forged one refused (clients dropped, nothing served)
    print(f"\n{C_CYAN}--- Case 5: gateway behind the mirror ({dp_name} {mc_name}) ---{C_RESET}\n")
    if os.path.isdir(db_dir):
        shutil.rmtree(db_dir)
        log_info("cleared database/")
    local_mirror, local_mirror_url = start_local_mirror()
    set_http_datapack_mirror(SERVER_BUILD, local_mirror_url)
    srv = start_server(SERVER_BUILD)
    if srv is None:
        summary()
        return
    gateway_client_args = ["--host", SERVER_HOST, "--port", str(GATEWAY_PORT),
                           "--autologin", "--character", "Player",
                           "--closewhenonmap"]
    empty_gateway_datapack()
    if start_gateway():
        run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, gateway_client_args,
                   "case5: via gateway, honest mirror",
                   success_marker="MapVisualiserPlayer::mapDisplayedSlot()")
        stop_gateway()
        check_datapack_match("case5 gateway", server_datapack, GATEWAY_DATAPACK)
        check_datapack_main_match("case5 gateway", server_datapack, GATEWAY_DATAPACK, mc_name)
    original_archive = forge_mirror_base_archive(base_archive)
    if original_archive is None:
        log_fail("case5: gateway refused the forged mirror", "unable to forge the mirror base archive")
    else:
        try:
            empty_gateway_datapack()
            if start_gateway():
                run_client(CLIENT_CPU_BUILD, CLIENT_CPU_BIN, gateway_client_args,
                           "case5: via gateway, forged mirror",
                           fail_marker="MapVisualiserPlayer::mapDisplayedSlot()",
                           expect_drop=True)
                gateway_out = stop_gateway()
                if "Datapack base from the mirror is corrupted" in gateway_out:
                    log_pass("case5: gateway refused the forged mirror")
                else:
                    log_fail("case5: gateway refused the forged mirror",
                             "no corrupted-mirror error in the gateway output")
                    for line in gateway_out.splitlines()[-30:]:
                        print(f"  | {line}")
        finally:
            with open(base_archive, "wb") as f:
                f.write(original_archive)
            log_info("mirror base archive restored")
    stop_server()
    local_mirror.shutdown()
    local_mirror.server_close()
    set_http_datapack_mirror(SERVER_BUILD, HTTP_DATAPACK_MIRROR)

    summary()


def summary():
    print(f"\n{C_CYAN}{'='*60}")
    print("  Summary")
    print(f"{'='*60}{C_RESET}")
    passed = sum(1 for r in results if r[1])
    failed = sum(1 for r in results if not r[1])
    total_elapsed = sum(r[3] for r in results)
    for name, ok, detail, elapsed in results:
        tag = f"{C_GREEN}PASS{C_RESET}" if ok else f"{C_RED}FAIL{C_RESET}"
        print(f"  [{tag}] {name}  {detail}  ({elapsed:.1f}s)")
    print(f"  total elapsed: {total_elapsed:.1f}s")
    print()
    print(f"  {C_GREEN}{passed} passed{C_RESET}, {C_RED}{failed} failed{C_RESET}")
    save_failed_cases()
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
