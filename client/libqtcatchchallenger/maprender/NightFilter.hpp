#ifndef CATCHCHALLENGER_NIGHTFILTER_H
#define CATCHCHALLENGER_NIGHTFILTER_H

#include "../../../general/base/GeneralType.hpp"

#include <QColor>
#include <QImage>
#include <QOpenGLContext>
#include <QOpenGLTextureBlitter>
#include <QPointer>
#include <QPoint>
#include <QRect>
#include <vector>

class QPainter;
namespace Tiled {
class MapRenderer;
class TileLayer;
}

//What gives light on a displayed map
struct MapLights
{
    CATCHCHALLENGER_TYPE_MAPID mapIndex;
    QPoint position;//of the map, in the scene
    Tiled::MapRenderer *renderer;
    std::vector<const Tiled::TileLayer *> layers;//"Lights": the pixels are the light, colour and strength (alpha)
    std::vector<QPoint> doors;//centre of the lit doors, in the scene
};

//The light on the map: the moon (the colour of the night, of the cave...) plus the lights.
//Coordinates are map pixels. Drawn by both clients after the map.
class NightFilter
{
public:
    NightFilter();
    void setColor(const QColor &color,const unsigned int &steps);//steps=0: at once
    bool nextStep();//false once the colour is reached
    bool isVisible() const;
    qreal darkness() const;//1 once it is dark enough to light the windows, 0 by day
    void paint(QPainter *painter,const QRectF &visible,const std::vector<MapLights> &maps);
private:
    void drawLight(const std::vector<MapLights> &maps);
    void multiplyWithOpenGL(QPainter *painter,const QRect &view);
    void drawMask(const qreal &zoom);//zoom 0: let the painter do it
    QRgb ground(const QRgb &lightPixel) const;

    QColor startColor,endColor,color;
    unsigned int step,stepCount;
    QRect area;//what light and mask cover, larger than the view to not draw them at each move
    std::vector<std::pair<CATCHCHALLENGER_TYPE_MAPID,QPoint> > lightMaps;//the maps drawn into light
    QImage light;//null if no light in this area
    QImage mask;
    QColor maskColor;
    qreal maskZoom;
    QOpenGLTextureBlitter blitter;
    QPointer<QOpenGLContext> blitterContext;//of the blitter, NULL once it is gone
};

#endif
