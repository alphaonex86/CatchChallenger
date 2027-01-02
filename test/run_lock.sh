# One full run at a time on this PC: two would share the port 61917 and the build
# directories. Kept in fd 9 until the run ends, also when it is killed.
take_run_lock() {
    exec 9>>"$1/all.sh.lock" || { echo "[all.sh] unable to open $1/all.sh.lock" >&2; return 1; }
    if ! flock -n 9; then
        echo "[all.sh] another all.sh is running, waiting for its end"
        flock 9 || { echo "[all.sh] unable to lock $1/all.sh.lock" >&2; return 1; }
    fi
}
