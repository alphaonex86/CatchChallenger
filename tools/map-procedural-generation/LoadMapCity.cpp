#include "LoadMapAll.h"

#include "../map-procedural-generation-terrain/LoadMap.h"
#include "../map-procedural-generation-terrain/MapBrush.h"
#include "TerrainFlattener.h"

#include <libtiled/tileset.h>
#include <libtiled/tile.h>
#include <libtiled/objectgroup.h>
#include <libtiled/mapobject.h>
#include <libtiled/mapwriter.h>
#include "../../general/base/cpp11addition.hpp"

#include <iostream>
#include <unordered_map>
#include <algorithm>
#include <QFileInfo>
#include <QDir>
#include <QCoreApplication>
#include <QDebug>

//in a map of a sea route, or beside one: the terrain of the town must not fill it
static bool touchesWaterRoute(const unsigned int cityX,const unsigned int cityY,const unsigned int mapXCount)
{
    unsigned int routeIndex=0;
    while(routeIndex<LoadMapAll::waterRoutes.size())
    {
        const std::vector<unsigned int> &chunks=LoadMapAll::waterRoutes.at(routeIndex).chunks;
        unsigned int index=0;
        while(index<chunks.size())
        {
            if(abs((int)(chunks.at(index)%mapXCount)-(int)cityX)<=1
                    && abs((int)(chunks.at(index)/mapXCount)-(int)cityY)<=1)
                return true;
            index++;
        }
        routeIndex++;
    }
    return false;
}

void LoadMapAll::addCityFlatZones(TerrainFlattener &flattener,const unsigned int worldWidth,const unsigned int worldHeight,
                                  const SettingsAll::SettingsExtra &config)
{
    flattener.setWorldSize(worldWidth,worldHeight);
    if(VoronioForTiledMapTmx::voronoiMap.tileToPolygonZoneIndex==NULL)
    {
        std::cerr << "addCityFlatZones called before the voronoi map is computed" << std::endl;
        abort();
    }
    unsigned int margin=config.cityFlattenMargin;
    if(margin*2>=config.mapWidth || margin*2>=config.mapHeight)
    {
        std::cerr << "[city] flattenMargin " << margin << " eats the whole chunk, ignored" << std::endl;
        margin=0;
    }
    unsigned int indexCity=0;
    while(indexCity<cities.size())
    {
        const City &city=cities.at(indexCity);
        const QRectF chunk(city.x*config.mapWidth+margin,city.y*config.mapHeight+margin,
                           config.mapWidth-2*margin,config.mapHeight-2*margin);
        //rectangle / circle / octagon are three ways to build ONE polygon
        QPolygonF polygon;
        if(config.cityFlattenShape=="circle")
        {
            float radius=chunk.width()/2.0;
            if(chunk.height()/2.0<radius)
                radius=chunk.height()/2.0;
            polygon=TerrainFlattener::circlePolygon(chunk.center(),radius,32);
        }
        else
        {
            if(config.cityFlattenShape=="octagon")
                polygon=TerrainFlattener::octagonPolygon(chunk,chunk.width()/4.0);
            else
                polygon=QPolygonF(chunk);
        }
        //the terrain the town already sits on: the band MOST of its cells have
        //(band 0 is water, a town is not built on it), and the mean noise value of
        //that band so the forced value stays inside it
        unsigned int heightCount[5];
        float heightSum[5];
        unsigned int moisureCount[7];
        float moisureSum[7];
        unsigned int bandIndex=0;
        while(bandIndex<5)
        {
            heightCount[bandIndex]=0;
            heightSum[bandIndex]=0.0;
            bandIndex++;
        }
        bandIndex=0;
        while(bandIndex<7)
        {
            moisureCount[bandIndex]=0;
            moisureSum[bandIndex]=0.0;
            bandIndex++;
        }
        //every voronoi zone painting a cell of the shape: those are the ones that
        //would cut the town, they must all take the flat value
        std::unordered_set<unsigned int> paintingZones;
        unsigned int tileY=city.y*config.mapHeight;
        while(tileY<city.y*config.mapHeight+config.mapHeight)
        {
            unsigned int tileX=city.x*config.mapWidth;
            while(tileX<city.x*config.mapWidth+config.mapWidth)
            {
                if(tileX<worldWidth && tileY<worldHeight
                        && polygon.containsPoint(QPointF(tileX+0.5,tileY+0.5),Qt::OddEvenFill))
                {
                    const unsigned int zoneIndex=VoronioForTiledMapTmx::voronoiMap.tileToPolygonZoneIndex[tileX+tileY*worldWidth].index;
                    const VoronioForTiledMapTmx::PolygonZone &zone=VoronioForTiledMapTmx::voronoiMap.zones.at(zoneIndex);
                    paintingZones.insert(zoneIndex);
                    if(zone.height<5)
                    {
                        heightCount[zone.height]++;
                        heightSum[zone.height]+=zone.heightFloat;
                    }
                    if(zone.moisure<7)
                    {
                        moisureCount[zone.moisure]++;
                        moisureSum[zone.moisure]+=zone.moisureFloat;
                    }
                }
                tileX++;
            }
            tileY++;
        }
        //dominant land height band
        unsigned int bestHeight=0;
        bandIndex=1;
        while(bandIndex<5)
        {
            if(heightCount[bandIndex]>0)
                if(bestHeight==0 || heightCount[bandIndex]>heightCount[bestHeight])
                    bestHeight=bandIndex;
            bandIndex++;
        }
        unsigned int bestMoisure=0;
        bandIndex=1;
        while(bandIndex<7)
        {
            if(moisureCount[bandIndex]>0)
                if(bestMoisure==0 || moisureCount[bandIndex]>moisureCount[bestMoisure])
                    bestMoisure=bandIndex;
            bandIndex++;
        }
        if(bestHeight==0 || bestMoisure==0)
            std::cerr << "No land under the city " << city.name << ", left unflattened" << std::endl;
        else
        {
            const float flatHeight=heightSum[bestHeight]/(float)heightCount[bestHeight];
            const float flatMoisure=moisureSum[bestMoisure]/(float)moisureCount[bestMoisure];
            const unsigned int flatIndex=flattener.addPolygon(polygon,flatHeight,flatMoisure,config.cityFlattenFalloff);
            //a PORT and a town beside a sea route keep their water, every other town is
            //flattened whole
            const bool port=(indexCity<portCity.size() && portCity.at(indexCity)!=0);
            flattener.setKeepWater(flatIndex,port || touchesWaterRoute(city.x,city.y,config.mapXCount));
            std::unordered_set<unsigned int>::const_iterator zoneIterator=paintingZones.cbegin();
            while(zoneIterator!=paintingZones.cend())
            {
                flattener.bindZone(*zoneIterator,flatIndex);
                ++zoneIterator;
            }
        }
        indexCity++;
    }
}

void LoadMapAll::addBuildingChain(const std::string &baseName, const std::string &description, const MapBrush::MapTemplate &mapTemplatebuilding, Tiled::Map &worldMap,
                                  const uint32_t &x, const uint32_t &y, const unsigned int mapWidth, const unsigned int mapHeight,
                                  const std::pair<uint8_t, uint8_t> pos, const City &city,const std::string &zone,
                                  const BotKind &botKind, const SettingsAll::SettingsExtra &setting,
                                  const std::vector<RoadMonster> &monsterPool, const uint8_t &level,
                                  const std::string &gymTypeName, const std::vector<std::string> &gymTypeMonsters,
                                  const BuildingVariant &variant)
{
    bool ok=false;
    //search the brush door and retarget
    std::unordered_map<Tiled::MapObject*,Tiled::Properties> oldValue;
    std::vector<Tiled::MapObject*> doors=getDoorsListAndTp(mapTemplatebuilding.tiledMap);
    unsigned int index=0;
    while(index<(unsigned int)doors.size())
    {
        Tiled::MapObject* object=doors.at(index);
        Tiled::Properties properties=object->properties();
        oldValue[object]=object->properties();
        if(mapTemplatebuilding.otherMap.size()>1)
            properties["map"]=QString::fromStdString(baseName)+"/"+properties.value("map").toString();
        else
            properties["map"]=QString::fromStdString(baseName);
        object->setProperties(properties);
        index++;
    }
    MapBrush::brushTheMap(worldMap,mapTemplatebuilding,x*mapWidth+pos.first,y*mapHeight+pos.second,MapBrush::mapMask,true);
    index=0;
    while(index<(unsigned int)doors.size())//reset to the old value
    {
        Tiled::MapObject* object=doors.at(index);
        object->setProperties(oldValue.at(object));
        index++;
    }
    doors.clear();
    //search next hop door and retarget
    {
        unsigned int indexMap=0;
        while(indexMap<mapTemplatebuilding.otherMap.size())
        {
            std::vector<Tiled::MapObject*> doorsLocale=getDoorsListAndTp(mapTemplatebuilding.otherMap.at(indexMap));
            doors.insert(doors.end(),doorsLocale.begin(),doorsLocale.end());
            unsigned int index=0;
            while(index<(unsigned int)doorsLocale.size())
            {
                Tiled::MapObject* object=doorsLocale.at(index);
                Tiled::Properties properties=object->properties();
                oldValue[object]=properties;
                if(properties.value("map").toString().toStdString()==mapTemplatebuilding.name)
                {
                    if(mapTemplatebuilding.otherMap.size()>1)
                        properties["map"]="../"+QString::fromStdString(LoadMapAll::lowerCase(city.name));
                    else
                        properties["map"]=QString::fromStdString(LoadMapAll::lowerCase(city.name));
                    properties["x"]=QString::number(properties.value("x").toUInt(&ok)+pos.first);
                    if(!ok)
                    {
                        std::cerr << "For one tmx map, x is not a number: " << properties.value("x").toString().toStdString() << std::endl;
                        abort();
                    }
                    properties["y"]=QString::number(properties.value("y").toUInt(&ok)+pos.second);
                    if(!ok)
                    {
                        std::cerr << "For one tmx map, y is not a number: " << properties.value("y").toString().toStdString() << std::endl;
                        abort();
                    }
                    object->setProperties(properties);
                }
                index++;
            }
            indexMap++;
        }
    }
    //write all next hop
    index=0;
    while(index<(unsigned int)mapTemplatebuilding.otherMap.size())
    {
        Tiled::Map *nextHopMap=mapTemplatebuilding.otherMap.at(index);
        Tiled::Properties properties=nextHopMap->properties();

        //Rebuild the <bot> definitions of this floor from the template's own
        //floor-N.xml SKELETON: the bots, their position, look direction and
        //skin come from the template, the CONTENT (names, lines, shop
        //catalogue, fight teams) is regenerated for this city. Done BEFORE the
        //tmx is written: it also repairs the bot objects in place (missing
        //type="bot", duplicated id, unknown skin).
        std::string filePath=("/dest/map/main/"+LoadMap::mainCode().toStdString()+"/")+LoadMapAll::lowerCase(city.name)+"/"+baseName+".tmx";
        if(mapTemplatebuilding.otherMap.size()>1)
            filePath=("/dest/map/main/"+LoadMap::mainCode().toStdString()+"/")+LoadMapAll::lowerCase(city.name)+"/"+baseName+"/"+mapTemplatebuilding.otherMapName.at(index)+".tmx";
        std::string xmlRelativePath=filePath.substr(std::string("/dest/map/").size());
        xmlRelativePath=xmlRelativePath.substr(0,xmlRelativePath.size()-4)+".xml";
        std::vector<Tiled::MapObject*> injectedBots;
        const QString botXml=interiorBotXml(variant,mapTemplatebuilding.otherMapName.at(index),
                                            xmlRelativePath,nextHopMap,botKind,city,setting,
                                            monsterPool,level,gymTypeName,gymTypeMonsters,
                                            injectedBots);

        QFileInfo fileInfo(QCoreApplication::applicationDirPath()+QString::fromStdString(filePath));
        QDir mapDir(fileInfo.absolutePath());
        if(!mapDir.mkpath(fileInfo.absolutePath()))
        {
            std::cerr << "Unable to create path: " << fileInfo.absolutePath().toStdString() << std::endl;
            abort();
        }
        Tiled::MapWriter maprwriter;

#ifdef TILED_CSV
        nextHopMap->setLayerDataFormat(Tiled::Map::CSV);  // DEBUG
#else
        //canonical datapack encoding: base64 + zstd (like the hand-made
        //reference maps), smaller than the libtiled default zlib.
        nextHopMap->setLayerDataFormat(Tiled::Map::Base64Zstandard);
#endif

        //a building interior is an INDOOR map: keep the map properties the
        //template author drew (template-check.py enforces type="indoor" there)
        //and add the property when the template lacks it. Clearing them all
        //dropped "indoor" from every written interior.
        {
            Tiled::Properties indoorProperties=properties;
            if(!indoorProperties.contains("type"))
                indoorProperties["type"]="indoor";
            nextHopMap->setProperties(indoorProperties);
        }
        //MapWriter writes each tileset relative to the file it is writing, from
        //the tileset's own fileName: point them at the SHIPPED copy (absolute)
        //so the reference stays inside the generated label, then put them back.
        std::vector<std::pair<Tiled::Tileset *,QString> > tilesetNames;
        {
            int tilesetIndex=0;
            while(tilesetIndex<nextHopMap->tilesetCount())
            {
                Tiled::Tileset * const tileset=nextHopMap->tilesetAt(tilesetIndex).get();
                const QString staged=LoadMap::shipTileset(
                            LoadMap::pooledTileset(QFileInfo(tileset->fileName()).fileName()));
                if(!tileset->fileName().isEmpty() && !staged.isEmpty())
                {
                    tilesetNames.push_back(std::pair<Tiled::Tileset *,QString>(tileset,tileset->fileName()));
                    tileset->setFileName(staged);
                }
                tilesetIndex++;
            }
        }
        if(!maprwriter.writeMap(nextHopMap,fileInfo.absoluteFilePath()))
        {
            std::cerr << "Unable to write " << fileInfo.absoluteFilePath().toStdString() << std::endl;
            abort();
        }
        {
            unsigned int restoreIndex=0;
            while(restoreIndex<tilesetNames.size())
            {
                tilesetNames.at(restoreIndex).first->setFileName(tilesetNames.at(restoreIndex).second);
                restoreIndex++;
            }
        }
        nextHopMap->setProperties(properties);

        {
            QString xmlPath(fileInfo.absoluteFilePath());
            xmlPath.remove(xmlPath.size()-4,4);
            xmlPath+=".xml";
            QFile xmlinfo(xmlPath);
            if(xmlinfo.open(QFile::WriteOnly))
            {
                QString content("<map");
                //a building interior is always indoor: the template tmx does not
                //always carry the property, the engine needs it
                if(properties.contains("type"))
                    content+=" type=\""+properties.value("type").toString()+"\"";
                else
                    content+=" type=\"indoor\"";
                if(!zone.empty())
                    content+=" zone=\""+QString::fromStdString(zone)+"\"";
                content+=">\n"
                         "  <name>"+QString::fromStdString(description)+"</name>\n";
                content+=botXml;
                content+="</map>";
                QByteArray contentData(content.toUtf8());
                xmlinfo.write(contentData.constData(),contentData.size());
                xmlinfo.close();
            }
            else
            {
                std::cerr << "Unable to write " << xmlPath.toStdString() << std::endl;
                abort();
            }
        }

        //the extra gym trainers were added to the SHARED template: remove them so
        //the next city starts from the template as its author drew it
        {
            Tiled::ObjectGroup * const npcGroup=LoadMap::searchObjectGroupByName(*nextHopMap,"Object");
            unsigned int injectedIndex=0;
            while(injectedIndex<injectedBots.size())
            {
                if(npcGroup!=NULL)
                    npcGroup->removeObject(injectedBots.at(injectedIndex));
                delete injectedBots.at(injectedIndex);
                injectedIndex++;
            }
        }
        index++;
    }
    //reset next hop
    {
        unsigned int index=0;
        while(index<(unsigned int)doors.size())//reset to the old value
        {
            Tiled::MapObject* object=doors.at(index);
            object->setProperties(oldValue.at(object));
            index++;
        }
    }
    doors.clear();
}

void LoadMapAll::loadMapTemplate(const char * folderName, MapBrush::MapTemplate &mapTemplate, const QString &fileName, const unsigned int mapWidth, const unsigned int mapHeight, Tiled::Map &worldMap)
{
    Tiled::Map *map=LoadMap::readMap(QString("template/")+QString(folderName)+fileName+".tmx");
    if((unsigned int)map->width()>mapWidth)
    {
        std::cout << "map->width()>mapWitdh for city" << std::endl;
        abort();
    }
    if((unsigned int)map->height()>mapHeight)
    {
        std::cout << "map->height()>mapHeight for city" << std::endl;
        abort();
    }
    mapTemplate=MapBrush::tiledMapToMapTemplate(map,worldMap);
    //reset the auto detection to grab ALL
    mapTemplate.x=0;
    mapTemplate.y=0;
    mapTemplate.name=fileName.toStdString();
    mapTemplate.width=map->width();
    mapTemplate.height=map->height();
    //force collision layer
    if(LoadMap::haveTileLayer(*map,"Walkable"))
        mapTemplate.baseLayerIndex=LoadMap::searchTileIndexByName(*map,"Walkable");
    else if(LoadMap::haveTileLayer(*map,"OnGrass"))
        mapTemplate.baseLayerIndex=LoadMap::searchTileIndexByName(*map,"OnGrass");
    //else do nothing

    if(mapTemplate.templateTilesetToMapTileset.empty())
    {
        std::cerr << "LoadMapAll::addCityContent(): mapTemplate.templateTilesetToMapTileset.empty()" << std::endl;
        abort();
    }

    //now search the next map
    std::vector<Tiled::Map *> mapList;
    std::vector<std::string> mapToLoad;
    std::unordered_map<std::string,unsigned int> fileToIndex;
    mapToLoad.push_back(fileName.toStdString());
    //an exterior with no door object still has its interior: the generator wires
    //the door itself (wireBuildingDoors), so floor-0 must join the chain here
    if(fileName!="floor-0" && QFile::exists(QCoreApplication::applicationDirPath()+
                                            "/template/"+QString(folderName)+"floor-0.tmx"))
        mapToLoad.push_back("floor-0");
    while(!mapToLoad.empty())
    {
        const std::string mapFile=mapToLoad.front();
        mapToLoad.erase(mapToLoad.cbegin());
        if(fileToIndex.find(mapFile)!=fileToIndex.cend())
        {}//already loaded through another door
        else
        {
            Tiled::Map *mapPointer;
            if(mapFile==fileName.toStdString())
                mapPointer=map;
            else
            {
                mapPointer=LoadMap::readMap(QString("template/")+QString(folderName)+QString::fromStdString(mapFile)+".tmx");
                mapTemplate.otherMapName.push_back(mapFile);
            }
            fileToIndex[mapFile]=mapList.size();
            mapList.push_back(mapPointer);
            std::vector<Tiled::MapObject*> doors=getDoorsListAndTp(mapPointer);
            unsigned int index=0;
            while(index<(unsigned int)doors.size())
            {
                Tiled::MapObject* object=doors.at(index);
                Tiled::Properties properties=object->properties();
                const std::string &mapString=properties.value("map").toString().toStdString();
                if(fileToIndex.find(mapString)!=fileToIndex.cend()
                        || vectorcontainsAtLeastOne(mapToLoad,mapString))
                {}//already loaded or queued
                else if(!QFile::exists(QCoreApplication::applicationDirPath()+"/template/"+
                                       QString(folderName)+QString::fromStdString(mapString)+".tmx"))
                {
                    //a hand made door pointing at a map that is not in this
                    //template folder (copy/paste between templates): the
                    //generator rewires it in wireBuildingDoors()
                    std::cerr << "Template " << folderName << ": door to the unknown map \""
                              << mapString << "\", rewired" << std::endl;
                }
                else
                    mapToLoad.push_back(mapString);
                object->setProperties(properties);
                index++;
            }
        }
    }
    mapList.erase(mapList.cbegin());
    mapTemplate.otherMap=mapList;
    if(mapTemplate.otherMap.size()!=mapTemplate.otherMapName.size())
    {
        std::cerr << "mapTemplate.otherMap.size()!=mapTemplate.otherMapName.size()" << std::endl;
        abort();
    }
}

std::vector<Tiled::MapObject*> LoadMapAll::getDoorsListAndTp(Tiled::Map * map)
{
    std::vector<Tiled::MapObject*> doors;
    const Tiled::ObjectGroup * const objectGroup=LoadMap::searchObjectGroupByName(*map,"Moving");
    if(objectGroup!=NULL)
    {
        const QList<Tiled::MapObject*> &objects=objectGroup->objects();
        unsigned int index=0;
        while(index<(unsigned int)objects.size())
        {
            Tiled::MapObject* object=objects.at(index);
            if(object->type()=="door" || object->type()=="teleport on it" || object->type()=="teleport on push")
            {
                Tiled::Properties properties=object->properties();
                if(properties.contains("map"))
                    doors.push_back(object);
            }
            index++;
        }
    }
    return doors;
}

void LoadMapAll::deleteMapList(MapBrush::MapTemplate &mapTemplatebuilding)
{
    // delete mapTemplatebuilding.tiledMap; // FIX Libtiled 1.3.x - Tiled::Map is now smart pointer and is deleted automaticaly
    mapTemplatebuilding.tiledMap=NULL;
    unsigned int index=0;
    while(index<mapTemplatebuilding.otherMap.size())
    {
        // delete mapTemplatebuilding.otherMap.at(index); // FIX Libtiled 1.3.x - Tiled::Map is now smart pointer and is deleted automaticaly
        index++;
    }
    mapTemplatebuilding.otherMap.clear();
    mapTemplatebuilding.otherMapName.clear();
}

void LoadMapAll::addMapChange(Tiled::Map &worldMap, const unsigned int &mapXCount, const unsigned int &mapYCount)
{
    Tiled::ObjectGroup * const movingLayer=LoadMap::searchObjectGroupByName(worldMap,"Moving");
    const Tiled::Tileset * const invisibleTileset=LoadMap::searchTilesetByName(worldMap,"invisible");

    Tiled::Cell newCell;
    newCell.setFlippedAntiDiagonally(false);
    newCell.setFlippedHorizontally(false);
    newCell.setFlippedVertically(false);
    newCell.setTile(invisibleTileset->tileAt(3));

    const unsigned int mapWidth=worldMap.width()/mapXCount;
    const unsigned int mapHeight=worldMap.height()/mapYCount;
    unsigned int y=0;
    while(y<mapYCount)
    {
        unsigned int x=0;
        while(x<mapXCount)
        {
            const uint8_t &zoneOrientation=LoadMapAll::mapPathDirection[x+y*mapXCount];
            if(zoneOrientation!=0)
            {
                int tileWidth = worldMap.tileWidth();
                int tileHeight = worldMap.tileHeight();

                QDir mapDir(QFileInfo(QString::fromStdString(LoadMapAll::getMapFile(x,y))).absoluteDir());
                if(zoneOrientation&Orientation_left)
                {
                    int tiles_x = x*mapWidth;
                    //ROW 0 OF THE MAP, not the middle of the side. The engine does
                    //NOT read this object as a teleport on one cell: it stores the
                    //neighbour plus an OFFSET taken from the object itself
                    //(Map_loaderMain.cpp: y_offset=objectTileY-1) and a crossing at
                    //row y lands at row y+offset on the other map
                    //(MoveOnTheMap.hpp). The middle of the side therefore shifted
                    //every crossing by 21 rows onto whatever was there, and 612 of
                    //the 804 border links of a world had no crossable row left at
                    //all. Row 0 (written as row 1, the -1 object convention) is an
                    //offset of 0: the player comes out where they went in.
                    int tiles_y = y*mapHeight+1;

                    // Convert to pixel units when creating a new Tiled::MapObject
                    // FIX: API change in v0.10.x - MapObjects now use pixel units instead of tile units
                    int pixels_x = tiles_x * worldMap.tileWidth();
                    int pixels_y = tiles_y * worldMap.tileHeight();

                    Tiled::MapObject* newobject=new Tiled::MapObject("","border-left",QPointF(pixels_x, pixels_y),QSizeF(tileWidth,tileHeight));
                    const QString nextMap(mapDir.relativeFilePath(QString::fromStdString(LoadMapAll::getMapFile(x-1,y))));
                    newobject->setProperty("map",nextMap);
                    newobject->setCell(newCell);
                    movingLayer->addObject(newobject);
                }
                if(zoneOrientation&Orientation_right)
                {
                    int tiles_x = x*mapWidth+mapWidth-1;
                    //row 0, for an offset of 0 — see border-left above
                    int tiles_y = y*mapHeight+1;

                    // Convert to pixel units when creating a new Tiled::MapObject
                    // FIX: API change in v0.10.x - MapObjects now use pixel units instead of tile units
                    int pixels_x = tiles_x * worldMap.tileWidth();
                    int pixels_y = tiles_y * worldMap.tileHeight();

                    Tiled::MapObject* newobject=new Tiled::MapObject("","border-right",QPointF(pixels_x,pixels_y),QSizeF(tileWidth,tileHeight));
                    const QString nextMap(mapDir.relativeFilePath(QString::fromStdString(LoadMapAll::getMapFile(x+1,y))));
                    newobject->setProperty("map",nextMap);
                    newobject->setCell(newCell);
                    movingLayer->addObject(newobject);
                }
                if(zoneOrientation&Orientation_top)
                {
                    //column 0, for an offset of 0: the engine takes x_offset from
                    //the object column (no -1 on x) and a crossing at column x
                    //lands at column x+offset — see border-left above
                    qreal tiles_x = x*mapWidth;
                    qreal tiles_y = y*mapHeight+1;

#ifdef DEBUG_DANIJEL
                    std::cout << "DEBUG border-top: Coord = " << x << ", " << y << std::endl;
                    std::cout << "DEBUG border-top: Tiles = " << tiles_x << ", " << tiles_y << std::endl;
#endif

                    // Convert to pixel units when creating a new Tiled::MapObject
                    // FIX: API change in v0.10.x - MapObjects now use pixel units instead of tile units
                    qreal pixels_x = tiles_x * worldMap.tileWidth();
                    qreal pixels_y = tiles_y * worldMap.tileHeight();

                    Tiled::MapObject* newobject=new Tiled::MapObject("","border-top",QPointF(pixels_x, pixels_y),QSizeF(tileWidth,tileHeight));
                    const QString nextMap(mapDir.relativeFilePath(QString::fromStdString(LoadMapAll::getMapFile(x,y-1))));
                    newobject->setProperty("map",nextMap);
                    newobject->setCell(newCell);
                    movingLayer->addObject(newobject);
                }
                if(zoneOrientation&Orientation_bottom)
                {
                    //column 0, for an offset of 0 — see border-top above
                    qreal tiles_x = x*mapWidth;
                    qreal tiles_y = y*mapHeight+mapHeight;

#ifdef DEBUG_DANIJEL
                    std::cout << "DEBUG border-bottom: Coord = " << x << ", " << y << std::endl;
                    std::cout << "DEBUG border-bottom: Tiles = " << tiles_x << ", " << tiles_y << std::endl;
#endif

                    // Convert to pixel units when creating a new Tiled::MapObject
                    // FIX: API change in v0.10.x - MapObjects now use pixel units instead of tile units
                    qreal pixels_x = tiles_x * worldMap.tileWidth();
                    qreal pixels_y = tiles_y * worldMap.tileHeight();

                    Tiled::MapObject* newobject=new Tiled::MapObject("","border-bottom",QPointF(pixels_x, pixels_y),QSizeF(tileWidth,tileHeight));
                    const QString nextMap(mapDir.relativeFilePath(QString::fromStdString(LoadMapAll::getMapFile(x,y+1))));
                    newobject->setProperty("map",nextMap);
                    newobject->setCell(newCell);
                    movingLayer->addObject(newobject);
                }
            }
            x++;
        }
        y++;
    }
}

std::string LoadMapAll::getMapFile(const unsigned int &x, const unsigned int &y)
{
    if(haveCityEntry(citiesCoordToIndex,x,y))
    {
        const LoadMapAll::City &city=LoadMapAll::cities.at(LoadMapAll::citiesCoordToIndex.at(x).at(y));
        return LoadMap::destMainDir().toStdString()+LoadMapAll::lowerCase(city.name)+"/"+LoadMapAll::lowerCase(city.name);
    }

    const RoadIndex &roadIndex=roadCoordToIndex.at(x).at(y);
    const LoadMapAll::Road &road=LoadMapAll::roads.at(roadIndex.roadIndex);
    if(road.haveOnlySegmentNearCity)
    {
        if(roadIndex.cityIndex.empty())
        {
            std::cerr << "road.haveOnlySegmentNearCity and roadIndex.cityIndex.empty()" << std::endl;
            abort();
        }
        const LoadMapAll::RoadToCity &cityIndex=roadIndex.cityIndex.front();
        return LoadMap::destMainDir().toStdString()+
                LoadMapAll::lowerCase(LoadMapAll::cities.at(cityIndex.cityIndex).name)+"/road-"+std::to_string(roadIndex.roadIndex+1)+
                "-"+LoadMapAll::orientationToString(LoadMapAll::reverseOrientation(cityIndex.orientation));
    }
    else
    {
        const unsigned int &indexCoord=vectorindexOf(road.coords,std::pair<uint16_t,uint16_t>(x,y));
        return LoadMap::destMainDir().toStdString()+"road-"+
                std::to_string(roadIndex.roadIndex+1)+"/"+std::to_string(indexCoord+1);
    }
}

std::string LoadMapAll::lowerCase(std::string str)
{
    std::transform(str.begin(),str.end(),str.begin(),::tolower);
    return str;
}
