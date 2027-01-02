#!/usr/bin/env python3
"""benchmarkserversave.py -- benchmark `catchchallenger-server-cli save`.

Workload: invoke the server with the `save` argument so it parses the
datapack, writes datapack-cache.bin.tmp, then exits. This is the path
that determines cold-start latency on every production server boot
that needs to (re)build its HPS cache. Lower-is-better on every
metric: wall time, max RSS, output cache file size.

Determinism:
  * Single, pinned datapack (DATAPACK_PATH below). The datapack is
    read-only at scope of this benchmark; if it changes underfoot the
    metrics drift and the operator should re-baseline.
  * RUN_REPEATS sequential invocations; first one is dropped (warmup
    against a cold pagecache).
  * Output written to a tmpfs run dir so disk IO doesn't dominate.

One-command target. Per benchmark/CLAUDE.md, run with no args, 1h
timeout. Builds catchchallenger-server-cli at -O2 with
CATCHCHALLENGER_DB_INTERNAL_VARS (RAM DB, implies DB_FILE) +
CATCHCHALLENGER_CACHE_HPS, runs every available profiler against
each measured invocation, prints a one-line progress update per cell,
writes candidate-<sha>.json under
benchmark/results/benchmarkserversave/<arch>/. If a champion.json
exists, applies the KEEP/DISCARD/ESCALATE matrix.
"""
import os
import re
import shlex
import sys
import shutil
import subprocess
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "test"))

import benchmark_helpers as bh
import benchmark_microbench as bmicro
import history_recorder as hr
import benchmark_remote as br

REPO_ROOT  = bh.REPO_ROOT
BENCH_DIR  = os.path.dirname(os.path.abspath(__file__))

# Concurrency marker: `server save` parses the datapack and writes the HPS
# cache, then exits -- it binds no port and uses no network, so it is safe
# to run in parallel with other benchmarks. (See benchmarkbotactions for
# the network-exclusive case.)
NETWORK_EXCLUSIVE = False

# Single pinned datapack path. CatchChallenger-datapack is the upstream
# vanilla data; an operator's own reference dataset would skew bytes-parsed
# across machines with / without that optional data. Keep one source of truth
# so champion.json values stay comparable.
DATAPACK_PATH = "/home/user/Desktop/CatchChallenger/CatchChallenger-datapack"

try:
    import test_config
    BUILD_ROOT = test_config.TMPFS_BUILD_ROOT
    TMPFS_ROOT = test_config.TMPFS_ROOT
except Exception:
    BUILD_ROOT = "/tmp/cc-build"
    TMPFS_ROOT = "/tmp"

SRC_SUBDIR  = os.path.join(REPO_ROOT, "server/cli")
BUILD_DIR   = os.path.join(BUILD_ROOT, "benchmark", "benchmarkserversave")
RUN_DIR     = os.path.join(TMPFS_ROOT, "cc-bench-serversave")
BIN_NAME    = "catchchallenger-server-cli"

RUN_REPEATS  = 5         # 1 warmup + 4 measured (warmup excluded from median)
# This benchmark's own port (the HPS cache carries it): `save` binds nothing,
# but a warm boot does, and 61920/61921 belong to botactions/clientlatency.
SERVERSAVE_PORT = 61923
RUN_TIMEOUT  = 600
BUILD_TIMEOUT = 1800


def _color(c, s): return f"{c}{s}{bh.C_RESET}"


def build():
    if not os.path.isdir(DATAPACK_PATH):
        print(_color(bh.C_RED, f"[build] datapack not found: {DATAPACK_PATH}"))
        return None
    os.makedirs(BUILD_DIR, exist_ok=True)
    print(_color(bh.C_CYAN, f"[build] {SRC_SUBDIR} -> {BUILD_DIR}"))
    bh.drop_stale_cmake_cache(BUILD_DIR, SRC_SUBDIR)
    cfg = ["cmake", "-S", SRC_SUBDIR, "-B", BUILD_DIR,
           "-DCMAKE_BUILD_TYPE=Release",
           # -O2 (not the Release default -O3): serversave measures the
           # one-shot datapack-cache build; -O2 is the optimisation level
           # production boots actually ship and -O3 only inflates the
           # binary here without a reproducible speed-up.
           "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG",
           # RAM DB only: DB_INTERNAL_VARS keeps the file-DB tree in
           # /dev/shm (tmpfs), never disk, and implies DB_FILE in CMake --
           # so we don't pass DB_FILE here. (DB_FILE only governs
           # player/character persistence; the datapack-cache path this
           # benchmark measures is independent of the DB backend.)
           "-DCATCHCHALLENGER_DB_INTERNAL_VARS=ON",
           "-DCATCHCHALLENGER_CACHE_HPS=ON",
           # every benchmark server: no DDoS filter, and the server times its
           # own phases (BENCH load_xml_us / cache_load_us / cache_serialize_us)
           "-DCATCHCHALLENGER_BENCHMARK=ON"]
    if shutil.which("ninja"):
        cfg += ["-G", "Ninja"]
    cfg += bh.cmake_accel_defs()
    rc, sout, serr, _ = bh.run_capture(cfg, timeout=300)
    if rc != 0:
        bh.print_local_build_error("build", "cmake configure", sout, serr)
        return None
    # Record which libs (system vs vendored) the local build linked, for
    # the "local" node's history record.
    bh.record_libs("local", sout)
    bld = [*bh.NICE_COMPILE, "cmake", "--build", BUILD_DIR, "--", "-j", str(os.cpu_count() or 1)]
    rc, sout, serr, _ = bh.run_capture(bld, timeout=BUILD_TIMEOUT)
    if rc != 0:
        bh.print_local_build_error("build", "cmake build", sout, serr)
        return None
    bin_path = os.path.join(BUILD_DIR, BIN_NAME)
    if not os.path.isfile(bin_path):
        print(_color(bh.C_RED, f"[build] missing: {bin_path}")); return None
    print(_color(bh.C_GREEN, f"[build] OK ({bh.binary_size(bin_path)} bytes)"))
    return bin_path


def setup_run_dir(bin_path):
    """Stage RUN_DIR so the binary's argv[0]-relative
    `<basedir>/datapack/informations.xml` resolves and `save` produces
    `datapack-cache.bin.tmp` here. Wipe between runs so every measured
    invocation starts from the same on-disk state."""
    if os.path.isdir(RUN_DIR):
        shutil.rmtree(RUN_DIR, ignore_errors=True)
    os.makedirs(RUN_DIR, exist_ok=True)
    # The server resolves files relative to the directory containing
    # argv[0]. Copy the binary into RUN_DIR so its base path is RUN_DIR.
    dst_bin = os.path.join(RUN_DIR, BIN_NAME)
    shutil.copy2(bin_path, dst_bin)
    os.chmod(dst_bin, 0o755)
    # HARD RULE (CLAUDE.md): never point a runtime binary's datapack dir
    # at the SOURCE datapack. The server only writes datapack-cache.bin
    # into RUN_DIR (never inside datapack/), but COPY rather than symlink
    # so no future writer / maincode-switch bug can ever reach the source
    # -- same lesson as testinggateway.stage_gateway_datapack. RUN_DIR is
    # tmpfs, wiped above; the copy is outside the measured window.
    shutil.copytree(DATAPACK_PATH, os.path.join(RUN_DIR, "datapack"),
                    symlinks=False)
    # Pick a maincode that actually exists in the datapack (server's
    # CommonSettingsServer regex requires ^[a-z0-9]+$ — brackets break
    # it). Prefer "test" when present (small map set, fastest parse).
    maincode = _detect_maincode(DATAPACK_PATH)
    xml = os.path.join(RUN_DIR, "server-properties.xml")
    with open(xml, "w") as f:
        f.write(
            '<?xml version="1.0"?>\n'
            '<configuration>\n'
            f'    <server-port value="{SERVERSAVE_PORT}"/>\n'
            '    <automatic_account_creation value="true"/>\n'
            '    <max-players value="200"/>\n'
            '    <httpDatapackMirror value=""/>\n'
            '    <master>\n'
            f'        <external-server-port value="{SERVERSAVE_PORT}"/>\n'
            '    </master>\n'
            '    <content>\n'
            f'        <mainDatapackCode value="{maincode}"/>\n'
            '        <subDatapackCode value=""/>\n'
            '    </content>\n'
            '</configuration>\n'
        )
    return dst_bin


def _detect_maincode(datapack_src):
    """Pick a maincode from `datapack/map/main/`. Prefer "test" (small
    map set) for benchmark speed; fall back to the first alphabetical
    maincode otherwise. Mirrors test/remote_build.py:_detect_maincode."""
    map_main = os.path.join(datapack_src, "map", "main")
    if not os.path.isdir(map_main):
        return "test"
    entries = sorted(os.listdir(map_main))
    for e in entries:
        if e == "test" and os.path.isdir(os.path.join(map_main, e)):
            return "test"
    for e in entries:
        if os.path.isdir(os.path.join(map_main, e)):
            return e
    return "test"


def cleanup_save_artifacts():
    """Remove the cache file before each measured invocation so every
    `save` does the FULL parse-then-write path -- never an incremental
    no-op short-circuit."""
    for name in ("datapack-cache.bin.tmp", "datapack-cache.bin"):
        p = os.path.join(RUN_DIR, name)
        try: os.remove(p)
        except FileNotFoundError: pass


PHASE_KEYS = ("load_xml_us", "cache_load_us", "cache_serialize_us", "cache_serialize_bytes")


def phase_metrics(texts):
    """CatchChallenger's own work, timed by the benchmark build itself (no
    process start, no disk): {name: (median, stddev)} over the BENCH lines of
    each run's output. load_xml_us exists only where the datapack is parsed."""
    out = {}
    for key in PHASE_KEYS:
        values = []
        for text in texts:
            found = re.findall(r"BENCH %s=(\d+)" % key, text or "")
            if found:
                values.append(int(found[-1]))
        med, std = bh.stats_of(values)
        if med is not None:
            out[key] = (med, std)
    return out


def cell_run(bin_path_in_runfir, profiler):
    """Run one (profiler) cell. Returns (flat_metric_dict, skip_reason).
    On success: (metrics, None). On skip: (None, 'SKIP:reason').
    On failure: (None, None)."""
    cmd = [bin_path_in_runfir, "save"]
    metrics = {}

    if profiler == "rusage":
        # warmup pass (cold pagecache). cwd=RUN_DIR (tmpfs) so the
        # server's own status/marker files + any core never land in
        # the checked-in benchmark/ tree.
        cleanup_save_artifacts()
        bh.measure_time_v(cmd, timeout=RUN_TIMEOUT, cwd=RUN_DIR)
        wall_samples, rss_samples, user_samples, sys_samples = [], [], [], []
        outputs = []
        cache_size = None
        for _ in range(RUN_REPEATS - 1):
            cleanup_save_artifacts()
            t = bh.measure_time_v(cmd, timeout=RUN_TIMEOUT, cwd=RUN_DIR)
            if t["rc"] != 0: return None, None
            if t["wall_s"]    is not None: wall_samples.append(t["wall_s"])
            if t["max_rss_kb"] is not None: rss_samples.append(t["max_rss_kb"])
            if t["user_s"]    is not None: user_samples.append(t["user_s"])
            if t["sys_s"]     is not None: sys_samples.append(t["sys_s"])
            outputs.append(t["stdout"])
            cache_dir = os.path.dirname(bin_path_in_runfir)
            for name in ("datapack-cache.bin.tmp", "datapack-cache.bin"):
                p = os.path.join(cache_dir, name)
                if os.path.isfile(p):
                    cache_size = os.path.getsize(p)
                    break
        for name, samples in (("wall_s", wall_samples), ("user_s", user_samples),
                              ("sys_s", sys_samples), ("max_rss_kb", rss_samples)):
            med, std = bh.stats_of(samples)
            if med is not None:
                metrics[name] = (med, std)
        if cache_size is not None:
            metrics["cache_bytes"] = (cache_size, 0.0)
        metrics.update(phase_metrics(outputs))
        # cpu_percent per CLAUDE.md "CPU% per sub-benchmark". This binary
        # is single-shot save (no workload axis), so we derive one
        # aggregate value from the (user+sys)/wall medians across the
        # measured passes. Server is single-threaded -> clamp at 100.
        pct_samples = []
        for u, sv, w in zip(user_samples, sys_samples, wall_samples):
            if w and w > 0:
                p = (u + sv) / w * 100.0
                pct_samples.append(min(100.0, p))
        if pct_samples:
            pmed, pstd = bh.stats_of(pct_samples)
            if pmed is not None:
                metrics["cpu_percent"] = (pmed, pstd)
        return metrics, None

    if profiler == "perf-stat":
        cleanup_save_artifacts()
        out = bh.measure_perf_stat(cmd, timeout=RUN_TIMEOUT, cwd=RUN_DIR)
        if not out:
            return None, "SKIP:" + bh.perf_no_hw_skip("local")
        for k, v in out.items():
            metrics[f"perf_{k}"] = (v, 0.0)
        return metrics, None

    if profiler == "callgrind":
        cleanup_save_artifacts()
        ic = bh.measure_callgrind(cmd, timeout=RUN_TIMEOUT * 30, outdir=RUN_DIR)
        if ic is None: return None, None
        metrics["callgrind_ir"] = (ic, 0.0)
        return metrics, None

    if profiler == "binary-size":
        sz = bh.binary_size(bin_path_in_runfir)
        if sz is None: return None, None
        metrics["binary_size_bytes"] = (sz, 0.0)
        return metrics, None
    return None, None


def _flat_to_metric_block(flat):
    """Convert {name -> (median, stddev)} to history-recorder schema."""
    out = {}
    for name, (med, std) in flat.items():
        unit = "s" if name.endswith("_s") else \
               "us" if name.endswith("_us") else \
               "kb" if name.endswith("_kb") else \
               "bytes" if name.endswith("_bytes") or name == "cache_bytes" else \
               "%" if name == "cpu_percent" else \
               "count"
        out[name] = {"value": med, "median": med, "stddev": std,
                     "unit": unit, "better": "lower", "samples": None}
    return out


def to_record_metrics(flat):
    out = {}
    for name, (med, std) in flat.items():
        unit = "s" if name.endswith("_s") else \
               "us" if name.endswith("_us") else \
               "kb" if name.endswith("_kb") else \
               "bytes" if name.endswith("_bytes") or name == "cache_bytes" else \
               "%" if name == "cpu_percent" else \
               "count"
        out[name] = {"median": med, "stddev": std, "unit": unit, "better": "lower"}
    return out


def _run_remote_cells_serversave(node, avail_profilers, skips, all_profilers,
                                 progress, per_tool, compile_flags):
    """Remote dispatch for one exec node: build on compile node, rsync datapack,
    write server-properties.xml, run `./catchchallenger-server-cli save` under
    each available profiler. Updates per_tool[label] in place."""
    label        = node["label"]
    compile_node = node.get("compile_node")
    if compile_node is None:
        for prof in all_profilers:
            progress.emit(prof, "no", label, status="SKIP", extra="no-compile-node")
            per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
        return

    exec_node = {"label": label,
                 "user":  node.get("ssh_user"),
                 "host":  node.get("ssh_host"),
                 "port":  node.get("ssh_port", 22),
                 "work_dir": node.get("work_dir") or "/tmp/cc-bench-serversave",
                 "cflags":   node.get("cflags"),
                 "cxxflags": node.get("cxxflags"),
                 "ldflags":  node.get("ldflags"),
                 # asmflags carries -m32 for the dual-bitness i686 sibling so
                 # the vendored libzstd x86_64 asm is assembled 32-bit too;
                 # arch/bitness let the runtime gate SKIP a box with no 32-bit
                 # loader instead of FAILing it.
                 "asmflags": node.get("asmflags"),
                 "arch":     node.get("arch"),
                 "bitness":  node.get("bitness"),
                 "lxc_nfs": node.get("lxc_nfs")}

    runnable = [p for p in all_profilers if p in avail_profilers]
    for prof in all_profilers:
        if prof not in runnable:
            reason = skips.get(prof, "tool-missing")
            progress.emit(prof, "no", label, status="SKIP", extra=reason)
            per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
    if not runnable:
        return

    # NFS-LXC bring-up (no-op for ordinary nodes) BEFORE any exec-node I/O:
    # the datapack rsync + xml write below must target the guest container,
    # not the device pre-chroot host. teardown in finally.
    orig_exec_node = exec_node
    rt_node, prep_msg = br.nfs_lxc_prepare(orig_exec_node, verbose=True)
    if rt_node is None:
        for prof in runnable:
            progress.emit(prof, "no", label, status="FAIL", extra=prep_msg)
            per_tool[label][prof] = {"status": "FAIL", "metrics": {}}
        br.nfs_lxc_teardown(orig_exec_node, verbose=True)
        return
    exec_node = rt_node
    try:
        _serversave_remote_body(node, exec_node, compile_node, label,
                                runnable, progress, per_tool)
    finally:
        br.nfs_lxc_teardown(orig_exec_node, verbose=True)


def _serversave_remote_body(node, exec_node, compile_node, label,
                            runnable, progress, per_tool):
    # Rsync the datapack to exec node before building — it's needed at runtime.
    if os.path.isdir(DATAPACK_PATH):
        rc_dp, msg_dp = br.rsync_datapack_to_exec(exec_node, DATAPACK_PATH,
                                                   remote_subdir="datapack",
                                                   timeout=600, server_mode=True)
        if rc_dp != 0:
            # SKIP, not FAIL: a datapack rsync that could not land is infra
            # (no room on the node, unreachable, read-only mount), so the node
            # is UNMEASURED -- which the decision matrix must read as unknown,
            # never as a regression. FAIL is reserved for a benchmark that ran
            # and produced bad data (benchmark/CLAUDE.md).
            reason = f"datapack-rsync-failed: {msg_dp[:80]}"
            bh.print_node_error("benchmarkserversave", label, "SKIP", reason)
            for prof in runnable:
                progress.emit(prof, "no", label, status="SKIP", extra=reason)
                per_tool[label][prof] = {"status": "SKIP", "metrics": {},
                                         "skip_reason": reason}
            return

    # Detect maincode from the local datapack (same logic as setup_run_dir).
    maincode = _detect_maincode(DATAPACK_PATH)
    ewd = exec_node["work_dir"]
    br.write_server_properties_on_exec(exec_node, maincode, port=SERVERSAVE_PORT,
                                       run_subdir=ewd)

    cmake_defs = {"CMAKE_BUILD_TYPE": "Release",
                  "CMAKE_CXX_FLAGS_RELEASE": "-O2 -DNDEBUG",  # -O2, not Release -O3
                  "CATCHCHALLENGER_DB_INTERNAL_VARS": "ON",  # RAM DB (tmpfs); implies DB_FILE
                  "CATCHCHALLENGER_CACHE_HPS": "ON", "CATCHCHALLENGER_BENCHMARK": "ON"}
    # runtime_cmd: wipe the cache file before each `save` so every invocation
    # does the full parse. The binary and datapack are both in work_dir.
    runtime_cmd = (f"rm -f {shlex.quote(ewd)}/datapack-cache.bin.tmp "
                   f"{shlex.quote(ewd)}/datapack-cache.bin && "
                   f"./{BIN_NAME} save")

    out, msg = br.run_benchmark_on_exec(
        compile_node=compile_node,
        exec_node=exec_node,
        cmake_src_subdir="server/cli",
        build_subdir=f"benchmarkserversave-{label}",
        bin_name=BIN_NAME,
        runtime_cmd=runtime_cmd,
        profilers=runnable,
        cmake_defs=cmake_defs,
        run_timeout=RUN_TIMEOUT,
        verbose=True,
    )

    for prof in runnable:
        res = out.get(prof)
        # A profiler that can't run on this arch (e.g. valgrind lacks the
        # 32-bit-ARM callgrind tool) reports skip_reason -> SKIP, not FAIL:
        # unknown metric, not bad data (benchmark/CLAUDE.md decision matrix).
        if isinstance(res, dict) and res.get("skip_reason"):
            reason = res["skip_reason"]
            progress.emit(prof, "no", label, status="SKIP", extra=reason[:80])
            per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
            continue
        if isinstance(res, dict) and res.get("rc") not in (None, 0):
            err_msg = res.get("error", f"exit code {res.get('rc')}")
            progress.emit(prof, "no", label, status="FAIL", extra=err_msg)
            per_tool[label][prof] = {"status": "FAIL", "metrics": {}, "error": err_msg}
            continue
        if res is None:
            if prof == "perf-stat" and msg == "ok":
                reason = bh.perf_no_hw_skip(label)
                progress.emit(prof, "no", label, status="SKIP", extra=reason)
                per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
            elif isinstance(msg, str) and msg.startswith("SKIP:"):
                # Infra failure (compile/push/bring-up) tagged by
                # benchmark_remote: unknown metric, not a regression.  Show the
                # full cause + re-run command under a banner.
                detail = msg[5:]
                bh.print_node_error("benchmarkserversave", label, "SKIP", detail)
                progress.emit(prof, "no", label, status="SKIP",
                              extra=detail[:80])
                per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
            else:
                detail = msg if msg != "ok" else "no-data"
                bh.print_node_error("benchmarkserversave", label, "FAIL", detail)
                progress.emit(prof, "no", label, status="FAIL",
                              extra=detail[:80])
                per_tool[label][prof] = {"status": "FAIL", "metrics": {}}
            continue
        if prof == "rusage":
            cell = {}
            if res.get("wall_s") is not None:
                cell["wall_s"] = res["wall_s"]
            if res.get("max_rss_kb") is not None:
                cell["max_rss_kb"] = res["max_rss_kb"]
            flat = {k: (v, 0.0) for k, v in cell.items()}
            flat.update(phase_metrics([res.get("stdout")]))
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _flat_to_metric_block(flat)}
        elif prof in ("perf-stat", "callgrind", "binary-size"):
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _flat_to_metric_block(
                                         {str(k): (v, 0.0)
                                          for k, v in (res if isinstance(res, dict) else {}).items()
                                          if isinstance(v, (int, float))})}
        else:
            per_tool[label][prof] = {"status": "PASS", "metrics": {}}
        progress.emit(prof, "no", label, status="PASS")


# Toshiba T2100 (i486 laptop over SLIP, comparison-only, see benchmark_t2100.py):
# no perf, no valgrind.
T2100_PROFILERS = ["rusage", "binary-size"]
T2100_SERVER_DEFS = {"CMAKE_CXX_FLAGS_RELEASE": "-O2 -DNDEBUG",
                     "CATCHCHALLENGER_DB_INTERNAL_VARS": "ON",
                     "CATCHCHALLENGER_CACHE_HPS": "ON", "CATCHCHALLENGER_BENCHMARK": "ON"}


def _t2100_save_rusage(t2100):
    """RUN_REPEATS `save` runs on the laptop, the first dropped as warmup, the
    way the local row measures. Returns (flat metrics, None) or (None, error)."""
    ex = t2100.exec_node()
    wd = shlex.quote(ex["work_dir"])
    cmd = f"cd {wd} && rm -f datapack-cache.bin.tmp datapack-cache.bin && ./{BIN_NAME} save"
    samples = {"wall_s": [], "user_s": [], "sys_s": [], "max_rss_kb": []}
    outputs = []
    for i in range(RUN_REPEATS):
        t = br.remote_time_v(ex, cmd, timeout=RUN_TIMEOUT)
        if t["rc"] != 0:
            return None, f"save failed: {t['error']}"
        if i > 0:
            outputs.append(t.get("stdout"))
            for name, values in samples.items():
                if t[name] is not None:
                    values.append(t[name])
    metrics = {}
    for name, values in samples.items():
        med, std = bh.stats_of(values)
        if med is not None:
            metrics[name] = (med, std)
    pct = [min(100.0, (u + s) / w * 100.0)
           for u, s, w in zip(samples["user_s"], samples["sys_s"], samples["wall_s"]) if w]
    med, std = bh.stats_of(pct)
    if med is not None:
        metrics["cpu_percent"] = (med, std)
    rc, sout, _ = t2100.ssh(f"cd {wd} && for f in datapack-cache.bin.tmp datapack-cache.bin; "
                            f"do [ -f $f ] && wc -c < $f && break; done")
    if rc == 0 and sout.strip().isdigit():
        metrics["cache_bytes"] = (int(sout.strip()), 0.0)
    metrics.update(phase_metrics(outputs))
    return metrics, None


def measure_t2100(progress, per_tool):
    """Cross-build the server here, push it with the datapack over the SLIP
    link, and time `save` on the laptop. Comparison-only: the caller keeps
    this label out of the decision record."""
    import benchmark_t2100 as t2100
    label = t2100.T2100_NODE["label"]
    cells, status = {}, "SKIP"
    srv, error = t2100.cross_build("server/cli", "build-serversave", BIN_NAME, T2100_SERVER_DEFS)
    if srv is None:
        error = "cross-build: " + error
    else:
        maincode = _detect_maincode(DATAPACK_PATH)
        props = os.path.join(t2100.T2100_PREFIX, "server-properties.xml")
        with open(props, "w") as f:
            f.write(br._server_properties_xml(maincode, SERVERSAVE_PORT))
        ok, error = t2100.push([srv, props])
        if ok:
            ok, error = t2100.push_datapack(DATAPACK_PATH, maincode)
        if ok:
            cells["binary-size"] = {"binary_size_bytes": (os.path.getsize(srv), 0.0)}
            rusage, error = _t2100_save_rusage(t2100)
            if rusage:
                cells["rusage"] = rusage
            status = "FAIL"
    if error:
        bh.print_node_error("benchmarkserversave", label, status, error)
    for prof in T2100_PROFILERS:
        if prof in cells:
            progress.emit(prof, "no", label, status="PASS")
            per_tool[label][prof] = {"status": "PASS", "metrics": _flat_to_metric_block(cells[prof])}
        else:
            progress.emit(prof, "no", label, status=status, extra=error[:80])
            per_tool[label][prof] = {"status": status, "metrics": {}}


# ESP32 boards (comparison-only, benchmark_esp32.BOARDS): no `save` and no
# filesystem, but the same benchmark build times the same work at every boot --
# loading the cache from flash (cache_load_us) and serialising it into memory
# (cache_serialize_us). One boot = one sample.
ESP32_BOOTS = RUN_REPEATS - 1


def measure_esp32(node, progress, per_tool):
    import benchmark_esp32 as esp
    label = node["label"]
    per_tool[label] = {}

    def finish(status, reason, metrics=None):
        if status != "PASS":
            bh.print_node_error("benchmarkserversave", label, status, reason)
        progress.emit("rusage", "no", label, status=status, extra=(reason or "")[:80])
        per_tool[label]["rusage"] = {"status": status,
                                     "metrics": _flat_to_metric_block(metrics or {})}

    if node["tty"] is None:
        return finish("SKIP", node["skip_reason"])
    tc_ok, tc_detail = esp.toolchain_status()
    if not tc_ok:
        return finish("SKIP", "esp-idf absent: " + tc_detail)
    conf = esp.load_config()
    ok, detail = esp.stage1_emit(verbose=False, benchmark=True)
    if ok:
        ok, detail = esp.build_firmware(conf, verbose=False, target=node["target"], benchmark=True)
    if ok:
        ok, detail = esp.flash(node["tty"], verbose=False, target=node["target"], benchmark=True)
    if not ok:
        return finish("SKIP", detail)
    marker = "BENCH cache_serialize_bytes"
    boots = []
    native = esp.BOARDS[node["target"]]["native_usb"]
    while len(boots) < ESP32_BOOTS:
        if boots and native:
            esp._run_idf(["esptool.py", "--port", node["tty"], "--after", "hard_reset", "run"],
                         timeout=60)
        if native:
            text = esp.read_native(esp.bypath_of(node["tty"]), 60, until=marker)
        else:
            text = esp.read_with_reset(node["tty"], secs=60, until=marker)
        if marker not in text:
            return finish("FAIL", f"boot {len(boots)} printed no {marker}; console tail:\n"
                                  + text[-1500:])
        boots.append(text)
    finish("PASS", None, phase_metrics(boots))


def main():
    args = bh.parse_bench_args()
    bh.set_node_filter(args.node)
    if bh.acquire_singleton_lock("benchmarkserversave") is None:
        return 3
    bmicro.ensure_missing()   # before any build or measurement, once this run owns its lock
    br.set_benchmark_label("benchmarkserversave")
    if NETWORK_EXCLUSIVE:
        if bh.acquire_network_lock("benchmarkserversave") is None:
            return 3
    comment = args.comment
    maxtime = args.maxtime
    bin_path = build()
    if bin_path is None: return 2
    run_bin = setup_run_dir(bin_path)

    if args.profile:
        cleanup_save_artifacts()
        tools = bh.profile_tools(args.profile)
        local_timeouts = {t: RUN_TIMEOUT * {"callgrind": 30, "massif": 20,
                                            "perf": 2}.get(t, 1) for t in tools}
        maincode = _detect_maincode(DATAPACK_PATH)

        def _stage_serversave(runtime_node):
            if os.path.isdir(DATAPACK_PATH):
                rc_dp, msg_dp = br.rsync_datapack_to_exec(
                    runtime_node, DATAPACK_PATH, remote_subdir="datapack",
                    timeout=600, server_mode=True)
                if rc_dp != 0:
                    return False, f"datapack-rsync: {msg_dp[:80]}"
            br.write_server_properties_on_exec(runtime_node, maincode,
                                               port=SERVERSAVE_PORT,
                                               run_subdir=runtime_node["work_dir"])
            return True, "ok"

        remote_spec = {
            "cmake_src_subdir": "server/cli",
            "build_subdir_base": "benchmarkserversave",
            "bin_name": BIN_NAME,
            "cmake_defs": {"CMAKE_BUILD_TYPE": "Release",
                           "CMAKE_CXX_FLAGS_RELEASE": "-O2 -DNDEBUG",
                           "CATCHCHALLENGER_DB_INTERNAL_VARS": "ON",  # RAM DB; implies DB_FILE
                           "CATCHCHALLENGER_CACHE_HPS": "ON", "CATCHCHALLENGER_BENCHMARK": "ON"},
            "runtime_cmd": (f"rm -f datapack-cache.bin.tmp datapack-cache.bin "
                            f"&& ./{BIN_NAME} save"),
            "stage_fn": _stage_serversave,
        }
        br.profile_fleet("benchmarkserversave", tools, [run_bin, "save"],
                         RUN_DIR, local_timeouts, remote_spec=remote_spec)
        return 0

    arch = bh.host_arch()
    # --node may exclude the host baseline; only prepend "local" when allowed.
    local_node = [{"label": "local", "arch": arch}] if bh.node_allowed("local", arch) else []
    # Dual 32/64-bit: append an i686 (-m32) sibling after every x86_64 exec
    # node that opted into benchmark_dual_bitness. Same-CPU 32-vs-64 compare.
    nodes = local_node + bh.expand_bitness_variants(bh.benchmark_exec_nodes())
    all_profilers = ["rusage", "binary-size", "perf-stat", "callgrind"]
    import benchmark_t2100 as t2100
    t2100_nodes = [t2100.T2100_NODE] if bh.node_allowed(t2100.T2100_NODE["label"],
                                                        t2100.T2100_NODE["arch"]) else []

    # Pre-resolve per-node profiler availability against the persisted
    # benchmark_disabled_tools list + a live runtime probe. Missing tools
    # may prompt the operator once (and the answer is persisted).
    node_profilers = {}
    node_skips     = {}
    for node in nodes:
        avail, skips = bh.profilers_runnable_on(node, all_profilers)
        node_profilers[node["label"]] = avail
        node_skips[node["label"]]     = skips

    total = sum(len(node_profilers[node["label"]]) for node in nodes)
    total += len(t2100_nodes) * len(T2100_PROFILERS)
    import benchmark_esp32
    esp32_nodes = benchmark_esp32.benchmark_nodes()
    total += len(esp32_nodes)
    progress = bh.Progress(total, "benchmarkserversave")
    deadline = bh.FleetDeadline()

    batch_id    = hr.new_batch_id()
    started_utc = hr.iso_now()
    # Pre-workload throttle-counter baseline for the local host so the
    # post-run sensor read attributes throttling to THIS run (delta), not
    # since-boot history. Remote nodes use the single post-run read.
    sensor_pre  = hr.sensor_baseline(hr.local_runner)
    compile_flags = ["-O2", "-DCMAKE_BUILD_TYPE=Release",
                     "-DCATCHCHALLENGER_DB_INTERNAL_VARS=ON",
                     "-DCATCHCHALLENGER_CACHE_HPS=ON",
                     "-DCATCHCHALLENGER_BENCHMARK=ON"]

    flat_local = {}
    per_tool   = {}    # node_label -> { tool -> {status, metrics} }
    t_batch_start = time.monotonic()
    truncated = False     # --maxtime stopped the batch before every node ran
    prev_label = None
    for node in nodes:
        label = node["label"]
        # --maxtime: at the node-loop boundary, stop launching more nodes
        # once the overall cap is exceeded; finalise with what completed.
        if bh.maxtime_reached(t_batch_start, maxtime, prev_label):
            truncated = True
            break
        prev_label = label
        per_tool[label] = {}
        # Per-node budget: restart the clock so a slow earlier node never
        # starves this one (see FleetDeadline).
        deadline.start_node(label)
        if deadline.reached():
            per_tool[label] = deadline.skip_node(label, all_profilers,
                                                 progress)
            continue
        if label != "local":
            _run_remote_cells_serversave(
                node, node_profilers[label], node_skips[label],
                all_profilers, progress, per_tool, compile_flags)
            continue
        for prof in all_profilers:
            if prof not in node_profilers[label]:
                reason = node_skips[label].get(prof, "tool-missing")
                progress.emit(prof, "no", label, status="SKIP", extra=reason)
                per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
                continue
            deadline.note(label, prof)
            cell, skip = cell_run(run_bin, prof)
            if cell is None:
                if skip and skip.startswith("SKIP:"):
                    reason = skip[5:]
                    progress.emit(prof, "no", label, status="SKIP", extra=reason)
                    per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
                else:
                    progress.emit(prof, "no", label, status="FAIL")
                    per_tool[label][prof] = {"status": "FAIL", "metrics": {}}
                continue
            flat_local.update(cell)
            progress.emit(prof, "no", label, status="PASS")
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _flat_to_metric_block(cell)}

    for node in t2100_nodes:
        per_tool[node["label"]] = {}
        measure_t2100(progress, per_tool)
    for node in esp32_nodes:
        measure_esp32(node, progress, per_tool)

    sha = bh.git_sha()

    ended_utc = hr.iso_now()
    rec = {
        "commit": sha,
        "comment": comment,
        "date":   ended_utc,
        "started_utc": started_utc,
        "ended_utc": ended_utc,
        "duration_seconds": hr.duration_seconds(started_utc, ended_utc),
        "batch_id": batch_id,
        "benchmark": "benchmarkserversave",
        "nodes": {},
    }
    for node in nodes:
        label = node["label"]
        if label == "local" and flat_local:
            rec["nodes"][label] = {
                "arch": node.get("arch", "?"),
                "libs": bh.LIBS_BY_NODE.get(label, {}),
                "metrics": to_record_metrics(flat_local),
            }
        elif label != "local" and label in per_tool:
            m = {}
            for tool, blk in per_tool[label].items():
                for k, v in blk.get("metrics", {}).items():
                    m[k] = {"median": v.get("median", v.get("value")),
                            "stddev": v.get("stddev", 0.0),
                            "unit":   v.get("unit"),
                            "better": v.get("better", "lower")}
            if m:
                rec["nodes"][label] = {"arch": node.get("arch", "?"),
                                        "libs": bh.LIBS_BY_NODE.get(label, {}),
                                        "metrics": m}
    # No candidate-<stamp>.json: nothing reads it (bh.candidate_path had
    # no reader), and every number in it is already in the per-platform
    # history records below + champion.json on promotion.

    # Per-platform history -- one JSON per (benchmark, run, platform).
    for node in nodes + t2100_nodes:
        if node["label"] not in per_tool:
            continue
        if node["label"] == "local":
            runner = hr.local_runner
        elif node.get("t2100"):
            runner = t2100.runner
        else:
            runner = hr.make_ssh_runner(node.get("ssh_host"),
                                        node.get("ssh_user"),
                                        node.get("ssh_port", 22))
        if node["label"] == "local":
            cc_path, dp_path = RUN_DIR, DATAPACK_PATH
        else:
            wd = node.get("work_dir") or "/tmp/cc-bench-serversave"
            cc_path, dp_path = wd, os.path.join(wd, "datapack")
        pr = hr.PlatformRecord("benchmarkserversave", batch_id,
                               node["label"], runner=runner,
                               arch_hint=node.get("arch")).collect(
                                   cc_binary_path=cc_path,
                                   datapack_path=dp_path,
                                   sensor_baseline=(sensor_pre
                                       if node["label"] == "local" else None))
        if node.get("t2100"):
            pr.platform.update(t2100.platform_fields())
        for tool, blk in per_tool[node["label"]].items():
            pr.add_result(tool, blk["metrics"], status=blk["status"])
            # Single-workload benchmark -> emit one "default" slice
            # carrying cpu_percent so the per-CLAUDE.md mandatory
            # field is present in the JSON.
            if tool == "rusage" and blk["status"] == "PASS":
                slice_keys = ("cpu_percent", "wall_s", "user_s", "sys_s",
                              "max_rss_kb", "cache_bytes") + PHASE_KEYS
                slice_metrics = {k: blk["metrics"][k]
                                 for k in slice_keys if k in blk["metrics"]}
                if slice_metrics:
                    pr.add_subbenchmark(tool, "default", slice_metrics)
        out_p = pr.write(commit=sha, started_utc=started_utc,
                         ended_utc=ended_utc,
                         compile_flags=(compile_flags + t2100.TARGET_FLAGS if node.get("t2100")
                             else compile_flags
                             + list(br.exec_node_flag_defs(node).values())),
                         simd_tier="generic",
                         bitness=node.get("bitness"),
                         harness_version=hr.harness_version(),
                         comment=comment)
        if out_p is not None:
            bh.chatter(_color(bh.C_CYAN, f"[history] {out_p}"))

    # ESP32 boards: no shell, so collect() cannot run -- the board's fixed
    # spec. (pr.write records nothing when all is SKIP.)
    for node in esp32_nodes:
        import benchmark_esp32 as esp
        pr = hr.PlatformRecord("benchmarkserversave", batch_id, node["label"],
                               runner=None, arch_hint=node.get("arch"))
        pr.platform.update(esp.esp32_platform_fields(node["target"]))
        for tool, blk in per_tool.get(node["label"], {}).items():
            pr.add_result(tool, blk["metrics"], status=blk["status"])
            if blk["status"] == "PASS":
                pr.add_subbenchmark(tool, "default", blk["metrics"])
        out_p = pr.write(commit=sha, started_utc=started_utc, ended_utc=ended_utc,
                         compile_flags=["-Os", "-DCATCHCHALLENGER_BENCHMARK", "-DCC_TARGET_ESP32"],
                         simd_tier="generic", harness_version=hr.harness_version(),
                         comment=comment)
        if out_p is not None:
            bh.chatter(_color(bh.C_CYAN, f"[history] {out_p}"))

    # Cross-platform champion compare. SKIP on a --node run OR a --maxtime
    # truncated run: decision + champion promotion need the WHOLE fleet.
    if not bh.node_filter_active() and not truncated:
        champ = bh.load_champion("benchmarkserversave")
        decision, summary = bh.decide_multi_node(champ, rec)
        bh.print_decision("benchmarkserversave", decision, summary)

        if decision == "KEEP":
            ch_p = bh.champion_path("benchmarkserversave")
            bh.write_record(ch_p, rec)
            print(_color(bh.C_GREEN, f"[champion] promoted -> {ch_p}"))

        hr.attach_decision("benchmarkserversave", batch_id, decision)
    # Charts are a VIEW of the history JSONs, regenerated here so they never
    # lag the numbers (benchmark/CLAUDE.md). `python3 svg.py [benchmark]
    # [node]` still renders any single one on demand, and
    # `python3 chart_generator.py [benchmark]` rebuilds them out of band.
    # Distil the compact tracked form NOW rather than in a separate step, so
    # series.json (one appended number per metric per run) + platform.json
    # (machine description, rewritten only when it changes) are always in
    # sync with the run that just finished.
    import history_series
    history_series.main()
    bh.regenerate_charts("benchmarkserversave")

    return 0


if __name__ == "__main__":
    sys.exit(main())
