#include "LitWindowsItem.hpp"

#include <QPainter>
#include <QPainterPath>
#include <map.h>
#include <tile.h>
#include <tilelayer.h>
#include <tileset.h>

qreal LitWindowsItem::opacity=0;

LitWindowsItem::LitWindowsItem(const Tiled::Map &map,const Tiled::TileLayer &lights,const bool &abovePlayer,QGraphicsItem *parent) :
    QGraphicsItem(parent),
    area(0,0,map.width()*map.tileWidth(),map.height()*map.tileHeight())
{
    setAcceptedMouseButtons(Qt::NoButton);
    int y=0;
    while(y<lights.height() && y<map.height())
    {
        int x=0;
        while(x<lights.width() && x<map.width())
        {
            const Tiled::Tile * const lit=lights.cellAt(x,y).tile();
            int index=(lit==NULL)?-1:map.layerCount()-1;
            while(index>=0)
            {
                const Tiled::Layer * const layer=map.layerAt(index);
                const Tiled::Tile *tile=NULL;
                if(layer->isTileLayer())
                    tile=static_cast<const Tiled::TileLayer *>(layer)->cellAt(x,y).tile();
                if(tile!=NULL && tile->tileset()==lit->tileset() && tile->property("lighton").toString()==QString::number(lit->id()))
                {
                    if((layer->name()=="WalkBehind")==abovePlayer)
                        windows.push_back(std::pair<QPoint,const Tiled::Tile *>(QPoint(x*map.tileWidth(),y*map.tileHeight()),lit));
                    index=0;
                }
                index--;
            }
            x++;
        }
        y++;
    }
}

bool LitWindowsItem::isEmpty() const
{
    return windows.empty();
}

QRectF LitWindowsItem::boundingRect() const
{
    return area;
}

//never clicked: the map under it is
QPainterPath LitWindowsItem::shape() const
{
    return QPainterPath();
}

void LitWindowsItem::paint(QPainter *painter,const QStyleOptionGraphicsItem *,QWidget *)
{
    if(opacity<=0)
        return;
    const qreal before=painter->opacity();
    painter->setOpacity(before*opacity);
    unsigned int index=0;
    while(index<windows.size())
    {
        const Tiled::Tile * const tile=windows.at(index).second;
        painter->drawPixmap(windows.at(index).first,tile->image(),tile->imageRect());
        index++;
    }
    painter->setOpacity(before);
}
