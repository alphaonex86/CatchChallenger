#include <QApplication>
#include <QSettings>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QCoreApplication>
#include <iostream>

#include <libtiled/mapwriter.h>
#include <libtiled/savefile.h>
#include <libtiled/mapobject.h>
#include <libtiled/objectgroup.h>

#include "znoise/headers/Simplex.hpp"
#include "CustomRand.h"
#include "VoronioForTiledMapTmx.h"
#include "LoadMap.h"
#include "TransitionTerrain.h"
#include "Settings.h"
#include "MapPlants.h"
#include "MiniMap.h"

#include <libtiled/tileset.h>
#include <libtiled/map.h>
#include <memory>

std::vector<Tiled::SharedTileset> LoadMap_tilesets_hack;
std::vector<std::unique_ptr<Tiled::Map>> LoadMap_map_hack;
std::vector<Tiled::SharedTileset> MapBrush_tilesets_hack;

/*To do: Tree/Grass, Rivers
http://www-cs-students.stanford.edu/~amitp/game-programming/polygon-map-generation/*/
/*template<typename T, size_t C, size_t R>  Matrix { std::array<T, C*R> };
 * operator[](int c, int r) { return arr[C*r+c]; }*/

int main(int argc, char *argv[])
{
    // Avoid performance issues with X11 engine when rendering objects
#ifdef Q_WS_X11
    QApplication::setGraphicsSystem(QStringLiteral("raster"));
#endif

    QApplication a(argc, argv);
    //a run is reproducible: no fdatasync per written map, it was 80% of the wall time
    Tiled::SaveFile::setSafeSavingEnabled(false);
    QElapsedTimer t;

    a.setOrganizationDomain(QStringLiteral("catchchallenger"));
    a.setApplicationName(QStringLiteral("map-procedural-generation-terrain"));
    a.setApplicationVersion(QStringLiteral("1.0"));

    if(!QFile::exists(QCoreApplication::applicationDirPath()+"/settings.ini"))
        QFile::copy(":/settings.ini",QCoreApplication::applicationDirPath()+"/settings.ini");
    //Work on a COPY: QSettings rewrites the whole file when putDefaultSettings
    //adds a key it does not have yet, and that strips every comment out of the
    //operator's config. The generator reads the settings, it never edits them.
    const QString settingsRunPath=QCoreApplication::applicationDirPath()+"/settings-run.ini";
    if(QFile::exists(settingsRunPath))
        if(!QFile::remove(settingsRunPath))
        {
            std::cerr << "Unable to replace " << settingsRunPath.toStdString() << std::endl;
            return 1;
        }
    if(!QFile::copy(QCoreApplication::applicationDirPath()+"/settings.ini",settingsRunPath))
    {
        std::cerr << "Unable to copy settings.ini to " << settingsRunPath.toStdString() << std::endl;
        return 1;
    }
    //IniFormat, not NativeFormat: NativeFormat only means "ini file" on Unix — on
    //Windows it is the system REGISTRY and the file would be ignored
    QSettings settings(settingsRunPath,QSettings::IniFormat);
    //the tool ships the tilesets it needs; stage them so a fresh build directory
    //generates with no manual copy and no datapack at hand
    if(!LoadMap::stageTilesetPool(QCoreApplication::applicationDirPath()+"/tileset"))
        return 1;
    //the label the base terrain is written under, once, for every path below
    LoadMap::resolveMainCode(settings);
    std::cout << "Generating the map label \"" << LoadMap::mainCode().toStdString() << "\"" << std::endl;
    //Created NOW, not at write time: the template tilesets are resolved as
    //"<label dir>/../../tileset/x.tsx", and the kernel cannot walk ".." through a
    //directory that does not exist yet, so every template load would fail.
    if(!QDir().mkpath(LoadMap::destMainDir()))
    {
        std::cerr << "Unable to create " << LoadMap::destMainDir().toStdString() << std::endl;
        return 1;
    }
    Settings::putDefaultSettings(settings);
    Settings::Setting config;
    Settings::populateSettings(settings, config);
    customRandSeed(config.seed);

    {
        const unsigned int totalWidth=config.mapWidth*config.mapXCount;
        const unsigned int totalHeight=config.mapHeight*config.mapYCount;
        t.start();
        const Grid &grid = VoronioForTiledMapTmx::generateGrid(totalWidth,totalHeight,30*config.mapXCount*config.mapYCount*config.scale_Zone,VoronioForTiledMapTmx::SCALE);
        qDebug("generateGrid took %lld ms", t.elapsed());

        const float noiseMapScaleMoisure=0.005f/((config.mapXCount+config.mapYCount)/2)*config.scale_TerrainMoisure*((config.mapXCount+config.mapYCount)/2);
        const float noiseMapScaleMap=0.005f/((config.mapXCount+config.mapYCount)/2)*config.scale_TerrainMap*((config.mapXCount+config.mapYCount)/2);
        Simplex heighmap(config.seed+500);
        Simplex moisuremap(config.seed+5200);

        t.start();
        VoronioForTiledMapTmx::voronoiMap=VoronioForTiledMapTmx::computeVoronoi(grid,totalWidth,totalHeight,config.tileStep);
        VoronioForTiledMapTmx::voronoiMap1px=VoronioForTiledMapTmx::computeVoronoi(grid,totalWidth,totalHeight,1);
        if(VoronioForTiledMapTmx::voronoiMap.zones.size()!=grid.size())
            abort();
        qDebug("computeVoronoi took %lld ms", t.elapsed());

        {
            Tiled::Map tiledMap(Tiled::Map::Orientation::Orthogonal,totalWidth,totalHeight,16,16);
            QHash<QString,Tiled::Tileset *> cachedTileset;
            LoadMap::addTerrainLayer(tiledMap,config.dotransition);
            LoadMap::loadAllTileset(cachedTileset,tiledMap);

            if(config.displayzone)
            {
                std::vector<std::vector<Tiled::ObjectGroup *> > arrayTerrainPolygon;
                Tiled::ObjectGroup *layerZoneWaterPolygon=LoadMap::addDebugLayer(tiledMap,arrayTerrainPolygon,true);
                std::vector<std::vector<Tiled::ObjectGroup *> > arrayTerrainTile;
                Tiled::ObjectGroup *layerZoneWaterTile=LoadMap::addDebugLayer(tiledMap,arrayTerrainTile,false);
                LoadMap::addPolygoneTerrain(arrayTerrainPolygon,layerZoneWaterPolygon,arrayTerrainTile,layerZoneWaterTile,grid,VoronioForTiledMapTmx::voronoiMap,heighmap,moisuremap,noiseMapScaleMoisure,noiseMapScaleMap,tiledMap.width(),tiledMap.height());
            }
            {
                t.start();
                LoadMap::addTerrain(grid,VoronioForTiledMapTmx::voronoiMap,heighmap,moisuremap,noiseMapScaleMoisure,noiseMapScaleMap,tiledMap.width(),tiledMap.height());
                LoadMap::addTerrain(grid,VoronioForTiledMapTmx::voronoiMap1px,heighmap,moisuremap,noiseMapScaleMoisure,noiseMapScaleMap,tiledMap.width(),tiledMap.height(),0,0,false);
                qDebug("Add terrain took %lld ms", t.elapsed());
                MapBrush::initialiseMapMask(tiledMap);
                if(config.dotransition)
                {
                    t.start();
                    TransitionTerrain::addTransitionGroupOnMap(tiledMap);
                    TransitionTerrain::addTransitionOnMap(tiledMap);
                    qDebug("Transitions took %lld ms", t.elapsed());
                }
                t.start();
                TransitionTerrain::mergeDown(tiledMap);
                qDebug("mergeDown took %lld ms", t.elapsed());
                TransitionTerrain::changeTileLayerOrder(tiledMap);
            }
            if(config.dominimap)
            {
                t.start();
                MiniMap::makeMap(heighmap,moisuremap,noiseMapScaleMoisure,noiseMapScaleMap,tiledMap.width(),tiledMap.height(),config.miniMapDivisor).save(QCoreApplication::applicationDirPath()+"/miniMapLinear.png","PNG");
                MiniMap::makeMapTiled(tiledMap.width(),tiledMap.height()).save(QCoreApplication::applicationDirPath()+"/miniMapPixel.png","PNG");
                MiniMap::makeMapTerrainOverview();
                qDebug("dominimap %lld ms", t.elapsed());
            }

            if(config.dovegetation)
            {
                t.start();
                MapPlants::addVegetation(tiledMap,VoronioForTiledMapTmx::voronoiMap);
                qDebug("Vegetation took %lld ms", t.elapsed());
            }
            {
                Tiled::ObjectGroup *layerZoneChunk=new Tiled::ObjectGroup("Chunk",0,0);
                layerZoneChunk->setColor(QColor("#ffe000"));
                tiledMap.addLayer(layerZoneChunk);

                unsigned int mapY=0;
                while(mapY<config.mapYCount)
                {
                    unsigned int mapX=0;
                    while(mapX<config.mapXCount)
                    {
                        Tiled::MapObject *object = new Tiled::MapObject(QString::number(mapX)+","+QString::number(mapY),"",QPointF(0,0), QSizeF(0.0,0.0));

                        unsigned int tiles_x = mapX*config.mapWidth;
                        unsigned int tiles_y = mapY*config.mapHeight;

                        // Convert to pixel units when creating a new Tiled::MapObject
                        // FIX: API change in v0.10.x - MapObjects now use pixel units instead of tile units
                        unsigned int pixels_x = tiles_x * tiledMap.tileWidth();
                        unsigned int pixels_y = tiles_y * tiledMap.tileHeight();

                        object->setPolygon(QPolygonF(QRectF(pixels_x,pixels_y,config.mapWidth*tiledMap.tileWidth(),config.mapHeight*tiledMap.tileHeight())));
                        object->setShape(Tiled::MapObject::Polygon);
                        layerZoneChunk->addObject(object);
                        mapX++;
                    }
                    mapY++;
                }
                layerZoneChunk->setVisible(false);
            }


            Tiled::MapWriter maprwriter;

            tiledMap.setLayerDataFormat(Tiled::Map::CSV);  // DEBUG

            if(!maprwriter.writeMap(&tiledMap,LoadMap::destMainDir()+"all.tmx"))
            {
                std::cerr << "Unable to write " << LoadMap::destMainDir().toStdString() << "all.tmx: "
                          << maprwriter.errorString().toStdString() << std::endl;
                return 1;
            }
        }
        //do tmx split
    }

    return 0;
}
