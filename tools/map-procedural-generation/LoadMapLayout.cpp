#include "LoadMapAll.h"

#include <libtiled/tile.h>
#include <libtiled/tilelayer.h>

#include <algorithm>
#include <iostream>
#include <queue>

#include "../map-procedural-generation-terrain/CustomRand.h"
#include "../map-procedural-generation-terrain/LoadMap.h"
#include "../map-procedural-generation-terrain/MapBrush.h"
#include "../map-procedural-generation-terrain/VoronioForTiledMapTmx.h"

//The readable layout of a chunk: the path of a road, its ledges, the groves of a
//town. Everything is a rigid block on the 2-tile grid of LoadMapAll::roadData.

static const unsigned int cellScale=2;
static const unsigned int roadCodePath=0x1;
static const unsigned int roadCodeGrass=0x3;
static const unsigned int roadCodeStair=0x4;
static const unsigned int roadCodeLedgeDown=0x80;

std::vector<bool> LoadMapAll::keepClear;

int LoadMapAll::borderTileIndex(const unsigned int &outside)
{
    if(outside&2)
    {
        if(outside&8)
            return 0;
        return (outside&16)?2:1;
    }
    if(outside&64)
    {
        if(outside&8)
            return 6;
        return (outside&16)?4:5;
    }
    if(outside&8)
        return 7;
    if(outside&16)
        return 3;
    if(outside&128)
        return 8;
    if(outside&32)
        return 9;
    if(outside&1)
        return 11;
    if(outside&4)
        return 10;
    return -1;
}

void LoadMapAll::markKeepClear(const Tiled::Map &worldMap,const unsigned int &x,const unsigned int &y)
{
    const size_t cellCount=(size_t)worldMap.width()*(size_t)worldMap.height();
    if(keepClear.size()!=cellCount)
        keepClear.assign(cellCount,false);
    if(x<(unsigned int)worldMap.width() && y<(unsigned int)worldMap.height())
        keepClear[x+y*(size_t)worldMap.width()]=true;
}

bool LoadMapAll::isKeptClear(const Tiled::Map &worldMap,const unsigned int &x,const unsigned int &y)
{
    if(keepClear.empty())
        return false;
    return keepClear.at(x+y*(size_t)worldMap.width());
}

//ONE road chunk seen by the passes below
struct RoadChunk
{
    const Tiled::TileLayer *collisions;
    const Tiled::TileLayer *water;
    const unsigned int *map;
    int originX,originY;
    int width,height;
};

static unsigned int roadCode(const RoadChunk &chunk,const int x,const int y)
{
    return chunk.map[x/(int)cellScale+y/(int)cellScale*(chunk.width/(int)cellScale)];
}

static bool roadTileFree(const RoadChunk &chunk,const int x,const int y)
{
    const unsigned int code=roadCode(chunk,x,y);
    if(code!=roadCodePath && code!=roadCodeGrass && code!=roadCodeStair)
        return false;
    return chunk.collisions->cellAt(chunk.originX+x,chunk.originY+y).tile()==NULL
            && chunk.water->cellAt(chunk.originX+x,chunk.originY+y).tile()==NULL;
}

struct RouteStep
{
    unsigned int cost;
    int state;
    bool operator<(const RouteStep &other) const
    {
        if(cost!=other.cost)
            return cost>other.cost;//priority_queue pops the greatest
        return state>other.state;
    }
};

//cheapest 2x2 brush route from start to a cell already in path: a turn is dear,
//so the way comes out as long straight strokes, and tall grass is avoided
static bool routeToPath(const RoadChunk &chunk,const std::pair<int,int> &start,std::vector<unsigned char> &path)
{
    static const int stepX[4]={0,0,-1,1};
    static const int stepY[4]={-1,1,0,0};
    static const unsigned int tileCost=10,grassCost=20,turnCost=60;
    const int stateCount=chunk.width*chunk.height*4;
    std::vector<unsigned int> best(stateCount,0xFFFFFFFF);
    std::vector<int> parent(stateCount,-1);
    std::priority_queue<RouteStep> queue;
    int direction=0;
    while(direction<4)
    {
        RouteStep first;
        first.cost=0;
        first.state=(start.first+start.second*chunk.width)*4+direction;
        best[first.state]=0;
        queue.push(first);
        direction++;
    }
    int found=-1;
    while(!queue.empty() && found<0)
    {
        const RouteStep current=queue.top();
        queue.pop();
        if(current.cost==best.at(current.state))
        {
            const int x=(current.state/4)%chunk.width;
            const int y=(current.state/4)/chunk.width;
            if(path.at(x+y*chunk.width)==2)
                found=current.state;
            else
            {
                direction=0;
                while(direction<4)
                {
                    const int nextX=x+stepX[direction];
                    const int nextY=y+stepY[direction];
                    if(nextX>=0 && nextY>=0 && nextX+1<chunk.width && nextY+1<chunk.height
                            && roadTileFree(chunk,nextX,nextY) && roadTileFree(chunk,nextX+1,nextY)
                            && roadTileFree(chunk,nextX,nextY+1) && roadTileFree(chunk,nextX+1,nextY+1))
                    {
                        RouteStep next;
                        next.cost=current.cost+tileCost;
                        if(roadCode(chunk,nextX,nextY)==roadCodeGrass)
                            next.cost+=grassCost;
                        if(direction!=current.state%4)
                            next.cost+=turnCost;
                        next.state=(nextX+nextY*chunk.width)*4+direction;
                        if(next.cost<best.at(next.state))
                        {
                            best[next.state]=next.cost;
                            parent[next.state]=current.state;
                            queue.push(next);
                        }
                    }
                    direction++;
                }
            }
        }
    }
    if(found<0)
        return false;
    int state=found;
    while(state>=0)
    {
        const int anchor=state/4;
        path[anchor]=2;//2 = brush anchor, 1 = covered by the brush
        const int covered[3]={anchor+1,anchor+chunk.width,anchor+chunk.width+1};
        int index=0;
        while(index<3)
        {
            if(path.at(covered[index])==0)
                path[covered[index]]=1;
            index++;
        }
        state=parent.at(state);
    }
    return true;
}

bool LoadMapAll::routeRoadPath(const Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                               const SettingsAll::SettingsExtra &setting,std::vector<unsigned char> &path)
{
    RoadChunk chunk;
    chunk.collisions=LoadMap::searchTileLayerByName(worldMap,"Collisions");
    chunk.water=LoadMap::searchTileLayerByName(worldMap,"Water");
    chunk.map=roadData[chunkX+chunkY*setting.mapXCount];
    chunk.width=(int)setting.mapWidth;
    chunk.height=(int)setting.mapHeight;
    chunk.originX=(int)chunkX*chunk.width;
    chunk.originY=(int)chunkY*chunk.height;
    path.assign(chunk.width*chunk.height,0);
    const int middleX=chunk.width/2-1;
    const int middleY=chunk.height/2-1;
    const uint8_t orientation=mapPathDirection[chunkX+chunkY*setting.mapXCount];
    std::vector<std::pair<int,int> > entries;
    if(orientation&Orientation_top)
        entries.push_back(std::pair<int,int>(middleX,0));
    if(orientation&Orientation_bottom)
        entries.push_back(std::pair<int,int>(middleX,chunk.height-2));
    if(orientation&Orientation_left)
        entries.push_back(std::pair<int,int>(0,middleY));
    if(orientation&Orientation_right)
        entries.push_back(std::pair<int,int>(chunk.width-2,middleY));
    if(entries.size()==1)
        entries.push_back(std::pair<int,int>(middleX,middleY));
    if(entries.empty())
        return true;
    path[entries.front().first+entries.front().second*chunk.width]=2;
    bool complete=true;
    unsigned int index=1;
    while(index<entries.size())
    {
        if(!routeToPath(chunk,entries.at(index),path))
            complete=false;
        index++;
    }
    index=0;
    while(index<path.size())
    {
        if(path.at(index)!=0)
            markKeepClear(worldMap,chunk.originX+index%chunk.width,chunk.originY+index/chunk.width);
        index++;
    }
    return complete;
}

//which roads show their path, one draw per road: it never stops between two of its maps
void LoadMapAll::drawnRoadPaths(const SettingsAll::SettingsExtra &setting,std::vector<bool> &drawn)
{
    drawn.assign(roads.size(),false);
    unsigned int index=0;
    while(index<roads.size())
    {
        const std::pair<uint16_t,uint16_t> &first=roads.at(index).coords.front();
        seedChunk(setting.seed,first.first,first.second,ChunkPass_roadPath);
        drawn[index]=(unsigned int)(customRand("road-path-drawn")%100)<setting.roadPathPercent;
        index++;
    }
}

static bool mapShowsPath(const std::vector<bool> &drawn,const int x,const int y)
{
    if(LoadMapAll::haveCityEntry(LoadMapAll::citiesCoordToIndex,x,y))
        return true;
    if(LoadMapAll::roadCoordToIndex.find(x)==LoadMapAll::roadCoordToIndex.cend()
            || LoadMapAll::roadCoordToIndex.at(x).find(y)==LoadMapAll::roadCoordToIndex.at(x).cend())
        return false;
    const LoadMapAll::RoadIndex &road=LoadMapAll::roadCoordToIndex.at(x).at(y);
    return !road.isCave && drawn.at(road.roadIndex);
}

//a road of plain ground keeps only the start of the path of the map it leads to
void LoadMapAll::plainRoadPath(const unsigned int &chunkX,const unsigned int &chunkY,const SettingsAll::SettingsExtra &setting,
                               const std::vector<bool> &drawn,std::vector<unsigned char> &path)
{
    static const int startTiles=5;
    if(mapShowsPath(drawn,chunkX,chunkY))
        return;
    const uint8_t orientation=mapPathDirection[chunkX+chunkY*setting.mapXCount];
    const bool top=(orientation&Orientation_top) && mapShowsPath(drawn,(int)chunkX,(int)chunkY-1);
    const bool bottom=(orientation&Orientation_bottom) && mapShowsPath(drawn,(int)chunkX,(int)chunkY+1);
    const bool left=(orientation&Orientation_left) && mapShowsPath(drawn,(int)chunkX-1,(int)chunkY);
    const bool right=(orientation&Orientation_right) && mapShowsPath(drawn,(int)chunkX+1,(int)chunkY);
    const int width=(int)setting.mapWidth;
    const int height=(int)setting.mapHeight;
    int cell=0;
    while(cell<width*height)
    {
        const int x=cell%width;
        const int y=cell/width;
        if(!((top && y<startTiles) || (bottom && y>=height-startTiles)
             || (left && x<startTiles) || (right && x>=width-startTiles)))
            path[cell]=0;
        cell++;
    }
}

//the edge tiles between two terrains are not hidden: the path ends on them, so it
//touches the beach it opens into
static bool pathHidden(const Tiled::TileLayer * const walkable,const Tiled::TileLayer * const onGrass,
                       const std::set<const Tiled::Tile *> &hiddenOn,const int x,const int y)
{
    return hiddenOn.find(walkable->cellAt(x,y).tile())!=hiddenOn.cend() && onGrass->cellAt(x,y).tile()==NULL;
}

void LoadMapAll::paintRoadPath(Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                               const SettingsAll::SettingsExtra &setting,const LoadMap::Terrain &terrain,
                               const std::set<const Tiled::Tile *> &hiddenOn,const std::vector<unsigned char> &path)
{
    Tiled::TileLayer * const walkable=LoadMap::searchTileLayerByName(worldMap,"Walkable");
    Tiled::TileLayer * const onGrass=LoadMap::searchTileLayerByName(worldMap,"OnGrass");
    const std::set<const Tiled::Tile *> ownBorder(terrain.transition_tile.cbegin(),terrain.transition_tile.cend());
    const unsigned int * const map=roadData[chunkX+chunkY*setting.mapXCount];
    const int width=(int)setting.mapWidth;
    const int height=(int)setting.mapHeight;
    int y=0;
    while(y<height)
    {
        int x=0;
        while(x<width)
        {
            const unsigned int worldX=chunkX*setting.mapWidth+x;
            const unsigned int worldY=chunkY*setting.mapHeight+y;
            //the path stops where the player has to cross tall grass or a stair,
            //and shows nothing on a ground that is already its own terrain
            if(path.at(x+y*width)!=0
                    && map[x/(int)cellScale+y/(int)cellScale*(width/(int)cellScale)]==roadCodePath
                    && walkable->cellAt(worldX,worldY).tile()!=terrain.tile
                    && !pathHidden(walkable,onGrass,hiddenOn,worldX,worldY))
            {
                unsigned int outside=0;
                unsigned int bit=0;
                int stepY=-1;
                while(stepY<=1)
                {
                    int stepX=-1;
                    while(stepX<=1)
                    {
                        if(stepX!=0 || stepY!=0)
                        {
                            const int nextX=x+stepX;
                            const int nextY=y+stepY;
                            //beyond the border the next map goes on with the path
                            if(nextX>=0 && nextY>=0 && nextX<width && nextY<height)
                                if((path.at(nextX+nextY*width)==0
                                        || pathHidden(walkable,onGrass,hiddenOn,worldX+stepX,worldY+stepY))
                                        //ground of the same terrain: the path opens into it
                                        && walkable->cellAt(worldX+stepX,worldY+stepY).tile()!=terrain.tile
                                        && ownBorder.find(onGrass->cellAt(worldX+stepX,worldY+stepY).tile())==ownBorder.cend())
                                    outside|=(1u<<bit);
                            bit++;
                        }
                        stepX++;
                    }
                    stepY++;
                }
                const int border=borderTileIndex(outside);
                if(border<0)
                {
                    walkable->setCell(worldX,worldY,Tiled::Cell(terrain.tile));
                    onGrass->setCell(worldX,worldY,Tiled::Cell());
                }
                else
                    onGrass->setCell(worldX,worldY,Tiled::Cell(terrain.transition_tile.at(border)));
            }
            x++;
        }
        y++;
    }
}

struct LedgeLine
{
    int row,left,right;
};

static bool roadCellFree(const RoadChunk &chunk,const int cellX,const int cellY)
{
    const int x=cellX*(int)cellScale;
    const int y=cellY*(int)cellScale;
    return roadTileFree(chunk,x,y) && roadTileFree(chunk,x+1,y)
            && roadTileFree(chunk,x,y+1) && roadTileFree(chunk,x+1,y+1)
            && roadCode(chunk,x,y)!=roadCodeStair;
}

static bool pathOnCell(const std::vector<unsigned char> &path,const int width,const int cellX,const int y)
{
    const int x=cellX*(int)cellScale;
    return path.at(x+y*width)!=0 || path.at(x+1+y*width)!=0;
}

unsigned int LoadMapAll::addRoadLedges(Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                                       const SettingsAll::SettingsExtra &setting,Tiled::Tile * const ledgeTile,
                                       const std::vector<unsigned char> &path)
{
    const int rowSpacing=(int)(setting.ledgeSpacing/cellScale);
    const int minCells=(int)((setting.ledgeMinLength+cellScale-1)/cellScale);
    Tiled::TileLayer * const ledges=LoadMap::searchTileLayerByName(worldMap,"LedgesDown");
    Tiled::TileLayer * const grass=LoadMap::searchTileLayerByName(worldMap,"Grass");
    unsigned int * const map=roadData[chunkX+chunkY*setting.mapXCount];
    RoadChunk chunk;
    chunk.collisions=LoadMap::searchTileLayerByName(worldMap,"Collisions");
    chunk.water=LoadMap::searchTileLayerByName(worldMap,"Water");
    chunk.map=map;
    chunk.width=(int)setting.mapWidth;
    chunk.height=(int)setting.mapHeight;
    chunk.originX=(int)chunkX*chunk.width;
    chunk.originY=(int)chunkY*chunk.height;
    const int cellWidth=chunk.width/(int)cellScale;
    const int cellHeight=chunk.height/(int)cellScale;
    //a whole walkable run the path crosses straight down: the ledge closes it but
    //for the path itself, so the way back up is always there
    std::vector<LedgeLine> lines;
    int row=2;
    while(row<cellHeight-2)
    {
        int cell=0;
        while(cell<cellWidth)
        {
            const int left=cell;
            int gap=0;
            int side=0;//cells since the path or the start of the run
            bool longSide=false;
            bool straight=true;
            while(cell<cellWidth && roadCellFree(chunk,cell,row-1) && roadCellFree(chunk,cell,row)
                  && roadCellFree(chunk,cell,row+1))
            {
                const int y=row*(int)cellScale;
                if(pathOnCell(path,chunk.width,cell,y) || pathOnCell(path,chunk.width,cell,y+1))
                {
                    gap++;
                    longSide|=side>=minCells;
                    side=0;
                    if(!pathOnCell(path,chunk.width,cell,y-1) || !pathOnCell(path,chunk.width,cell,y+2))
                        straight=false;
                }
                else
                    side++;
                //never through a block of tall grass, along its edge is fine
                if(roadCode(chunk,cell*(int)cellScale,y)==roadCodeGrass
                        && roadCode(chunk,cell*(int)cellScale,y+(int)cellScale)==roadCodeGrass)
                    straight=false;
                cell++;
            }
            if(cell==left)
                cell++;
            else if(straight && gap>=1 && gap<=2 && (longSide || side>=minCells))
            {
                LedgeLine line;
                line.row=row;
                line.left=left;
                line.right=cell;
                lines.push_back(line);
            }
        }
        row++;
    }
    std::vector<int> usedRows;
    while(!lines.empty() && usedRows.size()<setting.ledgeMaxPerRoad)
    {
        const unsigned int picked=customRand("ledge-pick")%lines.size();
        const LedgeLine line=lines.at(picked);
        lines.erase(lines.begin()+picked);
        bool wanted=customRand("ledge-chance")/(float)customRandMax<setting.ledgechance;
        unsigned int index=0;
        while(index<usedRows.size())
        {
            if(abs(usedRows.at(index)-line.row)<rowSpacing)
                wanted=false;
            index++;
        }
        if(wanted)
        {
            const int y=line.row*(int)cellScale+1;
            int cell=line.left;
            while(cell<line.right)
            {
                int sideEnd=cell;
                while(sideEnd<line.right && !pathOnCell(path,chunk.width,sideEnd,y))
                    sideEnd++;
                //a stub beside the path reads as a leftover: that side stays open
                if(sideEnd-cell>=minCells)
                    while(cell<sideEnd)
                    {
                        map[cell+line.row*cellWidth]|=roadCodeLedgeDown;
                        int x=cell*(int)cellScale;
                        while(x<(cell+1)*(int)cellScale)
                        {
                            ledges->setCell(chunk.originX+x,chunk.originY+y,Tiled::Cell(ledgeTile));
                            grass->setCell(chunk.originX+x,chunk.originY+y,Tiled::Cell());
                            markKeepClear(worldMap,chunk.originX+x,chunk.originY+y-1);
                            markKeepClear(worldMap,chunk.originX+x,chunk.originY+y);
                            markKeepClear(worldMap,chunk.originX+x,chunk.originY+y+1);
                            x++;
                        }
                        cell++;
                    }
                cell=sideEnd+1;
            }
            usedRows.push_back(line.row);
        }
    }
    return usedRows.size();
}

//a town cell nothing uses; around says it is only looked at as the neighbour of a
//grove, where the forest frame outside the hole is as good as free ground
static bool townCellFree(const RoadChunk &chunk,const Tiled::TileLayer * const walkable,
                         const LoadMapAll::CityHole &hole,const int cellX,const int cellY,const bool around)
{
    const int x=cellX*(int)cellScale;
    const int y=cellY*(int)cellScale;
    if(x<0 || y<0 || x>=chunk.width || y>=chunk.height)
        return around;
    const unsigned int code=roadCode(chunk,x,y);
    if(x<(int)hole.x || y<(int)hole.y || x+1>=(int)(hole.x+hole.width) || y+1>=(int)(hole.y+hole.height))
        return around && code!=CITY_AVENUE_CODE;
    if(code!=0 && code!=1)
        return false;
    int tile=0;
    while(tile<4)
    {
        const int worldX=chunk.originX+x+tile%2;
        const int worldY=chunk.originY+y+tile/2;
        if(walkable->cellAt(worldX,worldY).tile()==NULL
                || chunk.collisions->cellAt(worldX,worldY).tile()!=NULL
                || chunk.water->cellAt(worldX,worldY).tile()!=NULL)
            return false;
        tile++;
    }
    return true;
}

//one of the biggest blocks of eligible cells holding at most maxArea of them
static bool biggestBlock(const std::vector<unsigned char> &eligible,const int cellWidth,const int cellHeight,
                         const int minSide,const int maxWidth,const int maxHeight,const int maxArea,
                         const char * const reason,LoadMapAll::CityHole &block)
{
    std::vector<LoadMapAll::CityHole> candidates;
    int bestArea=0;
    int y=0;
    while(y<cellHeight)
    {
        int x=0;
        while(x<cellWidth)
        {
            int height=minSide;
            while(height<=maxHeight)
            {
                int width=minSide;
                while(width<=maxWidth)
                {
                    bool fits=(x+width<=cellWidth && y+height<=cellHeight && width*height<=maxArea
                               && width*height>=bestArea);
                    int cell=0;
                    while(fits && cell<width*height)
                    {
                        if(eligible.at(x+cell%width+(y+cell/width)*cellWidth)==0)
                            fits=false;
                        cell++;
                    }
                    if(fits)
                    {
                        if(width*height>bestArea)
                            candidates.clear();
                        bestArea=width*height;
                        LoadMapAll::CityHole candidate;
                        candidate.x=x;
                        candidate.y=y;
                        candidate.width=width;
                        candidate.height=height;
                        candidates.push_back(candidate);
                    }
                    width++;
                }
                height++;
            }
            x++;
        }
        y++;
    }
    if(candidates.empty())
        return false;
    block=candidates.at(customRand(reason)%candidates.size());
    return true;
}

void LoadMapAll::keepThickBlocks(std::vector<unsigned char> &solid,const int width,const int height,const int side)
{
    const std::vector<unsigned char> before(solid);
    std::fill(solid.begin(),solid.end(),0);
    int y=1-side;
    while(y<height)
    {
        int x=1-side;
        while(x<width)
        {
            bool full=true;
            int cell=0;
            while(full && cell<side*side)
            {
                const int cellX=x+cell%side,cellY=y+cell/side;
                if(cellX>=0 && cellY>=0 && cellX<width && cellY<height && before.at(cellX+cellY*width)==0)
                    full=false;
                cell++;
            }
            cell=0;
            while(full && cell<side*side)
            {
                const int cellX=x+cell%side,cellY=y+cell/side;
                if(cellX>=0 && cellY>=0 && cellX<width && cellY<height && before.at(cellX+cellY*width)!=0)
                    solid[cellX+cellY*width]=1;
                cell++;
            }
            x++;
        }
        y++;
    }
}

//On the mountain and the snow what the road leaves is rock with a cliff around it: no rock
//too thin to be a mountain, and the tall grass in a few blocks instead of everywhere.
void LoadMapAll::shapeMountainRoad(const Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting,
                                   const unsigned int &chunkX,const unsigned int &chunkY)
{
    static const int rockSide=3,minGrassSide=2,maxGrassWidth=5,maxGrassHeight=3,wayMargin=3;
    unsigned int * const map=roadData[chunkX+chunkY*setting.mapXCount];
    const int cellWidth=(int)(setting.mapWidth/cellScale);
    const int cellHeight=(int)(setting.mapHeight/cellScale);
    const int cellCount=cellWidth*cellHeight;
    const Tiled::TileLayer * const collisions=LoadMap::searchTileLayerByName(worldMap,"Collisions");
    const Tiled::TileLayer * const water=LoadMap::searchTileLayerByName(worldMap,"Water");
    const QStringList mountainNames=mountain.terrain.split(",");
    std::vector<unsigned char> onMountain(cellCount,isCaveChunk(chunkX,chunkY)?0:1),solid(cellCount,0),grass(cellCount,0);
    int cell=0;
    while(cell<cellCount)
    {
        unsigned int tile=0;
        while(tile<cellScale*cellScale)
        {
            const int x=(int)(chunkX*setting.mapWidth+(cell%cellWidth)*cellScale+tile%cellScale);
            const int y=(int)(chunkY*setting.mapHeight+(cell/cellWidth)*cellScale+tile/cellScale);
            //the ground is still on the layers of each terrain here: ask the zones
            const VoronioForTiledMapTmx::PolygonZone &zone=VoronioForTiledMapTmx::voronoiMap.zones.at(
                        VoronioForTiledMapTmx::voronoiMap.tileToPolygonZoneIndex[x+y*worldMap.width()].index);
            if(zone.height>4 || zone.moisure<1 || zone.moisure>6
                    || !mountainNames.contains(LoadMap::terrainList[zone.height][zone.moisure-1].terrainName)
                    || collisions->cellAt(x,y).tile()!=NULL || water->cellAt(x,y).tile()!=NULL)
                onMountain[cell]=0;
            tile++;
        }
        cell++;
    }
    //the open ground stays around the way and joined to it, the rest is rock
    std::vector<unsigned char> joined(cellCount,0);
    std::vector<int> queue;
    cell=0;
    while(cell<cellCount)
    {
        if(map[cell]!=0 && map[cell]!=roadCodeGrass)
        {
            joined[cell]=1;
            queue.push_back(cell);
        }
        cell++;
    }
    const std::vector<int> way(queue);
    while(!queue.empty())
    {
        const int from=queue.back();
        queue.pop_back();
        static const int stepX[4]={0,0,-1,1},stepY[4]={-1,1,0,0};
        int direction=0;
        while(direction<4)
        {
            const int x=from%cellWidth+stepX[direction],y=from/cellWidth+stepY[direction];
            if(x>=0 && y>=0 && x<cellWidth && y<cellHeight && joined.at(x+y*cellWidth)==0 && map[x+y*cellWidth]!=0)
            {
                bool near=false;
                unsigned int index=0;
                while(index<way.size() && !near)
                {
                    near=std::abs(way.at(index)%cellWidth-x)<=wayMargin && std::abs(way.at(index)/cellWidth-y)<=wayMargin;
                    index++;
                }
                if(near)
                {
                    joined[x+y*cellWidth]=1;
                    queue.push_back(x+y*cellWidth);
                }
            }
            direction++;
        }
    }
    cell=0;
    while(cell<cellCount)
    {
        if(onMountain.at(cell)!=0 && joined.at(cell)==0)
            map[cell]=0;
        //the ridge at the edge of the mountain is not part of a block: what stands thin beside it goes
        solid[cell]=(map[cell]==0 && onMountain.at(cell)!=0)?1:0;
        cell++;
    }
    keepThickBlocks(solid,cellWidth,cellHeight,rockSide);
    int openCells=0;
    cell=0;
    while(cell<cellCount)
    {
        if(onMountain.at(cell)!=0)
        {
            if(map[cell]==0 && solid.at(cell)==0)
                map[cell]=roadCodePath;
            if(map[cell]==roadCodeGrass)
            {
                grass[cell]=1;
                map[cell]=roadCodePath;
            }
        }
        if(map[cell]!=0)
            openCells++;
        cell++;
    }
    int budget=openCells*(int)setting.roadMountainGrassPercent/100;
    //the block across the way comes first, it is part of the budget
    cell=0;
    while(cell<cellCount)
    {
        if(map[cell]==ROAD_GRASS_CROSSING_CODE)
        {
            map[cell]=roadCodeGrass;
            if(onMountain.at(cell)!=0)
                budget--;
        }
        cell++;
    }
    CityHole block;
    bool placed=true;
    while(placed)
    {
        //a free cell between two blocks
        std::vector<unsigned char> eligible(grass);
        cell=0;
        while(cell<cellCount)
        {
            if(map[cell]==roadCodeGrass)
            {
                int around=0;
                while(around<9)
                {
                    const int x=cell%cellWidth+around%3-1,y=cell/cellWidth+around/3-1;
                    if(x>=0 && y>=0 && x<cellWidth && y<cellHeight)
                        eligible[x+y*cellWidth]=0;
                    around++;
                }
            }
            cell++;
        }
        placed=biggestBlock(eligible,cellWidth,cellHeight,minGrassSide,maxGrassWidth,maxGrassHeight,budget,"mountain-grass",block);
        if(placed)
        {
            unsigned int blockCell=0;
            while(blockCell<block.width*block.height)
            {
                map[block.x+blockCell%block.width+(block.y+blockCell/block.width)*cellWidth]=roadCodeGrass;
                blockCell++;
            }
            budget-=(int)(block.width*block.height);
        }
    }
}

void LoadMapAll::addCityGroves(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting)
{
    static const int minSide=2,maxGroveWidth=6,maxGroveHeight=3;
    const Tiled::TileLayer * const walkable=LoadMap::searchTileLayerByName(worldMap,"Walkable");
    unsigned int groveCount=0;
    unsigned int cityIndex=0;
    while(cityIndex<cities.size())
    {
        const City &city=cities.at(cityIndex);
        unsigned int * const map=roadData[city.x+city.y*setting.mapXCount];
        if(map!=NULL)
        {
            seedChunk(setting.seed,city.x,city.y,ChunkPass_groves);
            RoadChunk chunk;
            chunk.collisions=LoadMap::searchTileLayerByName(worldMap,"Collisions");
            chunk.water=LoadMap::searchTileLayerByName(worldMap,"Water");
            chunk.map=map;
            chunk.width=(int)setting.mapWidth;
            chunk.height=(int)setting.mapHeight;
            chunk.originX=(int)city.x*chunk.width;
            chunk.originY=(int)city.y*chunk.height;
            const CityHole hole=cityHole(city.type,setting.mapWidth,setting.mapHeight,setting);
            const int cellWidth=chunk.width/(int)cellScale;
            const int cellHeight=chunk.height/(int)cellScale;
            int street=0;
            while(street<chunk.width*chunk.height)
            {
                if(roadCode(chunk,street%chunk.width,street/chunk.width)==CITY_AVENUE_CODE)
                    markKeepClear(worldMap,chunk.originX+street%chunk.width,chunk.originY+street/chunk.width);
                street++;
            }
            int budget=-1;//cells, known once the free ground is counted
            bool placed=true;
            while(placed)
            {
                //a grove cell keeps one free cell all around: nothing is walled in
                std::vector<unsigned char> eligible(cellWidth*cellHeight,0);
                int freeCells=0;
                int y=0;
                while(y<cellHeight)
                {
                    int x=0;
                    while(x<cellWidth)
                    {
                        if(townCellFree(chunk,walkable,hole,x,y,false))
                        {
                            freeCells++;
                            bool clear=true;
                            int around=0;
                            while(around<9)
                            {
                                if(!townCellFree(chunk,walkable,hole,x+around%3-1,y+around/3-1,true))
                                    clear=false;
                                around++;
                            }
                            if(clear)
                                eligible[x+y*cellWidth]=1;
                        }
                        x++;
                    }
                    y++;
                }
                if(budget<0)
                    budget=freeCells*(int)setting.citySize[(unsigned int)city.type].grovePercent/100;
                CityHole grove;
                placed=biggestBlock(eligible,cellWidth,cellHeight,minSide,maxGroveWidth,maxGroveHeight,budget,"city-grove",grove);
                if(placed)
                {
                    //given back to the vegetation pass: it plants the trees of this
                    //terrain, on the same grid as the forest around the town
                    unsigned int cell=0;
                    while(cell<grove.width*grove.height)
                    {
                        const unsigned int cellX=grove.x+cell%grove.width;
                        const unsigned int cellY=grove.y+cell/grove.width;
                        map[cellX+cellY*cellWidth]=CITY_GROVE_CODE;
                        unsigned int tile=0;
                        while(tile<4)
                        {
                            const unsigned int worldX=chunk.originX+cellX*cellScale+tile%2;
                            const unsigned int worldY=chunk.originY+cellY*cellScale+tile/2;
                            const unsigned int bit=worldX+worldY*(unsigned int)worldMap.width();
                            MapBrush::mapMask[bit/8]&=(uint8_t)~(1u<<(7-bit%8));
                            markKeepClear(worldMap,worldX,worldY);
                            tile++;
                        }
                        cell++;
                    }
                    budget-=(int)(grove.width*grove.height);
                    groveCount++;
                }
            }
        }
        cityIndex++;
    }
    std::cout << "town groves: " << groveCount << " in " << cities.size() << " town(s)" << std::endl;
}

bool LoadMapAll::monsterFitsLevel(const uint16_t &monsterId,const uint8_t &level,const SettingsAll::SettingsExtra &setting)
{
    const std::map<uint16_t,std::pair<uint8_t,uint8_t> >::const_iterator range=setting.monsterLevels.find(monsterId);
    if(range==setting.monsterLevels.cend())
        return true;
    return level>=range->second.first && level<=range->second.second;
}

static bool monsterIdGreater(const LoadMapAll::RoadMonster &a,const LoadMapAll::RoadMonster &b)
{
    return a.monsterId>b.monsterId;
}

std::string LoadMapAll::encounterXml(const std::string &tag,const std::vector<RoadMonster> &monsters,
                                     const SettingsAll::SettingsExtra &setting)
{
    if(monsters.empty())
        return std::string();
    std::string xml="  <"+tag+">\n";
    unsigned int index=0;
    while(index<monsters.size())
    {
        const RoadMonster &monster=monsters.at(index);
        xml+="    <monster id=\""+monsterRef(monster.monsterId,setting).toStdString()+"\"";
        if(monster.minLevel==monster.maxLevel)
            xml+=" level=\""+std::to_string(monster.minLevel)+"\"";
        else
            xml+=" minLevel=\""+std::to_string(monster.minLevel)+"\" maxLevel=\""+std::to_string(monster.maxLevel)+"\"";
        xml+=" luck=\""+std::to_string(monster.luck)+"\"/>\n";
        index++;
    }
    return xml+"  </"+tag+">\n";
}

std::string LoadMapAll::waterEncounterXml(const Tiled::Map &worldMap,const unsigned int &chunkX,const unsigned int &chunkY,
                                          const uint8_t &level,const SettingsAll::SettingsExtra &setting)
{
    static const unsigned int speciesCount=3;
    const Tiled::TileLayer * const water=LoadMap::searchTileLayerByName(worldMap,"Water");
    bool haveWater=false;
    unsigned int tile=0;
    while(tile<setting.mapWidth*setting.mapHeight && !haveWater)
    {
        haveWater=water->cellAt(chunkX*setting.mapWidth+tile%setting.mapWidth,
                                chunkY*setting.mapHeight+tile/setting.mapWidth).tile()!=NULL;
        tile++;
    }
    if(!haveWater)
        return std::string();
    //height 0 is the water band: [wildMonsters] gives it its species like any terrain
    std::vector<RoadMonster> pool;
    unsigned int weightSum=0;
    const std::map<unsigned int,std::vector<LoadMap::TerrainMonster> > &waterMonsters=LoadMap::terrainList[0][0].terrainMonsters;
    std::map<unsigned int,std::vector<LoadMap::TerrainMonster> >::const_iterator group=waterMonsters.cbegin();
    while(group!=waterMonsters.cend())
    {
        unsigned int index=0;
        while(index<group->second.size())
        {
            if(monsterFitsLevel(group->second.at(index).monster,level,setting))
            {
                RoadMonster monster;
                monster.monsterId=group->second.at(index).monster;
                monster.minLevel=(level>4)?level-2:2;
                monster.maxLevel=level+2;
                monster.luck=group->first;
                pool.push_back(monster);
                weightSum+=group->first;
            }
            index++;
        }
        ++group;
    }
    if(pool.empty())
    {
        std::cerr << "[wildMonsters] has no species for the water at level " << (unsigned int)level << std::endl;
        return std::string();
    }
    seedChunk(setting.seed,chunkX,chunkY,ChunkPass_waterEncounter);
    std::vector<RoadMonster> picked;
    unsigned int pickedWeight=0;
    while(picked.size()<speciesCount && !pool.empty())
    {
        unsigned int draw=customRand("water-encounter-species")%weightSum;
        unsigned int index=0;
        while(draw>=pool.at(index).luck)
        {
            draw-=pool.at(index).luck;
            index++;
        }
        weightSum-=pool.at(index).luck;
        pickedWeight+=pool.at(index).luck;
        picked.push_back(pool.at(index));
        pool.erase(pool.begin()+index);
    }
    //the engine wants a total luck of 100: the rounding goes to the first one
    unsigned int luckLeft=100;
    unsigned int index=picked.size();
    while(index>1)
    {
        index--;
        picked[index].luck=(uint8_t)std::max(1u,100u*picked.at(index).luck/pickedWeight);
        luckLeft-=picked.at(index).luck;
    }
    picked[0].luck=(uint8_t)luckLeft;
    std::sort(picked.begin(),picked.end(),monsterIdGreater);
    return encounterXml("water",picked,setting);
}

Tiled::Tile *LoadMapAll::litTile(const Tiled::Tile * const tile)
{
    if(tile==NULL)
        return NULL;
    const QString lightOn=tile->property("lighton").toString();
    if(lightOn.isEmpty())
        return NULL;
    bool ok=false;
    const int id=lightOn.toInt(&ok);
    Tiled::Tile * const lit=ok?tile->tileset()->tileAt(id):NULL;
    if(lit==NULL)
        std::cerr << "tileset " << tile->tileset()->name().toStdString() << ", tile " << tile->id()
                  << ": lighton=" << lightOn.toStdString() << " is no tile of it" << std::endl;
    return lit;
}

void LoadMapAll::lightWindows(Tiled::Map &worldMap,const SettingsAll::SettingsExtra &setting)
{
    Tiled::TileLayer * const lights=LoadMap::searchTileLayerByName(worldMap,"Lights");
    if(lights==NULL)
    {
        std::cerr << "no layer Lights, the windows stay dark by night" << std::endl;
        return;
    }
    //the highest first: a window under something else is not seen
    std::vector<const Tiled::TileLayer *> layers;
    int layerIndex=worldMap.layerCount()-1;
    while(layerIndex>=0)
    {
        const Tiled::Layer * const layer=worldMap.layerAt(layerIndex);
        if(layer->isTileLayer() && layer!=lights)
            layers.push_back(static_cast<const Tiled::TileLayer *>(layer));
        layerIndex--;
    }
    unsigned int litCount=0,windowCount=0;
    unsigned int lastChunk=setting.mapXCount*setting.mapYCount;
    unsigned int rectIndex=0;
    while(rectIndex<cityBuildingRects.size())
    {
        const BuildingRect &rect=cityBuildingRects.at(rectIndex);
        const unsigned int chunk=rect.x/setting.mapWidth+rect.y/setting.mapHeight*setting.mapXCount;
        if(chunk!=lastChunk)
            seedChunk(setting.seed,chunk%setting.mapXCount,chunk/setting.mapXCount,ChunkPass_windows);
        lastChunk=chunk;
        std::vector<Tiled::Tile *> lit(rect.w*rect.h,NULL);
        unsigned int cell=0;
        while(cell<lit.size())
        {
            unsigned int index=0;
            while(index<layers.size() && lit.at(cell)==NULL)
            {
                lit[cell]=litTile(layers.at(index)->cellAt(rect.x+cell%rect.w,rect.y+cell/rect.w).tile());
                index++;
            }
            cell++;
        }
        //the tiles side by side are one window: lit or dark as a whole
        cell=0;
        while(cell<lit.size())
        {
            if(lit.at(cell)!=NULL)
            {
                const bool on=rect.alwaysLit || (unsigned int)(customRand("lit-window")%100)<setting.litWindowPercent;
                windowCount++;
                if(on)
                    litCount++;
                std::vector<unsigned int> todo(1,cell);
                while(!todo.empty())
                {
                    const unsigned int current=todo.back();
                    todo.pop_back();
                    Tiled::Tile * const tile=lit.at(current);
                    if(tile!=NULL)
                    {
                        lit[current]=NULL;
                        if(on)
                            lights->setCell(rect.x+current%rect.w,rect.y+current/rect.w,Tiled::Cell(tile));
                        if(current%rect.w>0)
                            todo.push_back(current-1);
                        if(current%rect.w+1<rect.w)
                            todo.push_back(current+1);
                        if(current>=rect.w)
                            todo.push_back(current-rect.w);
                        if(current+rect.w<lit.size())
                            todo.push_back(current+rect.w);
                    }
                }
            }
            cell++;
        }
        rectIndex++;
    }
    std::cout << "windows: " << litCount << " of " << windowCount << " lit by night" << std::endl;
}
