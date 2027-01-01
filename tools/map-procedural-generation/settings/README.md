# Settings: what do I change?

Edit `default/*.ini`, build, run: every line says what it does. To keep your own vision
apart, put only the keys you change in a small file and add it on top:

```
map-procedural-generation --override my-world.ini
```

```ini
; my-world.ini: a wet world of villages hidden in the woods, no cave
[General]
seed=1234
[city]
small\holePercent=35
[road]
region\waterchance=0.6
cave\percent=0
```

| I want... | file | key |
|---|---|---|
| another world | `world.ini` | `seed` |
| a bigger or smaller world | `world.ini` | `mapXCount`, `mapYCount` |
| bigger seas and biomes | `world.ini` | `scale_TerrainMap` lower |
| more towns | `world.ini` | `scale_City` higher |
| an easier or harder world | `world.ini` | `levelmapmin`, `levelmapmax` |
| more forest, desert, snow | `terrain.ini` | `heightmoisurelist` |
| bigger or denser towns | `city.ini` | `holePercent`, `densityPercent`, `minBuilding` |
| other houses in a climate | `city.ini` | `cityStyleTerrains` |
| one given town in one style | `cities-types.ini` | `town=style` |
| wider or tighter roads | `road.ini` | `extraSpacePercentMin`, `Max` |
| another path, or none on some ground | `road.ini` | `pathTerrain`, `pathHiddenOn` |
| more or fewer roads with a path on the ground | `road.ini` | `pathPercent` |
| more, fewer or longer ledges | `road.ini` | `ledge\...` |
| caves | `cave.ini` | `cave\percent`, `cave\maxDepth` |
| ferries or swimming | `water.ini` | `boatPercent` |
| more or fewer flowers and details | `decoration.ini` | `detailPercent` |
| other wild monsters | `monsters.ini` | one block per species |
| shops, faces of the people | `npc.ini` | `shopItems`, `*Skin` |
| names of the towns, lines of the people | `../text/` | `cities.txt`, `dialog.txt` |
| other tiles | `tiles.ini` | technical, only when a tileset changes |
| debug layers and pictures | `debug.ini` | `cityDebug`, `terrainDebug` |

All files of the folder are merged: a key may move to another file, but the same key in two
files is an error. `--config <folder or file>` replaces `default/` for another datapack.
