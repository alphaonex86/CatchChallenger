"""The overworld of a generated label as the PLAYER walks it, for check-generated.py.

The maps joined by their borders are put side by side, then walked from the doors of the
towns. What nobody reaches is filler; what is reached must always have something around."""
import configparser
import os
import re

#what the player sees around them, LoadMapAll::closedSideTiles
FRAME = 8
#share of the walked ground allowed nearer than that to the void: the corners of the
#linked sides, and the towns of the mountain where no wood grows
NEAR_VOID_PERCENT = 3
BORDERS = {"border-left": (-1, 0), "border-right": (1, 0),
           "border-top": (0, -1), "border-bottom": (0, 1)}
STEPS = ((-1, 0), (1, 0), (0, -1), (0, 1))
SETTINGS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "settings", "default")


def setting(name, section, key):
    #strict=False: a section may be written twice in one file, as QSettings reads it
    parser = configparser.ConfigParser(interpolation=None, strict=False, delimiters=("=",),
                                       comment_prefixes=(";",))
    parser.optionxform = str
    parser.read(os.path.join(SETTINGS, name), encoding="utf-8")
    return parser.get(section, key).strip('"')


def neighbours(maps, path):
    out = {}
    for obj in maps[path][3]:
        target = obj["properties"].get("map")
        if obj["type"] in BORDERS and target:
            if not target.endswith(".tmx"):
                target += ".tmx"
            target = os.path.normpath(os.path.join(os.path.dirname(path), target))
            if target in maps:
                out[BORDERS[obj["type"]]] = target
    return out


def layer_cells(maps, places, name):
    cells = set()
    for path, (left, top) in places.items():
        width, _, layers, _ = maps[path]
        for grid in (layers or {}).get(name, []):
            cells.update((left + i % width, top + i // width) for i, gid in enumerate(grid) if gid)
    return cells


def place(maps, links, start):
    places = {start: (0, 0)}
    queue = [start]
    while queue:
        path = queue.pop()
        left, top = places[path]
        for (dx, dy), target in links[path].items():
            if target not in places:
                size = maps[path] if dx + dy > 0 else maps[target]
                places[target] = (left + dx * size[0], top + dy * size[1])
                queue.append(target)
    return places


def walk(maps, places, links, blocked):
    owner = {}
    for path, (left, top) in places.items():
        width, height = maps[path][:2]
        for y in range(top, top + height):
            for x in range(left, left + width):
                owner[(x, y)] = path
    starts = set()
    for path, (left, top) in places.items():
        for obj in maps[path][3]:
            if obj["type"] in ("door", "teleport on push", "teleport on it"):
                for dy in (0, -1):
                    starts.add((left + obj["x"], top + obj["y"] + dy))
    reached = {cell for cell in starts if cell in owner and cell not in blocked}
    queue = list(reached)
    while queue:
        x, y = queue.pop()
        for step in STEPS:
            cell = (x + step[0], y + step[1])
            if cell in owner and cell not in reached and cell not in blocked \
                    and (owner[cell] == owner[(x, y)] or step in links[owner[(x, y)]]):
                reached.add(cell)
                queue.append(cell)
    return owner, reached


def near_void(owner):
    """cells of the maps with void less than FRAME tiles away, corners not counted"""
    near = set()
    for x, y in owner:
        for dx, dy in STEPS:
            if (x + dx, y + dy) not in owner:
                near.update((x - dx * i, y - dy * i) for i in range(FRAME - 1))
    return near


def check_street(path, tmx, world_map, problems):
    """the street of a town is not made of grass where no grass grows"""
    width, height, layers, _ = world_map
    if not layers or "Walkable" not in layers:
        return
    grid = layers["Walkable"][0]
    firsts = [(int(gid), os.path.basename(source)) for gid, source in
              re.findall(r'<tileset firstgid="(\d+)" source="([^"]*)"', tmx)]

    def name(gid):
        first, source = max((f for f in firsts if f[0] <= gid), default=(0, ""))
        return "%s/%d" % (source, gid - first)

    def terrain(key):
        return "%s/%s" % (os.path.basename(setting("tiles.ini", "terrain", key + "\\tsx")),
                          setting("tiles.ini", "terrain", key + "\\tileId"))

    ground = name(max(set(grid) - {0}, key=grid.count))
    street = name(grid[width // 2 + height // 2 * width])
    if ground in (terrain("mountain"), terrain("snow")) and street in (terrain("grass"), terrain("grass2")):
        problems.append((path, "a street of grass (%s) on the mountain or the snow" % street))


def check(maps, problems):
    swimmers = [s.strip() for s in setting("npc.ini", "building", "swimmerSkins").split(",")]
    links = {path: neighbours(maps, path) for path in maps}
    seen = set()
    total = near = 0
    for start in sorted(maps):
        if links[start] and start not in seen:
            places = place(maps, links, start)
            seen.update(places)
            blocked = layer_cells(maps, places, "Collisions")
            water = layer_cells(maps, places, "Water")
            owner, reached = walk(maps, places, links, blocked)
            total += len(reached)
            near += len(reached & near_void(owner))
            for path, (left, top) in places.items():
                name = os.path.basename(path)[:-4]
                if name == os.path.basename(os.path.dirname(path)):
                    check_street(path, open(path, encoding="utf-8").read(), maps[path], problems)
                for obj in maps[path][3]:
                    skin = obj["properties"].get("skin")
                    if obj["type"] == "bot" and skin:
                        cell = (left + obj["x"], top + obj["y"] - 1)
                        where = "%d,%d" % (obj["x"], obj["y"] - 1)
                        if cell not in reached:
                            problems.append((path, skin + " stands where nobody can walk, " + where))
                        if (cell in water) != (skin in swimmers):
                            problems.append((path, skin + (" walks on the water, " if cell in water
                                                           else " swims on the ground, ") + where))
    if total:
        percent = 100.0 * near / total
        print("%.1f%% of the walked ground is less than %d tiles from the void" % (percent, FRAME))
        if percent > NEAR_VOID_PERCENT:
            problems.append((sorted(seen)[0], "the player walks along the void: %.1f%% of the ground,"
                             " %d%% at most" % (percent, NEAR_VOID_PERCENT)))
