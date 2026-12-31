#ifndef CATCHCHALLENGER_MAPCONTROLLER_H
#define CATCHCHALLENGER_MAPCONTROLLER_H

#include "MapControllerMP.hpp"
#include "QMap_client.hpp"
#include "NightFilter.hpp"
#include "../../general/base/lib.h"

#include <string>
#include <vector>
#include <unordered_map>
#include <QTimer>
#include <QColor>

class DLL_PUBLIC MapController : public MapControllerMP
{
    Q_OBJECT
public:
    explicit MapController(const bool &centerOnPlayer=true, const bool &debugTags=false, const bool &useCache=true);
    ~MapController();
    virtual void connectAllSignals(CatchChallenger::Api_protocol_Qt *client);
    virtual void resetAll();
    //std::string mapIdToString(const CATCHCHALLENGER_TYPE_MAPID &mapId) const;
    bool remove_plant_full(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y);
    bool insert_plant_full(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const uint8_t &plant_id,const uint16_t &seconds_to_mature);
    void setColor(const QColor &color, const uint32_t &timeInMS=0);
    void updateMapColor(const uint32_t &timeInMS=0);//from the type of the current map and the events, like the night
    void paintNightFilter(QPainter *painter,const QRectF &visible);//visible: part of the scene drawn, in map pixels
    virtual bool asyncMapLoaded(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,QMap_client * tempMapObject);
protected:
    void drawForeground(QPainter *painter,const QRectF &rect) override;
private:
    Tiled::SharedTileset botFlags;
    NightFilter nightFilter;
    QTimer updateColorTimer;
    QTimer updateBotTimer;
protected slots:
    //plant
    void getPlantTimerEvent();
    bool updatePlantGrowing(CatchChallenger::ClientPlantWithTimer *plant);//return true if is growing
    //void insert_plant(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const uint8_t &plant_id,const uint16_t &seconds_to_mature);
    //void remove_plant(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y);
    void seed_planted(const bool &ok);
    void plant_collected(const CatchChallenger::Plant_collect &stat);
    virtual bool canGoTo(const CatchChallenger::Direction &direction, const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const COORD_TYPE &x,const COORD_TYPE &y, const bool &checkCollision);
    void tryLoadPlantOnMapDisplayed(const CATCHCHALLENGER_TYPE_MAPID &mapIndex);
    void updateGrowing();
    void updateColor();
    void loadPlayerFromCurrentMap();
    void updateBot();
    void newEvent(const uint8_t &event,const uint8_t &event_value);
public slots:
    virtual void datapackParsed();
    virtual void datapackParsedMainSub();
    virtual void reinject_signals();
private slots:
    void loadBotOnTheMap(const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const CATCHCHALLENGER_TYPE_BOTID &botId, const COORD_TYPE &x, const COORD_TYPE &y, const std::string &lookAt, const std::string &skin);
};

#endif // MAPCONTROLLER_H
