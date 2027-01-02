#!/usr/bin/env python3
"""benchmarkmapmanager.py -- benchmark MapVisibilityAlgorithm::min_balanced().

Workload: production-like move mix — each tick a deterministic 40% of
the players change direction (MOVE_PCT; LCG draw per player) and ~5% of
ticks insert+remove one player — at 7 player counts: 5, 10, 20, 50,
100, 200, 300. Determinism: seeded LCG, no rand/clock, x,y are
populated at startup and never touched again -- only direction changes
per tick.

One-command target -- per benchmark/CLAUDE.md, run with no args, 1h
timeout. Builds the C++ harness (benchmarkmapmanager/), runs every
profiler that's available (rusage via /usr/bin/time -v, perf stat,
callgrind, binary-size) on the host, prints a one-line progress update
per cell, and writes a candidate-<sha>.json under
benchmark/results/benchmarkmapmanager/<arch>/. If a champion.json
exists, applies the KEEP/DISCARD/ESCALATE matrix and prints the
verdict. Remote execution_nodes with `benchmark: true` and loadavg<1.0
are picked up dynamically; today every remote_nodes.json entry has
`benchmark: false`, so this collapses to the host-only baseline -- the
remote dispatch path is wired so adding a `benchmark: true` node
opts it in with no code change here.
"""
import os
import sys
import json
import re
import shutil
import subprocess
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "test"))

import benchmark_helpers as bh
import benchmark_microbench as bmicro
import benchmark_remote as br
import history_recorder as hr

REPO_ROOT  = bh.REPO_ROOT
BENCH_DIR  = os.path.dirname(os.path.abspath(__file__))
SRC_DIR    = os.path.join(BENCH_DIR, "benchmarkmapmanager")
# Was benchmark_min_network* until 2026-08-21: it measures min_balanced(), and
# that method was itself called min_network() until the view-range algorithm
# took the name (mapVisibility/minimize "network"). Renaming the binary orphans
# nothing -- the history is keyed by SCRIPT name (benchmark/history/<script>/)
# and by metric, never by the binary file name.
BIN_NAME   = "benchmark_min_balanced"

# Concurrency marker: pure in-process visibility loop, no port bind / no
# network (the binary name is historical). Safe to run in parallel.
NETWORK_EXCLUSIVE = False

# Build dir lives outside the source tree (root CLAUDE.md).
try:
    import test_config
    BUILD_ROOT = test_config.TMPFS_BUILD_ROOT
except Exception:
    BUILD_ROOT = os.path.join("/tmp", "cc-build")
BUILD_DIR  = os.path.join(BUILD_ROOT, "benchmark", "benchmarkmapmanager")

PLAYER_COUNTS = [5, 10, 20, 50, 100, 200, 300]
SEED          = 0x5EED
INSREM_PCT    = 5
# Deterministic % of players changing direction per tick (owner-set
# 2026-06-10: was effectively 100, which made every slot differ every
# tick and so made any skip-equal optimisation unmeasurable). Changing
# this value invalidates champion/history comparability — re-baseline
# the champion after any change.
MOVE_PCT      = 40
RUN_REPEATS   = 3        # warmup + 3 measured wall passes per cell

# Fixed-TIME model (benchmark/CLAUDE.md): the wall-time / throughput
# profilers (rusage, perf-stat) run each player-count for a fixed budget
# and report ticks completed (higher-is-better) -- NOT a fixed tick count
# timed to completion. Per-player-count budget in ms; total binary wall =
# MAP_BENCH_MS * len(PLAYER_COUNTS).
MAP_BENCH_MS  = 2000

# ---- Diagnostic axes (local host only, recorded as sub-benchmarks) --------
# These do NOT feed the candidate/champion metric set: the main sweep above
# keeps its exact historical workload so champion.json stays comparable.
# The axes answer questions the single mixed sweep cannot:
#   phase  -- insrem-pct 0 isolates the pure timer tick; 100 makes every
#             tick process a joining player (PATH1 full insert + everyone
#             else's PATH2 diff), so the new-player cost is measured
#             directly instead of being averaged in at 5% and lost in the
#             median. "mix" reproduces the main sweep's 5%.
#   move   -- the diff cost depends on how many slots actually differ;
#             sweeping it proves a change is not a win at one lucky point.
# Both axes are cheap because one binary invocation covers every player
# count: 3 phases * 4 move ratios = 12 invocations.
PHASE_RUNS      = [("steady", 0), ("mix", INSREM_PCT), ("join", 100)]
MOVE_PCT_SWEEP  = [0, 5, 40, 100]
MAP_AXES_MS     = 600

# ---- Lag axis -------------------------------------------------------------
# "Lag" = the server has NOT received a client's 0xE3 reply by the time the
# tick timer runs, i.e. the link's round trip exceeds the tick. That is the
# normal state on the 2G / ADSL / TOR home servers min_balanced targets, and it
# decides how much of a tick is SHARED work (cheap) versus per-client work (a
# private baseline plus its own coalesced diff). Sweeping it answers three
# questions one no-lag run cannot:
#   - how many bytes the hold-back actually saves (the whole point);
#   - where the CPU worst case is (short lag rounds make many clients catch up
#     on the SAME tick, which is per-client work and the old quadratic);
#   - how much memory the private baselines cost at high lag.
LAG_PCT_SWEEP    = [0, 5, 25, 50, 100]
LAG_ROUNDS_SWEEP = [1, 2, 5, 20]
LAG_PLAYERS      = [10, 50, 254]
# Callgrind's metric is a DETERMINISTIC instruction count, which a wall
# budget would make vary run-to-run, so callgrind alone stays fixed-
# iteration with a small tick count.
MAP_CALLGRIND_TICKS = 200
# callgrind counts only this function (+ callees) via
# --collect-atstart=no --toggle-collect, excluding process startup
# (dynamic linking ~70% of an otherwise-tiny single-core run). Glob
# matched against the binary's symbols at runtime — header-free, works on
# every cross node (benchmark/CLAUDE.md: target the long-lived server,
# not startup). min_balanced is the measured hot path and is never inlined.
MAP_CALLGRIND_TOGGLE = "*min_balanced*"

# Timeout DERIVED from the budget (timeout = budget + margin), not picked
# independently. The binary self-stops at the budget; the timeout is only
# the hard backstop for a hung run, so it must exceed total budget wall.
_BUDGET_WALL_S = (MAP_BENCH_MS / 1000.0) * len(PLAYER_COUNTS)
RUN_TIMEOUT    = int(_BUDGET_WALL_S * 3) + 120   # margin: warmup+startup+repeats
# Callgrind inflates wall ~30x; scale its timeout by the same factor so it
# measures the same WORK (its tick count is fixed, see MAP_CALLGRIND_TICKS).
RUN_TIMEOUT_CALLGRIND = RUN_TIMEOUT * 30

# ---- ESP32 on-device node (comparison-only) ------------------------------
# This benchmark is PURE CPU, so it runs ON the ESP32 (unlike the network
# latency benchmark, which only points a bot at the board). A self-contained
# ESP-IDF "benchmark firmware" (benchmark/benchmarkmapmanager/esp32/) compiles
# the SAME harness and prints the SAME `BENCH players=N ...` lines to UART; the
# harness flashes it, reads serial, and parses those lines with the existing
# parse_bench_lines(). The node is injected programmatically (remote_nodes.json
# is operator-owned and untouched). It self-skips cleanly when the ESP-IDF
# toolchain or the board is absent. COMPARISON-ONLY: a single on-device sample
# on a special target must NOT drive KEEP/DISCARD (benchmark/CLAUDE.md), so it is
# recorded in history + charts but excluded from the cross-fleet decision.
# Serial read budget: boot (5 s on a native-USB board waiting for the host) +
# 7 scenarios x 2 s fixed-time + slack. The read stops at BENCH_END, so a
# generous ceiling costs nothing.
ESP32_READ_SECS = 60
# Out-of-tree firmware build dir under the ESP32 prefix (separate from the
# server firmware's build-fw).
ESP32_FW_PROJECT_REL = os.path.join("benchmark", "benchmarkmapmanager", "esp32")
# Toshiba T2100 (i486, comparison-only, see benchmark_t2100.py): no perf, no valgrind.
T2100_PROFILERS = ["rusage", "binary-size"]


def _color(c, s): return f"{c}{s}{bh.C_RESET}"


def measure_esp32(node, progress, per_tool, per_subbench, all_metrics):
    """Build + flash + read + parse the on-device ESP32 benchmark firmware.
    Records one PASS/SKIP under per_tool[label]['rusage'] (reusing the rusage
    tool slot so it lands in the same metric block as the fleet's rusage path)
    and per-player-count subbenchmarks. Comparison-only: the caller excludes
    this label from the candidate decision record. Returns (status, reason).

    Self-skips (never FAIL) when: ESP-IDF absent, board not detected, firmware
    build fails, flash fails, or no BENCH line parsed -- an unmeasured special
    target is 'unknown', not a regression."""
    label = node["label"]
    try:
        import benchmark_esp32 as esp
    except Exception as ex:
        return "SKIP", f"benchmark_esp32 import failed: {ex}"
    # Device-side half (toolchain check -> board detect -> build -> flash ->
    # reset -> read serial) is identical for every on-device benchmark and
    # lives in benchmark_esp32.run_ondevice_benchmark(). Only the metric
    # mapping below is specific to this benchmark.
    if node["tty"] is None:
        return "SKIP", node["skip_reason"]
    status, reason, text = esp.run_ondevice_benchmark(
        os.path.join(REPO_ROOT, ESP32_FW_PROJECT_REL),
        os.path.join(esp.ESP32_PREFIX, "build-mapmanager"),
        read_secs=ESP32_READ_SECS, verbose=True,
        target=node["target"], serial=node["tty"])
    if status != "PASS":
        bh.print_node_error("benchmarkmapmanager", label, "SKIP", reason)
        return "SKIP", reason
    bench = parse_bench_lines(text)
    tried = re.findall(r"^BENCH_TRY players=(\d+)", text, re.M)
    if tried and "ticks_per_s" not in bench.get(int(tried[-1]), {}):
        # Built without exceptions: an allocation the heap check let through
        # aborts, and the panic handler halts the board right there.
        print(_color(bh.C_YELLOW,
              f"[esp32] the board stopped while running players={tried[-1]} "
              f"(out of memory past the heap check?): the counts after it are "
              f"missing from this run"))
    if not bench:
        bh.print_node_error("benchmarkmapmanager", label, "SKIP",
            "no BENCH line parsed from serial (board up but no output?). "
            "First 400 chars:\n" + text[:400])
        return "SKIP", "no-bench-output"
    # Build the same metric cell shape the fleet rusage path produces, so the
    # recorder + charts treat it identically.
    cell = {}
    for p, fields in bench.items():
        cell[(p, "ticks_per_s")]    = fields.get("ticks_per_s")
        cell[(p, "ticks")]          = fields.get("ticks")
        cell[(p, "median_tick_ns")] = fields.get("median_tick_ns")
        cell[(p, "p95_tick_ns")]    = fields.get("p95_tick_ns")
        cell[(p, "bytes_sent")]     = fields.get("bytes_sent")
        # measured on the board (FreeRTOS run-time stats + heap low-water mark)
        cell[(p, "cpu_percent")]    = fields.get("cpu_percent")
        cell[(p, "heap_used_kb")]   = fields.get("heap_used_kb")
    # drop None-only entries (skip_oom counts emit no tick metrics)
    cell = {k: v for k, v in cell.items() if v is not None}
    if not cell:
        return "SKIP", "all-counts-oom"
    per_tool[label]["rusage"] = {"status": "PASS",
                                 "metrics": _cell_to_metric_block(cell)}
    all_metrics[label] = aggregate_metrics(cell)
    # Per-player-count subbenchmarks; cpu_percent is the benchmark task's share
    # of the cell (FreeRTOS run-time stats), like getrusage/wall on Linux.
    cell_metrics = per_tool[label]["rusage"]["metrics"]
    slices = {}
    for p in PLAYER_COUNTS:
        prefix = f"p{p}_"
        sm = {}
        for key, blk in cell_metrics.items():
            if key.startswith(prefix):
                sm[key[len(prefix):]] = blk
        if sm:
            slices[f"{p}-players"] = sm
    if slices:
        per_subbench[label]["rusage"] = slices
    n_done = len([p for p in bench if "ticks_per_s" in bench[p]])
    n_oom  = len(bench) - n_done
    print(_color(bh.C_GREEN, f"[esp32] parsed {n_done} player-count(s) "
                             f"({n_oom} OOM-skipped on-device)"))
    return "PASS", None


def measure_t2100(node, progress, per_tool, all_metrics):
    """Cross-build here, push over the SLIP link, run on the laptop with the
    fleet's rusage + binary-size profilers and record them the fleet's way.
    Comparison-only: the caller keeps this label out of the decision record."""
    import benchmark_t2100 as t2100
    out = {}
    bin_path, err = t2100.cross_build("benchmark/benchmarkmapmanager",
                                      "build-mapmanager", BIN_NAME)
    if bin_path is None:
        msg = "SKIP:cross-build: " + err
    else:
        ok, detail = t2100.push([bin_path])
        if not ok:
            msg = "SKIP:push-failed: " + detail
        else:
            msg = "ok"
            ex = t2100.exec_node()
            out["rusage"] = br.remote_time_v(
                ex, f"cd {ex['work_dir']} && {_runtime_cmd_string('rusage')}",
                timeout=RUN_TIMEOUT)
            out["binary-size"] = os.path.getsize(bin_path)
    _record_remote_result(node["label"], T2100_PROFILERS, out, msg,
                          progress, per_tool, all_metrics)


def build():
    os.makedirs(BUILD_DIR, exist_ok=True)
    print(_color(bh.C_CYAN, f"[build] {SRC_DIR} -> {BUILD_DIR}"))
    bh.drop_stale_cmake_cache(BUILD_DIR, SRC_DIR)
    cfg = ["cmake", "-S", SRC_DIR, "-B", BUILD_DIR, "-DCMAKE_BUILD_TYPE=Release"]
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
    rc, sout, serr, _ = bh.run_capture(bld, timeout=900)
    if rc != 0:
        bh.print_local_build_error("build", "cmake build", sout, serr)
        return None
    bin_path = os.path.join(BUILD_DIR, BIN_NAME)
    if not os.path.isfile(bin_path):
        print(_color(bh.C_RED, f"[build] missing binary: {bin_path}")); return None
    print(_color(bh.C_GREEN, f"[build] OK ({bh.binary_size(bin_path)} bytes)"))
    return bin_path


def parse_bench_lines(stdout):
    """Parse the harness's `BENCH players=N ...` lines.

    Returns dict: { player_count_int : { metric_name : value } }."""
    out = {}
    for line in stdout.splitlines():
        if not line.startswith("BENCH "):
            continue
        f = {}
        for kv in line[len("BENCH "):].split():
            k, _, v = kv.partition("=")
            try: f[k] = int(v)
            except ValueError:
                try: f[k] = float(v)
                except ValueError: f[k] = v
        if "players" in f:
            out[int(f["players"])] = f
    return out


def _mode_args(profiler):
    """Per-profiler workload-size args. Throughput profilers use the
    fixed-TIME budget (--ms); callgrind uses a fixed deterministic tick
    count (--ticks)."""
    if profiler == "callgrind":
        return ["--ticks", str(MAP_CALLGRIND_TICKS)]
    return ["--ms", str(MAP_BENCH_MS)]


def run_one(bin_path, profiler="rusage", players_arg=None):
    cmd = [bin_path, *_mode_args(profiler),
           "--seed", str(SEED), "--insrem-pct", str(INSREM_PCT),
           "--move-pct", str(MOVE_PCT)]
    if players_arg is not None:
        for p in players_arg:
            cmd += ["--players", str(p)]
    return cmd


def cell_run(bin_path, profiler, label_node):
    """Run a single (profiler, players=*) cell on the local host.
    Returns (metrics_dict, error_msg) where metrics_dict is None on failure
    and error_msg contains the failure reason."""
    cmd = run_one(bin_path, profiler)
    run_cwd = os.path.dirname(bin_path)
    timeout = RUN_TIMEOUT_CALLGRIND if profiler == "callgrind" else RUN_TIMEOUT
    metrics = {}
    if profiler == "rusage":
        for _ in range(RUN_REPEATS):
            t = bh.measure_time_v(cmd, timeout=timeout, cwd=run_cwd)
            if t["rc"] != 0:
                return None, t.get("error") or f"time -v exited with code {t['rc']}"
        rc, sout, serr, dt = bh.run_capture(cmd, timeout=timeout,
                                            cwd=run_cwd,
                                            preexec_fn=bh._drop_core_rlimit)
        if rc != 0:
            return None, f"benchmark binary exited with code {rc}"
        bench = parse_bench_lines(sout)
        t = bh.measure_time_v(cmd, timeout=timeout, cwd=run_cwd)
        for p, fields in bench.items():
            # Fixed-time headline: throughput (ticks/s, higher-is-better)
            # + the work done (ticks completed). Latency stays per-tick.
            metrics[(p, "ticks_per_s")]    = fields.get("ticks_per_s")
            metrics[(p, "ticks")]          = fields.get("ticks")
            metrics[(p, "median_tick_ns")] = fields.get("median_tick_ns")
            metrics[(p, "p95_tick_ns")]    = fields.get("p95_tick_ns")
            metrics[(p, "bytes_sent")]     = fields.get("bytes_sent")
        if t["max_rss_kb"] is not None:
            metrics[(0, "max_rss_kb")] = t["max_rss_kb"]
        if t["wall_s"] is not None:
            metrics[(0, "wall_s")] = t["wall_s"]
        if not metrics:
            return None, "no metrics captured"
        return metrics, None
    if profiler == "perf-stat":
        out = bh.measure_perf_stat(cmd, timeout=timeout, cwd=run_cwd)
        if not out:
            return None, "SKIP:" + bh.perf_no_hw_skip("local")
        for evt, val in out.items():
            metrics[(0, f"perf_{evt}")] = val
        return metrics, None
    if profiler == "callgrind":
        # toggle_collect: count only min_balanced (+ callees) so the IR
        # excludes process startup (dynamic linking dominates an
        # otherwise-tiny run).
        ic = bh.measure_callgrind(cmd, timeout=timeout, outdir=BUILD_DIR,
                                  toggle_collect=MAP_CALLGRIND_TOGGLE)
        if ic is None:
            # measure_callgrind already printed the diagnostic banner
            # (AVX-512/unhandled-insn case) and may have auto-disabled
            # the tool. The terse FAIL summary still goes into the
            # per-cell history so the operator can grep for it.
            return None, ("callgrind captured no data "
                          "(see stderr for valgrind diagnostics; common "
                          "cause: host ld-linux uses AVX-512 EVEX "
                          "valgrind cannot decode)")
        metrics[(0, "callgrind_ir")] = ic
        return metrics, None
    if profiler == "binary-size":
        sz = bh.binary_size(bin_path)
        if sz is None:
            return None, "binary-size failed"
        metrics[(0, "binary_size_bytes")] = sz
        return metrics, None
    return None, f"unknown profiler: {profiler}"


def probe_cpu_percent_per_player(bin_path):
    """Run the bench binary once per PLAYER_COUNTS entry (single value
    via --players N) and derive cpu_percent = (user+sys)/wall*100 from
    /usr/bin/time -v. Returns {N -> cpu_percent}.

    The main sweep runs all player counts in a single process so we
    can't tease apart per-count CPU there. The probe is MAP_BENCH_MS per
    count (fixed-time), cheap relative to the sweep + callgrind cells."""
    out = {}
    for p in PLAYER_COUNTS:
        cmd = run_one(bin_path, players_arg=[p])
        t = bh.measure_time_v(cmd, timeout=RUN_TIMEOUT)
        if t.get("rc") != 0:
            continue
        wall = t.get("wall_s") or 0.0
        u    = t.get("user_s")
        sv   = t.get("sys_s")
        if wall <= 0 or u is None or sv is None:
            continue
        pct = (u + sv) / wall * 100.0
        # Single-threaded binary -> bounded at 100. >100 implies the
        # binary briefly spawned a worker (or scheduler jitter); clamp.
        out[p] = min(100.0, pct)
    return out


def _fit_exponent(points):
    """Least-squares slope of ln(y) against ln(x) over (player_count,
    cost) points -- the empirical scaling exponent of the algorithm.

    ~2.0 means the cost grows with the SQUARE of the player count (every
    recipient paying for every slot); ~1.0 means it grows linearly. This
    is the number that says whether a change actually removed a
    quadratic term or merely shaved a constant off one, which a single
    player-count cell cannot distinguish. Returns None if there are
    fewer than 2 usable points."""
    pts = []
    for x, y in points:
        if x and y and x > 0 and y > 0:
            pts.append((x, y))
    if len(pts) < 2:
        return None
    import math
    lx = [math.log(float(x)) for x, _ in pts]
    ly = [math.log(float(y)) for _, y in pts]
    n = len(pts)
    mx = sum(lx) / n
    my = sum(ly) / n
    num = 0.0
    den = 0.0
    for i in range(n):
        num += (lx[i] - mx) * (ly[i] - my)
        den += (lx[i] - mx) ** 2
    if den == 0:
        return None
    return num / den


def probe_axes(bin_path):
    """Run the phase x move-ratio matrix and derive the per-axis metrics.

    Returns (slices, table_rows):
      slices     -- {slice_label: {metric: metric_block}} for per_subbench
      table_rows -- list of tuples for the human-readable stdout summary

    Recorded as sub-benchmarks only, never in the candidate metric set,
    so the champion comparison keeps measuring exactly what it always
    measured."""
    slices = {}
    table_rows = []
    run_cwd = os.path.dirname(bin_path)
    for phase, insrem in PHASE_RUNS:
        for mv in MOVE_PCT_SWEEP:
            cmd = [bin_path, "--ms", str(MAP_AXES_MS), "--seed", str(SEED),
                   "--insrem-pct", str(insrem), "--move-pct", str(mv)]
            rc, sout, serr, _ = bh.run_capture(cmd, timeout=RUN_TIMEOUT,
                                               cwd=run_cwd)
            if rc != 0:
                print(_color(bh.C_YELLOW,
                             f"[axes] {phase}/move{mv}: binary rc={rc}, skipped"))
                continue
            bench = parse_bench_lines(sout)
            if not bench:
                print(_color(bh.C_YELLOW,
                             f"[axes] {phase}/move{mv}: no BENCH line, skipped"))
                continue
            fit_points = []
            for p in sorted(bench):
                f = bench[p]
                med = f.get("median_tick_ns")
                ticks = f.get("ticks")
                bytes_sent = f.get("bytes_sent")
                sm = {}
                if med is not None:
                    sm["median_tick_ns"] = {"value": med, "median": med,
                                            "stddev": 0.0, "unit": "ns",
                                            "better": "lower", "samples": [med]}
                    # Per-player cost: flat across player counts means the
                    # algorithm scales linearly, rising means quadratic.
                    nspp = float(med) / float(p)
                    sm["ns_per_player"] = {"value": nspp, "median": nspp,
                                           "stddev": 0.0, "unit": "ns",
                                           "better": "lower", "samples": [nspp]}
                    fit_points.append((p, med))
                if f.get("ticks_per_s") is not None:
                    sm["ticks_per_s"] = {"value": f["ticks_per_s"],
                                         "median": f["ticks_per_s"],
                                         "stddev": 0.0, "unit": "ticks/s",
                                         "better": "higher",
                                         "samples": [f["ticks_per_s"]]}
                # BYTES are what min_balanced exists to minimise, so carry
                # them normalised per tick per player -- the number that
                # matters on a 2G/ADSL uplink.
                if bytes_sent is not None and ticks:
                    bpp = float(bytes_sent) / float(ticks) / float(p)
                    sm["bytes_per_tick_per_player"] = {
                        "value": bpp, "median": bpp, "stddev": 0.0,
                        "unit": "bytes", "better": "lower", "samples": [bpp]}
                if f.get("visibility_state_bytes") is not None:
                    v = f["visibility_state_bytes"]
                    sm["visibility_state_bytes"] = {
                        "value": v, "median": v, "stddev": 0.0,
                        "unit": "bytes", "better": "lower", "samples": [v]}
                if sm:
                    slices[f"{phase}-move{mv}-{p}players"] = sm
                table_rows.append((phase, mv, p, med, f.get("ticks_per_s"),
                                   bytes_sent, ticks,
                                   f.get("visibility_state_bytes")))
            exp = _fit_exponent(fit_points)
            if exp is not None:
                slices[f"{phase}-move{mv}-scaling"] = {
                    "scaling_exponent": {"value": exp, "median": exp,
                                         "stddev": 0.0, "unit": "count",
                                         "better": "lower", "samples": [exp]}}
    return slices, table_rows


def probe_lag(bin_path):
    """Sweep lag share x lag rounds at a few player counts.

    Returns (slices, table_rows). Recorded as sub-benchmarks only, like the
    other axes -- the champion decision keeps comparing the historical
    no-lag workload."""
    slices = {}
    table_rows = []
    run_cwd = os.path.dirname(bin_path)
    for n in LAG_PLAYERS:
        for lp in LAG_PCT_SWEEP:
            rounds = LAG_ROUNDS_SWEEP if lp > 0 else [1]
            for lr in rounds:
                cmd = [bin_path, "--ms", str(MAP_AXES_MS), "--seed", str(SEED),
                       "--insrem-pct", "0", "--move-pct", str(MOVE_PCT),
                       "--lag-pct", str(lp), "--lag-rounds", str(lr),
                       "--players", str(n)]
                rc, sout, serr, _ = bh.run_capture(cmd, timeout=RUN_TIMEOUT,
                                                   cwd=run_cwd)
                if rc != 0:
                    print(_color(bh.C_YELLOW,
                                 f"[lag] n={n} lag={lp}%/{lr}: rc={rc}, skipped"))
                    continue
                bench = parse_bench_lines(sout)
                f = bench.get(n)
                if not f:
                    continue
                ticks = f.get("ticks") or 0
                bpt = (float(f["bytes_sent"]) / float(ticks) / float(n)
                       if (f.get("bytes_sent") is not None and ticks) else None)
                sm = {}
                if f.get("ticks_per_s") is not None:
                    sm["ticks_per_s"] = {"value": f["ticks_per_s"],
                                         "median": f["ticks_per_s"], "stddev": 0.0,
                                         "unit": "ticks/s", "better": "higher",
                                         "samples": [f["ticks_per_s"]]}
                if f.get("median_tick_ns") is not None:
                    sm["median_tick_ns"] = {"value": f["median_tick_ns"],
                                            "median": f["median_tick_ns"],
                                            "stddev": 0.0, "unit": "ns",
                                            "better": "lower",
                                            "samples": [f["median_tick_ns"]]}
                if bpt is not None:
                    sm["bytes_per_tick_per_player"] = {
                        "value": bpt, "median": bpt, "stddev": 0.0,
                        "unit": "bytes", "better": "lower", "samples": [bpt]}
                if f.get("visibility_state_bytes") is not None:
                    v = f["visibility_state_bytes"]
                    sm["visibility_state_bytes"] = {
                        "value": v, "median": v, "stddev": 0.0, "unit": "bytes",
                        "better": "lower", "samples": [v]}
                if sm:
                    slices[f"lag{lp}-rounds{lr}-{n}players"] = sm
                table_rows.append((n, lp, lr, f.get("ticks_per_s"),
                                   f.get("median_tick_ns"), bpt,
                                   f.get("visibility_state_bytes")))
    return slices, table_rows


def print_lag_table(table_rows):
    """Human-readable lag matrix on stdout."""
    if not table_rows:
        return
    print(_color(bh.C_CYAN, "[lag] lag-share x lag-rounds "
                            "(ticks/s, bytes/tick/player, state bytes)"))
    print("  players  lag%  rounds      ticks/s   median_ns   B/tick/player     state_B")
    for (n, lp, lr, tps, med, bpt, vsb) in table_rows:
        print(f"  {n:>7} {lp:>5} {lr:>7} {tps if tps is not None else 0:>12.0f}"
              f"   {med if med is not None else '-':>9}"
              f"   {bpt if bpt is not None else float('nan'):>13.2f}"
              f"   {vsb if vsb is not None else '-':>9}")


def print_axes_table(table_rows, slices):
    """Human-readable matrix on stdout. The recorded metrics go to
    history; this is what an operator actually reads after a run."""
    if not table_rows:
        return
    print(_color(bh.C_CYAN, "[axes] phase x move-ratio matrix "
                            "(median tick, bytes/tick/player, state bytes)"))
    print("  phase   move  players   median_ns   ticks/s   B/tick/player   state_B")
    for (phase, mv, p, med, tps, bsent, ticks, vsb) in table_rows:
        bpp = (float(bsent) / float(ticks) / float(p)
               if (bsent is not None and ticks) else float("nan"))
        print(f"  {phase:<7} {mv:>4}  {p:>7}   {med if med is not None else '-':>9}"
              f"   {tps if tps is not None else '-':>7.1f}   {bpp:>13.2f}"
              f"   {vsb if vsb is not None else '-':>7}")
    for label in sorted(slices):
        if label.endswith("-scaling"):
            exp = slices[label]["scaling_exponent"]["value"]
            print(_color(bh.C_CYAN,
                         f"  scaling exponent {label[:-len('-scaling')]:<14} "
                         f"= {exp:.2f}  (2.0 = quadratic in players, "
                         f"1.0 = linear)"))


def _metric_unit_better(metric_name):
    # Throughput is higher-is-better; everything else lower-is-better.
    better = "higher" if metric_name in ("ticks_per_s", "ticks") else "lower"
    unit = "ticks/s" if metric_name == "ticks_per_s" else \
           "ns" if metric_name.endswith("_ns") else \
           "bytes" if metric_name.endswith("_bytes") or metric_name == "bytes_sent" or metric_name == "binary_size_bytes" else \
           "kb" if metric_name.endswith("_kb") else \
           "s" if metric_name.endswith("_s") else \
           "%" if metric_name == "cpu_percent" or metric_name.endswith("_cpu_percent") else \
           "count"
    return unit, better


def _cell_to_metric_block(per_cell):
    """Convert the {(player, metric): value} cell dict into the per-tool
    `metrics` block expected by history_recorder.PlatformRecord."""
    out = {}
    for (player, metric_name), value in per_cell.items():
        if value is None: continue
        key = metric_name if player == 0 else f"p{player}_{metric_name}"
        unit, better = _metric_unit_better(metric_name)
        out[key] = {"value": value, "unit": unit, "better": better,
                    "samples": [value], "median": value, "stddev": 0.0}
    return out


def aggregate_metrics(per_cell):
    """Flatten nested {(player,metric): value} into a single
    metric-name -> {median, stddev, unit, better} dict suitable for
    champion/candidate JSON. We only have one sample per cell here
    (perf/callgrind/binary-size are deterministic); stddev=0."""
    out = {}
    for (player, metric_name), value in per_cell.items():
        if value is None: continue
        key = metric_name if player == 0 else f"p{player}_{metric_name}"
        unit, better = _metric_unit_better(metric_name)
        out[key] = {"median": value, "stddev": 0.0, "unit": unit, "better": better}
    return out


def _runtime_cmd_string(profiler="rusage"):
    """Build the bench binary's argv as a single shell-quoted string for
    use on the exec node. The binary lives in the exec node's work_dir
    after push_binary_to_exec; we invoke it as ./BIN_NAME so cwd is the
    work_dir. Per-profiler workload mode: fixed-time (--ms) for throughput
    profilers, fixed-iteration (--ticks) for callgrind."""
    parts = [f"./{BIN_NAME}", *_mode_args(profiler),
             "--seed", str(SEED), "--insrem-pct", str(INSREM_PCT),
             "--move-pct", str(MOVE_PCT)]
    return " ".join(parts)


def _remote_spec(node, avail_profilers, skips, all_profilers,
                 progress, per_tool):
    """Build the run_profiler_fleet spec for one remote exec node. Emits
    the SKIP progress lines (no-compile-node / tool-missing) up front so
    the counter stays in lock-step, then returns the spec dict -- or None
    when there's nothing to run (no compile node / no runnable profiler)."""
    label = node["label"]
    compile_node = node.get("compile_node")
    if compile_node is None:
        for prof in all_profilers:
            progress.emit(prof, "no", label, status="SKIP",
                          extra="no-compile-node")
            per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
        return None
    exec_node = {"label": label,
                 "user":  node.get("ssh_user"),
                 "host":  node.get("ssh_host"),
                 "port":  node.get("ssh_port", 22),
                 "work_dir": node.get("work_dir") or "/tmp/cc-bench-run",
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
                 "lxc_nfs": node.get("lxc_nfs"),
                 "ninja":  node.get("ninja")}
    runnable = [p for p in all_profilers if p in avail_profilers]
    for prof in all_profilers:
        if prof not in runnable:
            reason = skips.get(prof, "tool-missing")
            progress.emit(prof, "no", label, status="SKIP", extra=reason)
            per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
    if not runnable:
        return None
    return {
        "exec_node":         exec_node,
        "compile_node":      compile_node,
        "cmake_src_subdir":  "benchmark/benchmarkmapmanager",
        "build_subdir_base": "benchmarkmapmanager",
        "bin_name":          BIN_NAME,
        # Per-profiler workload mode: fixed-time (--ms) for rusage/perf-stat,
        # fixed-iteration (--ticks) for callgrind.
        "runtime_cmd":       {p: _runtime_cmd_string(p) for p in runnable},
        "profilers":         runnable,
        "cmake_defs":        {"CMAKE_BUILD_TYPE": "Release"},
        # Remote callgrind counts only min_balanced via --toggle-collect
        # (excludes startup). Resolved against symbols at runtime, so no
        # build define / valgrind header needed on the cross compile node.
        "callgrind_toggle":  MAP_CALLGRIND_TOGGLE,
        "run_timeout":       RUN_TIMEOUT,
    }


def _record_remote_result(label, runnable, out, msg,
                          progress, per_tool, all_metrics):
    """Parse one exec node's run_profiler_fleet result (out, msg) into
    per_tool/all_metrics + emit per-profiler progress. Run serially after
    the parallel fleet returns, so Progress needs no lock."""
    flat = {}
    for prof in runnable:
        res = out.get(prof)
        # A profiler that can't run on this arch (e.g. valgrind lacks the
        # 32-bit-ARM callgrind tool on the aarch64 host) reports skip_reason
        # -> SKIP, not FAIL: unknown metric, not bad data.
        if isinstance(res, dict) and res.get("skip_reason"):
            reason = res["skip_reason"]
            progress.emit(prof, "no", label, status="SKIP", extra=reason[:80])
            per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
            continue
        # Check for explicit failure with error message
        if isinstance(res, dict) and res.get("rc") not in (None, 0):
            err_msg = res.get("error", f"exit code {res.get('rc')}")
            progress.emit(prof, "no", label, status="FAIL", extra=err_msg)
            per_tool[label][prof] = {"status": "FAIL", "metrics": {}, "error": err_msg}
            continue
        if res is None:
            # Infra failures (compile/push/bring-up) are tagged "SKIP:" by
            # benchmark_remote; they mean the node has no measurement, not a
            # regression -- record SKIP so the decision matrix treats the
            # metric as unknown rather than a FAIL.  Either way show the full
            # cause + re-run command under a banner (the live line truncates).
            if isinstance(msg, str) and msg.startswith("SKIP:"):
                detail = msg[5:]
                bh.print_node_error("benchmarkmapmanager", label, "SKIP", detail)
                progress.emit(prof, "no", label, status="SKIP",
                              extra=detail[:80])
                per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
            else:
                detail = msg if msg != "ok" else "no-data"
                bh.print_node_error("benchmarkmapmanager", label, "FAIL", detail)
                progress.emit(prof, "no", label, status="FAIL",
                              extra=detail[:80])
                per_tool[label][prof] = {"status": "FAIL", "metrics": {}}
            continue
        # parse per-profiler structure into metric blocks
        if prof == "rusage":
            cell = {}
            if res.get("max_rss_kb") is not None:
                cell[(0, "max_rss_kb")] = res["max_rss_kb"]
            if res.get("wall_s") is not None:
                cell[(0, "wall_s")] = res["wall_s"]
            # Per-player throughput/latency from the binary's BENCH stdout
            # (captured by remote_time_v as res["stdout"]).
            for p, fields in parse_bench_lines(res.get("stdout") or "").items():
                cell[(p, "ticks_per_s")]    = fields.get("ticks_per_s")
                cell[(p, "ticks")]          = fields.get("ticks")
                cell[(p, "median_tick_ns")] = fields.get("median_tick_ns")
                cell[(p, "p95_tick_ns")]    = fields.get("p95_tick_ns")
                cell[(p, "bytes_sent")]     = fields.get("bytes_sent")
            if not cell:
                err_msg = res.get("error", "no-data")
                progress.emit(prof, "no", label, status="FAIL", extra=err_msg)
                per_tool[label][prof] = {"status": "FAIL", "metrics": {}, "error": err_msg}
                continue
            flat.update(cell)
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _cell_to_metric_block(cell)}
        elif prof == "perf-stat":
            if not res:
                reason = bh.perf_no_hw_skip(label)
                progress.emit(prof, "no", label, status="SKIP", extra=reason)
                per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
                continue
            cell = {(0, f"perf_{k}"): v for k, v in res.items()}
            flat.update(cell)
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _cell_to_metric_block(cell)}
        elif prof == "callgrind":
            if isinstance(res, int):
                cell = {(0, "callgrind_ir"): res}
                flat.update(cell)
                per_tool[label][prof] = {"status": "PASS",
                                         "metrics": _cell_to_metric_block(cell)}
            else:
                err_msg = res.get("error", "callgrind failed") if isinstance(res, dict) else "callgrind failed"
                progress.emit(prof, "no", label, status="FAIL", extra=err_msg)
                per_tool[label][prof] = {"status": "FAIL", "metrics": {}, "error": err_msg}
        elif prof == "binary-size":
            if res is None:
                progress.emit(prof, "no", label, status="FAIL", extra="no-data")
                per_tool[label][prof] = {"status": "FAIL", "metrics": {}}
                continue
            cell = {(0, "binary_size_bytes"): res}
            flat.update(cell)
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _cell_to_metric_block(cell)}
        else:
            per_tool[label][prof] = {"status": "FAIL", "metrics": {}}
        progress.emit(prof, "no", label, status="PASS")
    all_metrics[label] = aggregate_metrics(flat)


def main():
    args = bh.parse_bench_args()
    bh.set_node_filter(args.node)
    if bh.acquire_singleton_lock("benchmarkmapmanager") is None:
        return 3
    bmicro.ensure_missing()   # before any build or measurement, once this run owns its lock
    br.set_benchmark_label("benchmarkmapmanager")
    if NETWORK_EXCLUSIVE:
        if bh.acquire_network_lock("benchmarkmapmanager") is None:
            return 3
    comment = args.comment
    maxtime = args.maxtime
    bin_path = build()
    if bin_path is None:
        return 2

    if args.profile:
        tools = bh.profile_tools(args.profile)
        remote_spec = {
            "cmake_src_subdir": "benchmark/benchmarkmapmanager",
            "build_subdir_base": "benchmarkmapmanager",
            "bin_name": BIN_NAME,
            "cmake_defs": {"CMAKE_BUILD_TYPE": "Release"},
            "callgrind_toggle": MAP_CALLGRIND_TOGGLE,
            "runtime_cmd": {t: _runtime_cmd_string(t) for t in tools},
        }
        # local: profile each tool with its own workload-mode argv.
        for t in tools:
            scale = (30 if t == "callgrind" else 20 if t == "massif" else 2)
            tmo = RUN_TIMEOUT_CALLGRIND if t == "callgrind" else RUN_TIMEOUT * scale
            bh.profile_once(run_one(bin_path, t), t,
                            cwd=os.path.dirname(bin_path), timeout=tmo,
                            node_label="local", cpu_cores=os.cpu_count(),
                            toggle_collect=MAP_CALLGRIND_TOGGLE)
        # remote: build+push+run+pull per exec node (local_cmd=None: already
        # done the per-tool local runs above).
        br.profile_fleet("benchmarkmapmanager", tools, None, None, None,
                         remote_spec=remote_spec)
        return 0

    arch = bh.host_arch()
    # --node may exclude the host baseline; only prepend "local" when allowed.
    local_node = [{"label": "local", "arch": arch}] if bh.node_allowed("local", arch) else []
    # Dual 32/64-bit: append an i686 (-m32) sibling after every x86_64 exec
    # node that opted into benchmark_dual_bitness. run_profiler_fleet
    # serialises a node and its sibling on the shared host (per-host lock).
    nodes = local_node + bh.expand_bitness_variants(bh.benchmark_exec_nodes())
    all_profilers = ["rusage", "binary-size", "perf-stat", "callgrind"]

    # ESP32 on-device node, injected programmatically (remote_nodes.json
    # untouched). One cell (the firmware runs the whole sweep on boot). Honoured
    # by --node esp32 / --node xtensa-lx6 via node_allowed().
    import benchmark_esp32
    esp32_nodes = benchmark_esp32.benchmark_nodes()
    import benchmark_t2100 as t2100
    t2100_nodes = [t2100.T2100_NODE] if bh.node_allowed(t2100.T2100_NODE["label"],
                                                        t2100.T2100_NODE["arch"]) else []

    # Pre-resolve per-node profiler availability. profilers_runnable_on()
    # honours benchmark_disabled_tools (persisted skips) and probes the
    # node interactively for tools we haven't classified yet; the answer
    # is persisted so we never re-prompt for the same (node,tool).
    node_profilers = {}
    node_skips     = {}
    for node in nodes:
        avail, skips = bh.profilers_runnable_on(node, all_profilers)
        node_profilers[node["label"]] = avail
        node_skips[node["label"]]     = skips

    total = sum(len(node_profilers[node["label"]]) for node in nodes)
    total += len(esp32_nodes)   # one on-device cell per ESP32 node
    total += len(t2100_nodes) * len(T2100_PROFILERS)
    progress = bh.Progress(total, "benchmarkmapmanager")
    deadline = bh.FleetDeadline()

    batch_id    = hr.new_batch_id()
    started_utc = hr.iso_now()
    # Pre-workload throttle-counter baseline for the local host so the
    # post-run sensor read can attribute throttling to THIS run (delta),
    # not since-boot history. Remote nodes use the single post-run read.
    sensor_pre  = hr.sensor_baseline(hr.local_runner)
    compile_flags = ["-O3", "-DCMAKE_BUILD_TYPE=Release"]

    all_metrics  = {}     # node_label -> {flat metric dict}
    per_tool     = {}     # node_label -> { tool -> {status, metrics, ...} }
    per_subbench = {}     # node_label -> { tool -> { slice_label -> metric_block } }
    remote_specs = []     # built serially below, run in parallel after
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
        per_subbench[label] = {}
        # Per-node budget: restart the clock so a slow earlier node never
        # starves this one (see FleetDeadline).
        deadline.start_node(label)
        if deadline.reached():
            per_tool[label] = deadline.skip_node(label, all_profilers,
                                                 progress)
            all_metrics[label] = aggregate_metrics({})
            continue
        if label != "local":
            # Collect the spec now (emits SKIPs); the actual build+run is
            # done in parallel by run_profiler_fleet after this loop.
            spec = _remote_spec(node, node_profilers[label],
                                node_skips[label], all_profilers,
                                progress, per_tool)
            if spec is not None:
                remote_specs.append(spec)
            else:
                all_metrics[label] = aggregate_metrics({})
            continue
        flat = {}
        for prof in all_profilers:
            if prof not in node_profilers[label]:
                reason = node_skips[label].get(prof, "tool-missing")
                progress.emit(prof, "no", label, status="SKIP", extra=reason)
                per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
                continue
            deadline.note(label, prof)
            cell, err = cell_run(bin_path, prof, label)
            if cell is None:
                if err and err.startswith("SKIP:"):
                    reason = err[5:]
                    progress.emit(prof, "no", label, status="SKIP", extra=reason)
                    per_tool[label][prof] = {"status": "SKIP", "metrics": {}}
                else:
                    progress.emit(prof, "no", label, status="FAIL", extra=err or "profiler failed")
                    per_tool[label][prof] = {"status": "FAIL", "metrics": {}, "error": err or "profiler failed"}
                continue
            flat.update(cell)
            progress.emit(prof, "no", label, status="PASS")
            per_tool[label][prof] = {"status": "PASS",
                                     "metrics": _cell_to_metric_block(cell)}
        all_metrics[label] = aggregate_metrics(flat)

        # Per-CLAUDE.md "CPU% per sub-benchmark": for the rusage profile
        # only (perf/callgrind/binary-size are deterministic single
        # values and have no workload axis), probe each PLAYER_COUNTS
        # value individually and emit one sub-bench slice per count
        # carrying cpu_percent + the parsed BENCH tick metrics.
        if per_tool[label].get("rusage", {}).get("status") == "PASS":
            cpu_per_p = probe_cpu_percent_per_player(bin_path)
            slices = {}
            cell_metrics = per_tool[label]["rusage"]["metrics"]
            for p in PLAYER_COUNTS:
                slice_metrics = {}
                # pull parsed tick/byte values out of the existing flat
                # metric dict (keys are p<count>_<metric_name>).
                prefix = f"p{p}_"
                for key, blk in cell_metrics.items():
                    if key.startswith(prefix):
                        slice_metrics[key[len(prefix):]] = blk
                if p in cpu_per_p:
                    slice_metrics["cpu_percent"] = {
                        "value": cpu_per_p[p], "median": cpu_per_p[p],
                        "stddev": 0.0, "unit": "%", "better": "lower",
                        "samples": [cpu_per_p[p]],
                    }
                if slice_metrics:
                    slices[f"{p}-players"] = slice_metrics
            # Diagnostic axes: phase (steady / mix / join) x move ratio,
            # plus the derived per-player cost and scaling exponent. Merged
            # into the same sub-benchmark block; deliberately NOT added to
            # all_metrics so the champion decision keeps comparing the
            # historical workload only.
            axis_slices, axis_rows = probe_axes(bin_path)
            slices.update(axis_slices)
            print_axes_table(axis_rows, axis_slices)
            lag_slices, lag_rows = probe_lag(bin_path)
            slices.update(lag_slices)
            print_lag_table(lag_rows)
            per_subbench[label]["rusage"] = slices

    # Remote fleet, in PARALLEL: phase 1 builds every unique compile node
    # at once; phase 2 pushes the binary + runs the profilers on each exec
    # node (corresponding to its compile node) concurrently. Results are
    # recorded serially here afterwards so Progress stays single-threaded.
    if remote_specs:
        print(_color(bh.C_CYAN,
              f"[bench] remote fleet: building "
              f"{len({s['compile_node']['label'] for s in remote_specs})} "
              f"compile node(s) in parallel, then running "
              f"{len(remote_specs)} exec node(s)"))
        fleet = br.run_profiler_fleet(remote_specs, verbose=True)
        for spec in remote_specs:
            label = spec["exec_node"]["label"]
            out, msg = fleet.get(label, ({}, "no fleet result"))
            _record_remote_result(label, spec["profilers"], out, msg,
                                  progress, per_tool, all_metrics)

    # ---- ESP32 on-device node (comparison-only) --------------------------
    # PURE-CPU benchmark, so it runs ON the board (build firmware -> flash ->
    # read serial -> parse BENCH). Self-skips when toolchain/board absent.
    for node in esp32_nodes:
        label = node["label"]
        per_tool.setdefault(label, {})
        per_subbench.setdefault(label, {})
        st, reason = measure_esp32(node, progress, per_tool, per_subbench,
                                   all_metrics)
        progress.emit("rusage", "no", label, status=st,
                      extra=("" if st == "PASS" else (reason or "skip")[:80]))
        if st != "PASS":
            per_tool[label]["rusage"] = {"status": st, "metrics": {},
                                         "skip_reason": reason} \
                if st == "SKIP" else {"status": st, "metrics": {}}
            all_metrics.setdefault(label, aggregate_metrics({}))

    for node in t2100_nodes:
        per_tool[node["label"]] = {}
        per_subbench[node["label"]] = {}
        measure_t2100(node, progress, per_tool, all_metrics)

    sha = bh.git_sha()

    # Cross-platform candidate record — metrics from every node that
    # produced data, so the decision reflects the whole fleet.
    ended_utc = hr.iso_now()
    rec = {
        "commit": sha,
        "comment": comment,
        "date":   ended_utc,
        "started_utc": started_utc,
        "ended_utc": ended_utc,
        "duration_seconds": hr.duration_seconds(started_utc, ended_utc),
        "batch_id": batch_id,
        "benchmark": "benchmarkmapmanager",
        "nodes": {},
    }
    for node in nodes:
        label = node["label"]
        if label in all_metrics and all_metrics[label]:
            rec["nodes"][label] = {
                "arch": node.get("arch", "?"),
                "libs": bh.LIBS_BY_NODE.get(label, {}),
                "metrics": all_metrics[label],
            }
    # No candidate-<stamp>.json: nothing reads it (bh.candidate_path had
    # no reader), and every number in it is already in the per-platform
    # history records below + champion.json on promotion.

    # Per-platform history -- one JSON per (benchmark, run, platform).
    # Per benchmark/CLAUDE.md the file is append-only; never overwritten.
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
        # No datapack: this is a self-contained map-manager microbenchmark.
        if node["label"] == "local":
            cc_path = BUILD_DIR
        else:
            cc_path = node.get("work_dir") or "/tmp/cc-bench-run"
        pr = hr.PlatformRecord("benchmarkmapmanager", batch_id,
                               node["label"], runner=runner,
                               arch_hint=node.get("arch")).collect(
                                   cc_binary_path=cc_path,
                                   sensor_baseline=(sensor_pre
                                       if node["label"] == "local" else None))
        if node.get("t2100"):
            pr.platform.update(t2100.platform_fields())
        for tool, blk in per_tool[node["label"]].items():
            pr.add_result(tool, blk["metrics"], status=blk["status"])
        for tool, slices in per_subbench.get(node["label"], {}).items():
            for slabel, smetrics in slices.items():
                pr.add_subbenchmark(tool, slabel, smetrics)
        out_p = pr.write(commit=sha, started_utc=started_utc,
                         ended_utc=ended_utc,
                         compile_flags=(t2100.COMPILE_FLAGS if node.get("t2100")
                             else compile_flags
                             + list(br.exec_node_flag_defs(node).values())),
                         simd_tier="generic",
                         bitness=node.get("bitness"),
                         harness_version=hr.harness_version(),
                         comment=comment)
        if out_p is not None:
            bh.chatter(_color(bh.C_CYAN, f"[history] {out_p}"))

    # ESP32 per-platform history: no shell on the board, so collect() can't run
    # -- synthesize the fixed platform fields (shared helper). Written even on a
    # SKIP so the timeline shows the attempt; the chart skips empty-metric runs.
    for node in esp32_nodes:
        label = node["label"]
        if label not in per_tool:
            continue
        import benchmark_esp32 as esp
        pr = hr.PlatformRecord("benchmarkmapmanager", batch_id, label,
                               runner=None, arch_hint=node.get("arch"))
        pr.platform.update(esp.esp32_platform_fields(node["target"]))
        for tool, blk in per_tool[label].items():
            pr.add_result(tool, blk.get("metrics", {}),
                          status=blk.get("status", "SKIP"))
        for tool, slices in per_subbench.get(label, {}).items():
            for slabel, smetrics in slices.items():
                pr.add_subbenchmark(tool, slabel, smetrics)
        out_p = pr.write(commit=sha, started_utc=started_utc, ended_utc=ended_utc,
                         compile_flags=["-Os", "-DCATCHCHALLENGER_NOXML",
                                        "-DCC_TARGET_ESP32"],
                         simd_tier="generic",
                         harness_version=hr.harness_version(), comment=comment)
        if out_p is not None:
            bh.chatter(_color(bh.C_CYAN, f"[history] {out_p}"))

    # Cross-platform champion compare — aggregates every node's metrics,
    # not just the local host. SKIP entirely on a --node run OR a --maxtime
    # truncated run: the decision + champion promotion need the WHOLE fleet,
    # a partial run can't confirm a change helps/regresses everywhere.
    if not bh.node_filter_active() and not truncated:
        champ = bh.load_champion("benchmarkmapmanager")
        decision, summary = bh.decide_multi_node(champ, rec)
        bh.print_decision("benchmarkmapmanager", decision, summary)

        if decision == "KEEP":
            ch_p = bh.champion_path("benchmarkmapmanager")
            bh.write_record(ch_p, rec)
            print(_color(bh.C_GREEN, f"[champion] promoted -> {ch_p}"))

        hr.attach_decision("benchmarkmapmanager", batch_id, decision)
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
    bh.regenerate_charts("benchmarkmapmanager")

    return 0


if __name__ == "__main__":
    sys.exit(main())
