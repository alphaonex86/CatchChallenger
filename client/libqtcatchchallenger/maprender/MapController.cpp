#include "ClientPlantWithTimer.hpp"
#include "MapItem.hpp"
#include "MapController.hpp"
#include "../libqtcatchchallenger/QtDatapackClientLoader.hpp"
#include "../libqtcatchchallenger/Api_client_real.hpp"
#include "../libqtcatchchallenger/CliClientOptions.hpp"
#include "TemporaryTile.hpp"
#include "QMap_client.hpp"
#include "../../general/base/CommonDatapack.hpp"
#include "../../general/base/CommonDatapackServerSpec.hpp"
#include "../../general/base/CommonSettingsServer.hpp"
#include "../../general/base/GeneralStructures.hpp"
#include "../../general/base/MoveOnTheMap.hpp"

#include <iostream>
#include <QDebug>
#include <QDir>

//#define BOT_ICON_FEATURES

MapController::MapController(const bool &centerOnPlayer,const bool &debugTags,const bool &useCache) :
    MapControllerMP(centerOnPlayer,debugTags,useCache)
{
    if(!connect(this,&MapController::mapDisplayed,this,&MapController::tryLoadPlantOnMapDisplayed,Qt::QueuedConnection))
        abort();
    botFlags=NULL;

    imageOverAdded=false;
    updateColorIntervale=0;
    actualColor=Qt::transparent;
    tempColor=Qt::transparent;
    newColor=Qt::transparent;
    imageOver=new QGraphicsPixmapItem();
    imageOver->setZValue(1000);
    if(centerOnPlayer)
        imageOver->setPos(-width(),-height());
    else
        imageOver->setPos(0,0);
    updateColorTimer.setSingleShot(true);
    updateColorTimer.setInterval(50);
    if(!connect(&updateColorTimer,&QTimer::timeout,this,&MapController::updateColor))
        abort();
    updateBotTimer.setInterval(1000);
    updateBotTimer.start();
    if(!connect(&updateBotTimer,&QTimer::timeout,this,&MapController::updateBot))
        abort();
}

MapController::~MapController()
{
    if(botFlags!=NULL)
    {
        //delete botFlags;
        botFlags=NULL;
    }
}

bool MapController::asyncMapLoaded(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,QMap_client * tempMapObject)
{
    if(MapControllerMP::asyncMapLoaded(mapIndex,tempMapObject))
    {
        /*{
            if(QtDatapackClientLoader::datapackLoader->get_plantOnMap().find(fileName)!=
                    QtDatapackClientLoader::datapackLoader->get_plantOnMap().cend())
            {
                if(plantOnMap==NULL)
                    abort();
                const std::unordered_map<std::pair<uint8_t,uint8_t>,uint16_t,pairhash> &plantCoor=QtDatapackClientLoader::datapackLoader->get_plantOnMap().at(fileName);
                for (const std::pair<const std::pair<uint8_t,uint8_t>,uint16_t> &n : plantCoor) {
                    const uint16_t indexOfMap=n.second;
                    if(plantOnMap->size()>1000000)
                        abort();
                    if(plantOnMap->find(indexOfMap)!=plantOnMap->cend())
                    {
                        const uint8_t &x=n.first.first;
                        const uint8_t &y=n.first.second;
                        const CatchChallenger::PlayerPlant &playerPlant=plantOnMap->at(indexOfMap);
                        uint32_t seconds_to_mature=0;
                        if(playerPlant.mature_at>(uint64_t)QDateTime::currentMSecsSinceEpoch()/1000)
                            seconds_to_mature=static_cast<uint32_t>(playerPlant.mature_at-QDateTime::currentMSecsSinceEpoch()/1000);
                        if(QtDatapackClientLoader::datapackLoader->get_fullMapPathToId().find(fileName)!=
                                QtDatapackClientLoader::datapackLoader->get_fullMapPathToId().cend())
                            insert_plant(QtDatapackClientLoader::datapackLoader->get_fullMapPathToId().at(fileName),
                            static_cast<uint8_t>(x),static_cast<uint8_t>(y),playerPlant.plant,static_cast<uint16_t>(seconds_to_mature));
                        else
                            qDebug() << "!QtDatapackClientLoader::datapackLoader->fullMapPathToId.contains(plantIndexContent.map) for CommonSettingsServer::commonSettingsServer.plantOnlyVisibleByPlayer";
                    }
                }
            }
        }*/
        return true;
    }
    else
        return false;
}

void MapController::loadPlayerFromCurrentMap()
{
    MapVisualiserPlayer::loadPlayerFromCurrentMap();
    //const QRectF &rect=mScene->sceneRect();
    //qreal x=rect.x()-800,y=rect.y()-600;
    //imageOver->setPos(QPointF(x,y));
    //imageOver->setPos(QPointF(-800,-600));
}

void MapController::updateBot()
{
    if(!player_informations_is_set)
        return;
    if(current_map==65535)
        return;
    if(CatchChallenger::QMap_client::all_map.find(current_map)==CatchChallenger::QMap_client::all_map.cend())
        return;
    CatchChallenger::QMap_client * currentMap=CatchChallenger::QMap_client::all_map.at(current_map);
    if(currentMap==NULL)
        return;

    for (const std::pair<const std::pair<uint8_t,uint8_t>,CatchChallenger::BotDisplay> &n : currentMap->botsDisplay) {
        CatchChallenger::BotDisplay &botDisplay=currentMap->botsDisplay[n.first];
        if(botDisplay.mapObject==getPlayerMapObject())
            continue;
        if(botDisplay.tileset!=NULL && botDisplay.mapObject!=NULL)
        switch(botDisplay.botMove)
        {
            default:
            case CatchChallenger::BotMove::BotMove_Fixed:
            break;
            case CatchChallenger::BotMove::BotMove_Loop:
            {
                uint8_t baseTile=static_cast<uint8_t>(botDisplay.mapObject->cell().tile()->id());
                switch(baseTile)
                {
                    default:
                    case 7:
                        baseTile=10;//left
                    break;
                    case 1:
                        baseTile=4;//right
                    break;
                    case 10:
                        baseTile=1;//top
                    break;
                    case 4:
                        baseTile=7;//bottom
                    break;
                }
                Tiled::Cell cell=botDisplay.mapObject->cell();
                cell.setTile(botDisplay.tileset->tileAt(baseTile));
                botDisplay.mapObject->setCell(cell);
            }
            break;
            case CatchChallenger::BotMove::BotMove_Random:
            {
                uint8_t baseTile=0;
                switch(rand()%4)
                {
                    default:
                    case 0:
                        baseTile=10;//left
                    break;
                    case 1:
                        baseTile=4;//right
                    break;
                    case 2:
                        baseTile=1;//top
                    break;
                    case 3:
                        baseTile=7;//bottom
                    break;
                }
                Tiled::Cell cell=botDisplay.mapObject->cell();
                cell.setTile(botDisplay.tileset->tileAt(baseTile));
                botDisplay.mapObject->setCell(cell);
            }
            break;
        }
    }
}

void MapController::connectAllSignals(CatchChallenger::Api_protocol_Qt *client)
{
    MapControllerMP::connectAllSignals(client);
    if(!connect(client,&CatchChallenger::Api_protocol_Qt::QtnewEvent,this,&MapController::newEvent,Qt::QueuedConnection))
        abort();
    /*#if ! defined (CATCHCHALLENGER_ONLYMAPRENDER)
    if(!connect(client,&CatchChallenger::Api_client_real::Qtinsert_plant,this,&MapController::insert_plant))
        abort();
    if(!connect(client,&CatchChallenger::Api_client_real::Qtremove_plant,this,&MapController::remove_plant))
        abort();
    if(!connect(client,&CatchChallenger::Api_client_real::Qtseed_planted,this,&MapController::seed_planted))
        abort();
    if(!connect(client,&CatchChallenger::Api_client_real::Qtplant_collected,this,&MapController::plant_collected))
        abort();
    #endif*/
    if(!connect(QtDatapackClientLoader::datapackLoader,  &QtDatapackClientLoader::datapackParsed,this,&MapController::datapackParsed,Qt::QueuedConnection))
        abort();
    if(!connect(QtDatapackClientLoader::datapackLoader,  &QtDatapackClientLoader::datapackParsedMainSub,this,&MapController::datapackParsedMainSub,Qt::QueuedConnection))
        abort();
}

void MapController::resetAll()
{
    setColor(Qt::transparent);
    MapControllerMP::resetAll();
}

void MapController::datapackParsed()
{
    MapControllerMP::datapackParsed();
}

void MapController::datapackParsedMainSub()
{
    if(mHaveTheDatapack)
        return;
    MapControllerMP::datapackParsedMainSub();
}

bool MapController::canGoTo(const CatchChallenger::Direction &direction, const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const COORD_TYPE &x,const COORD_TYPE &y, const bool &checkCollision)
{
    if(!MapVisualiserPlayerWithFight::canGoTo(direction,mapIndex,x,y,checkCollision))
        return false;
    CATCHCHALLENGER_TYPE_MAPID new_map=mapIndex;
    COORD_TYPE new_x=x;
    COORD_TYPE new_y=y;
    if(!QtDatapackClientLoader::datapackLoader->move(direction,new_map,new_x,new_y,false))
        return false;
    const std::vector<std::string> &maps_convert=QtDatapackClientLoader::datapackLoader->get_maps();
    if(new_map>=maps_convert.size())
    {
        std::cerr << "MapController::canGoTo() new_map " << new_map << " >= maps_convert.size() " << maps_convert.size() << std::endl;
        return false;
    }
    const CatchChallenger::QMap_client * map_full=CatchChallenger::QMap_client::all_map.at(new_map);
    //a visible NPC on the DESTINATION tile is an obstacle (even a lookAt="move" bot,
    //whose tile stays walkable in flat_simplified_map). This used to test the SOURCE
    //(x,y) -- inverted: it let the player walk ONTO a bot, then blocked every step OUT
    //of the bot tile (walk-onto-NPC + wedged-on-NPC bugs).
    if(map_full->botsDisplay.find(std::pair<uint8_t,uint8_t>(new_x,new_y))!=map_full->botsDisplay.cend())
        return false;
    return true;
}

void MapController::loadBotOnTheMap(const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const CATCHCHALLENGER_TYPE_BOTID &botId, const COORD_TYPE &x, const COORD_TYPE &y, const std::string &lookAt, const std::string &skin)
{
    Q_UNUSED(botId);
    if(skin.empty())
    {
        std::cerr << "MapController::loadBotOnTheMap() skin empty" << std::endl;
        return;
    }
    CatchChallenger::QMap_client *parsedMap=CatchChallenger::QMap_client::all_map.at(mapIndex);

    if(parsedMap->botsDisplay.find(std::pair<uint8_t,uint8_t>(static_cast<uint8_t>(x),static_cast<uint8_t>(y)))!=parsedMap->botsDisplay.cend())
    {
        /*CatchChallenger::BotDisplay *botDisplay=&parsedMap->botsDisplay[std::pair<uint8_t,uint8_t>(static_cast<uint8_t>(x),static_cast<uint8_t>(y))];
        ObjectGroupItem::objectGroupLink.value(parsedMap->objectGroup)->addObject(botDisplay->mapObject);
        //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
        botDisplay->mapObject->setPosition(QPoint(x,y+1));
        MapObjectItem::objectLink.value(botDisplay->mapObject)->setZValue(y);*/

        std::cerr << "MapController::loadBotOnTheMap() parsedMap->botsDisplay.contains(std::pair<uint8_t,uint8_t>(static_cast<uint8_t>(x),static_cast<uint8_t>(y)))" << std::endl;
        return;
    }

    if(ObjectGroupItem::objectGroupLink.find(parsedMap->objectGroup)==ObjectGroupItem::objectGroupLink.cend())
    {
        qDebug() << QStringLiteral("loadBotOnTheMap(), ObjectGroupItem::objectGroupLink not contains parsedMap->objectGroup");
        return;
    }
    CatchChallenger::BotDisplay *botDisplay=&parsedMap->botsDisplay[std::pair<uint8_t,uint8_t>(static_cast<uint8_t>(x),static_cast<uint8_t>(y))];
    botDisplay->botMove=CatchChallenger::BotMove::BotMove_Fixed;
    CatchChallenger::Direction direction;
    int baseTile=-1;
    // Pin random/loop/move bots to face "bottom" (frame 7) when
    // --take-screenshot is on.  Otherwise the rand()%4 below picks a
    // direction that depends on every previous rand() call's history
    // (animation tile randomisation, etc.) — testingmap4client could
    // see the bot facing left in run A and bottom in run B even with
    // srand(42) pinned, since changes elsewhere in the boot sequence
    // shift the rand stream.  Operator's reference is captured with
    // bots facing "bottom" (the natural front-facing trainer sprite),
    // so override here for deterministic match.  Companion to the
    // animation-timer freeze in MapVisualiser-map.cpp.
    std::string effectiveLookAt=lookAt;
    if(!CliClientOptions::takeScreenshotPath.isEmpty()
       && (effectiveLookAt=="random" || effectiveLookAt=="loop" || effectiveLookAt=="move"))
        effectiveLookAt="bottom";
    if(effectiveLookAt=="random" || effectiveLookAt=="loop" || effectiveLookAt=="move")
    {
        switch(rand()%4)
        {
            default:
            case 0:
                baseTile=10;
                direction=CatchChallenger::Direction_move_at_left;
            break;
            case 1:
                baseTile=4;
                direction=CatchChallenger::Direction_move_at_right;
            break;
            case 2:
                baseTile=1;
                direction=CatchChallenger::Direction_move_at_top;
            break;
            case 3:
                baseTile=7;
                direction=CatchChallenger::Direction_move_at_bottom;
            break;
        }
        if(lookAt=="random")
            botDisplay->botMove=CatchChallenger::BotMove::BotMove_Random;
        else if(lookAt=="loop")
            botDisplay->botMove=CatchChallenger::BotMove::BotMove_Loop;
        else
            botDisplay->botMove=CatchChallenger::BotMove::BotMove_Move;
    }
    else if(effectiveLookAt=="left")
    {
        baseTile=10;
        direction=CatchChallenger::Direction_move_at_left;
    }
    else if(effectiveLookAt=="right")
    {
        baseTile=4;
        direction=CatchChallenger::Direction_move_at_right;
    }
    else if(effectiveLookAt=="top")
    {
        baseTile=1;
        direction=CatchChallenger::Direction_move_at_top;
    }
    else
    {
        if(effectiveLookAt!="bottom")
            qDebug() << (QStringLiteral("Wrong direction for the bot at %1 (%2,%3)").arg(mapIndex).arg(x).arg(y));
        baseTile=7;
        direction=CatchChallenger::Direction_move_at_bottom;
    }

    botDisplay->mapObject=new Tiled::MapObject();
    botDisplay->mapObject->setName("botDisplay");
    botDisplay->tileset=Tiled::Tileset::create("bot",16,24);
    MapItem::validTilesets_.emplace(botDisplay->tileset.data(), botDisplay->tileset);  // see MapObjectItem.cpp cellTilesetIsValid
    std::string skinPath=datapackPath+DATAPACK_BASE_PATH_SKIN+"/"+skin+"/trainer.png";
    if(!QFile(QString::fromStdString(skinPath)).exists())
    {
        QDir folderList(QStringLiteral("%1/skin/").arg(QString::fromStdString(datapackPath)));
        const QStringList &entryList=folderList.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        int entryListIndex=0;
        while(entryListIndex<entryList.size())
        {
            skinPath=datapackPath+DATAPACK_BASE_PATH_SKINBASE+entryList.at(entryListIndex).toStdString()+
                    "/"+skin+"/trainer.png";
            if(QFile(QString::fromStdString(skinPath)).exists())
                break;
            entryListIndex++;
        }
    }
    //do a cache here?
    if(!QFile(QString::fromStdString(skinPath)).exists())
    {
        qDebug() << "Unable the load the bot tileset (not found):" << QString::fromStdString(skinPath);
        if(!botDisplay->tileset->loadFromImage(QImage(QStringLiteral(":/CC/images/player_default/trainer.png")),QStringLiteral(":/CC/images/player_default/trainer.png")))
            qDebug() << "Unable the load the default bot tileset";
    }
    else if(!botDisplay->tileset->loadFromImage(QImage(QString::fromStdString(skinPath)),QString::fromStdString(skinPath)))
    {
        qDebug() << "Unable the load the bot tileset";
        if(!botDisplay->tileset->loadFromImage(QImage(QStringLiteral(":/CC/images/player_default/trainer.png")),QStringLiteral(":/CC/images/player_default/trainer.png")))
            qDebug() << "Unable the load the default bot tileset";
    }

    {
        Tiled::Cell cell=botDisplay->mapObject->cell();
        cell.setTile(botDisplay->tileset->tileAt(baseTile));
        botDisplay->mapObject->setCell(cell);

        ObjectGroupItem::objectGroupLink.at(parsedMap->objectGroup)->addObject(botDisplay->mapObject);
        //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
        botDisplay->mapObject->setPosition(QPoint(x,y+1));
        MapObjectItem::objectLink.at(botDisplay->mapObject)->setZValue(y);
    }

    const std::vector<std::string> &maps_convert=QtDatapackClientLoader::datapackLoader->get_maps();
    if(mapIndex>=maps_convert.size())
    {
        std::cerr << "MapController::loadBotOnTheMap() mapIndex " << mapIndex << " >= maps_convert.size() " << maps_convert.size() << std::endl;
        return;
    }
#ifdef BOT_ICON_FEATURES
    const CatchChallenger::CommonMap &logicalMap=QtDatapackClientLoader::datapackLoader->getMap(parsedMap->mapIndex);
    std::pair<uint8_t,uint8_t> Qtpos(x,y);
    std::pair<uint8_t,uint8_t> pos(x,y);
    {
        //add flags
        if(botFlags==NULL)
        {
            botFlags=Tiled::Tileset::create(QStringLiteral("botflags"),16,16);
            botFlags->loadFromImage(QImage(QStringLiteral(":/CC/images/flags.png")),QStringLiteral(":/CC/images/flags.png"));
            TemporaryTile::empty=botFlags->tileAt(15);
        }

        //fight collision bot
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            flag->setName("fight collision bot");
            botDisplay->temporaryTile=new TemporaryTile(flag);
            ObjectGroupItem::objectGroupLink.at(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.5));
            MapObjectItem::objectLink.at(flag)->setZValue(9999);
        }
        if(logicalMap.shops.find(pos)!=logicalMap.shops.cend())
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            flag->setName("Shops");
            botDisplay->flags.push_back(flag);
            Tiled::Cell cell=flag->cell();
            cell.setTile(botFlags->tileAt(2));
            flag->setCell(cell);
            ObjectGroupItem::objectGroupLink.at(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.0*botDisplay->flags.size()+0.5));
            MapObjectItem::objectLink.at(flag)->setZValue(y);
        }
        /*if(logicalMap.clan.find(pos)!=logicalMap.clan.cend())
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            flag->setName("Clan");
            botDisplay->flags << flag;
            Tiled::Cell cell=flag->cell();
            cell.tile=botFlags->tileAt(7);
            flag->setCell(cell);
            ObjectGroupItem::objectGroupLink.value(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.0*botDisplay->flags.size()+0.5));
            MapObjectItem::objectLink.value(flag)->setZValue(y);
        }*/
        if(logicalMap.heal.find(pos)!=logicalMap.heal.cend())
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            botDisplay->flags.push_back(flag);
            Tiled::Cell cell=flag->cell();
            cell.setTile(botFlags->tileAt(0));
            flag->setCell(cell);
            ObjectGroupItem::objectGroupLink.at(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.0*botDisplay->flags.size()+0.5));
            MapObjectItem::objectLink.at(flag)->setZValue(y);
        }
        if(logicalMap.zonecapture.find(pos)!=logicalMap.zonecapture.cend())
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            flag->setName("Zonecapture");
            botDisplay->flags.push_back(flag);
            Tiled::Cell cell=flag->cell();
            cell.setTile(botFlags->tileAt(6));
            flag->setCell(cell);
            ObjectGroupItem::objectGroupLink.at(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.0*botDisplay->flags.size()+0.5));
            MapObjectItem::objectLink.at(flag)->setZValue(y);
        }
        if(logicalMap.industries_pos.find(pos)!=logicalMap.industries_pos.cend())
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            flag->setName("Industry");
            botDisplay->flags << flag;
            Tiled::Cell cell=flag->cell();
            cell.tile=botFlags->tileAt(8);
            flag->setCell(cell);
            ObjectGroupItem::objectGroupLink.value(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.0*botDisplay->flags.size()+0.5));
            MapObjectItem::objectLink.value(flag)->setZValue(y);
        }
        if(logicalMap.botsFightTrigger.find(pos)!=logicalMap.botsFightTrigger.cend())
        {
            Tiled::MapObject * flag=new Tiled::MapObject();
            flag->setName("botsFight");
            botDisplay->flags << flag;
            Tiled::Cell cell=flag->cell();
            cell.tile=botFlags->tileAt(5);
            flag->setCell(cell);
            ObjectGroupItem::objectGroupLink.value(parsedMap->objectGroup)->addObject(flag);
            //move to the final position (integer), y+1 because the tile lib start y to 1, not 0
            flag->setPosition(QPointF(x,y-1.0*botDisplay->flags.size()+0.5));
            MapObjectItem::objectLink.value(flag)->setZValue(y);
        }
    }
#endif

    /*if(logicalMap.bots.at(Qtpos).step.find(1)!=logicalMap.bots.at(Qtpos).step.cend())
    {
        auto stepBot=logicalMap.bots.at(Qtpos).step.at(1);
        if(stepBot->Attribute("type")!=NULL && strcmp(stepBot->Attribute("type"),"fight")==0)
        {
            if(stepBot->Attribute("fightid")!=NULL)
            {
                bool ok;
                //16Bit: \see CommonDatapackServerSpec, Map_to_send,struct Bot_Semi,uint16_t id
                const uint16_t fightid=stringtouint16(stepBot->Attribute("fightid"),&ok);
                if(ok)
                {
                    if(CatchChallenger::CommonDatapackServerSpec::commonDatapackServerSpec.get_botFights().find(fightid)!=
                            CatchChallenger::CommonDatapackServerSpec::commonDatapackServerSpec.get_botFights().cend())
                    {
                        #ifdef DEBUG_CLIENT_BOT
                        qDebug() << (QStringLiteral("Put bot fight point %1 at %2 (%3,%4) in direction: %5").arg(fightid).arg(logicalMap.map_file).arg(x).arg(y).arg(direction));
                        #endif

                        uint32_t fightRange=5;
                        if(logicalMap.bots.at(Qtpos).properties.find("fightRange")!=logicalMap.bots.at(Qtpos).properties.cend())
                        {
                            fightRange=stringtouint32(logicalMap.bots.at(Qtpos).properties.at("fightRange"),&ok);
                            if(!ok)
                            {
                                qDebug() << (QStringLiteral("fightRange is not a number at %1 (%2,%3): %4")
                                    .arg(QString::fromStdString(logicalMap.map_file)).arg(x).arg(y)
                                    .arg(QString::fromStdString(logicalMap.bots.at(Qtpos).properties.at("fightRange"))));
                                fightRange=5;
                            }
                            else
                            {
                                if(fightRange>10)
                                {
                                    qDebug() << (QStringLiteral("fightRange is greater than 10 at %1 (%2,%3): %4")
                                        .arg(QString::fromStdString(logicalMap.map_file)).arg(x).arg(y)
                                        .arg(fightRange)
                                        );
                                    fightRange=5;
                                }
                            }
                        }

                        uint8_t temp_x=x,temp_y=y;
                        uint32_t index_botfight_range=0;
                        CatchChallenger::CommonMap *map=&parsedMap->logicalMap;
                        CatchChallenger::CommonMap *old_map=map;
                        while(index_botfight_range<fightRange)
                        {
                            if(!CatchChallenger::MoveOnTheMap::canGoTo(direction,*map,temp_x,temp_y,true,false))
                                break;
                            if(!CatchChallenger::MoveOnTheMap::move(direction,&map,&temp_x,&temp_y,true,false))
                                break;
                            if(map!=old_map)
                                break;
                            std::pair<uint8_t,uint8_t> temp_pos(temp_x,temp_y);
                            std::pair<uint8_t,uint8_t> Qttemp_pos(temp_x,temp_y);
                            logicalMap.botsFightTrigger[temp_pos].push_back(fightid);
                            logicalMap.botsFightTriggerExtra[Qttemp_pos].push_back(Qtpos);
                            index_botfight_range++;
                        }
                    }
                    else
                        qDebug() << QStringLiteral("No fightid %1 at MapController::loadBotOnTheMap").arg(fightid);
                }
                else
                    qDebug() << QStringLiteral("fightid not a number: ") << stepBot->Attribute("fightid");
            }
            else
                qDebug() << QStringLiteral("stepBot->Attribute(std::string(\"type\"))!=NULL && *stepBot->Attribute(std::string(\"type\"))==\"fight\" && stepBot->Attribute(std::string(\"fightid\"))!=NULL")
                         << " at " << QString::fromStdString(logicalMap.map_file) << "" << Qtpos.first << "," << Qtpos.second
                         << QString::number(stepBot->Attribute("type")!=NULL)
                         << QString::number(strcmp(stepBot->Attribute("type"),"fight"))
                         << QString::number(stepBot->Attribute("fightid")!=NULL);
        }
    }*/
    /*else
        qDebug() << QStringLiteral("logicalMap.bots.value(Qtpos).step.find(1)!=logicalMap.bots.value(Qtpos).step.cend()");*/
}

void MapController::setColor(const QColor &color, const uint32_t &timeInMS)
{
    /*QBrush brush;
    brush.setColor(QColor(45,85,111,150));
    QGraphicsRectItem *rect=mScene->addRect(0,0,8000,6000,QPen(),brush);
    rect->setZValue(1000);
    mScene->addItem(rect);*/
    updateColorTimer.stop();
    if(imageOverAdded)
    {
        imageOverAdded=false;
        mScene->removeItem(imageOver);
    }
    if(timeInMS<50)
    {
        updateColorIntervale=0;
        actualColor=color;
        tempColor=color;
        newColor=color;
        QPixmap pixmap(width()*4,height()*4);
        pixmap.fill(color);
        imageOver->setPixmap(pixmap);
        if(newColor.alpha()!=0)
            if(!imageOverAdded)
            {
                imageOverAdded=true;
                mScene->addItem(imageOver);
            }
    }
    else
    {
        newColor=color;
        updateColorIntervale=timeInMS/50;
        if(newColor.alpha()!=0 || tempColor.alpha()!=0)
            if(!imageOverAdded)
            {
                imageOverAdded=true;
                mScene->addItem(imageOver);
            }
        if(tempColor.alpha()==0)
            tempColor=QColor(color.red(),color.green(),color.blue(),0);
        if(newColor.alpha()==0)
            newColor=QColor(tempColor.red(),tempColor.green(),tempColor.blue(),0);
        actualColor=tempColor;
        updateColor();
    }
}

void MapController::updateMapColor(const uint32_t &timeInMS)
{
    if(!currentMapIsLoaded())
        return;
    const std::string &type=currentMapType();
    if(!QtDatapackClientLoader::datapackLoader->has_visualCategory(type))
    {
        setColor(Qt::transparent,timeInMS);
        return;
    }
    const DatapackClientLoader::VisualCategory &category=QtDatapackClientLoader::datapackLoader->get_visualCategory(type);
    const std::vector<uint8_t> &events=client->getEvents();
    DatapackClientLoader::CCColor color=category.defaultColor;
    unsigned int index=0;
    while(index<category.conditions.size())
    {
        const DatapackClientLoader::VisualCategory::VisualCategoryCondition &condition=category.conditions.at(index);
        if(condition.event<events.size() && events.at(condition.event)==condition.eventValue)
        {
            color=condition.color;
            break;
        }
        index++;
    }
    setColor(QColor(color.r,color.g,color.b,color.a),timeInMS);
}

void MapController::newEvent(const uint8_t &event,const uint8_t &event_value)
{
    std::cout << "event " << std::to_string(event) << " changed to " << std::to_string(event_value) << std::endl;
    updateMapColor(15000);
}

void MapController::updateColor()
{
    if(!player_informations_is_set)
        return;
    int rdiff;
    {
        rdiff=newColor.red()-actualColor.red();
        if(rdiff==0)
        {}
        else if(rdiff/(updateColorIntervale)!=0)
        {
            rdiff/=updateColorIntervale;
            if(rdiff>0)
            {
                if(rdiff>(newColor.red()-tempColor.red()))
                    rdiff=(newColor.red()-tempColor.red());
            }
            else
            {
                if(rdiff<(newColor.red()-tempColor.red()))
                    rdiff=(newColor.red()-tempColor.red());
            }
        }
        else
        {
            if(newColor.red()!=tempColor.red())
            {
                if(newColor.red()>tempColor.red())
                    rdiff=1;
                else
                    rdiff=-1;
            }
        }
    }
    int gdiff;
    {
        gdiff=newColor.green()-actualColor.green();
        if(gdiff==0)
        {}
        else if(gdiff/(updateColorIntervale)!=0)
        {
            gdiff/=updateColorIntervale;
            if(gdiff>0)
            {
                if(gdiff>(newColor.green()-tempColor.green()))
                    gdiff=(newColor.green()-tempColor.green());
            }
            else
            {
                if(gdiff<(newColor.green()-tempColor.green()))
                    gdiff=(newColor.green()-tempColor.green());
            }
        }
        else
        {
            if(newColor.green()!=tempColor.green())
            {
                if(newColor.green()>tempColor.green())
                    gdiff=1;
                else
                    gdiff=-1;
            }
        }
    }
    int bdiff;
    {
        bdiff=newColor.blue()-actualColor.blue();
        if(bdiff==0)
        {}
        else if(bdiff/(updateColorIntervale)!=0)
        {
            bdiff/=updateColorIntervale;
            if(bdiff>0)
            {
                if(bdiff>(newColor.blue()-tempColor.blue()))
                    bdiff=(newColor.blue()-tempColor.blue());
            }
            else
            {
                if(bdiff<(newColor.blue()-tempColor.blue()))
                    bdiff=(newColor.blue()-tempColor.blue());
            }
        }
        else
        {
            if(newColor.blue()!=tempColor.blue())
            {
                if(newColor.blue()>tempColor.blue())
                    bdiff=1;
                else
                    bdiff=-1;
            }
        }
    }
    int adiff;
    {
        adiff=newColor.alpha()-actualColor.alpha();
        if(adiff==0)
        {}
        else if(adiff/(updateColorIntervale)!=0)
        {
            adiff/=updateColorIntervale;
            if(adiff>0)
            {
                if(adiff>(newColor.alpha()-tempColor.alpha()))
                    adiff=(newColor.alpha()-tempColor.alpha());
            }
            else
            {
                if(adiff<(newColor.alpha()-tempColor.alpha()))
                    adiff=(newColor.alpha()-tempColor.alpha());
            }
        }
        else
        {
            if(newColor.alpha()!=tempColor.alpha())
            {
                if(newColor.alpha()>tempColor.alpha())
                    adiff=1;
                else
                    adiff=-1;
            }
        }
    }
    tempColor=QColor(tempColor.red()+rdiff,tempColor.green()+gdiff,tempColor.blue()+bdiff,tempColor.alpha()+adiff);
    QPixmap pixmap(width()*4,height()*4);
    pixmap.fill(tempColor);
    imageOver->setPixmap(pixmap);
    if(tempColor==newColor)
    {
        actualColor=newColor;
        if(newColor.alpha()==0)
            if(imageOverAdded)
            {
                imageOverAdded=false;
                mScene->removeItem(imageOver);
            }
    }
    else
        updateColorTimer.start();
}
