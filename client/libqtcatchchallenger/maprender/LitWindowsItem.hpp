#ifndef CATCHCHALLENGER_LITWINDOWSITEM_H
#define CATCHCHALLENGER_LITWINDOWSITEM_H

#include <QGraphicsItem>
#include <QPoint>
#include <QRectF>
#include <utility>
#include <vector>

namespace Tiled {
class Map;
class Tile;
class TileLayer;
}

//The windows lit by night, drawn over the map: the tiles of "Lights" that a tile of the map
//names with its property "lighton", an id of the same tileset.
class LitWindowsItem : public QGraphicsItem
{
public:
    //abovePlayer: the windows of the layer WalkBehind, else those of the other layers
    LitWindowsItem(const Tiled::Map &map,const Tiled::TileLayer &lights,const bool &abovePlayer,QGraphicsItem *parent);
    bool isEmpty() const;
    QRectF boundingRect() const;
    QPainterPath shape() const;
    void paint(QPainter *painter,const QStyleOptionGraphicsItem *,QWidget *);

    static qreal opacity;//of all of them, 0 by day, see NightFilter::darkness()
private:
    std::vector<std::pair<QPoint,const Tiled::Tile *> > windows;//in pixels of the map
    QRectF area;
};

#endif
