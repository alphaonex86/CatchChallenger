#include "NightFilter.hpp"

#include <QPainter>
#include <QRadialGradient>
#include <QtMath>
#include <maprenderer.h>
#include <tilelayer.h>

#define AREA_MARGIN 64//the view moves this far before the light is drawn again
#define AREA_ALIGN 16
#define DOOR_RADIUS 44
#define LIGHT_TINT 2//how much the ground takes the colour of the light
#define COLOR_BLUR_RADIUS 2
#define BLUR_SCALE 4//the blur of the strength is done on a smaller picture
#define BLUR_RADIUS_MAX 4//1, 2, 4: strong close to the tile, weak far from it
#define BLUR_REACH ((1+2+4)*2*BLUR_SCALE)

NightFilter::NightFilter() :
    startColor(0,0,0,0),
    endColor(0,0,0,0),
    color(0,0,0,0),
    step(0),
    stepCount(0),
    maskColor(0,0,0,0)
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
        drawMask();
    }
    else if(maskColor!=color)
        drawMask();
    if(mask.isNull())
        painter->fillRect(view,color);
    else
    {
        const bool smooth=painter->testRenderHint(QPainter::SmoothPixmapTransform);
        painter->setRenderHint(QPainter::SmoothPixmapTransform,true);
        painter->drawPixmap(area,mask);
        painter->setRenderHint(QPainter::SmoothPixmapTransform,smooth);
    }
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

//the colour of one picture with the alpha of the other
static void setColorKeepAlpha(QImage &image,const QImage &color)
{
    int y=0;
    while(y<image.height())
    {
        QRgb * const line=reinterpret_cast<QRgb *>(image.scanLine(y));
        const QRgb * const colorLine=reinterpret_cast<const QRgb *>(color.constScanLine(y));
        int x=0;
        while(x<image.width())
        {
            const int alpha=qAlpha(line[x]);
            const int colorAlpha=qAlpha(colorLine[x]);
            if(colorAlpha!=0)//both premultiplied
                line[x]=qRgba(qRed(colorLine[x])*alpha/colorAlpha,qGreen(colorLine[x])*alpha/colorAlpha,
                              qBlue(colorLine[x])*alpha/colorAlpha,alpha);
            x++;
        }
        y++;
    }
}

//the strength is blurred far around the tiles, their colour only a little: each pixel keeps its
//own shade. Then the doors.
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
                    tiles=QImage(source.size(),QImage::Format_ARGB32_Premultiplied);
                    tiles.fill(Qt::transparent);
                }
                QPainter painter(&tiles);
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
    light=QImage(area.size(),QImage::Format_ARGB32_Premultiplied);
    light.fill(Qt::transparent);
    QPainter painter(&light);
    painter.translate(-area.topLeft());
    if(!tiles.isNull())
    {
        keepBrightness(tiles);
        QImage halo=tiles.scaled(source.size()/BLUR_SCALE,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        painter.setRenderHint(QPainter::SmoothPixmapTransform,true);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationOver);
        int radius=1;
        while(radius<=BLUR_RADIUS_MAX)
        {
            blur(halo,radius);
            painter.drawImage(source,halo);
            radius*=2;
        }
        painter.end();
        QImage texture=tiles.copy(area.translated(-source.topLeft()));
        blur(texture,COLOR_BLUR_RADIUS);
        {
            QPainter under(&texture);
            under.setCompositionMode(QPainter::CompositionMode_DestinationOver);
            under.drawImage(0,0,light);
        }
        setColorKeepAlpha(light,texture);
        painter.begin(&light);
        painter.translate(-area.topLeft());
    }
    index=0;
    while(index<doors.size())
    {
        const QPoint &door=doors.at(index);
        QRadialGradient lamp(door,DOOR_RADIUS);
        lamp.setColorAt(0.0,QColor(255,200,90,190));
        lamp.setColorAt(0.4,QColor(255,200,90,140));
        lamp.setColorAt(1.0,QColor(255,200,90,0));
        painter.fillRect(QRect(door.x()-DOOR_RADIUS,door.y()-DOOR_RADIUS,DOOR_RADIUS*2,DOOR_RADIUS*2),lamp);
        index++;
    }
}

//where the light is weak the colour of the night stays, no mask without light: a plain colour is cheaper
void NightFilter::drawMask()
{
    maskColor=color;
    if(light.isNull())
    {
        mask=QPixmap();
        return;
    }
    QImage image(area.size(),QImage::Format_ARGB32_Premultiplied);
    image.fill(color);
    {
        QPainter painter(&image);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
        painter.drawImage(0,0,light);
        //the darker the night, the more the light is seen
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setOpacity(qMin<qreal>(1.0,color.alphaF()*LIGHT_TINT));
        painter.drawImage(0,0,light);
    }
    mask=QPixmap::fromImage(image);
}
