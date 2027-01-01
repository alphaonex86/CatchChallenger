#ifndef LOADMAPALL_H
#define LOADMAPALL_H

#include "../map-procedural-generation-terrain/VoronioForTiledMapTmx.h"
//every pass of the generator draws with customRand("<what for>"), never rand()
#include "../map-procedural-generation-terrain/CustomRand.h"
#include <QDir>
#include <libtiled/map.h>
#include <libtiled/mapobject.h>
#include "../../general/base/cpp11addition.hpp"
#include "../map-procedural-generation-terrain/MapBrush.h"
#include "../map-procedural-generation-terrain/LoadMap.h"
#include "../map-procedural-generation-terrain/znoise/headers/Simplex.hpp"

#include "SettingsAll.h"

#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <vector>
#include <string>
#include <cstdint>

//LoadMapAll::roadData codes of a town: the avenue is walkable (bit 0 set) so the
//entrance pathing checks still pass, but not 1 so no building/bot lands on it
#define CITY_AVENUE_CODE 0x0B
#define CITY_GROVE_CODE 0x06
//tall grass across the way of a road, plain grass once shapeMountainRoad() has run
#define ROAD_GRASS_CROSSING_CODE 0x13

class TerrainFlattener;

class LoadMapAll
{
public:
    enum Orientation : uint8_t
    {
        Orientation_none = 0,//where the target orientation don't matter
        Orientation_top = 1,
        Orientation_right = 2,
        Orientation_bottom = 4,
        Orientation_left = 8
    };
    struct SimplifiedMapForPathFinding
    {
        struct PathToGo
        {
            std::vector<std::pair<Orientation,uint8_t/*step number*/> > left;
            std::vector<std::pair<Orientation,uint8_t/*step number*/> > right;
            std::vector<std::pair<Orientation,uint8_t/*step number*/> > top;
            std::vector<std::pair<Orientation,uint8_t/*step number*/> > bottom;
        };
        std::unordered_map<std::pair<uint16_t,uint16_t>,PathToGo,pairhash> pathToGo;
        std::unordered_set<std::pair<uint16_t,uint16_t>,pairhash> pointQueued;
    };

    struct MapPointToParse
    {
        uint16_t x,y;
    };

    enum CityType
    {
        CityType_small,
        CityType_medium,
        CityType_big,
    };
    struct City
    {
        unsigned int x,y;
        std::string name;
        CityType type;
        std::unordered_map<uint16_t,std::vector<Orientation> > nearRoad;//road number, Orientation
        uint8_t level;
        //element type matched from the surrounding terrain (gym type follows it)
        std::string elementType;
        //visual style group of template/ the filler houses are drawn from
        //("sea-city", "desert-city"...), matched on the surrounding terrain
        std::string style;
        //sea within [water] harbourChunkRadius chunks: its shop sells what the
        //datapack asks for to WALK ON WATER (map/layers.xml monstersCollision
        //layer="Water" type="walkOn" item="N"), else the sea routes that start
        //next door cannot be swum
        bool coastal;
    };
    struct CityInternal
    {
        unsigned int x,y;
        std::string name;
        CityType type;
        std::vector<CityInternal *> citiesNeighbor;
    };
    static std::vector<City> cities;
    //which towns may put to sea ([water] portCityPercent): they are the only ones
    //a shortcut or an extra route may use, and the only ones whose chunk KEEPS its
    //water when the terrain is flattened — a port has to see the sea
    static std::vector<unsigned char> portCity;
    static std::unordered_map<uint16_t,std::unordered_map<uint16_t,unsigned int> > citiesCoordToIndex;
    static uint8_t *mapPathDirection;
    static unsigned int **roadData;
    struct Road
    {
        std::vector<std::pair<uint16_t,uint16_t> > coords;
        bool haveOnlySegmentNearCity;
    };
    static std::vector<Road> roads;
    struct RoadToCity
    {
        Orientation orientation;
        unsigned int cityIndex;
    };
    struct RoadMonster
    {
        uint16_t monsterId;
        uint8_t minLevel;
        uint8_t maxLevel;
        uint8_t luck;
    };
    struct RoadBot
    {
        uint8_t id;
        uint8_t look_at;
        uint8_t skin;
        unsigned int x,y;
    };
    struct RoadIndex
    {
        unsigned int roadIndex;
        std::vector<RoadToCity> cityIndex;
        //monster ref
        uint8_t level;//average zone level

        std::vector<RoadMonster> roadMonsters;
        std::vector<RoadBot> roadBot;
        //chunk converted to a cave (walled corridor, cave encounters)
        bool isCave;
        //chunk of a WATER PATH: a sea channel walled by rock instead of a road.
        //It rides the same graph as a land road (border teleports, level, wild
        //monsters — which come out of the water terrain band by construction),
        //only the painted content differs.
        bool isWater;
        //that channel is CLOSED and crossed by boat: no swimmable corridor, a
        //push-teleport on the boat tile jumps straight to the other shore
        bool isBoat;
    };
    //the two closed chunks a boat crossing joins, and the cities behind them
    struct BoatCrossing
    {
        uint16_t fromX,fromY;
        uint16_t toX,toY;
    };
    static std::vector<BoatCrossing> boatCrossings;
    //ONE water link of the mesh, as it was PLANNED: the chunks it runs through,
    //the land chunk of each group included at both ends, and whether it is a
    //ferry. The sea pass draws the lane on the FINAL map from this, so a lane
    //always starts and ends where the player can walk in.
    struct WaterRoute
    {
        std::vector<unsigned int> chunks;//chunkX+chunkY*mapXCount, land ends included
        bool isBoat;
    };
    static std::vector<WaterRoute> waterRoutes;
    //where each boat chunk moored its boat, and the teleport object waiting for
    //the far shore's cell: a crossing can only be wired once BOTH are painted
    static std::map<std::pair<uint16_t,uint16_t>,std::pair<uint8_t,uint8_t> > boatLandingCells;
    //ONE PER QUALIFYING SHIP TILE: the player boards where they stand, so every
    //tile of the boat with ground beside it carries the push-teleport
    static std::map<std::pair<uint16_t,uint16_t>,std::vector<Tiled::MapObject*> > boatTeleportObjects;
    //second pass: point each boat teleport at the cell the other shore moored on
    static void wireBoatCrossings();
    //plan of one cave chunk, decided at selection time: the chunk qualifies only
    //when its road connections are SEPARATED by the natural terrain (cliffs) so
    //the cave cannot be bypassed; each side enters through a mouth placed ON the
    //cliff collision line and lands on its own floor (crossing may require going
    //deeper through the stairs)
    struct CavePlanSide
    {
        uint8_t used;//0 = side absent or no mouth found
        uint8_t mouthKind;//1 = cliff faces bottom (entranceTile), 2 = cliff faces top (entranceTopTile)
        //1 = the mouth is a small ROCK OUTCROP standing in the pocket (flat
        //terrain, no cliff near); 0 = the mouth is embedded in the pocket wall
        uint8_t outcrop;
        uint8_t mouthX,mouthY;//overworld mouth, chunk-local tiles (on the cliff collision)
        uint8_t landX,landY;//overworld cell in front of the mouth (exit landing)
        uint8_t floor;//interior floor this side connects to
        uint8_t exitX,exitY;//interior exit cell on the ring line (floor frame)
        uint8_t exitLandX,exitLandY;//interior cell in front of the exit (entry landing)
    };
    struct CavePlan
    {
        uint8_t depth;
        std::vector<std::pair<uint8_t,uint8_t> > stairCells;
        CavePlanSide sides[4];//side order: left,right,top,bottom
    };
    static std::map<std::pair<uint16_t,uint16_t>,CavePlan> cavePlans;
    //tiles between the border and the front of the mouth
    static int caveApproachDepth(const SettingsAll::SettingsExtra &setting,const CavePlanSide &planSide,
                                 const unsigned int &side);
    static bool insideCavePocket(const SettingsAll::SettingsExtra &setting,const unsigned int &chunkX,
                                 const unsigned int &chunkY,const unsigned int &localX,const unsigned int &localY);
    static std::unordered_map<uint16_t,std::unordered_map<uint16_t,RoadIndex> > roadCoordToIndex;
    struct Zone
    {
        std::string name;
    };
    static std::unordered_map<std::string,Zone> zones;

    struct RoadMountain
    {
        QString terrain;
        QString layer;
        QString tile;
        QString tsx;
    };
    static RoadMountain mountain;
    static std::vector<Tiled::Tile*> mountainTiles;//the pieces of a cliff, see borderTileIndex

    //A building template is a FOLDER of template/: one exterior tmx (the facade
    //brushed on the city ground) plus its floor-N.tmx interiors and their
    //floor-N.xml content skeleton. A group holds one folder per variant
    //("sea-city/1".."sea-city/7"), or the files directly when it has a single
    //variant ("shop-small"). Groups are discovered on disk, never hard-coded.
    struct BuildingVariant
    {
        std::string folder;//"sea-city/1/", under template/
        std::string exterior;//"building-house": the exterior tmx base name
        MapBrush::MapTemplate mapTemplate;
        std::string facade;//the tiles of the exterior: several variants may look the same
        //door wiring, template-local tiles. doorX/doorY is the doorstep CELL the
        //player stands on (the engine door tile is the collision one above it),
        //spawnX/spawnY where they land inside floor-0.
        unsigned int doorX,doorY;
        unsigned int spawnX,spawnY;
    };
    //template/<group>/how-use.ini — how often an OPTIONAL template is used. Absent
    //file = the group is not spawned on its own (it is picked by name, like
    //heal-small or desert-market).
    //  [use]
    //  mapPercent=10   ; chance this template is used at all on an eligible map
    //  min=1           ; how many copies when it IS used
    //  max=3
    //  terrains="grass;sand" ; optional, empty = any terrain
    //  cityTypes=big,medium  ; optional, empty = any city size
    //A list is separated by ";" or ",". A ";" MUST be inside quotes, like the
    //lists of the settings: QSettings reads an unquoted one as the start of a
    //comment and the rest of the line is lost (said aloud, never silently).
    //One "terrains" entry is a terrain name, or "<terrain>-><neighbour>": the
    //ground must be <terrain> AND touch <neighbour>. The list is an OR, so
    //  terrains="sand->water;sand->grass;grass"
    //means sand by the water, OR sand by the grass, OR grass anywhere. A name
    //matches as a PREFIX of the [terrain] names, so "sand" also covers "sand2".
    struct TerrainRule
    {
        std::string terrain;
        std::string neighbour;//empty = no adjacency asked
    };
    struct TemplateUse
    {
        bool valid;//false = no how-use.ini, the group is never spawned on its own
        unsigned int mapPercent;
        unsigned int minCount,maxCount;
        std::vector<TerrainRule> terrains;
        std::vector<std::string> cityTypes;
        bool alongStreet;//lined up along the streets of a town instead of anywhere
        bool streetFront;//its whole foot just above a street of the town, facing it
        //customRand() stream of THIS template: its own how-use.ini path relative
        //to the binary ("template/sea/cargo-ship/how-use.ini"). Not a literal, but
        //still a fixed IDENTITY — one asset on disk, one stream — which is the
        //point: dropping a new template folder in must not shift what the ones
        //already there roll. A shared stream made every optional template of the
        //run move as soon as one more was scanned before it.
        std::string reason;
    };
    struct BuildingGroup
    {
        std::string name;
        std::vector<BuildingVariant> variants;
        TemplateUse use;
    };
    //read template/<folder>/how-use.ini; use.valid stays false when it is absent
    static TemplateUse readTemplateUse(const QString &folderPath);
    //footX,footY: the bottom left cell of a template
    static bool standsAboveStreet(const unsigned int * const map,const int mapWidth,const int mapHeight,
                                  const int footX,const int footY,const int width);
    //Roll how-use.ini for one map: 0 when the template is not used here, else the
    //number of copies to try. seedText makes it deterministic per map+template.
    static unsigned int templateUseCount(const TemplateUse &use);

    //Which building group plays a ROLE for a town, style FIRST then size:
    //  market+heal: <stem>-market-heal (ONE building for both)
    //            -> <stem>-market      + <stem>-heal
    //            -> <stem>-market-<size> + <stem>-heal-<size>
    //            -> shop-<size>        + heal-<size>
    //  gym:         <stem>-gym         -> gym-building
    //where <stem> is the city style folder without its "-city" suffix
    //("desert-city" -> "desert"). Nothing to declare: the folders are looked up on
    //disk, so dropping template/desert-market/ in is all it takes.
    struct CityBuildingSet
    {
        BuildingGroup *market;
        BuildingGroup *heal;
        //market==heal: ONE building holds both the shop and the heal bot (its
        //floor-N.xml skeleton carries a shop step AND a heal step)
        bool marketHealCombined;
        BuildingGroup *gym;
        //<stem>-special-building, spawned per its how-use.ini; NULL when absent
        BuildingGroup *special;
    };
    static CityBuildingSet cityBuildingSet(const std::string &style, const std::string &sizeSuffix);
    //style stem of a city style folder: "desert-city" -> "desert"
    static std::string cityStyleStem(const std::string &style);
    //cities-types.ini next to the binary: "<city name>=<style folder>" forces the
    //house style of that town (the terrain match is only a default). Loaded once.
    static void loadCityStyleOverrides();
    //the forced style of a city, empty when the file has no line for it
    static std::string cityStyleOverride(const std::string &cityName);
    //template/on-<what>/<name>/ : a DECORATION brushed as often as its OWN
    //how-use.ini says (per variant, not per group). It is NOT a building: no door
    //is wired, no interior is written, it is only brushed. Discovered on disk like
    //everything else, nothing to declare.
    //<what> is either:
    //  walkable — the GENERIC one: any cell the player can stand on, whatever the
    //             terrain (a Walkable tile, no Collisions, no WalkBehind). The
    //             decoration may well BE a collision itself (a tree trunk): what
    //             must be free of collision is the ground it is planted on.
    //  a [terrain] name — on-grass, on-water, on-mountain, on-sand, on-snow...:
    //             every cell of the footprint must be painted with that terrain
    //             (that is how a decoration goes on the WATER, where nothing walks).
    //In both cases the how-use.ini "terrains=" rules narrow it further.
    struct DecorationVariant
    {
        std::string folder;//"on-walkable/tree/big"
        MapBrush::MapTemplate mapTemplate;
        TemplateUse use;
    };
    struct DecorationGroup
    {
        //"walkable" = anyWalkable, else a [terrain] name: "grass", "water"...
        std::string terrain;
        bool anyWalkable;
        std::vector<DecorationVariant> variants;
    };
    static std::vector<DecorationGroup> decorationGroups;
    static QStringList decorationFolders(const QDir &groupDir);
    static void scanDecorationTemplates(Tiled::Map &worldMap,const unsigned int mapWidth,const unsigned int mapHeight);
    //brush the decorations of every chunk, on the cells that match.
    //Runs BEFORE the vegetation so a decoration can mask the trees off itself.
    static void addTerrainDecorations(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //the windows lit by night: their tile "lighton" (see litTile) into the layer "Lights"
    static void lightWindows(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //the tile of the same tileset to draw over this one by night, NULL if it gives no light
    static Tiled::Tile *litTile(const Tiled::Tile * const tile);
    //the tiles a [terrain] name paints with, for the terrain match above
    static std::set<Tiled::Tile*> terrainTiles(const std::string &terrainName);
    //Tile -> [terrain] name, for "terrains=" of how-use.ini. The BORDER band of a
    //zone is drawn with the transition tiles of the terrain it belongs to, so
    //those count as that terrain too, else two zones would never look adjacent.
    static std::map<const Tiled::Tile *,std::string> terrainNameByTile();
    //a "terrains=" keyword against a [terrain] name: prefix match, so the single
    //keyword "sand" covers both the "sand" and the "sand2" terrains
    static bool terrainKeywordMatch(const std::string &terrainName,const std::string &keyword);

    static std::map<std::string,BuildingGroup> buildingGroups;
    //the discovered "*-city" style groups, in scan order
    static std::vector<std::string> cityStyles;
    static int botId;

    //one inline <bot> definition is emitted per bot, as a direct child of the
    //map's own sibling .xml — that is the ONLY place the engine reads bots from
    //(Map_loader.cpp), matched to the .tmx bot object by its integer id.
    enum BotKind : uint8_t
    {
        BotKind_text=0,
        BotKind_heal=1,
        BotKind_shop=2,
        BotKind_fight=3,
        BotKind_leader=4
    };
    static QString botStepXml(const unsigned int &id, const BotKind &kind, const std::string &name,
                              const QString &lookAt, const SettingsAll::SettingsExtra &setting,
                              const std::vector<RoadMonster> &monsterPool, const uint8_t &level,
                              const std::string &gymTypeName, const std::vector<std::string> &gymTypeMonsters);
    //lowercase monster name when configured ([wildMonsters] <id>\name), else the id
    static QString monsterRef(const uint16_t &monsterId, const SettingsAll::SettingsExtra &setting);
    //=== LoadMapLayout.cpp ===
    //index in a 12-tile border list (8 sides then 4 inner corners) from the
    //neighbours that are OUTSIDE the zone (1,2,4 / 8,16 / 32,64,128); -1 = none
    static int borderTileIndex(const unsigned int &outside);
    //world cells nothing may be put on later (road path, ledges, groves)
    static std::vector<bool> keepClear;
    static void markKeepClear(const Tiled::Map &worldMap,const unsigned int &x,const unsigned int &y);
    static bool isKeptClear(const Tiled::Map &worldMap,const unsigned int &x,const unsigned int &y);
    //the 2-tile wide way joining the borders of a road chunk; false when a border is not reached
    static bool routeRoadPath(const Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                              const SettingsAll::SettingsExtra &setting,std::vector<unsigned char> &path);
    static void drawnRoadPaths(const SettingsAll::SettingsExtra &setting,std::vector<bool> &drawn);
    static void plainRoadPath(const unsigned int &chunkX,const unsigned int &chunkY,const SettingsAll::SettingsExtra &setting,
                              const std::vector<bool> &drawn,std::vector<unsigned char> &path);
    static void paintRoadPath(Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                              const SettingsAll::SettingsExtra &setting,const LoadMap::Terrain &terrain,
                              const std::set<const Tiled::Tile *> &hiddenOn,
                              const std::vector<unsigned char> &path);
    //one-way lines across the road, open only where the path goes; returns how many
    static unsigned int addRoadLedges(Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                                      const SettingsAll::SettingsExtra &setting,Tiled::Tile * const ledgeTile,
                                      const std::vector<unsigned char> &path);
    //give rigid blocks of the free town ground back to the vegetation pass
    static void addCityGroves(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    static void shapeMountainRoad(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                                  const unsigned int &chunkX,const unsigned int &chunkY);
    //only what a full side x side square covers stays solid, outside the map counts as solid
    //one of the houses whose facade this town shows the least
    static const BuildingVariant &leastSeenHouse(const BuildingGroup &group,std::map<std::string,unsigned int> &facadeUse,
                                                 const char * const reason);
    static void keepThickBlocks(std::vector<unsigned char> &solid,const int width,const int height,const int side);
    static bool monsterFitsLevel(const uint16_t &monsterId,const uint8_t &level,const SettingsAll::SettingsExtra &setting);
    static std::string encounterXml(const std::string &tag,const std::vector<RoadMonster> &monsters,
                                    const SettingsAll::SettingsExtra &setting);
    //the <water> block of a chunk holding water, empty otherwise
    static std::string waterEncounterXml(const Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                                         const uint8_t &level,const SettingsAll::SettingsExtra &setting);

    static bool isCaveChunk(const unsigned int &x, const unsigned int &y);
    //interior map base name of a cave chunk, e.g. "2-cave" (same folder as the chunk)
    static std::string caveInteriorBaseName(const unsigned int &x, const unsigned int &y);
    //paint the cave corridor over the chunk region of the WORLD map and write it as
    //the separate <chunk>-cave.tmx interior (type=cave, encounters + trainers);
    //call AFTER the natural overworld chunk has been saved — the region is consumed
    static bool writeCaveInterior(Tiled::Map &worldMap,
                                  const unsigned int &chunkX, const unsigned int &chunkY,
                                  const unsigned int &singleMapWidth, const unsigned int &singleMapHeight,
                                  const RoadIndex &roadIndex, const SettingsAll::SettingsExtra &setting,
                                  const std::string &overworldFile, const std::string &zoneName);
    //recolor the gym tileset blue parts with each gym type color and write
    //gym-<type>.png/.tsx into dest/map/tileset/ (the lower sprite parts sit exactly
    //128px below their position in the building and act as the recolor mask)
    static void generateGymTilesets(const SettingsAll::SettingsExtra &setting);
    //avenue/plaza ground derived from a city template tmx: Walkable fill tile +
    //OnGrass 3x3 border ring, translated to WORLD tileset cells
    struct CityGround
    {
        Tiled::Cell fill;
        Tiled::Cell border[3][3];//[y][x], center unused
        bool valid;
    };
    //one avenue ground per city SIZE (index = CityType)
    static CityGround cityGround[3];
    //one per [building] streetTerrains rule, wins over the one of the size
    static std::vector<CityGround> streetGround;
    //the rule of that terrain, -1 = none
    static int streetRule(const SettingsAll::SettingsExtra &setting,const std::string &terrain);
    //The HOLE a town is laid out in: the centered part of its chunk that holds the
    //avenue and every building, in chunk-local tiles. Everything outside stays
    //natural terrain and keeps its vegetation, which is what makes a small town
    //read as a town instead of a building lost in an empty field.
    //Pure function of the city size and the settings, so every pass (placement,
    //vegetation mask, debug overlay) agrees without storing anything.
    struct CityHole
    {
        unsigned int x,y,width,height;
    };
    static CityHole cityHole(const CityType &type,const unsigned int &mapWidth,const unsigned int &mapHeight,
                             const SettingsAll::SettingsExtra &setting);
    //Mark every city hole in MapBrush::mapMask, right after the mask is created and
    //BEFORE the terrain transitions run. That one mask drives three passes: the
    //outer-border pass then draws no mountain COLLISION ridge across the town
    //square (which is what refused every building lot), the transition pass leaves
    //the flattened ground alone, and the vegetation pass plants no tree inside.
    //Outside the hole nothing is masked, so the town keeps its natural tree frame.
    static void maskCityHoles(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting);
    //tiles of vegetation kept between the hole and the chunk border, always
    //(a town with trees right up against its border reads as a clearing)
    static const unsigned int cityHoleBorderRing=5;
    //city sign cells: re-asserted AFTER vegetation so a tree canopy (WalkBehind)
    //or any later decoration can never hide a sign
    struct CitySign
    {
        unsigned int x,y;
        Tiled::Cell cell;
    };
    static std::vector<CitySign> citySigns;
    static void reassertCitySigns(Tiled::Map &worldMap);
    //keep the later vegetation brush off a cell that must stay visible
    static void maskVegetationAround(Tiled::Map &worldMap, const unsigned int &tileX, const unsigned int &tileY,
                                     const int radius);
    //world-tile footprints of the placed city buildings: the avenue/path paint
    //must NEVER overwrite a building tile
    struct BuildingRect
    {
        unsigned int x,y,w,h;
        bool alwaysLit;//open by night: the heal, the shop, the gym
    };
    static std::vector<BuildingRect> cityBuildingRects;

    //Salt every customRand() stream for a CHUNK-LOCAL pass, from the world seed
    //and the chunk coordinates, and reset their counters. Every chunk then draws
    //from its OWN stream: changing how many random numbers one chunk consumes (a
    //new feature, a reordered block) can no longer shift the content of every
    //other chunk of the world, so a diff stays readable and a regression stays
    //local.
    //ONLY for passes whose result depends on that chunk alone. The height /
    //moisure / voronoi noise is global by construction and keeps the single
    //global sequence — reseeding it per chunk would tile the world.
    //pass distinguishes the successive passes over the same chunk, so pass N+1
    //does not replay the numbers pass N already drew.
    enum ChunkPass : uint8_t
    {
        ChunkPass_roadContent=1,//generateRoadContent: zones, buildings, caves plan
        ChunkPass_roadPaint=2,//addRoadContent: ground paint, ledges, bots
        ChunkPass_townsfolk=3,//addCityTownsfolk
        ChunkPass_caveInterior=4,//writeCaveInterior
        ChunkPass_chunkBots=5,//emitRoadBotsForChunk
        ChunkPass_decoration=6,//addTerrainDecorations
        ChunkPass_sea=7,//addSeaContent: the islets of a lane
        ChunkPass_seaContent=8,//addSeaContent: sea decorations, their bot, swimmers
        ChunkPass_groves=9,//addCityGroves
        ChunkPass_waterEncounter=10,//waterEncounterXml
        ChunkPass_roadPath=11,//drawnRoadPaths
        ChunkPass_windows=12//lightWindows
    };
    static void seedChunk(const unsigned int &seed, const unsigned int &chunkX, const unsigned int &chunkY,
                          const ChunkPass &pass);

    //Label of a chunk in the debug "Chunk" object layer of all.tmx: the REAL name
    //the chunk is kept under (the city, the road and its step, the cave), not the
    //"x,y" grid coordinates — those are already readable from the polygon.
    //Empty string when no map is written for that chunk.
    static std::string chunkDebugName(const unsigned int &x, const unsigned int &y);

    //WALKABILITY GUARD, run on the finished world before a single map is written.
    //Two things a generated world must never ship:
    // 1) a chunk whose border openings are not all reachable from one another —
    //    the player walks in through one side and cannot leave through the other,
    //    which cuts the world graph in two;
    // 2) a building door the player cannot reach — the doorstep must be in the
    //    BIGGEST walkable component of its chunk, the one the borders open on.
    //Walkable follows the engine: a cell is blocked when ANY layer named
    //Collisions holds a tile (they are OR-merged, Map_loaderMain.cpp); water and
    //ledges are passable (walkOn / one-way jumps).
    //Every problem of the whole world is collected so one run reports them all.
    //Returns false when the world must not be written.
    static bool checkWalkability(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting,
                                 std::vector<std::string> &errors);
    //NO ISOLATED MAP: flood the chunk graph — every pair of chunks joined by a
    //border teleport, plus every boat crossing — from the chunk of the first
    //start city. A written map the player can never reach is a broken world, so
    //the ones that are not reachable are reported and nothing is generated.
    //This is what makes "go to any map from any map, walking or from water" a
    //guarantee instead of an intention.
    static bool checkNoIsolatedMap(const SettingsAll::SettingsExtra &setting,
                                   std::vector<std::string> &errors);

    //WATER BODIES: connected components of the Water layer over the whole world.
    //A component holding at least [water] seaMinTiles cells is a SEA — big enough
    //to sail, and the only kind a water path is ever routed on. Anything smaller
    //is a LAKE: a pond in a field must not become a shipping lane.
    struct WaterBody
    {
        //64 bit: a world of 65536x65536 tiles overflows a 32 bit count, and a
        //silently wrapped size would call an ocean a puddle
        uint64_t size;
        bool isSea;
        //bounding box in world tiles, and one cell known to belong to it
        unsigned int minX,minY,maxX,maxY;
        unsigned int seedX,seedY;
    };
    static std::vector<WaterBody> waterBodies;
    //world-sized, waterNoBody on land: which body a tile belongs to
    static std::vector<uint16_t> waterBodyOfTile;
    //A COUNT OF TILES, as a human reads it: 254 tiles, 42k tiles, 52M tiles,
    //444G tiles. A raw 690208 says nothing at a glance.
    static std::string tileCountText(const uint64_t &count);
    enum : uint16_t { waterNoBody=0xFFFF };
    static void detectWaterBodies(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting);
    //[General] terrainDebug: Object layer "Terrain" with the OUTLINE polygon of
    //every sea and lake, named with its kind and size
    static void addDebugWaterBodies(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting);
    //WATER PATHS: sea routes joining coastal towns, registered in the SAME graph
    //as the land roads (mapPathDirection). The chunk grouping, the city links,
    //the levels, the wild monsters (which come out of the WATER terrain band by
    //construction), the border teleports and the minimap then all come for free;
    //only the painted content differs. Called from addCity, right before the road
    //grouping — that is the last moment the graph can still be changed.
    //A route may be the ONLY way to a town: the no-isolated-map check is what
    //guarantees the world stays whole, not the land network.
    static void addWaterPaths(const unsigned int mapXCount,const unsigned int mapYCount,
                              const unsigned int singleMapWidth,const unsigned int singleMapHeight,
                              const unsigned int worldWidth,
                              const SettingsAll::SettingsExtra &setting,
                              std::vector<std::pair<uint16_t,uint16_t> > &waterChunks,
                              std::vector<std::pair<uint16_t,uint16_t> > &boatChunks);
    static void linkChunkToNeighbour(const unsigned int &from,const unsigned int &to,
                                     const unsigned int &mapXCount);
    //stamp a rectangle of tiles from "tsx/id,width,height" (a sprite stored as a
    //block of the sheet), only where the destination is free WATER
    static void stampTileRect(Tiled::Map &worldMap,Tiled::TileLayer *layer,const QString &description,
                              const unsigned int &tileX,const unsigned int &tileY,
                              Tiled::TileLayer *waterLayer);

    //THE SEA, drawn ON THE WHOLE WORLD AT ONCE — the coast does not stop at a
    //chunk border, so neither may the rock that closes it. One pass, run after
    //the roads and the towns are painted and before anything grows:
    // 1) THE BEACH. The player can only enter the water where the shore is
    //    walkable, and may then swim [water] beachMin..beachMax tiles from it.
    //    That band is what they are allowed; the rock line is drawn on the water
    //    cells just outside it, so it follows the coast, wanders, and ends
    //    against the first cliff the beach dies on.
    // 2) THE LANES of the swimmable routes: the cheapest way from the beach of
    //    one end to the beach of the other, through the chunks the route was
    //    planned on, widened to a channel. A cell the way has to cut through
    //    (a cliff, a tree) is opened like a road corridor — whole plants only.
    // 3) THE HARBOURS of the boat crossings: the basin stays open water so the
    //    ship has room, and the sides no map lies behind are closed by a rock
    //    line boatBorderMin..boatBorderMax tiles inside the map border.
    // 4) the boat itself, moored along the shore with its push-teleport, the
    //    template/sea decorations, the islets and the swimmers.
    static void addSeaContent(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //filled by addSeaContent: where the player may swim, and the rock that closes
    //it. World sized, one byte per tile. carveChunkCorridor must never open a
    //wall cell — a repair through it would let the player into the open sea.
    static std::vector<unsigned char> seaAllowedCells;
    static std::vector<unsigned char> seaWallCells;
    //template/sea/<name>/: a decoration brushed on the water of a swimmable route
    //(how-use.ini says how often), with a fight bot next to it
    static std::vector<DecorationVariant> seaDecorations;
    static void scanSeaTemplates(Tiled::Map &worldMap,const unsigned int mapWidth,const unsigned int mapHeight);
    //THE ROCK, drawn LAST: once the vegetation is down and the walkability
    //repairs are over. One tile in the water against a shore the player can
    //really stand on (no collision, and a way leads there), plus the frame of
    //the water they may use. A shore under a tree is no shore and gets nothing.
    static void closeSeaAccess(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //LoadMapCheck.cpp, the finished world as the player walks it
    static void readWorldCells(const Tiled::Map &worldMap,std::vector<unsigned char> &water,
                               std::vector<unsigned char> &blocked);
    //tiles between a cell and the nearest side of its map no map is linked behind, 0 = on it
    static unsigned int closedSideDistance(const SettingsAll::SettingsExtra &setting,
                                           const unsigned int &x,const unsigned int &y);
    //from every town, crossing linked sides only; swimmable empty = all the water is
    static void playerReachableCells(const SettingsAll::SettingsExtra &setting,
                                     const std::vector<unsigned char> &water,
                                     const std::vector<unsigned char> &blocked,
                                     const std::vector<unsigned char> &swimmable,
                                     std::vector<unsigned char> &reached);
    //depth of that frame: what the player sees beyond their way is the wood, never the void
    static const unsigned int closedSideTiles=8;
    //the trees may grow again along the sides no map is linked behind: the open ground
    //of a map ends on its forest, never on nothing
    static void growClosedSides(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //a wood is a BLOCK: ground too narrow for two trees each way stays open, no lone tree
    static void dropThinWoods(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //a clearing nobody can walk to is a hole in the wood: given back to the trees
    static unsigned int fillUnreachableGround(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //the plain behind the cliffs: no road, no square, and no tree to close it. Open ground
    //for the engine, never a way for the player
    static bool isBehindCliff(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                              const unsigned int &x,const unsigned int &y);
    //the notch of a repair may come out on that plain: a cliff again along it
    static unsigned int closeCliffs(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting);
    //the reached cells only stopped by the edge of their map; returns how many are reached
    static unsigned int borderLeaks(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                                    std::vector<unsigned int> &leaks);
    static bool checkMapBorders(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                                std::vector<std::string> &errors);
    //GUARD: no way out into the open sea. Flooded from the towns the way the
    //player moves, on the FINAL map.
    static bool checkSeaClosed(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                               std::vector<std::string> &errors);

    static void addDebugCity(Tiled::Map &worldMap, unsigned int mapWidth, unsigned int mapHeight);
    //[General] cityDebug: Object layer "City" with the hole polygon of every town
    //and a ONE LINE label (name, size, level, type, style, hole, density, buildings)
    static void addDebugCityLimits(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting);
    //buildings really placed in each city, filled by the city pass, read by the
    //debug overlay (index = city index)
    static std::vector<unsigned int> cityBuildingCount;
    static std::vector<unsigned int> cityBuildingArea;
    static void addCity(Tiled::Map &worldMap, const Grid &grid, const std::vector<std::string> &citiesNames,
                        const unsigned int &mapXCount, const unsigned int &mapYCount,
                        const unsigned int &maxCityLinks, const unsigned int &cityRadius,
                        const Simplex &levelmap, const float &levelmapscale, const unsigned int &levelmapmin, const unsigned int &levelmapmax,
                        const SettingsAll::SettingsExtra &setting);
    //Declare one FLAT zone per city to the terrain shaper: a town cut in half by
    //two terrains looks wrong, so the height/moisure noise of its chunk is forced
    //to the DOMINANT terrain already found there (water excluded, a town is on
    //land) and ramps back to the natural noise outside over [city] flattenFalloff
    //tiles. Every Voronoi zone painting inside the shape is bound to it, so no
    //seam survives. Must run AFTER addCity (it needs the city list) and BEFORE the
    //terrain is drawn.
    static void addCityFlatZones(TerrainFlattener &flattener,const unsigned int worldWidth,const unsigned int worldHeight,
                                 const SettingsAll::SettingsExtra &config);
    static bool haveCityEntryInternal(const std::unordered_map<uint32_t,std::unordered_map<uint32_t,CityInternal *> > &positionsAndIndex,
                              const unsigned int &x, const unsigned int &y);
    static bool haveCityEntry(const std::unordered_map<uint16_t, std::unordered_map<uint16_t, unsigned int> > &positionsAndIndex,
                              const unsigned int &x, const unsigned int &y);
    static bool haveCityPath(const std::unordered_map<uint32_t,std::unordered_map<uint32_t,std::unordered_map<uint32_t,std::unordered_set<uint32_t> > > > &resolvedPath,
                                  const unsigned int &x1, const unsigned int &y1,
                                  const unsigned int &x2, const unsigned int &y2);
    static Orientation reverseOrientation(const Orientation &orientation);
    static std::string orientationToString(const Orientation &orientation);
    static void loadMapTemplate(const char * folderName,MapBrush::MapTemplate &mapTemplate,const QString& fileName,const unsigned int mapWidth,const unsigned int mapHeight,Tiled::Map &worldMap);
    //discover every building template group of template/ and load its variants
    //(exterior + interiors), staging their tilesets into dest/map/tileset/ and
    //wiring the door/exit objects. Called once before the city pass.
    static void scanBuildingTemplates(Tiled::Map &worldMap,const unsigned int mapWidth,const unsigned int mapHeight);
    //Validate the INPUT templates before a single file is written. Only the defects
    //nobody can repair without knowing the author's intent land here; every error is
    //collected so one run reports them all. Returns false when generation must stop.
    static bool precheckTemplates(std::vector<std::string> &errors);
    //NULL when the group does not exist on disk
    static BuildingGroup *buildingGroup(const std::string &name);
    //copy a tileset (tsx + its image) used by a template into dest/map/tileset/
    //so the generated datapack is self contained, and return the world instance
    static Tiled::SharedTileset stageTemplateTileset(Tiled::Map &worldMap,const QString &tsxPath);
    //compute the doorstep/spawn cells and create the missing door (exterior) and
    //exit (floor-0) objects: a template only has to draw the building
    static void wireBuildingDoors(BuildingVariant &variant);
    //<bot> definitions of one interior floor, rebuilt from the template's
    //floor-N.xml SKELETON (bot ids, step ids and step types are kept, every
    //content is regenerated for this city: texts, shop products, fight teams)
    //injectedBots receives the bot objects the generator ADDED to the shared
    //template (the extra gym trainers): the caller removes them once the map is
    //written, so the template stays as the author drew it
    static QString interiorBotXml(const BuildingVariant &variant,const std::string &floorName,
                                  const std::string &destinationFile,
                                  Tiled::Map *floorMap,const BotKind &kind,const City &city,
                                  const SettingsAll::SettingsExtra &setting,
                                  const std::vector<RoadMonster> &monsterPool,const uint8_t &level,
                                  const std::string &gymTypeName,const std::vector<std::string> &gymTypeMonsters,
                                  std::vector<Tiled::MapObject*> &injectedBots);
    //fight step content shared by the gym trainers and the in-house trainers
    static QString fightStepXml(const unsigned int &stepId,const bool &leader,
                                const SettingsAll::SettingsExtra &setting,
                                const std::vector<RoadMonster> &monsterPool,const uint8_t &level,
                                const std::string &gymTypeName,const std::vector<std::string> &gymTypeMonsters,
                                const QString &startText,const QString &winText);
    //write the npc text slots collected during the generation, so npcfill.py can
    //regenerate every line with the local LLM
    static void writeNpcSlots(const SettingsAll::SettingsExtra &setting);
    static void addMapChange(Tiled::Map &worldMap, const unsigned int &mapXCount, const unsigned int &mapYCount);
    static std::string getMapFile(const unsigned int &x, const unsigned int &y);
    static std::string lowerCase(std::string str);
    static void deleteMapList(MapBrush::MapTemplate &mapTemplatebuilding);
    static std::vector<Tiled::MapObject*> getDoorsListAndTp(Tiled::Map * map);
    static void addBuildingChain(const std::string &baseName, const std::string &description, const MapBrush::MapTemplate &mapTemplatebuilding, Tiled::Map &worldMap, const uint32_t &x, const uint32_t &y, const unsigned int mapWidth, const unsigned int mapHeight,
                                 const std::pair<uint8_t,uint8_t> pos, const City &city, const std::string &zone,
                                 const BotKind &botKind, const SettingsAll::SettingsExtra &setting,
                                 const std::vector<RoadMonster> &monsterPool, const uint8_t &level,
                                 const std::string &gymTypeName, const std::vector<std::string> &gymTypeMonsters,
                                 const BuildingVariant &variant);

    /**
     * @brief addRoadContent Populate road between the city
     * @param worldMap The world map
     */
    static void generateRoadContent(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting);
    static void addRoadContent(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting);
    static void cleanRoadPath(unsigned int *map, unsigned int width, unsigned int height);
    static bool checkPathing(unsigned int * map, unsigned int width, unsigned int height, unsigned int sx, unsigned int sy, unsigned int dx, unsigned int dy);
    static QString emitRoadBotsForChunk(Tiled::Map &worldMap,
                                        const unsigned int &chunkTileX, const unsigned int &chunkTileY,
                                        const unsigned int &singleMapWidth, const unsigned int &singleMapHeight,
                                        const RoadIndex &roadIndex, const SettingsAll::SettingsExtra &setting,
                                        const std::vector<unsigned char> &reached);
    //scatter a few flavour townsfolk (text NPCs) on the open ground of every city,
    //so a town is not an empty field (owner feedback).
    static void addCityTownsfolk(Tiled::Map &worldMap, const SettingsAll::SettingsExtra &setting,
                                 const unsigned int mapWidth, const unsigned int mapHeight);
    //inline <bot> defs (text) for the city chunk: renumbers the chunk's world bot
    //objects to local ids — the engine reads bots only from the map's own .xml.
    static QString emitCityBotsForChunk(Tiled::Map &worldMap,
                                        const unsigned int &chunkTileX, const unsigned int &chunkTileY,
                                        const unsigned int &singleMapWidth, const unsigned int &singleMapHeight,
                                        const SettingsAll::SettingsExtra &setting);
    static Tiled::Tile* fetchTile(Tiled::Map &worldMap, QString data);
    //the items a datapack's map/layers.xml declares as walkOn for the Water layer
    static bool readWaterWalkItems(const QString &datapackPath,std::vector<unsigned int> &items);
};

//LoadMapRoad.cpp: road, square of a town or pocket of a cave, on world tiles
bool checkEmptyRoad(const SettingsAll::SettingsExtra &setting,int tx,int ty);

#endif // LOADMAPALL_H
