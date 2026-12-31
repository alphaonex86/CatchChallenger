#include "NightFilter.hpp"

#include <QPaintEngine>
#include <QOpenGLContext>
#include <QPainter>
#include <QRadialGradient>
#include <QtMath>
#include <maprenderer.h>
#include <tilelayer.h>

#define AREA_MARGIN 64//the view moves this far before the light is drawn again
#define AREA_ALIGN 16
#define DOOR_RADIUS 56
#define LIGHT_STRENGTH 3//of a lava or of a lamp, the darker the night the more it is seen
#define LIGHT_SCALE 4//the light has no detail, the map under it has: drawn 16x smaller
#define BLUR_RADIUS_MAX 4//1, 2, 4: strong close to the tile, weak far from it
#define BLUR_REACH ((1+2+4)*2*LIGHT_SCALE)

NightFilter::NightFilter() :
    startColor(0,0,0,0),
    endColor(0,0,0,0),
    color(0,0,0,0),
    step(0),
    stepCount(0),
    maskColor(0,0,0,0),
    maskZoom(0)
{
}

void NightFilter::setColor(const QColor &newColor,const unsigned int &steps)
{
    startColor=color;
    endColor=newColor;
    //fade only the alpha from/to nothing, a transparent colour has no hue
    if(startColor.alpha()==0)
        startColor=QColor(newColor.red(),newColor.green(),newColor.blue(),0);
    if(endColor.alpha()==0)
        endColor=QColor(startColor.red(),startColor.green(),startColor.blue(),0);
    step=0;
    stepCount=steps;
    if(steps==0)
        color=endColor;
}

static int between(const int &from,const int &to,const unsigned int &step,const unsigned int &stepCount)
{
    return from+(to-from)*static_cast<int>(step)/static_cast<int>(stepCount);
}

bool NightFilter::nextStep()
{
    if(step>=stepCount)
        return false;
    step++;
    color=QColor(between(startColor.red(),endColor.red(),step,stepCount),
                 between(startColor.green(),endColor.green(),step,stepCount),
                 between(startColor.blue(),endColor.blue(),step,stepCount),
                 between(startColor.alpha(),endColor.alpha(),step,stepCount));
    return step<stepCount;
}

bool NightFilter::isVisible() const
{
    return color.alpha()!=0;
}

void NightFilter::paint(QPainter *painter,const QRectF &visible,const std::vector<MapLights> &maps)
{
    if(!isVisible())
        return;
    const QRect &view=visible.toAlignedRect();
    //Qt says yes for every OpenGL, but without this extension the mask hides the map
    const QOpenGLContext * const openGL=QOpenGLContext::currentContext();
    const bool multiply=painter->paintEngine()->type()==QPaintEngine::Raster
            || (openGL!=NULL && openGL->hasExtension("GL_KHR_blend_equation_advanced"));
    //without GPU a smooth zoom at each frame is dear: once the fade is over the mask is kept at the size of the screen
    const QTransform transform=painter->worldTransform();
    const bool cpu=painter->paintEngine()->type()==QPaintEngine::Raster && transform.type()<=QTransform::TxScale && step>=stepCount;
    const qreal zoom=cpu?transform.m11():0;
    std::vector<std::pair<CATCHCHALLENGER_TYPE_MAPID,QPoint> > displayed;
    unsigned int index=0;
    while(index<maps.size())
    {
        displayed.push_back(std::pair<CATCHCHALLENGER_TYPE_MAPID,QPoint>(maps.at(index).mapIndex,maps.at(index).position));
        index++;
    }
    if(!area.contains(view) || lightMaps!=displayed)
    {
        const QPoint topLeft(qFloor(static_cast<qreal>(view.left()-AREA_MARGIN)/AREA_ALIGN)*AREA_ALIGN,
                             qFloor(static_cast<qreal>(view.top()-AREA_MARGIN)/AREA_ALIGN)*AREA_ALIGN);
        area=QRect(topLeft,QSize((view.width()+AREA_MARGIN*2)/AREA_ALIGN+2,(view.height()+AREA_MARGIN*2)/AREA_ALIGN+2)*AREA_ALIGN);
        lightMaps=displayed;
        drawLight(maps);
        drawMask(multiply,zoom);
    }
    else if(maskColor!=color || maskZoom!=zoom)
        drawMask(multiply,zoom);
    const QPainter::CompositionMode mode=painter->compositionMode();
    if(multiply)
        painter->setCompositionMode(QPainter::CompositionMode_Multiply);
    if(mask.isNull())
        painter->fillRect(view,QColor::fromRgba(qUnpremultiply(ground(0,multiply))));
    else if(cpu)
    {
        painter->setWorldTransform(QTransform());
        painter->drawPixmap(transform.map(QPointF(area.topLeft())).toPoint(),mask);
        painter->setWorldTransform(transform);
    }
    else
    {
        const bool smooth=painter->testRenderHint(QPainter::SmoothPixmapTransform);
        painter->setRenderHint(QPainter::SmoothPixmapTransform,true);
        painter->drawPixmap(area,mask);
        painter->setRenderHint(QPainter::SmoothPixmapTransform,smooth);
    }
    painter->setCompositionMode(mode);
}

//What the eye sees of a white ground, for each channel: the moon plus this light. Never brighter
//than the day: the eye adapts. A light hides the moon, the sun hides all: alpha 0. Without
//the multiply of the painter: the nearest plain colour to put over the map.
QRgb NightFilter::ground(const QRgb &lightPixel,const bool &multiply) const
{
    static const int full=255*255;
    const int alpha=color.alpha();
    const int moonSeen=255-qAlpha(lightPixel);
    //twice the colour: a multiply gives less of it to a dark ground than a paint over it
    const int moonColor=multiply?2:1;
    const int moonRed=qMin(full,full-alpha*(255-color.red()*moonColor));
    const int moonGreen=qMin(full,full-alpha*(255-color.green()*moonColor));
    const int moonBlue=qMin(full,full-alpha*(255-color.blue()*moonColor));
    int red=moonRed/255*moonSeen+qRed(lightPixel)*alpha*LIGHT_STRENGTH;
    int green=moonGreen/255*moonSeen+qGreen(lightPixel)*alpha*LIGHT_STRENGTH;
    int blue=moonBlue/255*moonSeen+qBlue(lightPixel)*alpha*LIGHT_STRENGTH;
    const int moon=qMax(moonRed,qMax(moonGreen,moonBlue));
    const int brightest=qMax(moon,qMax(red,qMax(green,blue)));
    //from the moon to the day without a visible edge
    const unsigned int dark=static_cast<unsigned int>(full-moon);
    int seen=full;
    if(dark!=0)
        seen-=static_cast<int>(dark*dark/(dark+static_cast<unsigned int>(brightest-moon)));
    const int divider=qMax(1,brightest/255);
    red=qMin(255,red/divider*(seen/255)/255);
    green=qMin(255,green/divider*(seen/255)/255);
    blue=qMin(255,blue/divider*(seen/255)/255);
    if(multiply)
        return qRgb(red,green,blue);
    const int darkest=qMin(red,qMin(green,blue));
    return qRgba(red-darkest,green-darkest,blue-darkest,255-darkest);
}

//mean of the 2*radius+1 pixels around each one, nothing outside of the line
static void blurLine(uchar * const line,const int &count,const int &stride,const int &radius,std::vector<uchar> &copy)
{
    copy.resize(count);
    int channel=0;
    while(channel<4)
    {
        int index=0;
        while(index<count)
        {
            copy[index]=line[index*stride+channel];
            index++;
        }
        int sum=0;
        index=-radius;
        while(index<count)
        {
            if(index+radius<count)
                sum+=copy.at(index+radius);
            if(index>radius)
                sum-=copy.at(index-radius-1);
            if(index>=0)
                line[index*stride+channel]=static_cast<uchar>(sum/(radius*2+1));
            index++;
        }
        channel++;
    }
}

static void blur(QImage &image,const int &radius)
{
    std::vector<uchar> copy;
    const int bytesPerLine=static_cast<int>(image.bytesPerLine());
    uchar * const bits=image.bits();
    int pass=0;
    while(pass<2)
    {
        int y=0;
        while(y<image.height())
        {
            blurLine(bits+y*bytesPerLine,image.width(),4,radius,copy);
            y++;
        }
        int x=0;
        while(x<image.width())
        {
            blurLine(bits+x*4,image.height(),bytesPerLine,radius,copy);
            x++;
        }
        pass++;
    }
}

//a dark pixel gives little light: a lamp shines by its bulb, not by its post
static void keepBrightness(QImage &image)
{
    int y=0;
    while(y<image.height())
    {
        QRgb * const line=reinterpret_cast<QRgb *>(image.scanLine(y));
        int x=0;
        while(x<image.width())
        {
            const QRgb p=line[x];//premultiplied
            line[x]=qRgba(qRed(p),qGreen(p),qBlue(p),qMax(qMax(qRed(p),qGreen(p)),qBlue(p)));
            x++;
        }
        y++;
    }
}

//the light of the tiles goes on around them, then the doors
void NightFilter::drawLight(const std::vector<MapLights> &maps)
{
    light=QImage();
    //a light out of the area can shine into it
    const QRect source=area.adjusted(-BLUR_REACH,-BLUR_REACH,BLUR_REACH,BLUR_REACH);
    QImage tiles;
    std::vector<QPoint> doors;
    unsigned int index=0;
    while(index<maps.size())
    {
        const MapLights &map=maps.at(index);
        unsigned int layerIndex=0;
        while(layerIndex<map.layers.size())
        {
            const Tiled::TileLayer * const layer=map.layers.at(layerIndex);
            const QRectF exposed=QRectF(source.translated(-map.position)).intersected(map.renderer->boundingRect(layer->rect()));
            if(!exposed.isEmpty())
            {
                if(tiles.isNull())
                {
                    tiles=QImage(source.size()/LIGHT_SCALE,QImage::Format_ARGB32_Premultiplied);
                    tiles.fill(Qt::transparent);
                }
                QPainter painter(&tiles);
                painter.setRenderHint(QPainter::SmoothPixmapTransform,true);
                painter.scale(1.0/LIGHT_SCALE,1.0/LIGHT_SCALE);
                painter.translate(map.position-source.topLeft());
                map.renderer->drawTileLayer(&painter,layer,exposed);
            }
            layerIndex++;
        }
        unsigned int doorIndex=0;
        while(doorIndex<map.doors.size())
        {
            const QPoint &door=map.doors.at(doorIndex);
            if(area.adjusted(-DOOR_RADIUS,-DOOR_RADIUS,DOOR_RADIUS,DOOR_RADIUS).contains(door))
                doors.push_back(door);
            doorIndex++;
        }
        index++;
    }
    if(tiles.isNull() && doors.empty())
        return;
    light=QImage(area.size()/LIGHT_SCALE,QImage::Format_ARGB32_Premultiplied);
    light.fill(Qt::transparent);
    QPainter painter(&light);
    if(!tiles.isNull())
    {
        keepBrightness(tiles);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationOver);
        int radius=1;
        while(radius<=BLUR_RADIUS_MAX)
        {
            blur(tiles,radius);
            painter.drawImage(-BLUR_REACH/LIGHT_SCALE,-BLUR_REACH/LIGHT_SCALE,tiles);
            radius*=2;
        }
    }
    painter.scale(1.0/LIGHT_SCALE,1.0/LIGHT_SCALE);
    painter.translate(-area.topLeft());
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    index=0;
    while(index<doors.size())
    {
        const QPoint &door=doors.at(index);
        QRadialGradient lamp(door,DOOR_RADIUS);
        lamp.setColorAt(0.0,QColor(255,190,90,255));
        lamp.setColorAt(0.25,QColor(255,190,90,150));
        lamp.setColorAt(0.5,QColor(255,190,90,64));
        lamp.setColorAt(0.75,QColor(255,190,90,16));
        lamp.setColorAt(1.0,QColor(255,190,90,0));
        painter.fillRect(QRect(door.x()-DOOR_RADIUS,door.y()-DOOR_RADIUS,DOOR_RADIUS*2,DOOR_RADIUS*2),lamp);
        index++;
    }
}

//no mask without light: a plain colour is cheaper
void NightFilter::drawMask(const bool &multiply,const qreal &zoom)
{
    maskColor=color;
    maskZoom=zoom;
    if(light.isNull())
    {
        mask=QPixmap();
        return;
    }
    QImage image(light.size(),QImage::Format_ARGB32_Premultiplied);
    int y=0;
    while(y<image.height())
    {
        const QRgb * const lightLine=reinterpret_cast<const QRgb *>(light.constScanLine(y));
        QRgb * const line=reinterpret_cast<QRgb *>(image.scanLine(y));
        int x=0;
        while(x<image.width())
        {
            line[x]=ground(lightLine[x],multiply);
            x++;
        }
        y++;
    }
    if(zoom>0)
        image=image.scaled((QSizeF(area.size())*zoom).toSize(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    mask=QPixmap::fromImage(image);
}
