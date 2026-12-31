#include "NightFilter.hpp"

#include <QImage>
#include <QPainter>
#include <QRadialGradient>

#define MASK_SCALE 4
#define MASK_MARGIN 64//the view moves this far before the mask is drawn again
#define LIGHT_RADIUS 44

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

void NightFilter::paint(QPainter *painter,const QRectF &visible,const std::vector<QPointF> &lights)
{
    if(!isVisible())
        return;
    const QRect &area=visible.toAlignedRect();
    if(!maskArea.contains(area) || maskColor!=color || maskLights!=lights)
        drawMask(area,lights);
    if(mask.isNull())
        painter->fillRect(area,color);
    else
    {
        const bool smooth=painter->testRenderHint(QPainter::SmoothPixmapTransform);
        painter->setRenderHint(QPainter::SmoothPixmapTransform,true);
        painter->drawPixmap(maskArea,mask);
        painter->setRenderHint(QPainter::SmoothPixmapTransform,smooth);
    }
}

//no mask when no light is seen: a plain colour is cheaper
void NightFilter::drawMask(const QRect &visible,const std::vector<QPointF> &lights)
{
    maskColor=color;
    maskLights=lights;
    maskArea=visible.adjusted(-MASK_MARGIN,-MASK_MARGIN,MASK_MARGIN,MASK_MARGIN);
    maskArea.setSize(QSize((maskArea.width()/MASK_SCALE+1)*MASK_SCALE,(maskArea.height()/MASK_SCALE+1)*MASK_SCALE));
    mask=QPixmap();
    QImage image;
    unsigned int index=0;
    while(index<lights.size())
    {
        const QPointF &light=lights.at(index);
        const QRectF halo(light.x()-LIGHT_RADIUS,light.y()-LIGHT_RADIUS,LIGHT_RADIUS*2,LIGHT_RADIUS*2);
        if(halo.intersects(maskArea))
        {
            if(image.isNull())
            {
                image=QImage(maskArea.size()/MASK_SCALE,QImage::Format_ARGB32_Premultiplied);
                image.fill(color);
            }
            QPainter painter(&image);
            painter.setPen(Qt::NoPen);
            painter.scale(1.0/MASK_SCALE,1.0/MASK_SCALE);
            painter.translate(-maskArea.topLeft());
            //the hole in the night
            QRadialGradient hole(light,LIGHT_RADIUS);
            hole.setColorAt(0.0,QColor(0,0,0,255));
            hole.setColorAt(0.4,QColor(0,0,0,190));
            hole.setColorAt(1.0,QColor(0,0,0,0));
            painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
            painter.fillRect(halo,hole);
            //the lamp, as strong as the night is dark
            QRadialGradient lamp(light,LIGHT_RADIUS);
            lamp.setColorAt(0.0,QColor(255,200,90,color.alpha()));
            lamp.setColorAt(1.0,QColor(255,200,90,0));
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            painter.fillRect(halo,lamp);
        }
        index++;
    }
    if(!image.isNull())
        mask=QPixmap::fromImage(image);
}
