#!/usr/bin/env python3
"""
testingcompilationmac.py — CatchChallenger macOS cross-compile + package
test, run entirely on this Linux host from the local osxcross prefix.

History: qemu mac VM (192.168.158.34) → osxcross LXC container (root@
2803:1920::2:ff08) → local prefix at /mnt/data/perso/progs/
catchchallenger-osxcross (operator request 2026-09-01: no container
dependency — the LXC fleet is down after every host reboot). The prefix
holds the toolchain extracted from that container's rootfs:
  - osxcross/ (clang wrappers, target darwin20.4 / macOS 11+, cctools)
  - qt6-macos/6.5.3/macos (Qt for macOS, Mach-O)
  - libdmg-hfsplus/ (Linux-native .dmg creator)
  - macports deps (libogg, libopus, opusfile, libvorbis, zstd, lz4,
    openssl, zlib)
The compiler driver, ninja, lld, ccache and the Qt host tools (moc/uic/
rcc, /usr/lib64/qt6/libexec) come from this host.

Build pipeline (per --target arch, default x86_64):
  1. Check the toolchain prefix is present (else self-skip).
  2. rsync sources to <prefix>/work/.
  3. <arch>-apple-darwin20.4-cmake -G Ninja
       -DCMAKE_PREFIX_PATH=<prefix>/qt6-macos/6.5.3/macos
       -DCMAKE_MACOSX_BUNDLE=ON       (so qtcpu800x600 also builds a .app)
       -DCMAKE_BUILD_TYPE=Release
       -DCMAKE_C_COMPILER_LAUNCHER=ccache
       -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
       -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld
     + the per-target -D switches from cmake_helpers.pro_to_cmake_target.
  4. cmake --build (ninja) -j$(nproc).
  5. Stage CatchChallenger-datapack/ next to the .app
     (e.g. .../catchchallenger.app  ->  .../datapack/).
  6. Run test/macdeployqt_linux.py on the .app to bundle frameworks +
     plugins (Qt's own macdeployqt is Mach-O and can't run here).
  7. ad-hoc codesign with osxcross's `<arch>-apple-darwin20.4-codesign`
     when present (osxcross 13+ ships rcodesign-style fakesign tooling
     under that name) — otherwise note that real Apple Developer ID
     codesign + notarize requires a macOS host (xcrun notarytool).
  8. Package: libdmg-hfsplus .dmg when its binary is present, else a
     portable .zip of the .app + datapack pair, which is the deliverable
     for users who'll mount the artefact on a real Mac.

This is a compile + package test: macOS Mach-O binaries cannot be
executed on the Linux host, so there is no run / multi-mode phase. If
you need to verify that the produced .app actually launches, copy the
.dmg or .zip onto a real macOS box and run it there.

The optimisation knobs (ccache + ninja + lld) are explicit per the
user's request. mold has no Mach-O backend (its mac support project
"sold" is unmaintained), so cross-link uses lld; ccache caches every .o
across runs in <prefix>/ccache (pinned so `ccache -C` on the retry path
can't wipe the workstation's shared cache).
"""

# Drop the .pyc cache for this process so import diagnostic / build_paths
# never lands a __pycache__/ dir in the source tree.  Set before the
# first LOCAL import; stdlib bytecode is unaffected.
import sys
sys.dont_write_bytecode = True


import os, sys, signal, subprocess, json, time, shlex, shutil
import build_paths
import diagnostic
import wall_cap
wall_cap.arm()
from cmd_helpers import SSH_TIMEOUT_MARKER, clamp_local

build_paths.ensure_root()

# ── config ─────────────────────────────────────────────────────────────────
_CONFIG_PATH = os.path.join(os.path.expanduser("~"),
                            ".config", "catchchallenger-testing", "config.json")
with open(_CONFIG_PATH, "r") as _f:
    _config = json.load(_f)

# ── paths ───────────────────────────────────────────────────────────────────
ROOT          = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATAPACKS     = _config["paths"]["datapacks"]

CLIENT_CPU_PRO = "client/qtcpu800x600/qtcpu800x600.pro"
CLIENT_GL_PRO  = "client/qtopengl/catchchallenger-qtopengl.pro"

# ── osxcross toolchain (LOCAL prefix — the LXC container is retired) ───────
# Operator request 2026-09-01: the mac build runs entirely on this host from
# the toolchain at OSX_PREFIX (extracted from the old osxcross LXC rootfs:
# osxcross/, qt6-macos/, libdmg-hfsplus/ — see deploy/extract notes). When
# the prefix is missing/incomplete the script self-skips, and deploy.sh's
# post-build freshness re-check dies loudly instead of publishing.
OSX_PREFIX        = "/mnt/data/perso/progs/catchchallenger-osxcross"
OSX_TARGET_TRIPLE = "x86_64-apple-darwin20.4"   # arch wrapper prefix
OSX_QT            = f"{OSX_PREFIX}/qt6-macos/6.5.3/macos"
OSX_OSXCROSS_BIN  = f"{OSX_PREFIX}/osxcross/target/bin"
OSX_WORK_DIR      = f"{OSX_PREFIX}/work"
OSX_DATAPACK_DIR  = f"{OSX_PREFIX}/datapack"
OSX_ARTIFACT_DIR  = f"{OSX_PREFIX}/artifacts"
OSX_DMG_BIN       = f"{OSX_PREFIX}/libdmg-hfsplus/build/dmg/dmg"
# Optional env hook, sourced by every osx_run() call; write it into the
# prefix when the toolchain needs more than PATH (macports vars, …).
OSX_ENV_SH        = f"{OSX_PREFIX}/env.sh"
# Host-native (Linux ELF) moc/uic/rcc of the SAME 6.5.3 version as the
# target Qt, installed into the prefix via:
#   .aqt-venv/bin/aqt install-qt linux desktop 6.5.3 gcc_64 \
#       --archives qtbase icu -O <OSX_PREFIX>/qt6-host
# The workstation's own Qt6 tools do NOT work here: 6.11's Qt6*Tools
# cmake configs call _qt_internal_should_include_targets(), which the
# 6.5.3 target Qt's cmake modules don't define → configure error. (The
# retired container got away with Debian's 6.8 tools; 6.11 is too far.)
OSX_HOST_QT_CMAKE = f"{OSX_PREFIX}/qt6-host/6.5.3/gcc_64/lib/cmake"
# Debian genisoimage copied from the container rootfs into the prefix —
# self-contained (deps resolve against host libs). The host's cdrtools
# mkisofs can NOT be used: Gentoo ships it without the siconv charset
# tables, so `-hfs` dies with "Unknown HFS charset 'cp10000'" and the
# empty ISO would silently become a 4 KiB "valid" dmg.
OSX_ISO_TOOL      = f"{OSX_PREFIX}/bin/genisoimage"
OSX_MACDEPLOYQT   = OSX_QT + "/bin/macdeployqt"
OSX_CMAKE         = f"{OSX_OSXCROSS_BIN}/{OSX_TARGET_TRIPLE}-cmake"
RSYNC_TIMEOUT     = 900
COMPILE_TIMEOUT   = 1800
DEPLOY_TIMEOUT    = 600
APP_NAME          = "catchchallenger.app"

# ── colours ─────────────────────────────────────────────────────────────────
C_GREEN = "\033[92m"
C_RED   = "\033[91m"
C_CYAN  = "\033[96m"
C_RESET = "\033[0m"

results = []
_last_log_time = [time.monotonic()]
total_expected = [0]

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


# ── local-run wrapper ───────────────────────────────────────────────────────
def osx_run(cmd, timeout=COMPILE_TIMEOUT):
    """Run a build-pipeline shell snippet locally via `bash -c`. Env:
    OSX_ENV_SH sourced when present, osxcross target/bin on PATH, and
    CCACHE_DIR pinned inside the prefix so the retry path's `ccache -C`
    can never wipe this workstation's shared cache."""
    timeout = clamp_local(timeout)
    wrapped = (f"[ -f {shlex.quote(OSX_ENV_SH)} ] && "
               f". {shlex.quote(OSX_ENV_SH)} >/dev/null 2>&1; "
               f"export PATH={shlex.quote(OSX_OSXCROSS_BIN)}:$PATH "
               f"CCACHE_DIR={shlex.quote(OSX_PREFIX + '/ccache')}; " + cmd)
    args = ["nice", "-n", "19", "ionice", "-c", "3", "bash", "-c", wrapped]
    diagnostic.record_cmd(args, None)
    try:
        p = subprocess.run(args, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return -1, f"{SSH_TIMEOUT_MARKER}: {timeout}s"


def osx_toolchain_present():
    """The local toolchain is complete enough to build: cmake wrapper
    executable + target Qt present."""
    return (os.path.isfile(OSX_CMAKE) and os.access(OSX_CMAKE, os.X_OK)
            and os.path.isdir(OSX_QT))


def rsync_to_osx(src, dst, extra_args=None):
    # Anchor every "build" exclude to the project ROOT (leading `/`),
    # otherwise rsync also drops vendored build/ subdirs like
    # general/libzstd/build/{cmake,meson,…} which the project's
    # CMakeLists.txt depends on (add_subdirectory(general/libzstd/
    # build/cmake)). Without the anchor, the osxcross-side cmake
    # configure fails with:
    #   add_subdirectory given source "general/libzstd/build/cmake"
    #   which is not an existing directory.
    # build dirs at ANY depth (see benchmark_remote.py: the anchored form let
    # ~878MB of nested ones travel), minus the build/cmake the vendored zstd
    # and xxhash ship as SOURCE -- which is exactly what the comment above is
    # about. rsync takes the first matching rule, includes stay first.
    args = ["rsync", "-art", "--delete",
            "--include=**/libzstd/build/", "--include=**/libzstd/build/**",
            "--include=**/libxxhash/build/", "--include=**/libxxhash/build/**",
            "--exclude=build/", "--exclude=build-*/", "--exclude=*-build/",
            "--exclude=.git/"]
    if extra_args:
        args += list(extra_args)
    os.makedirs(dst, exist_ok=True)
    args += [src + "/", dst + "/"]
    diagnostic.record_cmd(args, None)
    timeout = clamp_local(RSYNC_TIMEOUT)
    try:
        p = subprocess.run(args, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    except subprocess.TimeoutExpired:
        return False, f"TIMEOUT after {timeout}s"
    if p.returncode != 0:
        return False, f"rc={p.returncode}\n" + p.stdout.decode(errors="replace")[-1500:]
    return True, ""


def rsync_sources():
    name = "rsync sources to osxcross"
    log_info(f"{name}: {ROOT} -> {OSX_WORK_DIR}")
    ok, err = rsync_to_osx(ROOT, OSX_WORK_DIR)
    if ok:
        log_pass(name)
        return True
    log_fail(name, err.splitlines()[0] if err else "")
    print(err[-1500:])
    return False


# Datapack file-extension whitelist for installer / .dmg / .apk:
# only files the client actually loads at runtime end up shipped.
_DATAPACK_KEEP_EXT = ("tmx", "xml", "tsx", "js",
                      "png", "jpg", "gif",
                      "ogg", "opus")


def rsync_datapack(src):
    """rsync the datapack to osxcross — filtered to keep only runtime-
    relevant extensions (.tmx / .xml / .tsx / .js / .png / .jpg / .gif
    / .ogg / .opus). README.md / .po / .ts / build leftovers are
    excluded so the eventual .dmg stays under the shipping ceiling."""
    name = "rsync datapack to osxcross"
    log_info(f"{name}: {src} -> {OSX_DATAPACK_DIR} "
             f"(ext whitelist: {','.join(_DATAPACK_KEEP_EXT)})")
    # rsync filter order matters — rules are evaluated top-down for
    # each path. We want:
    #   1. EXCLUDE every dot-prefixed entry first (.git, .qt,
    #      .DS_Store, .gitignore, …) regardless of file vs dir.
    #   2. INCLUDE every surviving directory so the recurse keeps
    #      going.
    #   3. INCLUDE files with one of the allow-listed extensions.
    #   4. EXCLUDE everything else.
    filters = ["--exclude=.*", "--include=*/"]
    ei = 0
    while ei < len(_DATAPACK_KEEP_EXT):
        filters.append(f"--include=*.{_DATAPACK_KEEP_EXT[ei]}")
        ei += 1
    filters.append("--exclude=*")
    ok, err = rsync_to_osx(src, OSX_DATAPACK_DIR, extra_args=filters)
    if ok:
        log_pass(name)
        return True
    log_fail(name, err.splitlines()[0] if err else "")
    print(err[-1500:])
    return False


# ── build ───────────────────────────────────────────────────────────────────
def build_target(pro_rel, label):
    """cmake configure + ninja build via osxcross. Returns the remote
    .app path on success, None on failure."""
    import cmake_helpers as _ch
    name = f"compile {label} (mac, osxcross)"
    try:
        target, configure_flags, source_subdir = _ch.pro_to_cmake_target(pro_rel)
    except KeyError:
        log_fail(name, f"no cmake target mapping for {pro_rel}")
        return None
    build_dir = f"{OSX_WORK_DIR}/build-mac-{OSX_TARGET_TRIPLE}/{target}"
    # Per "one binary per CMakeLists.txt" refactor: -S points at the
    # binary's specific subdir, not the repo root.
    src_dir   = f"{OSX_WORK_DIR}/{source_subdir}"
    flag_args = " ".join(shlex.quote(f) for f in configure_flags)
    log_info(f"osxcross cmake configure {label} ({OSX_TARGET_TRIPLE})")
    rc, out = osx_run(
        f"mkdir -p {build_dir} && "
        f"{OSX_CMAKE} -S {src_dir} -B {build_dir} "
        f"-G Ninja "
        f"-DCMAKE_BUILD_TYPE=Release "
        f"-DCMAKE_CXX_STANDARD=17 "
        # The osxcross toolchain sets
        # CMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY which restricts every
        # find_package() to look only inside CMAKE_FIND_ROOT_PATH
        # (toolchain default: the macOS SDK + macports). The Qt6
        # install at OSX_QT isn't inside either, so
        # find_package(Qt6) fails even when -DCMAKE_PREFIX_PATH points
        # at it. Two fixes layered for robustness:
        #   1. Switch the find-root policy to BOTH so CMAKE_PREFIX_PATH
        #      is consulted alongside CMAKE_FIND_ROOT_PATH.
        #   2. ADD the Qt install root to CMAKE_FIND_ROOT_PATH itself.
        #      This makes the Qt6 sub-component find_package() calls
        #      (Qt6Core, Qt6Gui, Qt6Network, ...) resolve via the
        #      same path-search as the parent Qt6 find_package().
        # Pin Qt6_DIR explicitly so the top-level find_package(Qt6)
        # skips the search entirely.
        f"-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH "
        # The `;` in CMAKE_FIND_ROOT_PATH / CMAKE_PREFIX_PATH lists
        # is cmake's list separator but ALSO bash's statement
        # terminator — single-quote the value so the `bash -c` shell
        # passes the whole string to cmake intact.
        f"'-DCMAKE_FIND_ROOT_PATH={OSX_QT};{OSX_HOST_QT_CMAKE}' "
        f"'-DCMAKE_PREFIX_PATH={OSX_QT};/usr' "
        f"-DQt6_DIR={OSX_QT}/lib/cmake/Qt6 "
        # Cross-compile needs HOST-native moc/uic/rcc; the target Qt
        # at OSX_QT ships Mach-O binaries that don't run on Linux.
        # This host's Qt6 (Gentoo) installs:
        #   /usr/lib64/qt6/libexec/{moc,uic,rcc,…}       (Linux ELF)
        #   {OSX_HOST_QT_CMAKE}/Qt6CoreTools/            (cmake config)
        # Pin each `*Tools` cmake-config dir explicitly so Qt's
        # cross-compile find logic (Qt6Config.cmake → for module
        # matching `Tools$`) picks up the host tools from /usr instead
        # of trying to run the Mach-O binaries.
        f"-DQt6CoreTools_DIR={OSX_HOST_QT_CMAKE}/Qt6CoreTools "
        f"-DQt6GuiTools_DIR={OSX_HOST_QT_CMAKE}/Qt6GuiTools "
        f"-DQt6WidgetsTools_DIR={OSX_HOST_QT_CMAKE}/Qt6WidgetsTools "
        f"-DQt6DBusTools_DIR={OSX_HOST_QT_CMAKE}/Qt6DBusTools "
        f"-DCMAKE_MACOSX_BUNDLE=ON "
        f"-DCMAKE_C_COMPILER_LAUNCHER=ccache "
        f"-DCMAKE_CXX_COMPILER_LAUNCHER=ccache "
        # -fno-lto on test builds (see cmake_helpers.py for the rationale).
        f"-DCMAKE_C_FLAGS_INIT=-fno-lto "
        f"-DCMAKE_CXX_FLAGS_INIT=-fno-lto "
        f"-DCMAKE_EXE_LINKER_FLAGS='-fuse-ld=lld -fno-lto' "
        f"-DCMAKE_SHARED_LINKER_FLAGS='-fuse-ld=lld -fno-lto' "
        f"-DCMAKE_MODULE_LINKER_FLAGS='-fuse-ld=lld -fno-lto' "
        # Audio + websockets are re-enabled on the osxcross Qt6 install
        # (Qt6Multimedia + Qt6WebSockets are present alongside Qt6Core).
        # If a fresh prefix is missing either module, install them with:
        #   aqt install-qt mac desktop 6.5.3 clang_64 \
        #       -O <OSX_PREFIX>/qt6-macos \
        #       -m qtmultimedia qtwebsockets qtcharts
        f"{flag_args} 2>&1",
        timeout=COMPILE_TIMEOUT)
    if rc != 0:
        _fc.set_extras(name, host="localhost", compile_output=(out or ""))
        log_fail(name, f"cmake configure failed (rc={rc})")
        if out.strip():
            print(out[-3000:])
        return None
    log_info(f"ninja build {label} -j$(nproc)")
    build_cmd = f"{OSX_CMAKE} --build {build_dir} --target {target} -j$(nproc) 2>&1"
    rc, out = osx_run(build_cmd, timeout=COMPILE_TIMEOUT)
    if rc != 0:
        log_info(f"build failed; flushing the mac ccache and retrying once ({label})")
        osx_run("ccache -C 2>/dev/null || true", timeout=120)
        rc, out = osx_run(build_cmd, timeout=COMPILE_TIMEOUT)
    if rc != 0:
        _fc.set_extras(name,
                       host="localhost",
                       cmd=f"bash -c {build_cmd!r}",
                       compile_output=(out or ""))
        log_fail(name, f"ninja build failed (rc={rc}) [retried after ccache -C]")
        if out.strip():
            print(out[-3000:])
        return None
    # Self-contained per-binary CMakeLists.txt: the .app lands at
    # <build_dir>/<APP_NAME> directly (or some *.app under build_dir).
    rc, out = osx_run(
        f"ls -d {build_dir}/{APP_NAME} 2>/dev/null || "
        f"ls -d {build_dir}/*.app 2>/dev/null | head -1",
        timeout=15)
    app_path = out.strip().splitlines()[0] if out.strip() else ""
    if rc != 0 or not app_path:
        log_fail(name, ".app bundle not found on osxcross")
        if out.strip():
            print(out[-1500:])
        return None
    log_pass(name, f"-> {app_path}")
    return app_path


# ── stage datapack next to the .app ─────────────────────────────────────────
def stage_datapack(app_path):
    """Copy CatchChallenger-datapack/ to <parent-of-.app>/datapack/.
    The parent dir mirrors the runtime layout: an .app at /root/foo.app
    expects its datapack at /root/datapack/. The server-gui binary
    falls back to this plain `datapack/` location when
    `datapack/internal/` is missing (see BaseServer2.cpp)."""
    name = f"stage datapack near {os.path.basename(app_path)}"
    parent = os.path.dirname(app_path)
    target = parent + "/datapack"
    log_info(f"{name}: {OSX_DATAPACK_DIR} -> {target}")
    rc, out = osx_run(
        f"rm -rf {parent}/datapack && mkdir -p {target} && "
        f"cp -a {OSX_DATAPACK_DIR}/. {target}/ 2>&1",
        timeout=300)
    if rc != 0:
        log_fail(name, f"rc={rc}")
        if out.strip():
            print(out[-1500:])
        return False
    log_pass(name)
    return True


# ── deploy + sign + package ─────────────────────────────────────────────────
def deploy_and_package(app_path, label):
    """Run macdeployqt, ad-hoc codesign (best-effort), then produce a
    distributable archive next to the .app:
      - macdeployqt -dmg if the host has hdiutil (macOS only) OR if
        macdeployqt's built-in dmg path succeeds.
      - else, zip the .app for transport to a real Mac.

    Returns the artifact path on the remote host on success, None on
    deploy failure (packaging failure is non-fatal — the bundled .app
    is still useful)."""
    deploy_name = f"macdeployqt {label}"
    # Qt's macdeployqt is a Mach-O binary that won't run on Linux. Use
    # the Linux-native equivalent we ship at test/macdeployqt_linux.py —
    # it walks the .app's binary deps via the osxcross
    # otool/install_name_tool wrappers (Linux ELF), copies the needed
    # Qt6 frameworks + plugins into the bundle, and rewrites
    # install_names so the .app finds them via
    # @executable_path/../Frameworks/. Runs in place from the test dir.
    script_local = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "macdeployqt_linux.py")
    log_info(f"{deploy_name}: macdeployqt_linux.py {app_path}")
    rc, out = osx_run(
        f"python3 {shlex.quote(script_local)} "
        f"--app {shlex.quote(app_path)} "
        f"--qt {shlex.quote(OSX_QT)} "
        f"--osxcross-bin {shlex.quote(OSX_OSXCROSS_BIN)} "
        f"--triple {OSX_TARGET_TRIPLE} 2>&1",
        timeout=DEPLOY_TIMEOUT)
    if rc != 0:
        log_fail(deploy_name, f"rc={rc}")
        if out.strip():
            print(out[-2500:])
        return None
    log_pass(deploy_name)

    # Ad-hoc codesign — osxcross ships per-target codesign_allocate but no
    # actual codesign tool, so on Linux we cannot produce an Apple-valid
    # signature. Try osxcross's `xcrun codesign` shim if it exists,
    # otherwise warn and continue. A real Developer ID signature + notarize
    # has to happen on a Mac (xcrun notarytool submit ... --wait).
    sign_name = f"codesign --sign - {label} (ad-hoc)"
    rc, out = osx_run(
        f"if command -v {OSX_TARGET_TRIPLE}-codesign >/dev/null 2>&1; then "
        f"  {OSX_TARGET_TRIPLE}-codesign --force --deep --sign - {shlex.quote(app_path)} 2>&1; "
        f"elif command -v xcrun >/dev/null 2>&1 && xcrun -f codesign >/dev/null 2>&1; then "
        f"  xcrun codesign --force --deep --sign - {shlex.quote(app_path)} 2>&1; "
        f"else "
        f"  echo 'no codesign tool on this Linux host; ad-hoc signature skipped'; "
        f"  echo 'real Apple Developer ID signing must run on macOS:'; "
        f"  echo '  codesign --deep --force --sign \"Developer ID Application: ...\" {os.path.basename(app_path)}'; "
        f"  echo '  xcrun notarytool submit ... --wait'; "
        f"  exit 0; "
        f"fi",
        timeout=120)
    if rc == 0:
        log_pass(sign_name)
    else:
        log_fail(sign_name, f"rc={rc}")
        if out.strip():
            print(out[-1500:])

    # Build a real .dmg via libdmg-hfsplus (Linux-native HFS+ DMG
    # creator at OSX_DMG_BIN, extracted from the retired container —
    # see its commit for the install + build steps).
    # The tool wants a STAGING DIRECTORY containing what to place on
    # the DMG (typically the .app + a Symlink/Alias to /Applications,
    # but we just ship the .app + sibling datapack/), produces an
    # uncompressed HFS+ image, then converts to a UDZO-compressed .dmg.
    # Fallback: portable .zip when the dmg binary isn't present/working
    # (skip the dmg step gracefully).
    pkg_name = f"package {label} (.dmg or .zip)"
    parent = os.path.dirname(app_path)
    app_base = os.path.basename(app_path)
    artifact_base = f"{label}-{OSX_TARGET_TRIPLE}"
    osx_run(f"mkdir -p {OSX_ARTIFACT_DIR}", timeout=15)
    # pipefail: the ISO/dmg tools are piped through `tail -3`, which
    # otherwise masks their exit code from `set -e`.
    rc, out = osx_run(
        f"set -e -o pipefail; "
        f"DMG_BIN={shlex.quote(OSX_DMG_BIN)}; "
        f"if [ -x \"$DMG_BIN\" ]; then "
        # Stage the .app + datapack under a clean temp dir so the
        # DMG's root has predictable contents.
        f"  STAGE=$(mktemp -d /tmp/cc-dmg-stage.XXXXXX); "
        f"  cp -a {shlex.quote(parent)}/{shlex.quote(app_base)} \"$STAGE/\"; "
        f"  [ -d {shlex.quote(parent)}/datapack ] && "
        f"      cp -a {shlex.quote(parent)}/datapack \"$STAGE/\"; "
        f"  OUT={OSX_ARTIFACT_DIR}/{shlex.quote(artifact_base + '.dmg')}; "
        # libdmg-hfsplus's `dmg create` wants a SOURCE.iso first (HFS+
        # ISO image), then converts to compressed .dmg. mkisofs' -hfs
        # (cdrtools, this host) produces the right HFS+ overlay —
        # genisoimage inherited these exact flags from it.
        f"  ISO=$(mktemp /tmp/cc-dmg.XXXXXX.iso); "
        f"  {OSX_ISO_TOOL} -V CatchChallenger -no-pad -r -hfs -hide-hfs '*.DS_Store' "
        f"      -o \"$ISO\" \"$STAGE\" 2>&1 | tail -3; "
        # libdmg-hfsplus 'dmg' usage: `dmg <input.iso> <output.dmg>`
        # — positional only, no subcommand.
        f"  \"$DMG_BIN\" \"$ISO\" \"$OUT\" 2>&1 | tail -3; "
        f"  rm -rf \"$STAGE\" \"$ISO\"; "
        f"  echo PACKAGE_OK=$OUT; "
        f"else "
        f"  cd {shlex.quote(parent)} && "
        f"  zip -qry {OSX_ARTIFACT_DIR}/{shlex.quote(artifact_base + '.zip')} "
        f"      {shlex.quote(app_base)} datapack 2>&1 && "
        f"  echo PACKAGE_OK={OSX_ARTIFACT_DIR}/{artifact_base}.zip; "
        f"fi",
        timeout=DEPLOY_TIMEOUT)
    artifact = ""
    li = 0
    lines = out.splitlines()
    while li < len(lines):
        if lines[li].startswith("PACKAGE_OK="):
            artifact = lines[li].split("=", 1)[1].strip()
        li += 1
    if rc != 0 or not artifact:
        log_fail(pkg_name, f"rc={rc}")
        if out.strip():
            print(out[-2000:])
        return app_path
    # Silent-failure floor: a failed/empty ISO still converts into a tiny
    # "valid" dmg (2026-09-01: broken host mkisofs → 4 KiB dmg PASSed all
    # the way to promote). Any real artifact carries the ~120 MB .app, so
    # anything under 10 MiB is a packaging failure, not an artifact.
    try:
        art_size = os.path.getsize(artifact)
    except OSError:
        art_size = 0
    if art_size < 10 * 1024 * 1024:
        log_fail(pkg_name, f"artifact suspiciously small ({art_size} bytes) "
                           f"— packaging silently failed")
        if out.strip():
            print(out[-2000:])
        return app_path
    log_pass(pkg_name, f"-> {artifact}")
    # Promote the artifact: copy from the prefix's artifacts/ dir to
    # the local tmpfs root so publish_binaries / deploy.sh sees it at
    # the canonical path. Mirrors what testingcompilation{windows,
    # android}.py do via cleanup_helpers.promote_artifact().
    promote_name = f"promote mac artifact {label}"
    ext = ".dmg" if artifact.endswith(".dmg") else ".zip"
    local_dst = f"/mnt/data/perso/tmpfs/catchchallenger-{label}{ext}"
    copy_err = ""
    try:
        shutil.copy2(artifact, local_dst)
    except OSError as exc:
        copy_err = str(exc)
    if copy_err or not os.path.isfile(local_dst):
        log_fail(promote_name, f"copy failed: {copy_err or 'missing after copy'}")
    else:
        log_pass(promote_name, f"-> {local_dst} "
                               f"({os.path.getsize(local_dst)} bytes)")
        # Publish the .dmg to the world-readable drop the website's upload
        # pipeline picks up (mirrors testingcompilation{windows,android}.py).
        # Only for the real .dmg, not the .zip fallback. Best-effort: a
        # missing /mnt/data/world must not fail the build.
        if ext == ".dmg":
            world_dmg = "/mnt/data/world/catchchallenger-mac-os-x.dmg"
            try:
                os.makedirs(os.path.dirname(world_dmg), exist_ok=True)
                shutil.copy2(local_dst, world_dmg)
                log_info(f"published dmg -> {world_dmg}")
            except OSError as world_exc:
                log_info(f"WARNING: could not publish dmg to "
                         f"{world_dmg}: {world_exc}")
    return artifact


# ── main ────────────────────────────────────────────────────────────────────
def cleanup(*_args):
    sys.exit(1)


signal.signal(signal.SIGINT, cleanup)
signal.signal(signal.SIGTERM, cleanup)


def main():
    print(f"\n{C_CYAN}{'='*60}")
    print("  CatchChallenger — macOS osxcross compile + package")
    print(f"{'='*60}{C_RESET}\n")

    failed_cases = load_failed_cases()
    if failed_cases is not None and len(failed_cases) == 0:
        log_info("all previously passed, skipping (delete failed.json for full re-run)")
        return

    if not osx_toolchain_present():
        log_info(f"local osxcross toolchain missing/incomplete at "
                 f"{OSX_PREFIX} — skipping mac test")
        save_failed_cases()
        summary()
        return

    if should_run("rsync sources to osxcross", failed_cases):
        if not rsync_sources():
            save_failed_cases(); summary(); return

    dp_src = DATAPACKS[0] if DATAPACKS else None
    if dp_src is None:
        log_fail("rsync datapack to osxcross", "no datapack configured")
        save_failed_cases(); summary(); return
    if should_run("rsync datapack to osxcross", failed_cases):
        if not rsync_datapack(dp_src):
            save_failed_cases(); summary(); return

    targets = [
        (CLIENT_CPU_PRO, "qtcpu800x600"),
        (CLIENT_GL_PRO,  "qtopengl"),
    ]
    ti = 0
    while ti < len(targets):
        pro_rel, label = targets[ti]
        if should_run(f"compile {label} (mac, osxcross)", failed_cases):
            app_path = build_target(pro_rel, label)
            if app_path is not None:
                if should_run(f"stage datapack near {APP_NAME}", failed_cases):
                    stage_datapack(app_path)
                if should_run(f"macdeployqt {label}", failed_cases):
                    deploy_and_package(app_path, label)
        ti += 1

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
