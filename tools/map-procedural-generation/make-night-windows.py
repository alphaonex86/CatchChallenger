#!/usr/bin/env python3
"""The windows of the houses, lit: new tiles under the sheets of tileset/building/.

The property "lighton" of a window tile gives the id of its lit tile, always in the same
sheet: the GLASS alone, in the yellow of a lamp, all the rest transparent. The tiles already
in the sheets do not move nor change. Run it after adding a house to WINDOWS, then look at
the picture of --preview and show it to the owner before the commit.

    ./make-night-windows.py [--preview out.png]"""
import sys
sys.dont_write_bytecode = True

import argparse
import colorsys
import importlib.util
import os
import xml.etree.ElementTree as ElementTree

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SHEETS = os.path.join(HERE, "tileset", "building")
TILE = 16
DARK, BRIGHT = (214, 140, 40), (255, 240, 160)

_spec = importlib.util.spec_from_file_location("render_tmx", os.path.join(HERE, "render-tmx.py"))
render_tmx = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(render_tmx)

FLAT_LEFT = [(29, 69, 37, 78), (75, 69, 83, 78), (29, 92, 37, 101), (75, 92, 83, 101)]
PARIS = [(28, 61, 37, 75), (72, 61, 81, 75), (24, 98, 33, 114), (51, 98, 61, 107),
         (79, 98, 88, 114), (24, 133, 33, 149), (79, 133, 88, 149)]
MED_TOP = [(13, 56, 28, 74), (33, 56, 48, 74), (53, 56, 68, 74)]
HEAL_LOW = [(24, 45, 88, 69), (24, 69, 31, 88), (81, 69, 88, 88)]
# template folder: the rectangles holding a window, in pixels (left, top, right, bottom)
WINDOWS = {
    "brown-city/1": [(36, 67, 54, 69)],
    "brown-city/2": [(22, 39, 33, 42), (47, 39, 58, 42), (43, 64, 61, 66)],
    "desert-city/1": [(37, 63, 48, 76), (48, 63, 59, 76)],
    "desert-city/2": [(26, 62, 36, 71), (39, 62, 49, 71), (19, 111, 30, 123), (54, 111, 65, 123)],
    "flat-roof-city/1": FLAT_LEFT,
    "flat-roof-city/2": [(32, 69, 49, 77), (65, 69, 73, 78), (65, 92, 73, 101)],
    "flat-roof-city/3": FLAT_LEFT + [(107, 98, 115, 107), (137, 98, 145, 107),
                                     (107, 124, 115, 133), (137, 124, 145, 133)],
    "flat-roof-city/9": [(12, 47, 20, 53), (36, 47, 44, 53), (60, 47, 68, 53), (12, 63, 20, 69),
                         (36, 63, 44, 69), (60, 63, 68, 69), (6, 96, 23, 107), (57, 96, 74, 107)],
    "gym-building": [(33, 104, 39, 114), (48, 104, 55, 114), (89, 104, 96, 114), (105, 104, 111, 114)],
    "heal-big/1": [(24, 45, 88, 117), (24, 117, 31, 136), (81, 117, 88, 136)],
    "heal-medium/1": HEAL_LOW,
    "heal-small/1": HEAL_LOW,
    "med-city/1": [(41, 56, 56, 74), (61, 56, 70, 65), (16, 89, 25, 103), (30, 89, 39, 103)],
    "med-city/2": [(9, 55, 27, 74), (28, 54, 39, 67), (41, 87, 51, 103), (55, 87, 65, 103)],
    "med-city/3": MED_TOP + [(16, 89, 25, 103), (30, 89, 39, 103)],
    "med-city/4": MED_TOP,
    "paris-city/1": PARIS,
    "paris-city/2": PARIS,
    "red-city/1": [(60, 71, 83, 89)],
    "red-city/2": [(52, 52, 60, 61), (29, 71, 52, 89)],
    "red-city/3": [(29, 54, 51, 59), (59, 54, 85, 64), (59, 76, 85, 88)],
    "red-city/4": [(16, 62, 30, 75), (33, 62, 46, 74), (60, 90, 84, 108)],
    "sea-city/1": [(16, 87, 32, 95)],
    "sea-city/3": [(16, 87, 32, 95), (49, 87, 65, 95), (96, 119, 112, 127)],
    "shop-big": [(84, 59, 105, 69), (9, 110, 46, 125)],
    "shop-small": [(57, 58, 85, 71)],
}


def is_glass(pixel, name):
    """Blue, or the dark opening of a house of the desert."""
    hue, saturation, value = colorsys.rgb_to_hsv(*[c / 255 for c in pixel[:3]])
    if name.startswith("desert-"):
        return saturation < 0.25 and value < 0.4
    low = 0.52 if name == "med-city/2" else 0.47
    return low < hue < 0.66 and saturation > 0.2 and value > 0.3


def house_cells(path):
    """[(sheet, tile id, tile picture)] of each cell, the highest first"""
    root = ElementTree.parse(path).getroot()
    sheets = []
    for node in root.findall("tileset"):
        tsx = os.path.join(os.path.dirname(path), node.get("source"))
        image = ElementTree.parse(tsx).getroot().find("image").get("source")
        sheets.append((int(node.get("firstgid")), os.path.splitext(os.path.basename(tsx))[0],
                       Image.open(os.path.join(os.path.dirname(tsx), image)).convert("RGBA")))
    sheets.sort(key=lambda sheet: sheet[0])
    layers = [layer for layer in root.iter("layer") if layer.get("name") != "Lights"]
    layers.sort(key=lambda layer: layer.get("name") == "WalkBehind")
    width, height = int(root.get("width")), int(root.get("height"))
    cells = {}
    for layer in reversed(layers):
        gids = render_tmx.decode_layer_data(layer.find("data"), width, height)
        for index, gid in enumerate(gids):
            if gid:
                first, name, picture = [sheet for sheet in sheets if sheet[0] <= gid][-1]
                tile = gid - first
                left, top = tile % (picture.width // TILE) * TILE, tile // (picture.width // TILE) * TILE
                cells.setdefault((index % width, index // width), []).append(
                    (name, tile, picture.crop((left, top, left + TILE, top + TILE))))
    return cells, width, height


def glass_of(path, name):
    """{(sheet, tile id): {(x, y): brightness}}, plus the cells for the preview"""
    cells, width, height = house_cells(path)
    glass = {}
    for left, top, right, bottom in WINDOWS[name]:
        for y in range(top, bottom):
            for x in range(left, right):
                for sheet, tile, picture in cells.get((x // TILE, y // TILE), []):
                    pixel = picture.getpixel((x % TILE, y % TILE))
                    if pixel[3] > 0:
                        if pixel[3] == 255 and is_glass(pixel, name):
                            glass.setdefault((sheet, tile), {})[(x % TILE, y % TILE)] = max(pixel[:3])
                        break
    return glass, cells, width, height


def lit(value, low, high):
    share = (value - low) / (high - low) if high > low else 1
    return tuple(round(a + (b - a) * share) for a, b in zip(DARK, BRIGHT)) + (255,)


def add_to_sheet(name, tiles):
    """tiles: {tile id: its glass, lit}. The lit tiles of a run before are replaced."""
    tsx = os.path.join(SHEETS, name + ".tsx")
    root = ElementTree.parse(tsx).getroot()
    image = root.find("image")
    png = os.path.join(SHEETS, image.get("source"))
    sheet = Image.open(png).convert("RGBA")
    columns = sheet.width // TILE
    rows = -(-sheet.height // TILE)
    for node in list(root.findall("tile")):
        properties = node.find("properties")
        for item in list(properties if properties is not None else []):
            if item.get("name") == "lighton":
                rows = min(rows, int(item.get("value")) // columns)
                properties.remove(item)
        if properties is not None and len(properties) == 0:
            root.remove(node)
    first = rows * columns
    out = Image.new("RGBA", (sheet.width, (rows - (-len(tiles) // columns)) * TILE), (0, 0, 0, 0))
    out.paste(sheet.crop((0, 0, sheet.width, min(sheet.height, rows * TILE))), (0, 0))
    nodes = {int(node.get("id")): node for node in root.findall("tile")}
    for index, tile in enumerate(sorted(tiles)):
        lit_id = first + index
        out.paste(tiles[tile], (lit_id % columns * TILE, lit_id // columns * TILE))
        if tile not in nodes:
            nodes[tile] = ElementTree.Element("tile", id=str(tile))
        properties = nodes[tile].find("properties")
        if properties is None:
            properties = ElementTree.SubElement(nodes[tile], "properties")
        ElementTree.SubElement(properties, "property", name="lighton", value=str(lit_id))
    for node in root.findall("tile"):
        root.remove(node)
    root.extend([nodes[tile] for tile in sorted(nodes)])
    image.set("width", str(out.width))
    image.set("height", str(out.height))
    for attribute, value in (("tilecount", out.width // TILE * (out.height // TILE)), ("columns", columns)):
        if root.get(attribute) is not None:
            root.set(attribute, str(value))
    out.save(png, optimize=True)
    ElementTree.indent(root, " ")
    with open(tsx, "w", encoding="utf-8") as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n' + ElementTree.tostring(root, encoding="unicode") + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--preview", help="picture of the houses with their windows lit")
    args = parser.parse_args()
    tiles, houses = {}, []
    for name in sorted(WINDOWS):
        folder = os.path.join(HERE, "template", name)
        path = [os.path.join(folder, f) for f in sorted(os.listdir(folder))
                if f.endswith(".tmx") and not f.startswith("floor")][0]
        glass, cells, width, height = glass_of(path, name)
        values = [value for pixels in glass.values() for value in pixels.values()]
        if not values:
            print(f"{name}: no glass in its rectangles", file=sys.stderr)
            return 1
        for (sheet, tile), pixels in glass.items():
            picture = tiles.setdefault(sheet, {}).setdefault(tile, Image.new("RGBA", (TILE, TILE), (0, 0, 0, 0)))
            for spot, value in pixels.items():
                picture.putpixel(spot, lit(value, min(values), max(values)))
        houses.append((cells, width, height))
    for sheet in sorted(tiles):
        add_to_sheet(sheet, tiles[sheet])
        print(f"{sheet}: {len(tiles[sheet])} window tiles")
    if args.preview:
        out = Image.new("RGBA", (1000, 1000), (40, 50, 90, 255))
        left = top = line = 0
        for cells, width, height in houses:
            if left + width * TILE > out.width:
                left, top, line = 0, top + line, 0
            for (x, y), stack in cells.items():
                for sheet, tile, picture in reversed(stack):
                    spot = (left + x * TILE, top + y * TILE)
                    out.alpha_composite(picture, spot)
                    if tile in tiles.get(sheet, {}):
                        out.alpha_composite(tiles[sheet][tile], spot)
            left, line = left + width * TILE, max(line, height * TILE)
        out.crop((0, 0, out.width, min(out.height, top + line))).resize(
            (out.width * 2, min(out.height, top + line) * 2), 0).convert("RGB").save(args.preview)
    return 0


if __name__ == "__main__":
    sys.exit(main())
