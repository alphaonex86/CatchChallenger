#ifndef CATCHCHALLENGER_NIGHTFILTER_H
#define CATCHCHALLENGER_NIGHTFILTER_H

#include <QColor>
#include <QPixmap>
#include <QPointF>
#include <QRect>
#include <vector>

class QPainter;

//The colour put over the map (night, cave...), with a soft hole in it around each
//lit door. Coordinates are map pixels. Drawn by both clients after the map.
class NightFilter
{
public:
    NightFilter();
    void setColor(const QColor &color,const unsigned int &steps);//steps=0: at once
    bool nextStep();//false once the colour is reached
    bool isVisible() const;
    void paint(QPainter *painter,const QRectF &visible,const std::vector<QPointF> &lights);
private:
    void drawMask(const QRect &visible,const std::vector<QPointF> &lights);

    QColor startColor,endColor,color;
    unsigned int step,stepCount;
    //1 pixel for MASK_SCALE map pixels: cheap to draw again, and the smooth upscale is the blur
    QPixmap mask;
    QRect maskArea;
    QColor maskColor;
    std::vector<QPointF> maskLights;
};

#endif
