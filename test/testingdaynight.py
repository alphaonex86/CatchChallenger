#!/usr/bin/env python3
"""testingdaynight.py — the night seen by the player, in both clients.

Solo game, "/setevent day night" then "day" typed in the chat, screenshots through
the automation channel. The night has to darken the map to blue, the doors of the
houses have to stay lit, the day has to come back as it was. qtopengl also runs with a
real OpenGL (software, Xvfb), with and without the blend extension an old GPU lacks. The city also gets a
"Lights" layer holding a tile of lava and one of water: never drawn, but red and blue
light once it is dark. Two tiles get the property "lighton" and their lit tile into "Lights":
it is drawn over them by night only, under the player. The spots are those of the city of the "test" maincode: the player starts at 15,26."""
import sys
sys.dont_write_bytecode = True

import base64
import faulthandler
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import time
import zlib

import wall_cap
wall_cap.arm()
import build_paths
import cleanup_helpers
import cmake_helpers
import datapack_stage
import diagnostic
import failed_cases as _fc
import log_check
import phase_timer
import process_helpers
import solo_client
from cmd_helpers import clamp_local
from PIL import Image, ImageStat

build_paths.ensure_root()

DIAG = diagnostic.parse_diag_args()
SUFFIX = diagnostic.build_dir_suffix(DIAG)
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NPROC = str(os.cpu_count() or 1)
SCRIPT_NAME = os.path.basename(__file__)

faulthandler.enable()
faulthandler.dump_traceback_later(wall_cap.cap_for(SCRIPT_NAME) + 10, exit=False)
faulthandler.register(signal.SIGUSR1)

with open(os.path.join(os.path.expanduser("~"), ".config", "catchchallenger-testing",
                       "config.json"), encoding="utf-8") as _f:
    DATAPACK = json.load(_f)["paths"]["datapacks"][0]

ON_MAP_TIMEOUT = 90
FADE_TIMEOUT = 40  # the clients fade in 15s
COMPILE_TIMEOUT = 900
NICE_PREFIX = ["nice", "-n", "19", "ionice", "-c", "3"]
PLAYER = (15, 26)
# tile offset from the player (x, y)
LIT_DOOR = (0, -1)
FAR_FROM_DOORS = (3, 2)
LAVA_LIGHT = (-3, 0)  # on the grass
WATER_LIGHT = (-3, 1)  # touches the one of the lava, keeps its own colour
LAVA_TILE = 416  # in animations.tsx
WATER_TILE = 384
WINDOW = (4, -2)
UNDER_PLAYER = (0, 0)
# spot: (tileset, first id of it in the map, the tile drawn there); its lit tile is the last of the sheet
WINDOWS = {WINDOW: ("t2", 7185, 512), UNDER_PLAYER: ("t1", 6161, 289)}
WINDOW_LIGHT = (255, 230, 60, 255)
OWNER_FILE = "notes.txt"  # the datapack of a solo game may be a git checkout: nothing is deleted there

CLIENTS = {
    "qtcpu800x600": ("client/qtcpu800x600/qtcpu800x600.pro",
                     "CATCHCHALLENGER_BUILD_QTCPU800X600_SINGLEPLAYER"),
    "qtopengl": ("client/catchchallenger.pro",
                 "CATCHCHALLENGER_BUILD_QTOPENGL_SINGLEPLAYER"),
}
BLEND_EXTENSIONS = ("GL_KHR_blend_equation_advanced", "GL_KHR_blend_equation_advanced_coherent",
                    "GL_NV_blend_equation_advanced", "GL_NV_blend_equation_advanced_coherent")
# (case, client, environment over Xvfb, None = no window and no OpenGL)
CASES = (
    ("qtcpu800x600", "qtcpu800x600", None),
    ("qtopengl", "qtopengl", None),
    ("qtopengl OpenGL", "qtopengl", {}),
    ("qtopengl old GPU", "qtopengl",
     {"MESA_EXTENSION_OVERRIDE": " ".join("-" + name for name in BLEND_EXTENSIONS)}),
)
RUN_ROOT = build_paths.build_path("client/build/run-daynight" + SUFFIX)
LIT_DATAPACK = os.path.join(RUN_ROOT, "datapack")

C_GREEN = "\033[92m"; C_RED = "\033[91m"; C_CYAN = "\033[96m"; C_RESET = "\033[0m"
results = []


def log_info(msg):
    print(f"{phase_timer.t()} {C_CYAN}[INFO]{C_RESET} {msg}", flush=True)


def _log_result(name, ok, detail):
    results.append((name, ok, detail))
    tag = f"{C_GREEN}[PASS]" if ok else f"{C_RED}[FAIL]"
    print(f"{phase_timer.t()} {tag}{C_RESET} {name}  {detail}", flush=True)
    phase_timer.record_event("pass" if ok else "fail", name, ok=ok, dt=0, detail=detail)


def log_pass(name, detail=""):
    _log_result(name, True, detail)


def log_fail(name, detail=""):
    _log_result(name, False, detail)


def ensure_dir(path):
    os.makedirs(path, exist_ok=True)


def run_cmd(args, cwd, timeout=COMPILE_TIMEOUT, env=None):
    diagnostic.record_cmd(NICE_PREFIX + list(args), cwd)
    try:
        p = subprocess.run(NICE_PREFIX + list(args), cwd=cwd, timeout=clamp_local(timeout),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, check=False)
        return p.returncode, p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired:
        return -1, f"TIMEOUT after {timeout}s"


def add_lit_tile(name, tile):
    """Paints the last tile of the sheet, the "lighton" of the tile. Returns its id."""
    tsx = os.path.join(LIT_DATAPACK, "map", "tileset", name + ".tsx")
    with open(tsx, encoding="utf-8") as f:
        text = f.read()
    png = os.path.join(os.path.dirname(tsx), re.search(r'<image source="([^"]+)"', text).group(1))
    sheet = Image.open(png).convert("RGBA")
    columns, rows = sheet.width // 16, sheet.height // 16
    sheet.paste(WINDOW_LIGHT, ((columns - 1) * 16, (rows - 1) * 16, columns * 16, rows * 16))
    sheet.save(png)
    lit = columns * rows - 1
    with open(tsx, "w", encoding="utf-8") as f:
        f.write(text.replace("</tileset>", f'<tile id="{tile}"><properties><property name="lighton" value="{lit}"/>'
                                           "</properties></tile></tileset>"))
    return lit


def make_lit_datapack():
    """Copy of the staged datapack with the light of a lava and of a water tile."""
    if os.path.isdir(LIT_DATAPACK):
        shutil.rmtree(LIT_DATAPACK)
    shutil.copytree(datapack_stage.staged_local(DATAPACK), LIT_DATAPACK)
    with open(os.path.join(LIT_DATAPACK, OWNER_FILE), "w", encoding="utf-8") as f:
        f.write("not a file of the game")
    path = os.path.join(LIT_DATAPACK, "map", "main", "test", "city.tmx")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    width, height = [int(n) for n in re.search(r'<map [^>]*? width="(\d+)" height="(\d+)"', text).groups()]
    first_gid = int(re.search(r'firstgid="(\d+)" source="[^"]*/animations.tsx"', text).group(1))
    cells = [0] * (width * height)
    for spot, tile in ((LAVA_LIGHT, LAVA_TILE), (WATER_LIGHT, WATER_TILE)):
        cells[PLAYER[0] + spot[0] + (PLAYER[1] + spot[1]) * width] = first_gid + tile
    for spot, (name, first, tile) in WINDOWS.items():
        cells[PLAYER[0] + spot[0] + (PLAYER[1] + spot[1]) * width] = first + add_lit_tile(name, tile)
    data = base64.b64encode(zlib.compress(struct.pack(f"<{len(cells)}I", *cells))).decode()
    layer = (f'<layer id="1000" name="Lights" width="{width}" height="{height}" visible="0">'
             f'<data encoding="base64" compression="zlib">{data}</data></layer>\n')
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace("<objectgroup", layer + "<objectgroup", 1))


def build(client_name):
    """Path of the client, None if it does not compile."""
    pro, define = CLIENTS[client_name]
    path = build_paths.build_path(f"client/build/testing-daynight-{client_name}{SUFFIX}")
    cleanup_helpers.register_build_dir(path)
    ok = cmake_helpers.build_project(
        os.path.join(ROOT, pro), path, client_name, root=ROOT, nproc=NPROC,
        log_info=log_info, log_pass=log_pass, log_fail=log_fail, ensure_dir=ensure_dir,
        run_cmd=run_cmd, diag=DIAG, diag_module=diagnostic, extra_defines=[define, "CATCHCHALLENGER_NOAUDIO"])
    if not ok:
        return None
    link = os.path.join(path, "datapack", "internal")
    if os.path.islink(link):
        os.remove(link)
    os.makedirs(os.path.dirname(link), exist_ok=True)
    os.symlink(LIT_DATAPACK, link)
    return os.path.join(path, "catchchallenger")


class Shot:
    """Mean colour of the tiles around the player, who is in the middle of the map view."""
    def __init__(self, path):
        self.image = Image.open(path).convert("RGB")
        # MapControllerMP::scaleFactor() with the zoom 4 of the datapack
        self.tile = 16 * ((min(self.image.size) * 4 + 511) // 512)

    def spot(self, offset):
        return ImageStat.Stat(self._crop(offset)).mean

    def contrast(self, offset):
        """Of the drawing: a colour laid over it erases it, a light does not."""
        return ImageStat.Stat(self._crop(offset).convert("L")).stddev[0]

    def _crop(self, offset):
        x = self.image.width / 2 + (offset[0] - 0.5) * self.tile
        y = self.image.height / 2 + (offset[1] - 0.5) * self.tile
        box = (int(x), int(y), int(x + self.tile), int(y + self.tile))
        return self.image.crop(box)


def take_shot(client, name):
    path = os.path.join(client.run_dir, name + ".png")
    if not client.command("SCREENSHOT " + path, "OK SCREENSHOT"):
        return None
    return Shot(path)


def difference(first, second):
    return max(abs(a - b) for a, b in zip(first, second))


def wait_settled(client, name):
    """The shot once two in a row, 1s apart, show the same ground, None on error."""
    previous = None
    deadline = time.monotonic() + diagnostic.scale_timeout(DIAG, FADE_TIMEOUT)
    while time.monotonic() < deadline:
        shot = take_shot(client, name)
        if shot is None:
            return None
        ground = shot.spot(FAR_FROM_DOORS)
        if previous is not None and difference(ground, previous) < 0.01:
            return shot
        previous = ground
        time.sleep(1)
    return None


def set_event(client, value):
    client.send_chat("/setevent day " + value)
    time.sleep(2)  # the fade has to be started before looking for its end
    return wait_settled(client, value)


def nightfall(client, day):
    """(some shot is between the day and the night, the night)"""
    client.send_chat("/setevent day night")
    grounds = []
    deadline = time.monotonic() + diagnostic.scale_timeout(DIAG, FADE_TIMEOUT)
    settled = False
    while not settled and time.monotonic() < deadline:
        shot = take_shot(client, "fade")
        if shot is None:
            return False, None
        grounds.append(shot.spot(FAR_FROM_DOORS)[0])
        settled = len(grounds) > 1 and grounds[-1] < day.spot(FAR_FROM_DOORS)[0] - 1 \
            and abs(grounds[-1] - grounds[-2]) < 0.01
        time.sleep(0.2)
    night = wait_settled(client, "night")
    if night is None:
        return False, None
    between = [g for g in grounds if night.spot(FAR_FROM_DOORS)[0] + 1 < g < day.spot(FAR_FROM_DOORS)[0] - 1]
    return bool(between), night


def look_inside(client, problems):
    """Through the lit door by night: an interior is the same by day and by night."""
    set_event(client, "night")
    outside = client.command("GETSTATE", "STATE ")
    client.command(f"CLICKTILE {PLAYER[0]} {PLAYER[1] - 1}", "OK")
    time.sleep(5)
    inside = client.command("GETSTATE", "STATE ")
    if not outside or not inside or outside[-1].split()[1] == inside[-1].split()[1]:
        problems.append(f"the house was not entered: {outside} -> {inside}")
        return
    night = wait_settled(client, "inside-night")
    day = set_event(client, "day")
    if night is None or day is None:
        problems.append("no settled screenshot inside")
        return
    for spot in ((1, 0), (-1, 0), (0, -1)):
        if difference(night.spot(spot), day.spot(spot)) > 1:
            problems.append(f"the night is seen inside at {spot}: {day.spot(spot)} -> {night.spot(spot)}")


def look_at_the_night(client, problems):
    day = set_event(client, "day")
    if day is None:
        problems.append("no settled screenshot")
        return ""
    faded, night = nightfall(client, day)
    if not faded:
        problems.append("the night did not come little by little")
    back = set_event(client, "day")
    if day is None or night is None or back is None:
        problems.append("no settled screenshot")
        return ""
    ground_day, ground_night = day.spot(FAR_FROM_DOORS), night.spot(FAR_FROM_DOORS)
    door_day, door_night = day.spot(LIT_DOOR), night.spot(LIT_DOOR)
    if ground_night[0] > ground_day[0] * 0.9 or ground_night[1] > ground_day[1] * 0.9:
        problems.append(f"the night is not darker: {ground_day} -> {ground_night}")
    if ground_night[2] / max(ground_night[1], 1) <= ground_day[2] / max(ground_day[1], 1):
        problems.append(f"the night is not bluer: {ground_day} -> {ground_night}")
    if door_night[0] < door_day[0] * 0.95:
        problems.append(f"the door is not lit: {door_day} -> {door_night}")
    contrast = night.contrast(LIT_DOOR) / day.contrast(LIT_DOOR)
    if contrast < 0.65:
        problems.append(f"the light erases the drawing of the door: contrast x{contrast:.2f}")
    lava_day, lava_night = day.spot(LAVA_LIGHT), night.spot(LAVA_LIGHT)
    if lava_day[0] > lava_day[1]:
        problems.append(f"the Lights layer is seen by day: {lava_day}")
    if lava_night[0] / lava_night[1] < 1.9 * lava_day[0] / lava_day[1]:
        problems.append(f"no red light on the lava: {lava_day} -> {lava_night}")
    water_day, water_night = day.spot(WATER_LIGHT), night.spot(WATER_LIGHT)
    if water_night[2] / water_day[2] < 1.25 * lava_night[2] / lava_day[2]:
        problems.append(f"no blue light on the water: {water_day} -> {water_night}")
    window_day, window_night = day.spot(WINDOW), night.spot(WINDOW)
    # partly under the wall it would be 156, 157, 83
    if window_night[0] < 200 or window_night[0] < 3 * window_night[2]:
        problems.append(f"the window is not lit: {window_day} -> {window_night}")
    if difference(back.spot(WINDOW), window_day) > 1:
        problems.append(f"the window stays lit by day: {window_day} -> {back.spot(WINDOW)}")
    if difference(night.spot(UNDER_PLAYER), window_night) < 40:
        problems.append("the lit tile covers the player")
    if difference(back.spot(FAR_FROM_DOORS), ground_day) > 1:
        problems.append(f"the day did not come back: {ground_day} -> {back.spot(FAR_FROM_DOORS)}")
    look_inside(client, problems)
    return (f"ground {[round(c) for c in ground_day]} -> {[round(c) for c in ground_night]}, "
            f"door {[round(c) for c in door_day]} -> {[round(c) for c in door_night]} contrast x{contrast:.2f}, "
            f"window {[round(c) for c in window_day]} -> {[round(c) for c in window_night]}, "
            f"lava {[round(c) for c in lava_day]} -> {[round(c) for c in lava_night]}, "
            f"water {[round(c) for c in water_day]} -> {[round(c) for c in water_night]}")


def start_xvfb():
    """(process, display) of an X server of our own, the free display is chosen by it."""
    read_fd, write_fd = os.pipe()
    try:
        proc = subprocess.Popen(["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "1280x800x24", "-nolisten", "tcp"],
                                pass_fds=(write_fd,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                preexec_fn=process_helpers.setsid_and_pdeathsig)
    except OSError as error:
        os.close(read_fd)
        os.close(write_fd)
        log_info(f"Xvfb: {error}")
        return None, ""
    os.close(write_fd)
    with os.fdopen(read_fd) as f:
        display = f.readline().strip()
    return proc, ":" + display if display else ""


def night_case(case, binary, window_env):
    run_dir = os.path.join(RUN_ROOT, case.replace(" ", "-"))
    if os.path.isdir(run_dir):
        shutil.rmtree(run_dir)
    os.makedirs(run_dir)
    env = dict(diagnostic.runtime_env(DIAG) or {})
    xvfb = None
    if window_env is not None:
        xvfb, display = start_xvfb()
        if not display:
            log_fail(f"{case} night", "no Xvfb on this host, needed for a real OpenGL")
            return
        env.update(QT_QPA_PLATFORM="xcb", DISPLAY=display, LIBGL_ALWAYS_SOFTWARE="1", **window_env)
    client = solo_client.SoloClient(binary, run_dir, wrapper=diagnostic.runtime_wrapper(DIAG), env=env)
    diagnostic.record_cmd(client.args, run_dir)
    problems = []
    detail = ""
    error = client.start(clamp_local(diagnostic.scale_timeout(DIAG, ON_MAP_TIMEOUT)))
    if error:
        problems.append(error)
    else:
        detail = look_at_the_night(client, problems)
    code = client.stop()
    if xvfb is not None:
        xvfb.terminate()
        xvfb.wait()
    if code != 0:
        problems.append(f"exit {code} instead of a clean quit")
    if not os.path.exists(os.path.join(LIT_DATAPACK, OWNER_FILE)):
        problems.append(f"the client deleted {OWNER_FILE} of its solo datapack")
    problems += log_check.problems(client.log_path)
    if problems:
        log_fail(f"{case} night", "; ".join(problems) + f" ({run_dir})")
    else:
        log_pass(f"{case} night", detail)


def main():
    failed_cases = _fc.load_names(SCRIPT_NAME)
    if failed_cases is not None and not failed_cases:
        log_info("all previously passed, skipping (delete test/failed.json for full re-run)")
        return
    make_lit_datapack()
    for client_name in CLIENTS:
        binary = build(client_name)
        if binary is not None:
            for case, case_client, window_env in CASES:
                if case_client == client_name:
                    night_case(case, binary, window_env)
    failed = [(name, _fc.make_detail(detail)) for name, ok, detail in results if not ok]
    _fc.save(SCRIPT_NAME, failed)
    print(f"\n  {len(results) - len(failed)} passed, {len(failed)} failed")
    # a missing build or night is a failure, not a silence
    if failed or len(results) != len(CLIENTS) + len(CASES):
        sys.exit(1)


if __name__ == "__main__":
    main()
