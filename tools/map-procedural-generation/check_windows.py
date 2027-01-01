"""The windows lit by night: property "lighton" of a tileset, the id of the lit tile in the same sheet."""
import os
import re


def of_tileset(tsx):
    """({tile id: id of its lit tile}, [problem]) of a tileset."""
    with open(tsx, encoding="utf-8") as f:
        text = f.read()
    windows = {int(tile): int(lit) for tile, lit in re.findall(
        r'<tile id="(\d+)"[^>]*>\s*<properties>(?:(?!</properties>).)*?name="lighton" value="(\d+)"', text, re.S)}
    problems = []
    if len(windows) != text.count('name="lighton"'):
        problems.append('a "lighton" is not the id of a tile')
    if windows:
        width, height = [int(re.search(r'<image[^>]*\s%s="(\d+)"' % side, text).group(1)) for side in ("width", "height")]
        count = (width // 16) * (height // 16)
        for tile, lit in sorted(windows.items()):
            if lit >= count or lit in windows:
                problems.append("tile %d: lighton=%d is no lit tile of the sheet" % (tile, lit))
    return windows, problems


def of_map(path, layers, cache, problems):
    """Count of the windows lit on this map; its lights over no window of their own are reported."""
    with open(path, encoding="utf-8") as f:
        sources = [(int(gid), os.path.normpath(os.path.join(os.path.dirname(path), source))) for gid, source in
                   re.findall(r'<tileset firstgid="(\d+)" source="([^"]+)"', f.read())]
    sources.sort(reverse=True)
    lit_gids = {}
    for first, tsx in sources:
        if tsx not in cache:
            cache[tsx], found = of_tileset(tsx) if os.path.exists(tsx) else ({}, [])
            problems.extend((tsx, problem) for problem in found)
        for tile, lit in cache[tsx].items():
            lit_gids.setdefault(first + lit, set()).add(first + tile)
    count = 0
    for lights in layers.get("Lights", []):
        for cell, gid in enumerate(lights):
            if gid in lit_gids:
                count += 1
                if not any(grid[cell] in lit_gids[gid] for name in layers if name != "Lights" for grid in layers[name]):
                    problems.append((path, "lit window over no window, cell %d" % cell))
    return count
