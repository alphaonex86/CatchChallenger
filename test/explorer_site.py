"""Generate the web site of one town with the datapack explorer, and check it.

One town only: the picture of the whole world alone takes minutes to compress."""
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXPLORER_DIR = os.path.join(ROOT, "tools", "datapack-explorer-generator-cli")
RUN_TIMEOUT = 300


def one_town_datapack(datapack, target):
    """Copy datapack with a single town of its generated world and the test maps. Returns the town."""
    world = os.path.join(datapack, "map", "main", "generated")
    with open(os.path.join(world, "start.xml"), encoding="utf-8") as f:
        start = f.read()
    town = re.search(r'<map[^>]*file="([^"/]+)/', start).group(1)
    shutil.copytree(datapack, target, ignore=lambda folder, names: [
        n for n in names if n in (".git", "music") or os.path.join(folder, n) == os.path.join(datapack, "map", "main")])
    label = os.path.join(target, "map", "main", "generated")
    os.makedirs(label)
    for name in (town, "tileset", "zone"):
        shutil.copytree(os.path.join(world, name), os.path.join(label, name))
    for name in ("informations.xml", "start.xml"):
        shutil.copy(os.path.join(world, name), label)
    # its maps use what the generated world has not, the fishing for example
    shutil.copytree(os.path.join(datapack, "map", "main", "test"), os.path.join(target, "map", "main", "test"))
    first = re.search(r"<start\b.*?</start>", start, re.DOTALL).group(0)
    with open(os.path.join(label, "start.xml"), "w", encoding="utf-8") as f:
        f.write(re.sub(r"<start\b.*</start>", lambda _: first, start, flags=re.DOTALL))
    return town


def run(explorer, map2png, datapack, work_dir, website):
    """(passed, detail) of the site generated in work_dir, removed at the end.

    website: root of the web site, its css/ and images/ are what the pages look like."""
    shutil.rmtree(work_dir, ignore_errors=True)
    try:
        site = os.path.join(work_dir, "site")
        staged = os.path.join(work_dir, "datapack")
        town = one_town_datapack(datapack, staged)
        os.makedirs(site)
        made = subprocess.run([explorer, "--datapack=" + staged, "--localpath=" + site, "--map2png=" + map2png],
                              cwd=work_dir, capture_output=True, text=True, timeout=RUN_TIMEOUT)
        if made.returncode != 0:
            return False, f"rc={made.returncode}: " + (made.stdout + made.stderr)[-400:]
        passed, detail = True, town
        for check in (["check-explorer.py", site], ["check-view.py", site, website]):
            checked = subprocess.run([sys.executable, "-B", os.path.join(EXPLORER_DIR, check[0])] + check[1:],
                                     capture_output=True, text=True, timeout=RUN_TIMEOUT)
            passed = passed and checked.returncode == 0
            detail += f", {check[0]}: " + (checked.stdout + checked.stderr).strip()[-600:]
        return passed, detail
    except subprocess.TimeoutExpired as error:
        return False, f"timeout: {error}"
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)
