#include "LoadMapAll.h"

#include "../map-procedural-generation-terrain/LoadMap.h"
#include "../map-procedural-generation-terrain/MapBrush.h"
#include "../map-procedural-generation-terrain/MapPlants.h"

#include <libtiled/tilelayer.h>

#include <iostream>
#include <map>

//What the PLAYER can do on the finished world: which cells they reach, and which of
//those touch a side of their map nothing lies behind. Read by the generator to place
//its content, and by its guards.

void LoadMapAll::readWorldCells(const Tiled::Map &worldMap,std::vector<unsigned char> &water,
                                std::vector<unsigned char> &blocked)
{
    const unsigned int worldWidth=(unsigned int)worldMap.width();
    const unsigned int cellCount=worldWidth*(unsigned int)worldMap.height();
    water.assign(cellCount,0);
    blocked.assign(cellCount,0);
    unsigned int layerIndex=0;
    while(layerIndex<(unsigned int)worldMap.layerCount())
    {
        const Tiled::Layer * const layer=worldMap.layerAt(layerIndex);
        const bool isWater=(layer->name()=="Water");
        //the engine OR-merges every layer named Collisions
        if(layer->isTileLayer() && (isWater || layer->name()=="Collisions"))
        {
            const Tiled::TileLayer * const tileLayer=static_cast<const Tiled::TileLayer *>(layer);
            std::vector<unsigned char> &target=isWater?water:blocked;
            unsigned int cell=0;
            while(cell<cellCount)
            {
                if(tileLayer->cellAt(cell%worldWidth,cell/worldWidth).tile()!=NULL)
                    target[cell]=1;
                cell++;
            }
        }
        layerIndex++;
    }
}

unsigned int LoadMapAll::closedSideDistance(const SettingsAll::SettingsExtra &setting,
                                            const unsigned int &x,const unsigned int &y)
{
    const uint8_t links=mapPathDirection[x/setting.mapWidth+y/setting.mapHeight*setting.mapXCount];
    const unsigned int localX=x%setting.mapWidth;
    const unsigned int localY=y%setting.mapHeight;
    const Orientation sides[4]={Orientation_left,Orientation_right,Orientation_top,Orientation_bottom};
    const unsigned int distances[4]={localX,setting.mapWidth-1-localX,localY,setting.mapHeight-1-localY};
    unsigned int nearest=setting.mapWidth+setting.mapHeight;
    unsigned int side=0;
    while(side<4)
    {
        if((links&sides[side])==0 && distances[side]<nearest)
            nearest=distances[side];
        side++;
    }
    return nearest;
}

void LoadMapAll::playerReachableCells(const SettingsAll::SettingsExtra &setting,
                                      const std::vector<unsigned char> &water,
                                      const std::vector<unsigned char> &blocked,
                                      const std::vector<unsigned char> &swimmable,
                                      std::vector<unsigned char> &reached)
{
    const unsigned int worldWidth=setting.mapWidth*setting.mapXCount;
    const unsigned int worldHeight=setting.mapHeight*setting.mapYCount;
    const Orientation sides[4]={Orientation_left,Orientation_right,Orientation_top,Orientation_bottom};
    const int stepX[4]={-1,1,0,0};
    const int stepY[4]={0,0,-1,1};
    reached.assign(worldWidth*worldHeight,0);
    std::vector<unsigned int> queue;
    unsigned int cityIndex=0;
    while(cityIndex<cities.size())
    {
        const unsigned int cell=cities.at(cityIndex).x*setting.mapWidth+setting.mapWidth/2
                +(cities.at(cityIndex).y*setting.mapHeight+setting.mapHeight/2)*worldWidth;
        if(blocked.at(cell)==0 && reached.at(cell)==0)
        {
            reached[cell]=1;
            queue.push_back(cell);
        }
        cityIndex++;
    }
    unsigned int queueIndex=0;
    while(queueIndex<queue.size())
    {
        const unsigned int cell=queue.at(queueIndex);
        const int x=(int)(cell%worldWidth);
        const int y=(int)(cell/worldWidth);
        const unsigned int chunk=(unsigned int)x/setting.mapWidth+(unsigned int)y/setting.mapHeight*setting.mapXCount;
        unsigned int direction=0;
        while(direction<4)
        {
            const int nextX=x+stepX[direction];
            const int nextY=y+stepY[direction];
            if(nextX>=0 && nextY>=0 && nextX<(int)worldWidth && nextY<(int)worldHeight)
            {
                const unsigned int next=(unsigned int)nextX+(unsigned int)nextY*worldWidth;
                const unsigned int nextChunk=(unsigned int)nextX/setting.mapWidth
                        +(unsigned int)nextY/setting.mapHeight*setting.mapXCount;
                //a map is left by a LINKED side only
                const bool crossable=(nextChunk==chunk || (mapPathDirection[chunk]&sides[direction])!=0);
                if(crossable && reached.at(next)==0 && blocked.at(next)==0
                        && (water.at(next)==0 || swimmable.empty() || swimmable.at(next)!=0))
                {
                    reached[next]=1;
                    queue.push_back(next);
                }
            }
            direction++;
        }
        queueIndex++;
    }
}

void LoadMapAll::growClosedSides(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting)
{
    const unsigned int worldWidth=(unsigned int)worldMap.width();
    unsigned int y=0;
    while(y<(unsigned int)worldMap.height())
    {
        unsigned int x=0;
        while(x<worldWidth)
        {
            const uint8_t links=mapPathDirection[x/setting.mapWidth+y/setting.mapHeight*setting.mapXCount];
            if(links!=0 && closedSideDistance(setting,x,y)<closedSideTiles && !isKeptClear(worldMap,x,y))
            {
                const unsigned int bit=x+y*worldWidth;
                MapBrush::mapMask[bit/8]&=(uint8_t)~(1u<<(7-bit%8));
            }
            x++;
        }
        y++;
    }
}

void LoadMapAll::dropThinWoods(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting)
{
    static const unsigned int blockTiles=4;//two round trees each way
    const unsigned int worldWidth=(unsigned int)worldMap.width();
    const unsigned int worldHeight=(unsigned int)worldMap.height();
    std::vector<unsigned char> water;
    std::vector<unsigned char> blocked;
    readWorldCells(worldMap,water,blocked);
    std::vector<unsigned char> thick(water.size(),0);
    //2 tiles is the grid of the roads and of the round trees
    unsigned int y=0;
    while(y+blockTiles<=worldHeight)
    {
        unsigned int x=0;
        while(x+blockTiles<=worldWidth)
        {
            bool full=true;
            unsigned int inBlock=0;
            while(inBlock<blockTiles*blockTiles && full)
            {
                const unsigned int cell=x+inBlock%blockTiles+(y+inBlock/blockTiles)*worldWidth;
                full=(water.at(cell)==0 && blocked.at(cell)==0
                      && (MapBrush::mapMask[cell/8]&(1u<<(7-cell%8)))==0);
                inBlock++;
            }
            inBlock=0;
            while(inBlock<blockTiles*blockTiles && full)
            {
                thick[x+inBlock%blockTiles+(y+inBlock/blockTiles)*worldWidth]=1;
                inBlock++;
            }
            x+=2;
        }
        y+=2;
    }
    unsigned int cell=0;
    while(cell<thick.size())
    {
        if(thick.at(cell)==0 && closedSideDistance(setting,cell%worldWidth,cell/worldWidth)>=closedSideTiles)
            MapBrush::mapMask[cell/8]|=(uint8_t)(1u<<(7-cell%8));
        cell++;
    }
}

//the vegetation pass plants something on this terrain
static bool growsTrees(const unsigned int cell)
{
    const VoronioForTiledMapTmx::PolygonZone &zone=VoronioForTiledMapTmx::voronoiMap.zones.at(
                VoronioForTiledMapTmx::voronoiMap.tileToPolygonZoneIndex[cell].index);
    return zone.height>0 && !MapPlants::mapPlantsOptions[zone.height][zone.moisure-1].tmx.isEmpty();
}

bool LoadMapAll::isBehindCliff(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                               const unsigned int &x,const unsigned int &y)
{
    const Tiled::TileLayer * const waterLayer=LoadMap::searchTileLayerByName(worldMap,"Water");
    return !growsTrees(x+y*(unsigned int)worldMap.width()) && !isKeptClear(worldMap,x,y)
            && !checkEmptyRoad(setting,(int)x,(int)y)
            && waterLayer->cellAt((int)x,(int)y).tile()==NULL;
}

unsigned int LoadMapAll::closeCliffs(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting)
{
    static const int neighbourX[8]={-1,0,1,-1,1,-1,0,1};
    static const int neighbourY[8]={-1,-1,-1,0,0,1,1,1};
    const int worldWidth=worldMap.width();
    std::vector<unsigned char> water;
    std::vector<unsigned char> blocked;
    std::vector<unsigned char> reached;
    readWorldCells(worldMap,water,blocked);
    playerReachableCells(setting,water,blocked,seaAllowedCells,reached);
    Tiled::TileLayer * const mountainLayer=LoadMap::searchTileLayerByName(worldMap,mountain.layer);
    unsigned int closed=0;
    unsigned int cell=0;
    while(cell<reached.size())
    {
        const int x=(int)cell%worldWidth;
        const int y=(int)cell/worldWidth;
        if(reached.at(cell)!=0 && isBehindCliff(worldMap,setting,(unsigned int)x,(unsigned int)y))
        {
            unsigned int openSides=0;
            bool touchesWay=false;
            unsigned int bit=0;
            while(bit<8)
            {
                const int nextX=x+neighbourX[bit];
                const int nextY=y+neighbourY[bit];
                if(nextX>=0 && nextY>=0 && nextX<worldWidth && nextY<worldMap.height()
                        && !isBehindCliff(worldMap,setting,(unsigned int)nextX,(unsigned int)nextY))
                {
                    openSides|=1u<<bit;
                    if((neighbourX[bit]==0 || neighbourY[bit]==0)
                            && reached.at((unsigned int)(nextX+nextY*worldWidth))!=0)
                        touchesWay=true;
                }
                bit++;
            }
            const int tileIndex=borderTileIndex(openSides);
            if(touchesWay && tileIndex>=0 && tileIndex<(int)mountainTiles.size())
            {
                mountainLayer->setCell(x,y,Tiled::Cell(mountainTiles.at((unsigned int)tileIndex)));
                closed++;
            }
        }
        cell++;
    }
    return closed;
}

unsigned int LoadMapAll::fillUnreachableGround(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting)
{
    const unsigned int worldWidth=(unsigned int)worldMap.width();
    std::vector<unsigned char> water;
    std::vector<unsigned char> blocked;
    std::vector<unsigned char> reached;
    std::vector<unsigned char> planted;
    readWorldCells(worldMap,water,blocked);
    planted.assign(blocked.size(),0);
    const Tiled::TileLayer * const walkLayer=LoadMap::searchTileLayerByName(worldMap,"Walkable");
    Tiled::TileLayer * const grassLayer=LoadMap::searchTileLayerByName(worldMap,"Grass");
    unsigned int cell=0;
    while(cell<planted.size())
    {
        if(walkLayer->cellAt(cell%worldWidth,cell/worldWidth).tile()!=NULL && growsTrees(cell))
        {
            planted[cell]=1;
            if((MapBrush::mapMask[cell/8]&(1u<<(7-cell%8)))==0)
                blocked[cell]=1;
        }
        cell++;
    }
    playerReachableCells(setting,water,blocked,seaAllowedCells,reached);
    unsigned int filled=0;
    cell=0;
    while(cell<planted.size())
    {
        const unsigned int x=cell%worldWidth;
        const unsigned int y=cell/worldWidth;
        if(planted.at(cell)!=0 && blocked.at(cell)==0 && water.at(cell)==0 && reached.at(cell)==0
                && !isKeptClear(worldMap,x,y))
        {
            MapBrush::mapMask[cell/8]&=(uint8_t)~(1u<<(7-cell%8));
            grassLayer->setCell((int)x,(int)y,Tiled::Cell());
            filled++;
        }
        cell++;
    }
    return filled;
}

unsigned int LoadMapAll::borderLeaks(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                                     std::vector<unsigned int> &leaks)
{
    std::vector<unsigned char> water;
    std::vector<unsigned char> blocked;
    std::vector<unsigned char> reached;
    readWorldCells(worldMap,water,blocked);
    playerReachableCells(setting,water,blocked,std::vector<unsigned char>(),reached);
    leaks.clear();
    const unsigned int worldWidth=(unsigned int)worldMap.width();
    unsigned int reachedCount=0;
    unsigned int cell=0;
    while(cell<reached.size())
    {
        if(reached.at(cell)!=0)
        {
            reachedCount++;
            if(closedSideDistance(setting,cell%worldWidth,cell/worldWidth)==0)
                leaks.push_back(cell);
        }
        cell++;
    }
    return reachedCount;
}

bool LoadMapAll::checkMapBorders(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                                 std::vector<std::string> &errors)
{
    //a tile or two beside a tree the grid could not plant is not a way out
    static const unsigned int toleratedCells=8;
    std::vector<unsigned int> leaks;
    const unsigned int reachedCount=borderLeaks(worldMap,setting,leaks);
    std::map<unsigned int,unsigned int> leaksOfChunk;
    unsigned int leakIndex=0;
    while(leakIndex<leaks.size())
    {
        const unsigned int x=leaks.at(leakIndex)%(unsigned int)worldMap.width();
        const unsigned int y=leaks.at(leakIndex)/(unsigned int)worldMap.width();
        leaksOfChunk[x/setting.mapWidth+y/setting.mapHeight*setting.mapXCount]++;
        leakIndex++;
    }
    std::cout << "borders: " << leaks.size() << " cell(s) in " << leaksOfChunk.size() << " map(s), of the "
              << reachedCount << " the player reaches, are only stopped by the edge of their map" << std::endl;
    std::map<unsigned int,unsigned int>::const_iterator chunk=leaksOfChunk.cbegin();
    while(chunk!=leaksOfChunk.cend())
    {
        if(chunk->second>toleratedCells)
        {
            const unsigned int chunkX=chunk->first%setting.mapXCount;
            const unsigned int chunkY=chunk->first/setting.mapXCount;
            errors.push_back(chunkDebugName(chunkX,chunkY)+" at "+std::to_string(chunkX)+","+std::to_string(chunkY)
                             +": "+std::to_string(chunk->second)+" reachable cell(s) on a side no map is linked behind");
        }
        ++chunk;
    }
    return errors.empty();
}
