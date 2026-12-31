#ifndef MINIMAPALL_H
#define MINIMAPALL_H

#include "../map-procedural-generation-terrain/MiniMap.h"
#include <QPainter>
#include <vector>

class MiniMapAll
{
public:
    static QImage makeMapTiled(const unsigned int worldWidthMap, const unsigned int worldHeightMap,
                               const unsigned int mapWidth,const unsigned int mapHeight);
    static void loadRoadIcons(const QString &suffix,std::vector<QImage> &icons);
    static void drawRoad(const uint8_t orientation,QPainter &p,const unsigned int x,const unsigned int y,const unsigned int mapWidth,const unsigned int mapHeight,const std::vector<QImage> &icons);

    static QImage minimapcitybig;
    static QImage minimapcitymedium;
    static QImage minimapcitysmall;
    //boat.png: a crossing is a place on the world map, like a town
    static QImage minimapboat;
};

#endif // MINIMAPALL_H
