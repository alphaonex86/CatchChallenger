#!/usr/bin/env python3
"""From every start point of a datapack the player can walk away.

On foot and with nothing in the bag (no swim, no lava item, no teleport with a
condition), through the doors, up to the border of a map. A start point closed by a
decoration on the wrong layer looks fine on the screen and locks a new player in.
  datapack_start.py [datapack...]   default: those of the config and the copies of the builds"""
import sys
sys.dont_write_bytecode = True

import importlib.util
import os
import xml.etree.ElementTree as ET

import build_datapacks

CHECKER = os.path.join(build_datapacks.ROOT, "tools", "map-procedural-generation", "check-generated.py")


def load_map_reader():
    spec = importlib.util.spec_from_file_location("check_generated", CHECKER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


READER = load_map_reader()


def gated_layers(datapack):
    """Layers walked on only with an item, water and lava."""
    found = set()
    for node in ET.parse(os.path.join(datapack, "map", "layers.xml")).getroot():
        if node.get("type") == "walkOn" and node.get("item") and node.get("layer"):
            found.add(node.get("layer"))
    return found


class World:
    def __init__(self, root, gated):
        self.root = root
        self.gated = gated
        self.maps = {}

    def load(self, name):
        if name not in self.maps:
            width, height, layers, objects = READER.read_map(os.path.join(self.root, name + ".tmx"))
            if layers is None:
                raise RuntimeError("python zstandard is missing, the maps can't be read")
            for gate in self.gated:
                layers.setdefault("Collisions", []).extend(layers.get(gate, []))
            self.maps[name] = (width, height, layers, objects)
        return self.maps[name]

    def resolve(self, current, target):
        name = os.path.normpath(os.path.join(os.path.dirname(current), target))
        name = name[:-4] if name.endswith(".tmx") else name
        return name if os.path.exists(os.path.join(self.root, name + ".tmx")) else None


def on_border(kind, cells, width, height):
    side = {"border-left": lambda x, y: x == 0, "border-right": lambda x, y: x == width - 1,
            "border-top": lambda x, y: y == 0, "border-bottom": lambda x, y: y == height - 1}.get(kind)
    return side is not None and any(side(x, y) for x, y in cells)


def can_leave(world, start):
    """start = (map, x, y)"""
    todo = [start]
    seen = set()
    while todo:
        name, x, y = todo.pop()
        if (name, x, y) not in seen:
            width, height, layers, objects = world.load(name)
            cells = READER.flood([(x, y)], layers, width, height, READER.ledge_cells(layers, width), False)
            seen.update((name, cx, cy) for cx, cy in cells)
            for obj in objects:
                target = obj["properties"].get("map")
                target = world.resolve(name, target) if target else None
                if target is not None:
                    if on_border(obj["type"], cells, width, height):
                        return True
                    tile = (obj["x"], obj["y"] - 1)
                    near = [tile] + [(tile[0] + dx, tile[1] + dy) for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))]
                    if "x" in obj["properties"] and "y" in obj["properties"] \
                            and not any(key.startswith("condition") for key in obj["properties"]) \
                            and any(cell in cells for cell in near):
                        todo.append((target, int(obj["properties"]["x"]), int(obj["properties"]["y"])))
    return False


def closed_starts(datapack):
    """(start points checked, those the player can't leave)"""
    checked = 0
    closed = []
    gated = gated_layers(datapack)
    mains = os.path.join(datapack, "map", "main")
    for code in sorted(os.listdir(mains)):
        path = os.path.join(mains, code, "start.xml")
        if os.path.exists(path):
            world = World(os.path.join(mains, code), gated)
            for node in ET.parse(path).getroot().iter("map"):
                name = node.get("file")
                start = (name[:-4] if name.endswith(".tmx") else name, int(node.get("x")), int(node.get("y")))
                checked += 1
                if not can_leave(world, start):
                    closed.append(f"{code}/{start[0]} {start[1]},{start[2]}")
    return checked, closed


def datapacks():
    return build_datapacks.config_datapacks() + build_datapacks.copies()


def main():
    failed = False
    for datapack in sys.argv[1:] or datapacks():
        checked, closed = closed_starts(datapack)
        failed = failed or bool(closed) or checked == 0
        print(f"{datapack}: {checked} start point(s), {'closed: ' + ', '.join(closed) if closed else 'all open'}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
