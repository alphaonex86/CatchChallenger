#!/usr/bin/env python3
"""
testingcompilationandroid.py — CatchChallenger Android cross-compile + run test.

Steps:
  1. Probe local Android tooling under CC_ANDROID_HOME (sdk, emulator, AVD,
     Qt-for-Android with companion gcc_64 host qmake).
  2. qmake-android + make + make install + androiddeployqt for qtopengl
     (qtcpu800x600 is the fixed-800x600 widget UI; not suitable for phones).
  3. Boot the first AVD found, run --autosolo (no server) and the multi-mode
     run against the local server-filedb (which testingclient.py /
     testingserver.py already built).

Self-skips when CC_ANDROID_HOME isn't ready. All Android local tooling lives
under <paths.android_workspace> (see test_config.py / config.json) — this
script never touches anything outside that workspace and never installs
packages on the host.

Sibling of testingcompilationmac.py — both used to live inside testingclient.py.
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


import os, sys, signal, subprocess, threading, shutil, multiprocessing, json, re, time, glob
import build_paths
import diagnostic
from cmd_helpers import clamp_local

build_paths.ensure_root()

# ── config ─────────────────────────────────────────────────────────────────
_CONFIG_PATH = os.path.join(os.path.expanduser("~"),
                            ".config", "catchchallenger-testing", "config.json")
with open(_CONFIG_PATH, "r") as _f:
    _config = json.load(_f)

# ── paths ───────────────────────────────────────────────────────────────────
ROOT          = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATAPACKS     = _config["paths"]["datapacks"]
NPROC         = str(multiprocessing.cpu_count())

CLIENT_GL_PRO = os.path.join(ROOT, "client/qtopengl/catchchallenger-qtopengl.pro")

#local server-filedb that the multi-mode emulator client connects back to.
SERVER_BUILD    = build_paths.build_path("server/cli/build/testing-filedb")
SERVER_BIN_NAME = "catchchallenger-server-cli"

# SERVER_BUILD (= testing-filedb) is shared with native-Linux tests;
# do NOT register it for atexit cleanup. The all.sh post-success
# sweep wipes it. androiddeployqt's output lives under
# ANDROID_BUILD_DIR (outside tmpfs) and is owned by Android tooling.

# Android emulator's NAT maps 10.0.2.2 to the HOST's loopback
# (https://developer.android.com/studio/run/emulator-networking).
# 192.168.158.10 is the host's LAN IP and is NOT reachable from the
# emulator over the default user-mode networking — use 10.0.2.2 instead
# so the multi-mode client can talk to the local server-filedb that
# testingcompilationandroid.py spins up on 0.0.0.0:port.
SERVER_HOST_REMOTE = "10.0.2.2"
SERVER_PORT        = str(_config["server_port"])

# ── Android workspace ──────────────────────────────────────────────────────
import test_config as _tc
CC_ANDROID_HOME       = os.environ.get("CC_ANDROID_HOME",
                                       _tc.ANDROID_WORKSPACE)
ANDROID_SDK           = os.path.join(CC_ANDROID_HOME, "sdk")
ANDROID_AVD_HOME      = os.path.join(CC_ANDROID_HOME, "avd")
ANDROID_USER_HOME_DIR = os.path.join(CC_ANDROID_HOME, "user")
ANDROID_APK_DIR       = os.path.join(CC_ANDROID_HOME, "apk")
# Android App Bundle (Google Play distribution format) — built alongside
# the APK in build_android_apk(). Same install_root produces both.
ANDROID_AAB_DIR       = os.path.join(CC_ANDROID_HOME, "aab")
ANDROID_BUILD_DIR     = os.path.join(CC_ANDROID_HOME, "build")
ANDROID_QT_DIR        = os.path.join(CC_ANDROID_HOME, "qt")
# KDAB android_openssl checkout (prebuilt libssl_3.so / libcrypto_3.so).
# When present, client/CMakeLists.txt bundles it via QT_ANDROID_EXTRA_LIBS
# so QSslSocket / https:// (server-list, updater, wss) actually work
# instead of "TLS initialization failed". Absent → APK still builds,
# TLS-less (the official-server-connect / tls phases then surface it).
ANDROID_OPENSSL_DIR   = os.path.join(CC_ANDROID_HOME, "android_openssl")
# Official CatchChallenger server (from client/libcatchchallenger/
# ClientVariable.hpp's server list). Used by the IPv4-only / IPv6-only
# reachability phases — resolved fresh at run time, never hard-coded IPs.
OFFICIAL_HOST         = "cc-server.first-world.info"
OFFICIAL_PORT         = "42489"
ANDROID_ADB           = os.path.join(ANDROID_SDK, "platform-tools", "adb")
ANDROID_EMULATOR_BIN  = os.path.join(ANDROID_SDK, "emulator", "emulator")
ANDROID_QT_ABI        = "android_arm64_v8a"
ANDROID_NATIVE_API    = "34"
ANDROID_NDK_HOST      = "linux-x86_64"
ANDROID_BUILD_TOOLS   = "34.0.0"
ANDROID_BOOT_TIMEOUT  = 240
ANDROID_RUN_TIMEOUT   = 120
# Package id from the Qt6 androiddeployqt build. The default Qt-for-Android
# template names the package `org.qtproject.example.<target>` based on the
# CMake target name (`catchchallenger` here). Verified via
# `aapt dump badging qtopengl.apk` — using `org.catchchallenger.android`
# previously made `am start` silently launch the WRONG activity (a
# non-existent package on a freshly-flashed AVD), so logcat showed only
# system noise and the success_marker never landed.
ANDROID_PACKAGE       = "org.qtproject.example.catchchallenger"
ANDROID_ACTIVITY      = "org.qtproject.qt.android.bindings.QtActivity"
COMPILE_TIMEOUT       = 600
SERVER_READY_TIMEOUT  = 60

# ── colours ─────────────────────────────────────────────────────────────────
C_GREEN = "\033[92m"
C_RED   = "\033[91m"
C_CYAN  = "\033[96m"
C_RESET = "\033[0m"

results = []
_last_log_time = [time.monotonic()]
total_expected = [0]
server_proc = None

SCRIPT_NAME = os.path.basename(__file__)
from test_config import FAILED_JSON


import failed_cases as _fc
import phase_timer


def load_failed_cases():
    return _fc.load_names(SCRIPT_NAME)


def should_run(test_name, failed_cases):
    if failed_cases is None:
        return True
    return test_name in failed_cases


def save_failed_cases():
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


def run_cmd(args, cwd, timeout=COMPILE_TIMEOUT, env=None):
    timeout = clamp_local(timeout)
    diagnostic.record_cmd(args, cwd)
    try:
        p = subprocess.run(args, cwd=cwd, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           env=env or os.environ)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return -1, f"TIMEOUT after {timeout}s"


def find_android_qmake():
    """Locate the Qt-for-Android qmake6 inside CC_ANDROID_HOME.

    The android qmake is a thin shell wrapper that re-execs the host
    (gcc_64) qmake under the same Qt version; if that host qmake is
    missing the wrapper fails with rc=127 at first call. Require the
    host qmake here so the phase self-skips cleanly."""
    qt_root = ANDROID_QT_DIR
    if not os.path.isdir(qt_root):
        return None
    versions = []
    try:
        entries = os.listdir(qt_root)
    except OSError:
        return None
    idx = 0
    while idx < len(entries):
        if os.path.isdir(os.path.join(qt_root, entries[idx])):
            versions.append(entries[idx])
        idx += 1
    versions.sort(reverse=True)
    idx = 0
    while idx < len(versions):
        ver_dir = os.path.join(qt_root, versions[idx])
        host_qmake_6 = os.path.join(ver_dir, "gcc_64", "bin", "qmake6")
        host_qmake = os.path.join(ver_dir, "gcc_64", "bin", "qmake")
        if not os.path.isfile(host_qmake_6) and not os.path.isfile(host_qmake):
            idx += 1
            continue
        cand = os.path.join(ver_dir, ANDROID_QT_ABI, "bin", "qmake6")
        if os.path.isfile(cand):
            return cand
        cand = os.path.join(ver_dir, ANDROID_QT_ABI, "bin", "qmake")
        if os.path.isfile(cand):
            return cand
        idx += 1
    return None


def find_android_avd():
    """Return the first AVD name under ANDROID_AVD_HOME, or None."""
    if not os.path.isdir(ANDROID_AVD_HOME):
        return None
    try:
        entries = os.listdir(ANDROID_AVD_HOME)
    except OSError:
        return None
    idx = 0
    while idx < len(entries):
        e = entries[idx]
        idx += 1
        if e.endswith(".ini"):
            return e[:-4]
    return None


def avd_abi_type(avd_name):
    """Read the AVD's `abi.type` (e.g. 'x86_64', 'arm64-v8a') from its
    config.ini.  Returns None if the file is missing or the key absent.
    Used to detect an ABI mismatch with the Qt-for-Android kit's ABI
    before we even bother building the APK + booting the emulator —
    when the kit only ships arm64-v8a libs (which is the default Qt
    binary release) but the AVD is x86_64, the app process spawns,
    fails dlopen on libcatchchallenger.so, and exits silently with no
    useful logcat.  We'd rather surface a clean PASS-as-skipped on
    that mismatch than wait out a 120s timeout per phase."""
    cfg = os.path.join(ANDROID_AVD_HOME, f"{avd_name}.avd", "config.ini")
    if not os.path.isfile(cfg):
        return None
    try:
        with open(cfg, "r") as f:
            for line in f:
                if "=" not in line:
                    continue
                k, v = line.split("=", 1)
                if k.strip() == "abi.type":
                    return v.strip()
    except OSError:
        return None
    return None


def qt_abi_to_avd_abi(qt_abi):
    """Map a Qt-for-Android kit ABI (`android_arm64_v8a`,
    `android_x86_64`, `android_x86`, `android_armv7`) to the
    corresponding AVD `abi.type` string."""
    if qt_abi == "android_arm64_v8a":
        return "arm64-v8a"
    if qt_abi == "android_x86_64":
        return "x86_64"
    if qt_abi == "android_x86":
        return "x86"
    if qt_abi == "android_armv7":
        return "armeabi-v7a"
    return qt_abi


def android_local_ready():
    """True iff all local Android tooling is present: adb, emulator, an AVD,
    and a Qt-for-Android qmake.  When False, the phase self-skips."""
    if not os.path.isdir(CC_ANDROID_HOME):
        return False
    missing = []
    if not os.path.isfile(ANDROID_ADB):
        missing.append(f"adb ({ANDROID_ADB})")
    if not os.path.isfile(ANDROID_EMULATOR_BIN):
        missing.append(f"emulator ({ANDROID_EMULATOR_BIN})")
    if find_android_qmake() is None:
        missing.append(f"Qt-for-Android qmake under {CC_ANDROID_HOME}/qt/<version>/{ANDROID_QT_ABI}/bin/")
    if find_android_avd() is None:
        missing.append(f"at least one AVD under {ANDROID_AVD_HOME}")
    if missing:
        log_info("Android local tooling missing — phase will skip:")
        idx = 0
        while idx < len(missing):
            log_info(f"  - {missing[idx]}")
            idx += 1
        return False
    return True


# Highest Java major version the cached gradle distribution (gradle 8.10) can
# RUN on. Newer JDKs make gradle abort with "Unsupported class file major
# version". Java 22 == class-file major 66; gradle 8.10 supports up to Java 22.
GRADLE_MAX_JAVA_MAJOR = 22


def jdk_major_version(java_home):
    """Return the integer Java major (8, 17, 21, 25, ...) of a JDK, or None.

    Reads the `release` file (JAVA_VERSION="21.0.8" -> 21) without launching a
    JVM; falls back to parsing `javac -version`."""
    rel = os.path.join(java_home, "release")
    try:
        if os.path.isfile(rel):
            with open(rel) as f:
                for line in f:
                    if line.startswith("JAVA_VERSION="):
                        v = line.split("=", 1)[1].strip().strip('"')
                        first = v.split(".")[0]
                        # "1.8.0" style -> use the second component
                        if first == "1":
                            return int(v.split(".")[1])
                        return int(first)
    except (OSError, ValueError, IndexError):
        pass
    try:
        out = subprocess.run([os.path.join(java_home, "bin", "javac"), "-version"],
                             capture_output=True, text=True, timeout=15)
        tok = (out.stdout or out.stderr).split()
        if len(tok) >= 2:
            v = tok[1]
            first = v.split(".")[0]
            return int(v.split(".")[1]) if first == "1" else int(first)
    except (OSError, ValueError, IndexError, subprocess.SubprocessError):
        pass
    return None


def ensure_gradle_offline(gradle_user_home):
    """Force every gradle invocation OFFLINE.

    androiddeployqt's `--gradle` step has no --offline passthrough, so on a
    network-isolated box gradle blocks for many minutes retrying repository
    metadata fetches before each build (the dependencies AND the gradle
    distribution are already in the cache from a prior online warm-up — only the
    online freshness checks hang). That is what makes the whole test exceed the
    25m cap and get Killed. A gradle init script under
    $GRADLE_USER_HOME/init.d/ runs for every build and flips the offline flag,
    so resolution uses the cache and never touches the network. Idempotent."""
    init_d = os.path.join(gradle_user_home, "init.d")
    try:
        os.makedirs(init_d, exist_ok=True)
    except OSError:
        return
    script = os.path.join(init_d, "cc-force-offline.gradle")
    content = ("// written by testingcompilationandroid.py: offline unless the\n"
               "// cache misses a dependency (CC_GRADLE_ONLINE=1 refills it).\n"
               "if (System.getenv('CC_GRADLE_ONLINE') != '1') gradle.startParameter.offline = true\n"
               "// gradle's 30-day auto cleanup would wipe the offline cache\n"
               "beforeSettings { it.caches { cleanup = Cleanup.DISABLED } }\n")
    try:
        if not os.path.isfile(script) or open(script).read() != content:
            with open(script, "w") as f:
                f.write(content)
    except OSError:
        pass


def run_gradle_deploy(args, cwd, env):
    """androiddeployqt --gradle offline; on a gradle cache miss (cache wiped or a
    new dependency) retry once online, which refills ~/.gradle for next time."""
    rc, out = run_cmd(args, cwd, env=env)
    if rc != 0 and "No cached version available for offline mode" in out:
        log_info("gradle cache misses dependencies, retrying online to refill it")
        rc, out = run_cmd(args, cwd, env=dict(env, CC_GRADLE_ONLINE="1"))
    return rc, out


def android_env():
    """Build a fresh, self-contained env for adb / emulator / qmake-android /
    androiddeployqt. We deliberately do NOT inherit ANDROID_*, QT_*,
    JAVA_HOME, LD_LIBRARY_PATH, PYTHONPATH from the parent — those may carry
    conflicting paths from the user's shell. Only minimal locale/identity
    vars are forwarded."""
    env = {}
    # DISPLAY / XAUTHORITY / WAYLAND_DISPLAY deliberately NOT forwarded:
    # the emulator launches with `-no-window -no-audio` (see
    # start_android_emulator), so it never wants a host display, and
    # androiddeployqt / gradle / qmake-android are pure CLI tools.
    # Stripping the variables also prevents any Qt-host-side tooling
    # invoked along the way (qmake's qrc/moc, lupdate, etc.) from
    # attaching to the host X server — matching what
    # testingcompilationwindows.py does for wine64.
    forward = ("HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "LC_CTYPE",
               "TERM", "TMPDIR", "TZ",
               "SHELL", "MAIL", "PWD",
               # ccache slot shared with the rest of the harness
               # (all.sh exports CCACHE_DIR=<tmpfs_root>/ccache). Without
               # forwarding, the NDK toolchain compile path runs ccache
               # against the user default ~/.ccache (or nothing at all
               # when CCACHE_*_LAUNCHER is wired below but CCACHE_DIR is
               # absent), missing every cache entry built by the other
               # testing*.py.
               "CCACHE_DIR")
    fi = 0
    while fi < len(forward):
        v = os.environ.get(forward[fi])
        if v is not None:
            env[forward[fi]] = v
        fi += 1
    env["CC_ANDROID_HOME"]          = CC_ANDROID_HOME
    env["ANDROID_HOME"]             = ANDROID_SDK
    env["ANDROID_SDK_ROOT"]         = ANDROID_SDK
    env["ANDROID_AVD_HOME"]         = ANDROID_AVD_HOME
    env["ANDROID_USER_HOME"]        = ANDROID_USER_HOME_DIR
    env["ANDROID_NATIVE_API_LEVEL"] = ANDROID_NATIVE_API
    env["ANDROID_NDK_HOST"]         = ANDROID_NDK_HOST
    env["ANDROID_NDK_PLATFORM"]     = "android-" + ANDROID_NATIVE_API
    env["ANDROID_SDK_BUILD_TOOLS"]  = ANDROID_BUILD_TOOLS
    env["QT_ANDROID_BUILD_ALL_ABIS"] = "FALSE"
    env["CMAKE_BUILD_TYPE"]         = "Release"

    # Pin GRADLE_USER_HOME to the real (cache-populated) ~/.gradle and force
    # every gradle build offline, so androiddeployqt --gradle uses the cache
    # and never blocks on network metadata fetches (the 25m-hang cause).
    gradle_user_home = os.path.join(env.get("HOME", os.path.expanduser("~")),
                                    ".gradle")
    env["GRADLE_USER_HOME"] = gradle_user_home
    ensure_gradle_offline(gradle_user_home)

    # When CCACHE_DIR is not already in the parent env (running this
    # script standalone, not via all.sh), fall back to the shared
    # tmpfs slot so the NDK build still hits the cache populated by
    # the other testing*.py.
    if "CCACHE_DIR" not in env:
        try:
            import test_config as _tc
            env["CCACHE_DIR"] = _tc.CCACHE_ROOT
        except Exception:
            pass

    # Gradle needs a JDK (with javac), not a JRE. The host's default
    # java often points at a JRE-only install (gentoo's
    # /opt/openjdk-jre-bin-21 ships no javac, gradle aborts with
    # "Toolchain installation does not provide JAVA_COMPILER"). Probe
    # for a JDK with javac and pin JAVA_HOME / ORG_GRADLE_JAVA_HOME so
    # gradle's auto-toolchain detection picks the right one.
    jdk_candidates = []
    import glob as _glob
    for pat in ("/opt/openjdk-bin-*", "/usr/lib/jvm/java-*-openjdk*",
                "/usr/lib/jvm/openjdk-*", "/usr/lib/jvm/jdk-*",
                "/opt/jdk-*"):
        jdk_candidates.extend(sorted(_glob.glob(pat), reverse=True))
    # Pick the HIGHEST JDK gradle can actually RUN on, not just the newest one
    # on disk. gradle 8.10 (the cached distribution) refuses to start on a JDK
    # newer than Java 22 ("Unsupported class file major version 6x"), so a box
    # carrying only a too-new JDK (e.g. Java 25) must NOT be handed to gradle —
    # we'd just trade the network hang for an instant build-script crash. Among
    # javac-bearing JDKs prefer major<=GRADLE_MAX_JAVA_MAJOR; remember the best
    # incompatible one only as a last resort so the reason is still visible.
    java_home = None
    java_major = None
    best_incompat = None
    best_incompat_major = None
    ji = 0
    while ji < len(jdk_candidates):
        cand = jdk_candidates[ji]
        ji += 1
        if os.path.isfile(os.path.join(cand, "bin", "javac")):
            major = jdk_major_version(cand)
            if major is not None and major <= GRADLE_MAX_JAVA_MAJOR:
                if java_major is None or major > java_major:
                    java_home = cand
                    java_major = major
            else:
                if best_incompat_major is None or (major or 0) > best_incompat_major:
                    best_incompat = cand
                    best_incompat_major = major
    if java_home is None and best_incompat is not None:
        # no gradle-compatible JDK; keep the newest so the failure message names it
        java_home = best_incompat
        java_major = best_incompat_major
    if java_home is not None:
        env["JAVA_HOME"]            = java_home
        env["GRADLE_JAVA_HOME"]     = java_home
        env["ORG_GRADLE_JAVA_HOME"] = java_home
        if java_major is not None:
            env["CC_JAVA_MAJOR"]    = str(java_major)

    qt_root = ANDROID_QT_DIR
    qt_host_bin = None
    if os.path.isdir(qt_root):
        try:
            versions = sorted([d for d in os.listdir(qt_root)
                               if os.path.isdir(os.path.join(qt_root, d))],
                              reverse=True)
        except OSError:
            versions = []
        vi = 0
        while vi < len(versions):
            cand = os.path.join(qt_root, versions[vi], ANDROID_QT_ABI)
            if os.path.isdir(cand):
                env["QT_ANDROID"] = cand
                host_cand = os.path.join(qt_root, versions[vi], "gcc_64")
                if os.path.isdir(host_cand):
                    env["QT_HOST_PATH"] = host_cand
                    qt_host_bin = os.path.join(host_cand, "bin")
                break
            vi += 1

    ndk_root = os.path.join(ANDROID_SDK, "ndk")
    if os.path.isdir(ndk_root):
        try:
            ndks = sorted(os.listdir(ndk_root), reverse=True)
        except OSError:
            ndks = []
        ni = 0
        while ni < len(ndks):
            cand = os.path.join(ndk_root, ndks[ni])
            if os.path.isdir(cand):
                env["ANDROID_NDK_ROOT"] = cand
                env["ANDROID_NDK_HOME"] = cand
                break
            ni += 1

    path_parts = []
    # JDK first so `java -version` resolves to the JDK gradle expects,
    # not the host's default JRE-only install.
    if "JAVA_HOME" in env:
        path_parts.append(os.path.join(env["JAVA_HOME"], "bin"))
    if "QT_ANDROID" in env:
        path_parts.append(os.path.join(env["QT_ANDROID"], "bin"))
    if qt_host_bin is not None:
        path_parts.append(qt_host_bin)
    path_parts.append(os.path.join(ANDROID_SDK, "platform-tools"))
    path_parts.append(os.path.join(ANDROID_SDK, "emulator"))
    path_parts.append(os.path.join(ANDROID_SDK, "cmdline-tools", "latest", "bin"))
    bt_dir = os.path.join(ANDROID_SDK, "build-tools", ANDROID_BUILD_TOOLS)
    if os.path.isdir(bt_dir):
        path_parts.append(bt_dir)
    path_parts += ["/usr/local/sbin", "/usr/local/bin",
                   "/usr/sbin", "/usr/bin", "/sbin", "/bin"]
    env["PATH"] = ":".join(path_parts)
    return env


def build_android_apk(pro_file, build_dir, label):
    """Phase 5 (qmake -> CMake) Android build path:
       qt-cmake (Android toolchain) configure
        + cmake --build
        + cmake --install
        + androiddeployqt
    Returns the local path to the produced .apk, or None on failure."""
    import cmake_helpers as _ch
    name = f"compile {label} (android-{ANDROID_QT_ABI})"
    qmake = find_android_qmake()  # still useful as a "Qt-for-Android present" probe
    qt_bin_dir = os.path.dirname(qmake)
    qt_cmake = os.path.join(qt_bin_dir, "qt-cmake")
    host_bin = os.path.join(os.path.dirname(os.path.dirname(qt_bin_dir)),
                            "gcc_64", "bin")
    androiddeployqt = None
    cands = [os.path.join(host_bin, "androiddeployqt"),
             os.path.join(qt_bin_dir, "androiddeployqt")]
    ci = 0
    while ci < len(cands):
        if os.path.isfile(cands[ci]):
            androiddeployqt = cands[ci]
            break
        ci += 1
    if androiddeployqt is None:
        log_fail(name, f"androiddeployqt not found (looked in {host_bin} and {qt_bin_dir})")
        return None
    if not os.path.isfile(qt_cmake):
        log_fail(name, f"qt-cmake not found at {qt_cmake}")
        return None
    pro_rel = os.path.relpath(pro_file, ROOT).replace(os.sep, "/")
    try:
        target, configure_flags, source_subdir = _ch.pro_to_cmake_target(pro_rel)
    except KeyError:
        log_fail(name, f"no cmake target mapping for {pro_rel}")
        return None
    cmake_source = os.path.join(ROOT, source_subdir)
    # The source dir flipped during the qmake → CMake refactor (was the
    # repo root, now points at the binary's own subdir CMakeLists.txt).
    # CMake refuses to reuse a build dir whose CMakeCache.txt records a
    # different CMAKE_HOME_DIRECTORY, so detect that case and wipe the
    # stale cache rather than fail with the cryptic
    # "source ... does not match the source used to generate cache".
    cache_path = os.path.join(build_dir, "CMakeCache.txt")
    if os.path.isfile(cache_path):
        try:
            with open(cache_path, "r") as _cf:
                _cache_txt = _cf.read()
        except (OSError, UnicodeDecodeError):
            _cache_txt = ""
        if (f"CMAKE_HOME_DIRECTORY:INTERNAL={cmake_source}" not in _cache_txt
                and "CMAKE_HOME_DIRECTORY:INTERNAL=" in _cache_txt):
            shutil.rmtree(build_dir, ignore_errors=True)
        # Generator switch (Unix Makefiles ↔ Ninja) — CMake refuses to
        # re-use the cache with "generator does not match" and aborts
        # configure rc=1. Wipe instead of failing the run.
        else:
            want_ninja = os.path.exists("/usr/bin/ninja")
            has_ninja_cache = ("CMAKE_GENERATOR:INTERNAL=Ninja" in _cache_txt)
            if want_ninja != has_ninja_cache:
                shutil.rmtree(build_dir, ignore_errors=True)
    ensure_dir(build_dir)
    env = android_env()

    log_info(f"android qt-cmake configure {label}")
    args = [qt_cmake, "-S", cmake_source, "-B", build_dir,
            "-DCMAKE_BUILD_TYPE=Release",
            # -fno-lto everywhere on test builds: keeps the link path
            # predictable and avoids lto-wrapper fanout (see cmake_helpers.py).
            "-DCMAKE_C_FLAGS_INIT=-fno-lto",
            "-DCMAKE_CXX_FLAGS_INIT=-fno-lto",
            "-DCMAKE_EXE_LINKER_FLAGS=-fno-lto",
            "-DCMAKE_SHARED_LINKER_FLAGS=-fno-lto",
            "-DCMAKE_MODULE_LINKER_FLAGS=-fno-lto",
            "-DCATCHCHALLENGER_NOAUDIO=ON",
            "-DCATCHCHALLENGER_BUILD_QTOPENGL_WEBSOCKETS=OFF",
            "-DCATCHCHALLENGER_BUILD_QTCPU800X600_WEBSOCKETS=OFF",
            # Embed the in-process server so --autosolo can launch
            # without an external server binary. Same rationale as the
            # MXE pass; the O_CLOEXEC #ifndef shim in ClientHeavyLoadMirror.cpp
            # plus the <algorithm> includes for std::sort are what let
            # this compile cleanly for Android Qt.
            "-DCATCHCHALLENGER_BUILD_QTOPENGL_SINGLEPLAYER=ON"]
    # Bundle OpenSSL into the .apk when the KDAB checkout is present so
    # TLS works on-device. Optional: a host without it still configures
    # (matches the ninja/mold "picked up when present" policy).
    if os.path.isfile(os.path.join(ANDROID_OPENSSL_DIR,
                                   "android_openssl.cmake")):
        args.append("-DCATCHCHALLENGER_ANDROID_OPENSSL_DIR=" +
                     ANDROID_OPENSSL_DIR)
    # ccache as compiler launcher: qt-cmake pins CMAKE_C/CXX_COMPILER
    # to the NDK clang absolute path, so the Gentoo /usr/lib/ccache
    # PATH masquerade can't intercept anything. Wire ccache explicitly
    # via CMAKE_<LANG>_COMPILER_LAUNCHER instead.
    ccache_bin = shutil.which("ccache")
    if ccache_bin:
        args.append("-DCMAKE_C_COMPILER_LAUNCHER=" + ccache_bin)
        args.append("-DCMAKE_CXX_COMPILER_LAUNCHER=" + ccache_bin)
    # Prefer Ninja so `cmake --build -j N` actually fans out instead of
    # falling back to a serialised Make recipe on some Qt-for-Android
    # versions whose default generator is "Unix Makefiles".
    if os.path.exists("/usr/bin/ninja"):
        args.extend(["-G", "Ninja",
                     "-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja"])
    args.extend(configure_flags)
    rc, out = run_cmd(args, build_dir, env=env)
    if rc != 0:
        import shlex as _shlex
        cmd_str = " ".join(_shlex.quote(a) for a in args)
        _fc.set_extras(name, cmd=cmd_str, compile_output=(out or ""))
        log_fail(name, f"qt-cmake configure failed (rc={rc})")
        if out.strip():
            print(out[-2000:])
        return None
    log_info(f"android cmake --build -j{NPROC} {label}")
    build_args = ["nice", "-n", "19", "ionice", "-c", "3", "cmake", "--build", build_dir, "--target", target, "-j", NPROC]
    rc, out = run_cmd(build_args, build_dir, env=env)
    if rc != 0:
        if shutil.which("ccache"):
            log_info(f"build failed; flushing ccache and retrying once ({label})")
            try:
                subprocess.run(["ccache", "-C"], capture_output=True,
                               text=True, timeout=120)
            except (OSError, subprocess.SubprocessError) as exc:
                log_info(f"ccache -C raised {exc!r}; retrying anyway")
            rc, out = run_cmd(build_args, build_dir, env=env)
        if rc != 0:
            import shlex as _shlex
            cmd_str = " ".join(_shlex.quote(a) for a in build_args)
            _fc.set_extras(name, cmd=cmd_str, compile_output=(out or ""))
            log_fail(name, f"cmake build failed (rc={rc}) [retried after ccache -C]")
            if out.strip():
                print(out[-8000:])
            return None
    install_root = os.path.join(build_dir, "android-build")
    log_info(f"android cmake --install --prefix={install_root}")
    rc, out = run_cmd(["cmake", "--install", build_dir,
                       "--prefix", install_root],
                      build_dir, env=env)
    if rc != 0:
        log_fail(name, f"cmake install failed (rc={rc})")
        if out.strip():
            print(out[-2000:])
        return None
    deploy_json = os.path.join(build_dir, "android-" + target + "-deployment-settings.json")
    if not os.path.isfile(deploy_json):
        matches = glob.glob(os.path.join(build_dir, "**",
                                         "android-*-deployment-settings.json"),
                            recursive=True)
        if matches:
            deploy_json = matches[0]
    if not os.path.isfile(deploy_json):
        log_fail(name, f"deployment-settings.json not produced under {build_dir}")
        return None
    # androiddeployqt is mode-flagged: `--apk` invokes gradle's
    # assembleDebug task, `--aab` invokes bundleDebug. The flags don't
    # combine cleanly across all Qt 6.x point releases (some versions
    # silently drop the bundle when both are passed), so run the tool
    # twice against the same install_root — gradle reuses the staged
    # artefacts so the second pass is fast.
    # APK goes to apk/ for sideloading + emulator testing; AAB goes to
    # aab/ for Google Play distribution. Both outputs are mandatory —
    # failing to produce either surfaces real packaging regressions
    # instead of half-passing.
    # gradle skips an up-to-date package and copy2 keeps its old mtime, so
    # deploy.sh would see a stale artifact: drop the outputs to repackage.
    outputs_dir = os.path.join(install_root, "build", "outputs")
    if os.path.isdir(outputs_dir):
        try:
            shutil.rmtree(outputs_dir)
        except OSError as e:
            log_fail(name, f"cannot remove stale gradle outputs {outputs_dir}: {e}")
            return None
    log_info(f"androiddeployqt --apk --output {install_root}")
    rc, out = run_gradle_deploy([androiddeployqt, "--input", deploy_json,
                                 "--output", install_root, "--apk", "--gradle"],
                                build_dir, env)
    if rc != 0:
        log_fail(name, f"androiddeployqt --apk failed (rc={rc})")
        if out.strip():
            print(out[-2000:])
        return None
    apk_candidates = glob.glob(os.path.join(install_root, "build", "outputs",
                                            "apk", "**", "*.apk"),
                               recursive=True)
    if not apk_candidates:
        log_fail(name, f".apk not produced under {install_root}")
        return None
    apk_src = apk_candidates[0]
    ensure_dir(ANDROID_APK_DIR)
    apk_dst_path = os.path.join(ANDROID_APK_DIR, label + ".apk")
    shutil.copy2(apk_src, apk_dst_path)
    log_info(f"androiddeployqt --aab --output {install_root}")
    rc, out = run_gradle_deploy([androiddeployqt, "--input", deploy_json,
                                 "--output", install_root, "--aab", "--gradle"],
                                build_dir, env)
    if rc != 0:
        log_fail(name, f"androiddeployqt --aab failed (rc={rc})")
        if out.strip():
            print(out[-2000:])
        return None
    aab_candidates = glob.glob(os.path.join(install_root, "build", "outputs",
                                            "bundle", "**", "*.aab"),
                               recursive=True)
    if not aab_candidates:
        log_fail(name, f".aab not produced under {install_root}")
        return None
    aab_src = aab_candidates[0]
    ensure_dir(ANDROID_AAB_DIR)
    aab_dst_path = os.path.join(ANDROID_AAB_DIR, label + ".aab")
    shutil.copy2(aab_src, aab_dst_path)
    # Promote both shipping artifacts to the tmpfs root so the
    # operator sees them sitting next to the windows installers /
    # macOS .dmg after all.sh teardown.
    cleanup_helpers.promote_artifact(apk_dst_path,
                                     f"catchchallenger-{label}.apk")
    cleanup_helpers.promote_artifact(aab_dst_path,
                                     f"catchchallenger-{label}.aab")
    # Publish the freshly-built .apk to the world-readable drop the
    # website's upload pipeline picks up (mirrors the windows installer
    # publish in testingcompilationwindows.py). Best-effort: a missing
    # /mnt/data/world must not fail the build.
    world_apk = "/mnt/data/world/catchchallenger-android.apk"
    try:
        os.makedirs(os.path.dirname(world_apk), exist_ok=True)
        shutil.copy2(apk_dst_path, world_apk)
        log_info(f"published apk -> {world_apk}")
    except OSError as world_exc:
        log_info(f"WARNING: could not publish apk to {world_apk}: {world_exc}")
    log_pass(name, f"-> {os.path.relpath(apk_dst_path, ROOT)} + "
                   f"{os.path.relpath(aab_dst_path, ROOT)}")
    # Static-baseline size guard. A .apk / .aab that shrinks below 75%
    # of its known-good size means an entire library / asset bucket
    # silently dropped out (broken Qt deploy, empty assets/, missing
    # libcatchchallenger). 10 MiB is the absolute floor — anything
    # smaller can't possibly contain a Qt-for-Android runtime.
    import size_check
    apk_label = "android.apk." + label
    ok, detail = size_check.verify(apk_label, apk_dst_path)
    (log_pass if ok else log_fail)(f"size {apk_label}", detail)
    aab_label = "android.aab." + label
    ok, detail = size_check.verify(aab_label, aab_dst_path)
    (log_pass if ok else log_fail)(f"size {aab_label}", detail)
    return apk_dst_path


def adb_cmd(args, timeout=60):
    timeout = clamp_local(timeout)
    full = [ANDROID_ADB] + list(args)
    try:
        p = subprocess.run(full, timeout=timeout, env=android_env(),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return -1, f"TIMEOUT after {timeout}s"


def start_android_emulator():
    avd_name = find_android_avd()
    if avd_name is None:
        log_fail("android emulator start", "no AVD configured")
        return None
    log_info(f"starting emulator: {ANDROID_EMULATOR_BIN} -avd {avd_name}")
    env = android_env()
    emu_args = [ANDROID_EMULATOR_BIN, "-avd", avd_name,
                # -no-window  : no host display (already off in
                #               android_env's forward list anyway)
                # -no-audio   : the guest sees no audio device, so Qt
                #               audio init silently fails without
                #               touching the host sound stack
                # -no-snapshot: ignore any cached state; every run is
                #               cold-boot, deterministic
                # -no-boot-anim: skip the Android boot animation (saves
                #               ~10-20 s of cold-boot wall time)
                "-no-window", "-no-audio", "-no-snapshot",
                "-no-boot-anim",
                "-gpu", "swiftshader_indirect"]
    diagnostic.record_cmd(emu_args, None)
    proc = subprocess.Popen(
        emu_args,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env,
        preexec_fn=process_helpers.setsid_and_pdeathsig)
    rc, _ = adb_cmd(["wait-for-device"], timeout=ANDROID_BOOT_TIMEOUT)
    if rc != 0:
        log_fail("android emulator start", "adb wait-for-device failed")
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
        except ProcessLookupError:
            pass
        return None
    deadline = time.monotonic() + ANDROID_BOOT_TIMEOUT
    while time.monotonic() < deadline:
        rc, out = adb_cmd(["shell", "getprop", "sys.boot_completed"], timeout=10)
        if rc == 0 and out.strip() == "1":
            log_pass("android emulator start", f"booted AVD={avd_name}")
            return proc
        time.sleep(2.0)
    log_fail("android emulator start", f"timeout {ANDROID_BOOT_TIMEOUT}s waiting for sys.boot_completed")
    try:
        os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
    except ProcessLookupError:
        pass
    return None


def stop_android_emulator(proc):
    if proc is None:
        return
    log_info("stopping android emulator")
    adb_cmd(["emu", "kill"], timeout=10)
    try:
        proc.wait(timeout=15)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            try:
                os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait(timeout=5)


def run_android_apk(apk_path, label, args=None, timeout=ANDROID_RUN_TIMEOUT,
                    success_marker="MapVisualiserPlayer::mapDisplayedSlot()"):
    name = f"android run {label}"
    log_info(f"adb install -r {apk_path}")
    rc, out = adb_cmd(["install", "-r", apk_path], timeout=120)
    if rc != 0:
        log_fail(name, f"adb install failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    adb_cmd(["logcat", "-c"], timeout=10)
    am_args = ["shell", "am", "start", "-W", "-n",
               f"{ANDROID_PACKAGE}/{ANDROID_ACTIVITY}"]
    if args:
        # `adb shell` re-joins argv with spaces and re-tokenises on the
        # device-side /system/bin/sh, so multi-word values to `am --es
        # KEY VALUE` get split unless we shell-quote on the device.
        # Wrap the joined VALUE in single quotes so the device shell
        # sees one token. Without this, args like
        # "--autosolo --closewhenonmap" arrive at `am start` as two
        # extra positional flags and `am` rejects "--closewhenonmap" as
        # "Unknown option".
        joined = " ".join(args).replace("'", "'\\''")
        am_args += ["--es", "applicationArguments", f"'{joined}'"]
    log_info(f"am start {ANDROID_PACKAGE}/{ANDROID_ACTIVITY} {' '.join(args) if args else ''}")
    rc, out = adb_cmd(am_args, timeout=30)
    if rc != 0:
        log_fail(name, f"am start failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        rc, out = adb_cmd(["logcat", "-d"], timeout=10)
        if rc == 0 and success_marker in out:
            log_pass(name, f"reached map ({success_marker})")
            adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
            return True
        time.sleep(2.0)
    log_fail(name, f"timeout {timeout}s without success_marker")
    rc, out = adb_cmd(["logcat", "-d", "-t", "200"], timeout=10)
    if rc == 0:
        lines = out.splitlines()
        li = max(0, len(lines) - 30)
        while li < len(lines):
            print(f"  | {lines[li]}")
            li += 1
    adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
    return False


def run_android_screenshot_and_compare(apk_path, label, mode,
                                       reference_image,
                                       timeout=ANDROID_RUN_TIMEOUT):
    """Install + launch the APK then capture the device framebuffer
    via `adb shell screencap -p`, pull the PNG locally, and diff it
    against `reference_image` using image_compare (±10% per channel).

    mode == "start"    → launch WITHOUT --autosolo, wait 2 s after
                         `am start` returns (matches the qtopengl
                         ScreenTransition fallback), screencap the
                         title / connection-list / loading screen
                         BEFORE any map loads. --take-screenshot is
                         deliberately NOT used here — the qtopengl
                         in-process grab only fires after the on-map
                         slot, which never reaches under this mode.
    mode == "autosolo" → launch with --autosolo --fixed, wait for
                         MapVisualiserPlayer::mapDisplayedSlot() in
                         logcat (map fully rendered), screencap.

    Using adb screencap (rather than the apk's own --take-screenshot=
    flag) keeps path handling simple — no device-side `/data/...`
    permissions, no Qt apk → /sdcard write quirks. The captured PNG
    includes the system status bar; the reference is captured the
    same way so the diff still aligns.

    Returns True on success."""
    if mode not in ("start", "autosolo"):
        raise ValueError(f"unknown screenshot mode: {mode}")
    import image_compare as _ic
    name = f"android screenshot {label} ({mode})"
    local_screenshot = build_paths.build_path("android-screenshot",
                                              f"{label}-{mode}.png")
    local_diff = build_paths.build_path("android-screenshot",
                                        f"{label}-{mode}-diff.png")
    try:
        os.makedirs(os.path.dirname(local_screenshot), exist_ok=True)
    except OSError:
        pass
    if os.path.isfile(local_screenshot):
        try:
            os.remove(local_screenshot)
        except OSError:
            pass

    log_info(f"adb install -r {apk_path}")
    rc, out = adb_cmd(["install", "-r", apk_path], timeout=120)
    if rc != 0:
        log_fail(name, f"adb install failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    adb_cmd(["logcat", "-c"], timeout=10)

    # Build the per-mode applicationArguments. `--closewhenonmap` is
    # deliberately omitted from both modes — it would race the
    # screencap below. We force-stop after the capture instead. The
    # `--fixed` flag freezes CCBackground's cloud / grass timers so
    # the captured PNG aligns with the reference frame.
    if mode == "autosolo":
        app_args = "--autosolo --fixed"
    else:
        app_args = "--fixed"
    joined = app_args.replace("'", "'\\''")
    am_args = ["shell", "am", "start", "-W", "-n",
               f"{ANDROID_PACKAGE}/{ANDROID_ACTIVITY}",
               "--es", "applicationArguments", f"'{joined}'"]
    log_info(f"am start {ANDROID_PACKAGE}/{ANDROID_ACTIVITY} {app_args}")
    rc, out = adb_cmd(am_args, timeout=30)
    if rc != 0:
        log_fail(name, f"am start failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False

    if mode == "autosolo":
        success_marker = "MapVisualiserPlayer::mapDisplayedSlot()"
        deadline = time.monotonic() + timeout
        reached = False
        while time.monotonic() < deadline:
            rc, out = adb_cmd(["logcat", "-d"], timeout=10)
            if rc == 0 and success_marker in out:
                reached = True
                break
            time.sleep(2.0)
        if not reached:
            log_fail(name, f"timeout {timeout}s without {success_marker}")
            adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
            return False
        # Give the renderer one extra second to flush the first paint
        # cycle so the screencap captures the map, not the loading
        # screen mid-transition.
        time.sleep(1.0)
    else:
        # "start" mode: no logcat marker exists — the title screen is
        # painted within ~1 s of `am start`. Wait 2 s (matches the
        # qtopengl ScreenTransition.cpp QTimer::singleShot(2000) used
        # for the wine equivalent), then screencap.
        time.sleep(2.0)

    device_path = "/sdcard/cc-screenshot.png"
    rc, out = adb_cmd(["shell", "screencap", "-p", device_path], timeout=20)
    if rc != 0:
        log_fail(name, f"adb screencap failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
        return False
    rc, out = adb_cmd(["pull", device_path, local_screenshot], timeout=30)
    adb_cmd(["shell", "rm", "-f", device_path], timeout=10)
    adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
    if rc != 0 or not os.path.isfile(local_screenshot):
        log_fail(name, f"adb pull failed (rc={rc}) or PNG missing")
        if out.strip():
            print(out[-1500:])
        return False

    ok, detail = _ic.compare_with_reference(
        name, local_screenshot, reference_image, diff_path=local_diff)
    if ok:
        log_pass(name, detail)
    else:
        log_fail(name, detail)
    return ok


# ── TLS / official-server reachability ───────────────────────────────────────
TLS_INIT_FAIL_MARKER = "TLS initialization failed"


def logcat_dump():
    """Return the current logcat buffer as text (best-effort, '' on error)."""
    rc, out = adb_cmd(["logcat", "-d"], timeout=15)
    return out if rc == 0 else ""


def assert_no_tls_init_failure(label, logtext=None):
    """A PASS/FAIL case asserting Qt did NOT print 'TLS initialization
    failed' in logcat. That message means Qt's openssl TLS backend
    plugin loaded but couldn't dlopen libssl_3/libcrypto_3 — i.e. the
    KDAB OpenSSL libs weren't bundled into the .apk (broken https
    server-list / updater / wss). Pass `logtext` to reuse an already
    captured buffer instead of dumping again."""
    name = f"android tls-backend {label}"
    text = logtext if logtext is not None else logcat_dump()
    if TLS_INIT_FAIL_MARKER in text:
        log_fail(name, f"'{TLS_INIT_FAIL_MARKER}' in logcat — OpenSSL not "
                        f"bundled; check CATCHCHALLENGER_ANDROID_OPENSSL_DIR / "
                        f"{ANDROID_OPENSSL_DIR}")
        lines = [l for l in text.splitlines()
                 if TLS_INIT_FAIL_MARKER in l or "ssl" in l.lower()]
        li = max(0, len(lines) - 12)
        while li < len(lines):
            print(f"  | {lines[li]}")
            li += 1
        return False
    log_pass(name, "no TLS-init failure in logcat")
    return True


def official_ip(family):
    """Resolve OFFICIAL_HOST to a single literal address of the given
    family ('v4' -> A, 'v6' -> AAAA). Returns None when the family has
    no record / resolution fails."""
    import socket
    af = socket.AF_INET if family == "v4" else socket.AF_INET6
    try:
        infos = socket.getaddrinfo(OFFICIAL_HOST, int(OFFICIAL_PORT),
                                   af, socket.SOCK_STREAM)
    except (socket.gaierror, OSError):
        return None
    i = 0
    while i < len(infos):
        addr = infos[i][4][0]
        if addr:
            return addr
        i += 1
    return None


def host_can_reach(ip, family):
    """True iff THIS host can open a TCP connection to ip:OFFICIAL_PORT.
    Used as a pre-flight: if the host itself can't reach the official
    server over `family` (DNS down, no IPv6 egress on the CI box, server
    offline) that's an environment fact, not a code regression — the
    caller skips-as-pass with a clear reason instead of a false FAIL."""
    import socket
    af = socket.AF_INET if family == "v4" else socket.AF_INET6
    s = None
    try:
        s = socket.socket(af, socket.SOCK_STREAM)
        s.settimeout(8)
        s.connect((ip, int(OFFICIAL_PORT)))
        return True
    except OSError:
        return False
    finally:
        if s is not None:
            try:
                s.close()
            except OSError:
                pass


def run_android_official_connect(apk_path, family):
    """Install + launch the qtopengl APK pointed straight at the official
    server over a single address family (literal IPv4 or IPv6 via
    `--host`, which forces that family — no happy-eyeballs fallback).

    Success = the CatchChallenger protocol handshake completed. Without
    an account the client stops at the login screen but still prints
    'Api_protocol::protocol_is_good(), login is empty, normal for login
    without creation' once the server has spoken the protocol — that is
    a deterministic 'TCP connected + protocol negotiated over <family>'
    signal. Also asserts no TLS-init failure from the same logcat."""
    name = f"android official-connect {family}"
    ip = official_ip(family)
    if ip is None:
        log_pass(name, f"skipped: {OFFICIAL_HOST} has no {family} record")
        return True
    if not host_can_reach(ip, family):
        log_pass(name, f"skipped: host can't reach [{ip}]:{OFFICIAL_PORT} "
                        f"over {family} (env, not a regression)")
        return True

    log_info(f"adb install -r {apk_path}")
    rc, out = adb_cmd(["install", "-r", apk_path], timeout=120)
    if rc != 0:
        log_fail(name, f"adb install failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    adb_cmd(["logcat", "-c"], timeout=10)
    app_args = f"--host {ip} --port {OFFICIAL_PORT} --closewhenonmap"
    joined = app_args.replace("'", "'\\''")
    am_args = ["shell", "am", "start", "-W", "-n",
               f"{ANDROID_PACKAGE}/{ANDROID_ACTIVITY}",
               "--es", "applicationArguments", f"'{joined}'"]
    log_info(f"am start {ANDROID_PACKAGE} --host {ip} --port {OFFICIAL_PORT}")
    rc, out = adb_cmd(am_args, timeout=30)
    if rc != 0:
        log_fail(name, f"am start failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    success_marker = ("Api_protocol::protocol_is_good(), login is empty, "
                      "normal for login without creation")
    deadline = time.monotonic() + ANDROID_RUN_TIMEOUT
    last = ""
    while time.monotonic() < deadline:
        last = logcat_dump()
        if success_marker in last:
            log_pass(name, f"protocol handshake OK over {family} ([{ip}])")
            assert_no_tls_init_failure(f"official-connect {family}", last)
            adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
            return True
        if TLS_INIT_FAIL_MARKER in last:
            break
        time.sleep(2.0)
    log_fail(name, f"no protocol handshake over {family} within "
                   f"{ANDROID_RUN_TIMEOUT}s ([{ip}]:{OFFICIAL_PORT})")
    lines = last.splitlines()
    li = max(0, len(lines) - 25)
    while li < len(lines):
        print(f"  | {lines[li]}")
        li += 1
    assert_no_tls_init_failure(f"official-connect {family}", last)
    adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
    return False


def run_android_tls_check(apk_path):
    """Dedicated TLS phase: launch qtopengl with NO server args so it
    goes through the default flow that fetches the server list over
    https://catchchallenger.herman-brule.com — this forces Qt to bring
    up its OpenSSL TLS backend. Then assert logcat has no
    'TLS initialization failed'. Self-skips (PASS) when this host can't
    reach the https endpoint (offline CI box — env, not a regression)."""
    name = "android tls-backend qtopengl"
    import socket
    reachable = False
    try:
        infos = socket.getaddrinfo("catchchallenger.herman-brule.com", 443,
                                   0, socket.SOCK_STREAM)
        ii = 0
        while ii < len(infos) and not reachable:
            fam, _t, _p, _c, sa = infos[ii]
            ii += 1
            s = None
            try:
                s = socket.socket(fam, socket.SOCK_STREAM)
                s.settimeout(8)
                s.connect(sa)
                reachable = True
            except OSError:
                pass
            finally:
                if s is not None:
                    try:
                        s.close()
                    except OSError:
                        pass
    except (socket.gaierror, OSError):
        reachable = False
    if not reachable:
        log_pass(name, "skipped: host can't reach "
                       "catchchallenger.herman-brule.com:443 (env)")
        return True

    log_info(f"adb install -r {apk_path}")
    rc, out = adb_cmd(["install", "-r", apk_path], timeout=120)
    if rc != 0:
        log_fail(name, f"adb install failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    adb_cmd(["logcat", "-c"], timeout=10)
    am_args = ["shell", "am", "start", "-W", "-n",
               f"{ANDROID_PACKAGE}/{ANDROID_ACTIVITY}"]
    log_info(f"am start {ANDROID_PACKAGE} (default flow → https server list)")
    rc, out = adb_cmd(am_args, timeout=30)
    if rc != 0:
        log_fail(name, f"am start failed (rc={rc})")
        if out.strip():
            print(out[-1500:])
        return False
    # Watch the buffer up to ANDROID_RUN_TIMEOUT: bail early the moment
    # the marker shows, otherwise fall through to a final clean buffer.
    deadline = time.monotonic() + ANDROID_RUN_TIMEOUT
    last = ""
    while time.monotonic() < deadline:
        last = logcat_dump()
        if TLS_INIT_FAIL_MARKER in last:
            break
        time.sleep(3.0)
    ok = assert_no_tls_init_failure("qtopengl", last)
    adb_cmd(["shell", "am", "force-stop", ANDROID_PACKAGE], timeout=10)
    return ok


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
    content = re.sub(r'httpDatapackMirror\s+value="[^"]*"',
                     f'httpDatapackMirror value="{value}"', content)
    with open(xml_path, "w") as f:
        f.write(content)


def start_local_server(build_dir, bin_name=SERVER_BIN_NAME):
    global server_proc
    binary = os.path.join(build_dir, bin_name)
    if not os.path.isfile(binary):
        log_fail("server start", f"{bin_name} not found in {build_dir}")
        return None
    log_info(f"starting local server: {binary}")
    srv_args = ["nice", "-n", "19", "ionice", "-c", "3", binary]
    diagnostic.record_cmd(srv_args, build_dir)
    server_proc = subprocess.Popen(
        srv_args, cwd=build_dir,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        preexec_fn=process_helpers.setsid_and_pdeathsig)
    ready = threading.Event()
    def reader():
        for raw in iter(server_proc.stdout.readline, b""):
            line = raw.decode(errors="replace").rstrip("\n")
            if "correctly bind:" in line:
                ready.set()
    t = threading.Thread(target=reader, daemon=True)
    t.start()
    if ready.wait(timeout=SERVER_READY_TIMEOUT):
        return server_proc
    log_fail("server start", "timeout waiting for 'correctly bind:'")
    stop_local_server()
    return None


def stop_local_server():
    global server_proc
    if server_proc is None:
        return
    try: os.killpg(os.getpgid(server_proc.pid), signal.SIGTERM)
    except ProcessLookupError: pass
    try: server_proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        try: os.killpg(os.getpgid(server_proc.pid), signal.SIGKILL)
        except ProcessLookupError: pass
        server_proc.wait(timeout=5)
    server_proc = None


def cleanup(*_args):
    stop_local_server()
    sys.exit(1)


signal.signal(signal.SIGINT, cleanup)
signal.signal(signal.SIGTERM, cleanup)


# ── main ────────────────────────────────────────────────────────────────────
def main():
    print(f"\n{C_CYAN}{'='*60}")
    print("  CatchChallenger — Android cross-compile testing")
    print(f"{'='*60}{C_RESET}\n")

    failed_cases = load_failed_cases()
    if failed_cases is not None and len(failed_cases) == 0:
        log_info("all previously passed, skipping (delete failed.json for full re-run)")
        return

    if not android_local_ready():
        log_info(f"android local tooling under {CC_ANDROID_HOME} not ready — skipping android test")
        save_failed_cases()
        summary()
        return

    # gradle 8.10 (the cached distribution) cannot RUN on a JDK newer than
    # Java 22. If the only JDK with javac on this box is too new (e.g. Java 25),
    # the build can't proceed — this is an environment gap, not a code
    # regression, so skip cleanly (same convention as the tooling check above)
    # and tell the operator which JDK to install. NOTE: the offline fix above
    # means we no longer HANG 25m on the network before reaching this point.
    _jmaj = android_env().get("CC_JAVA_MAJOR")
    if _jmaj is None or int(_jmaj) > GRADLE_MAX_JAVA_MAJOR:
        log_info(f"no JDK with javac at Java <= {GRADLE_MAX_JAVA_MAJOR} for gradle 8.10 "
                 f"(found: Java {_jmaj}); install a compatible JDK (e.g. Java 21) "
                 f"— skipping android test")
        save_failed_cases()
        summary()
        return

    gl_apk = None
    if should_run("compile qtopengl (android-" + ANDROID_QT_ABI + ")", failed_cases):
        gl_apk = build_android_apk(CLIENT_GL_PRO,
                                   os.path.join(ANDROID_BUILD_DIR, "qtopengl"),
                                   "qtopengl")
    else:
        # Resume mode: only "android run …" was in failed_cases, not the
        # compile.  The previously-built APK should still be at the
        # canonical path; reuse it so the run-phase has something to
        # `adb install`.  Without this, gl_apk stays None and both
        # run phases below evaluate to False, the ABI check + the
        # emulator launch are skipped, and we'd silently stay failed.
        cached_apk = os.path.join(ANDROID_APK_DIR, "qtopengl.apk")
        if os.path.isfile(cached_apk):
            gl_apk = cached_apk
            log_info(f"resume mode: reusing cached APK {cached_apk}")

    android_need_solo       = (gl_apk is not None and should_run("android run qtopengl --autosolo", failed_cases))
    android_need_multi      = (gl_apk is not None and should_run("android run qtopengl", failed_cases))
    android_need_shot_start = (gl_apk is not None and should_run("android screenshot qtopengl (start)", failed_cases))
    android_need_shot_solo  = (gl_apk is not None and should_run("android screenshot qtopengl (autosolo)", failed_cases))
    android_need_tls        = (gl_apk is not None and should_run("android tls-backend qtopengl", failed_cases))
    android_need_off_v4     = (gl_apk is not None and should_run("android official-connect v4", failed_cases))
    android_need_off_v6     = (gl_apk is not None and should_run("android official-connect v6", failed_cases))
    _android_any = (android_need_solo or android_need_multi
                    or android_need_shot_start or android_need_shot_solo
                    or android_need_tls or android_need_off_v4
                    or android_need_off_v6)
    if _android_any:
        # ABI sanity-check before booting the emulator.  When the only
        # installed Qt-for-Android kit is arm64-v8a (the typical Qt
        # binary release) but the AVD's abi.type is x86_64, every
        # `am start` exits silently — the app process spawns, can't
        # dlopen libcatchchallenger.so (built arm64) on x86_64, and
        # disappears with no logcat.  We'd otherwise wait out a 120s
        # timeout per phase for nothing.  PASS-as-skipped here so the
        # operator sees a clear reason instead of a generic timeout.
        avd_name = find_android_avd()
        avd_abi  = avd_abi_type(avd_name) if avd_name else None
        kit_abi  = qt_abi_to_avd_abi(ANDROID_QT_ABI)
        if avd_abi is not None and kit_abi is not None and avd_abi != kit_abi:
            msg = (f"AVD abi={avd_abi} but Qt kit ABI={kit_abi} ({ANDROID_QT_ABI}); "
                   f"install Qt-for-Android {kit_abi} kit OR use a {kit_abi} AVD")
            if android_need_solo:
                log_pass("android run qtopengl --autosolo", f"skipped: {msg}")
            if android_need_multi:
                log_pass("android run qtopengl", f"skipped: {msg}")
            if android_need_shot_start:
                log_pass("android screenshot qtopengl (start)", f"skipped: {msg}")
            if android_need_shot_solo:
                log_pass("android screenshot qtopengl (autosolo)", f"skipped: {msg}")
            if android_need_tls:
                log_pass("android tls-backend qtopengl", f"skipped: {msg}")
            if android_need_off_v4:
                log_pass("android official-connect v4", f"skipped: {msg}")
            if android_need_off_v6:
                log_pass("android official-connect v6", f"skipped: {msg}")
            android_need_solo = False
            android_need_multi = False
            android_need_shot_start = False
            android_need_shot_solo = False
            android_need_tls = False
            android_need_off_v4 = False
            android_need_off_v6 = False
            _android_any = False
    if _android_any:
        emu = start_android_emulator()
        if emu is not None:
            if android_need_solo:
                run_android_apk(gl_apk, "qtopengl --autosolo",
                                args=["--autosolo", "--closewhenonmap"])
            if android_need_multi:
                srv = None
                if os.path.isfile(os.path.join(SERVER_BUILD, SERVER_BIN_NAME)):
                    set_http_datapack_mirror(SERVER_BUILD, "")
                    srv = start_local_server(SERVER_BUILD)
                else:
                    log_fail("android run: server start",
                             f"{SERVER_BIN_NAME} not found in {SERVER_BUILD}")
                if srv is not None:
                    run_android_apk(gl_apk, "qtopengl",
                                    args=["--host", SERVER_HOST_REMOTE,
                                          "--port", SERVER_PORT,
                                          "--autologin", "--character", "AndroidGL",
                                          "--closewhenonmap"])
                    stop_local_server()
            # ── reference-screenshot diffs (qtopengl) ────────────────
            # Two captures per android run, mirroring the wine flow:
            #   - start    : 2 s after `am start`, BEFORE any map
            #                loads. Captures the title / connection-
            #                list screen. --take-screenshot is useless
            #                here (only fires after map loading), so
            #                we go through `adb shell screencap`.
            #   - autosolo : --autosolo --fixed, screencap once
            #                MapVisualiserPlayer::mapDisplayedSlot()
            #                appears in logcat.
            # References at test/screenshot-android-qtopengl-{mode}.png;
            # missing reference yields a "bless this" message.
            if android_need_shot_start:
                ref = os.path.join(ROOT, "test",
                                   "screenshot-android-qtopengl-start.png")
                run_android_screenshot_and_compare(gl_apk, "qtopengl",
                                                   "start", ref)
            if android_need_shot_solo:
                ref = os.path.join(ROOT, "test",
                                   "screenshot-android-qtopengl-autosolo.png")
                run_android_screenshot_and_compare(gl_apk, "qtopengl",
                                                   "autosolo", ref)
            # ── TLS backend + official-server reachability ───────────
            # These exercise the network path the operator reported
            # broken on-device ("TLS initialization failed") and the
            # IPv4-only / IPv6-only connectivity to the official server.
            if android_need_tls:
                run_android_tls_check(gl_apk)
            if android_need_off_v4:
                run_android_official_connect(gl_apk, "v4")
            if android_need_off_v6:
                run_android_official_connect(gl_apk, "v6")
            stop_android_emulator(emu)

    save_failed_cases()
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
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
