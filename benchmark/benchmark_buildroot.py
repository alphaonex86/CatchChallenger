#!/usr/bin/env python3
"""benchmark_buildroot.py -- cross build of one repo binary with a Buildroot
toolchain, for the retro x86 targets that have no compile node (the Toshiba
T2100, the z386 soft PC): configure + build here, strip, and reject the binary
if it holds an instruction the target CPU lacks.
"""
import os
import shutil

import benchmark_helpers as bh


class Toolchain:
    """One Buildroot output directory and the opcode checker of its board."""

    def __init__(self, buildroot_output, tool_prefix, opcode_check, prefix):
        """`tool_prefix`: e.g. "i486-buildroot-linux-uclibc-"; `opcode_check`:
        argv prefix of the checker, completed with <objdump> <dir> [cpu];
        `prefix`: where the build directories go."""
        host = os.path.join(buildroot_output, "host")
        self.toolchain_file = os.path.join(host, "share", "buildroot", "toolchainfile.cmake")
        self.tool_prefix = os.path.join(host, "bin", tool_prefix)
        self.staging = os.path.join(buildroot_output, "staging")
        self.opcode_check = opcode_check
        self.prefix = prefix

    def status(self):
        """(ok, detail): ok when the toolchain and the checker exist."""
        for path in (self.toolchain_file, self.tool_prefix + "strip", self.opcode_check[1]):
            if not os.path.exists(path):
                return False, f"missing {path} (Buildroot output of the board's project)"
        return True, "toolchain present"

    def cross_build(self, src_subdir, build_name, bin_name, cmake_defs, out_subdir,
                    check_cpu=(), timeout=1800):
        """Configure + build `src_subdir` (repo-relative), then strip the binary
        into <build>/<out_subdir>/<bin_name> and reject it if the checker finds
        code the CPU cannot run. The unstripped binary stays in <build>.
        Returns (stripped path, None) or (None, error)."""
        ok, detail = self.status()
        if not ok:
            return None, detail
        build_dir = os.path.join(self.prefix, build_name)
        defs = {"CMAKE_TOOLCHAIN_FILE": self.toolchain_file}
        defs.update(cmake_defs)
        cfg = ["cmake", "-S", os.path.join(bh.REPO_ROOT, src_subdir), "-B", build_dir]
        if shutil.which("ninja"):
            cfg += ["-G", "Ninja"]
        cfg += [f"-D{k}={v}" for k, v in defs.items()]
        bh.drop_stale_cmake_cache(build_dir, os.path.join(bh.REPO_ROOT, src_subdir))
        for step in (cfg, [*bh.NICE_COMPILE, "cmake", "--build", build_dir, "-j", str(os.cpu_count() or 1)]):
            rc, sout, serr, _ = bh.run_capture(step, timeout=timeout)
            if rc != 0:
                return None, f"{' '.join(step)} failed:\n{(sout + serr)[-3000:]}"
        out_dir = os.path.join(build_dir, out_subdir)
        os.makedirs(out_dir, exist_ok=True)
        stripped = os.path.join(out_dir, bin_name)
        rc, sout, serr, _ = bh.run_capture([self.tool_prefix + "strip", "-o", stripped,
                                            os.path.join(build_dir, bin_name)], timeout=120)
        if rc != 0:
            return None, f"strip failed: {serr.strip()}"
        rc, sout, serr, _ = bh.run_capture([*self.opcode_check, self.tool_prefix + "objdump", out_dir,
                                            *check_cpu], timeout=600)
        if rc != 0:
            return None, f"code the CPU cannot run in the build:\n{serr.strip()}"
        return stripped, None
