"""Single loader for test-side machine-local paths.

The test harness runs on a personal workstation where the operator stores
big build artefacts on a tmpfs, MXE under /mnt/data, etc. Hard-coding any
of those paths in the repo would leak the operator's filesystem layout
into a public git history, so every machine-local path lives in
~/.config/catchchallenger-testing/config.json instead. This module is
the only place the JSON keys are translated into Python constants.

Required `paths.*` keys:
  tmpfs_root         scratch dir for build outputs, screenshots,
                     failed.json, ccache, datapack stage cache.
  mxe_prefix         dedicated MXE install (testingcompilationwindows).
  msi_dir            WiX 3.11 + signing cert (testingcompilationwindows).
  android_workspace  SDK / AVD / APK staging (testingcompilationandroid).
  remote_nodes_json  full path to the JSON describing remote compile/exec
                     nodes; lives outside the repo so personal SSH hosts
                     and rootfs paths don't leak into git history.

Optional:
  generated_datapack datapack whose map/main/generated/ follows the map
                     generator (update-generated.py, run by commit_guard.py).

Derived constants exported here:
  TMPFS_ROOT         <paths.tmpfs_root>
  TMPFS_BUILD_ROOT   <tmpfs_root>/cc-build
  LOCAL_CACHE_ROOT   <paths.datapack_cache_root> — a PERSISTENT on-disk
                     dir (NOT under tmpfs: the datapack is read-only for
                     the whole run, so RAM-backing it only wastes RAM).
                     Set it in config.json; falls back to
                     ~/.cache/catchchallenger/datapack-cache. stage_datapacks
                     aborts the run if this resolves onto tmpfs/ramfs.
  CCACHE_ROOT        <paths.ccache_root> — a PERSISTENT on-disk dir (NOT
                     under tmpfs: survives reboot, doesn't eat RAM). Set it
                     in config.json; falls back to ~/.cache/ccache.
  FAILED_JSON        <tmpfs_root>/failed.json
  TIME_JSON          <tmpfs_root>/time.json
  MONITOR_JSON       <tmpfs_root>/monitor.json
  PYCACHE_DIR        <tmpfs_root>/cc-build/__pycache__
  MAP2PNG_OUTPUT     <tmpfs_root>/catchchallenger-map2png.png
  MAP2PNG_DIFF       <tmpfs_root>/fail.png
  SCREENSHOT_OUTPUT  <tmpfs_root>/screenshot.png
  SCREENSHOT_DIFF    <tmpfs_root>/fail-map4client.png
  MXE_PREFIX         <paths.mxe_prefix>
  MSI_DIR            <paths.msi_dir>
  WINE_PREFIX        <paths.wine_prefix> — the dedicated WINEPREFIX the
                     windows harness runs every wine64 in (never the
                     operator's ~/.wine). PERSISTENT on-disk: a fresh
                     prefix makes the first run of each client rebuild its
                     datapack cache, which overruns the screenshot
                     timeouts. Set it in config.json; falls back to
                     ~/.cache/catchchallenger/wineprefix.
  ANDROID_WORKSPACE  <paths.android_workspace>

The config is read lazily on first attribute access so importing the
module on a node where the file is missing (e.g. an exec_node where we
only run a binary) doesn't crash. Anything that actually NEEDS a path
will trip a clear error then.
"""
import json, os

CONFIG_PATH = os.path.expanduser("~/.config/catchchallenger-testing/config.json")

# Dummy template written when the operator runs the test harness for
# the first time and the config file does not yet exist. Every value is
# a placeholder the operator MUST replace — paths point at /tmp scratch
# dirs and obviously-fake checkout locations so a typo'd run fails
# loudly instead of silently writing tons of files into a wrong tree.
_DUMMY_CONFIG = {
    "qmake": "qmake6",
    "httpDatapackMirror": "http://example.invalid/mirror/",
    "server_host": "localhost",
    "server_port": 61917,
    "paths": {
        "datapacks": [
            "/path/to/CatchChallenger-datapack",
            "/path/to/another-reference-datapack"
        ],
        "www_root": "/path/to/www-root",
        "savegame_cpu": "~/.local/share/CatchChallenger/client-qtcpu800x600/savegames",
        "savegame_gl": "~/.local/share/CatchChallenger/client/solo",
        "client_datapack_cache": "~/.local/share/CatchChallenger/client-qtcpu800x600/datapack",
        "tmpfs_root": "/tmp/cc-test",
        "ccache_root": "/tmp/cc-test/ccache",
        "mxe_prefix": "/path/to/mxe",
        "msi_dir": "/path/to/msi-tooling",
        "android_workspace": "/path/to/android-workspace",
        "remote_nodes_json": "/path/to/remote_nodes.json",
        "git_repo": "/path/to/CatchChallenger/git",
        "bisect_work": "/tmp/cc-test/bisec"
    },
    "postgresql": {
        "database": "catchchallenger",
        "user": "postgres"
    }
}


def _ensure_config_file():
    """Create CONFIG_PATH with dummy values when missing so the harness
    has something to read. The dummy values WILL fail at first use —
    that is the point: a fresh checkout shouldn't silently inherit some
    other operator's real paths. The operator edits this file once."""
    if os.path.isfile(CONFIG_PATH):
        return
    os.makedirs(os.path.dirname(CONFIG_PATH), exist_ok=True)
    with open(CONFIG_PATH, "w") as f:
        json.dump(_DUMMY_CONFIG, f, indent=4)
        f.write("\n")
    print(f"test_config: wrote dummy {CONFIG_PATH} — edit it before running tests",
          file=__import__("sys").stderr)


_cfg_cache = None

def _load():
    global _cfg_cache
    if _cfg_cache is None:
        _ensure_config_file()
        with open(CONFIG_PATH, "r") as f:
            _cfg_cache = json.load(f)
    return _cfg_cache

def _path(key):
    cfg = _load()
    paths = cfg.get("paths", {})
    if key not in paths:
        raise KeyError(
            f"missing paths.{key} in {CONFIG_PATH} — see test_config.py docstring")
    return os.path.expanduser(paths[key])


def __getattr__(name):
    """Lazy module-level attribute lookup (PEP 562). Avoids reading the
    JSON at import time, which keeps `import test_config` cheap even
    when the file is missing."""
    if name == "TMPFS_ROOT":
        return _path("tmpfs_root")
    if name == "TMPFS_BUILD_ROOT":
        return os.path.join(_path("tmpfs_root"), "cc-build")
    if name == "LOCAL_CACHE_ROOT":
        # The staged datapack cache lives on PERSISTENT disk, NOT tmpfs:
        # the datapack is READ-ONLY for the whole run and never rewritten
        # between tests, so keeping it RAM-backed only wastes RAM (and is
        # lost on reboot for no gain). Mirrors CCACHE_ROOT. The machine-
        # local disk path is in config.json (paths.datapack_cache_root) so
        # it never leaks into git; fall back to a ~/.cache location.
        # stage_datapacks.py asserts this resolves OFF tmpfs and aborts the
        # run otherwise.
        try:
            return _path("datapack_cache_root")
        except KeyError:
            return os.path.expanduser("~/.cache/catchchallenger/datapack-cache")
    if name == "CCACHE_ROOT":
        # ccache lives on PERSISTENT disk, NOT tmpfs: a multi-gigabyte
        # cache on a RAM-backed mount wastes RAM and is lost on reboot,
        # whereas the cache is cheap to keep and expensive to rebuild. The
        # real (machine-local) path lives in config.json so it never leaks
        # into git; fall back to ccache's conventional ~/.cache location.
        try:
            return _path("ccache_root")
        except KeyError:
            return os.path.expanduser("~/.cache/ccache")
    if name == "FAILED_JSON":
        return os.path.join(_path("tmpfs_root"), "failed.json")
    if name == "TIME_JSON":
        return os.path.join(_path("tmpfs_root"), "time.json")
    if name == "MONITOR_JSON":
        return os.path.join(_path("tmpfs_root"), "monitor.json")
    if name == "PYCACHE_DIR":
        return os.path.join(_path("tmpfs_root"), "cc-build", "__pycache__")
    if name == "MAP2PNG_OUTPUT":
        return os.path.join(_path("tmpfs_root"), "catchchallenger-map2png.png")
    if name == "MAP2PNG_DIFF":
        return os.path.join(_path("tmpfs_root"), "fail.png")
    if name == "SCREENSHOT_OUTPUT":
        return os.path.join(_path("tmpfs_root"), "screenshot.png")
    if name == "SCREENSHOT_DIFF":
        return os.path.join(_path("tmpfs_root"), "fail-map4client.png")
    if name == "MXE_PREFIX":
        return _path("mxe_prefix")
    if name == "MSI_DIR":
        return _path("msi_dir")
    if name == "WINE_PREFIX":
        # See LOCAL_CACHE_ROOT for the same PERSISTENT-not-tmpfs argument.
        try:
            return _path("wine_prefix")
        except KeyError:
            return os.path.expanduser("~/.cache/catchchallenger/wineprefix")
    if name == "ANDROID_WORKSPACE":
        return _path("android_workspace")
    if name == "REMOTE_NODES_JSON":
        return _path("remote_nodes_json")
    if name == "GIT_REPO":
        # Source git repo for testingbisect.py. Optional — defaults to
        # /home/user/Desktop/CatchChallenger/git when not configured (the
        # operator's current setup) so existing configs keep working.
        try:
            return _path("git_repo")
        except KeyError:
            return os.path.expanduser("/home/user/Desktop/CatchChallenger/git")
    if name == "BISECT_WORK":
        # Per-bisect-run work tree. Lives on tmpfs by default to avoid
        # hammering the SSD with 20 worktree checkouts × full builds.
        try:
            return _path("bisect_work")
        except KeyError:
            return os.path.join(_path("tmpfs_root"), "bisec")
    raise AttributeError(f"module 'test_config' has no attribute {name!r}")


# ── datapack checksum cache (used by datapack_stage.py) ────────────────────
# Stored in config.json under `paths.datapack_checksums` as a {src_path:
# checksum} dict. On `stage_all()` we compare the freshly-computed source
# checksum against the stored one; on a match every rsync (local + each
# remote LXC) is SKIPPED, which on a no-change all.sh start saves the
# multi-hundred-MB host→LXC SSH transfer entirely. Persisted in config so
# the cache survives across sessions.

_CHECKSUM_LOCK = __import__("threading").Lock()


def get_datapack_checksum(src_path):
    """Return the cached checksum for `src_path`, or "" if none recorded."""
    cfg = _load()
    table = cfg.get("paths", {}).get("datapack_checksums") or {}
    return table.get(src_path, "")


def set_datapack_checksum(src_path, checksum):
    """Persist `checksum` for `src_path` to config.json. Read-modify-write
    serialised across stage_all worker threads via _CHECKSUM_LOCK."""
    global _cfg_cache
    with _CHECKSUM_LOCK:
        # Re-read from disk so two parallel writers don't lose each
        # other's update — the threaded stage_all calls us once per
        # successfully-staged source.
        with open(CONFIG_PATH, "r") as f:
            cfg = json.load(f)
        paths = cfg.setdefault("paths", {})
        table = paths.setdefault("datapack_checksums", {})
        table[src_path] = checksum
        with open(CONFIG_PATH, "w") as f:
            json.dump(cfg, f, indent=4)
            f.write("\n")
        # Refresh the in-process cache so a subsequent get_ in the same
        # process sees the new value.
        _cfg_cache = cfg
