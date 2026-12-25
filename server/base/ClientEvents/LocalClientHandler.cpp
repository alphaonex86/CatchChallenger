#include "../Client.hpp"
#include <iostream>
#include "../SQL/PreparedDBQuery.hpp"
#include "../GlobalServerData.hpp"
#include "../../general/base/CommonSettingsServer.hpp"
#include "../MapManagement/MapVisibilityAlgorithm.hpp"
#include "../ClientList.hpp"
#include "../GlobalServerData.hpp"
#include <cstring>

using namespace CatchChallenger;

bool Client::checkCollision()
{
    if(!MoveOnTheMap::isWalkable(MapVisibilityAlgorithm::flat_map_list.at(mapIndex),x,y))
    {
        errorOutput("can't wall at: "+std::to_string(x)+","+std::to_string(y)+" on map: "+std::to_string(mapIndex));
        return false;
    }
    else
        return true;
}

void Client::removeFromClan()
{
    clanChangeWithoutDb(0);
}

Player_private_and_public_informations &Client::get_public_and_private_informations()
{
    return public_and_private_informations;
}

const Player_private_and_public_informations &Client::get_public_and_private_informations_ro() const
{
    return public_and_private_informations;
}

std::string Client::directionToStringToSave(const Direction &direction)
{
    switch(direction)
    {
        case Direction_look_at_top:
        case Direction_move_at_top:
            return "1";
        break;
        case Direction_look_at_right:
        case Direction_move_at_right:
            return "2";
        break;
        case Direction_look_at_bottom:
        case Direction_move_at_bottom:
            return "3";
        break;
        case Direction_look_at_left:
        case Direction_move_at_left:
            return "4";
        break;
        default:
        break;
    }
    return "3";
}

std::string Client::orientationToStringToSave(const Orientation &orientation)
{
    switch(orientation)
    {
        case Orientation_top:
            return "top";
        break;
        case Orientation_bottom:
            return "bottom";
        break;
        case Orientation_right:
            return "right";
        break;
        case Orientation_left:
            return "left";
        break;
        default:
        break;
    }
    return "bottom";
}

/* why do that's here?
 * Because the ClientMapManagement can be totaly satured by the square complexity
 * that's allow to continue the player to connect and play
 * the overhead for the network it just at the connexion */
void Client::put_on_the_map(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const Orientation &orientation)
{
    //CATCHCHALLENGER_TYPE_MAPID sendedMap;//see mapIndex -> not need change directly, Client::removeClientOnMap(() Client::singleMove()
    MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
    MapBasicMove::put_on_the_map(mapIndex,x,y,orientation);
    insertClientOnMap(MapVisibilityAlgorithm::flat_map_list[mapIndex]);

/* now send via Client::characterIsRightSendData() and now player on map is independent algo   uint32_t posOutput=0;

    //packet code
    ProtocolParsingBase::tempBigBufferForOutput[posOutput]=0x6B;
    posOutput=1+4;

    //map list size, only one because packet only for this player
    ProtocolParsingBase::tempBigBufferForOutput[posOutput]=0x01;
    posOutput+=1;

    //send the current map of the player
    if(MapVisibilityAlgorithm::flat_map_list.size()<=255)
    {
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=static_cast<uint8_t>(map.id);
        posOutput+=1;
    }
    else
    {
        {const uint16_t _tmp_le=(htole16(map.id));memcpy(ProtocolParsingBase::tempBigBufferForOutput+posOutput,&_tmp_le,sizeof(_tmp_le));}

        posOutput+=2;
    }
    //send only for this player
    if(GlobalServerData::serverSettings.max_players<=255)
    {
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=0x01;
        posOutput+=1;
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=static_cast<uint8_t>(public_and_private_informations.public_informations.simplifiedId_forMap);
        posOutput+=1;
    }
    else
    {
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=0x01;
        posOutput+=1;
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=0x00;
        posOutput+=1;
        {const uint16_t _tmp_le=(htole16(public_and_private_informations.public_informations.simplifiedId_forMap));memcpy(ProtocolParsingBase::tempBigBufferForOutput+posOutput,&_tmp_le,sizeof(_tmp_le));}

        posOutput+=2;
    }
    ProtocolParsingBase::tempBigBufferForOutput[posOutput]=x;
    posOutput+=1;
    ProtocolParsingBase::tempBigBufferForOutput[posOutput]=y;
    posOutput+=1;
    if(GlobalServerData::serverSettings.dontSendPlayerType && public_and_private_informations.public_informations.type==Player_type_premium)
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=uint8_t((uint8_t)orientation | (uint8_t)Player_type_normal);
    else
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=uint8_t((uint8_t)orientation | (uint8_t)public_and_private_informations.public_informations.type);
    posOutput+=1;

    if(!CommonSettingsServer::commonSettingsServer.dontSendPseudo)
    {
        #ifdef CATCHCHALLENGER_HARDENED
        if(public_and_private_informations.public_informations.pseudo.size()>255)
        {
            std::cerr << "preload_other() public_and_private_informations.public_informations.pseudo size > 255 abort" << std::endl;
            abort();
        }
        #endif
        ProtocolParsingBase::tempBigBufferForOutput[posOutput]=static_cast<uint8_t>(public_and_private_informations.public_informations.pseudo.size());
        posOutput+=1;
        memcpy(ProtocolParsingBase::tempBigBufferForOutput+posOutput,public_and_private_informations.public_informations.pseudo.data(),public_and_private_informations.public_informations.pseudo.size());
        posOutput+=public_and_private_informations.public_informations.pseudo.size();
    }

    //skin id
    ProtocolParsingBase::tempBigBufferForOutput[posOutput]=public_and_private_informations.public_informations.skinId;
    posOutput+=1;

    //the following monster id to show
    if(public_and_private_informations.playerMonster.empty())
        {const uint16_t _tmp_le=(0);memcpy(ProtocolParsingBase::tempBigBufferForOutput+posOutput,&_tmp_le,sizeof(_tmp_le));}

    else
        {const uint16_t _tmp_le=(htole16(public_and_private_informations.playerMonster.front().monster));memcpy(ProtocolParsingBase::tempBigBufferForOutput+posOutput,&_tmp_le,sizeof(_tmp_le));}

    posOutput+=2;

    //set the dynamic size
    {const uint32_t _tmp_le=(htole32(posOutput-1-4));memcpy(ProtocolParsingBase::tempBigBufferForOutput+1,&_tmp_le,sizeof(_tmp_le));}


    if(!sendRawBlock(ProtocolParsingBase::tempBigBufferForOutput,posOutput))
        return;*/

    //load the first time the random number list
    //the file DB restores randomIndex/randomSize, but this connection's client queue starts
    //empty: resend from the first unconsumed seed, so a reconnect alone changes nothing
    randomIndex%=CATCHCHALLENGER_SERVER_RANDOM_INTERNAL_SIZE;
    randomSize=0;
    generateRandomNumber();

    #ifdef CATCHCHALLENGER_HARDENED
    if(index_connected_player==PLAYER_INDEX_FOR_CONNECTED_MAX)
    {
        std::cerr << "index_connected_player is not set (abort)" << std::endl;
        abort();
    }
    #endif
    if(public_and_private_informations.clan>0)
        sendClanInfo();

    updateCanDoFight();
    if(getAbleToFight())
        botFightCollision(mapIndex,map,x,y);
    else if(haveMonsters())
        checkLoose();

    unsigned int index=0;
    while(index<GlobalServerData::serverPrivateVariables.server_message.size())
    {
        receiveSystemText(GlobalServerData::serverPrivateVariables.server_message.at(index));
        index++;
    }
}

void Client::createMemoryClan()
{
    #ifdef CATCHCHALLENGER_HARDENED
    if(index_connected_player==PLAYER_INDEX_FOR_CONNECTED_MAX)
    {
        std::cout << "not connected player, abort" << std::endl;
        abort();
    }
    #endif

    if(GlobalServerData::serverPrivateVariables.clanList.find(public_and_private_informations.clan)==GlobalServerData::serverPrivateVariables.clanList.end())
    {
        Clan clan;
        clan.cash=0;
        clan.connected_players.push_back(index_connected_player);
        GlobalServerData::serverPrivateVariables.clanList[public_and_private_informations.clan]=clan;
        #ifndef CATCHCHALLENGER_SERVER
        if(GlobalServerData::serverPrivateVariables.cityStatusListReverse.find(public_and_private_informations.clan)!=GlobalServerData::serverPrivateVariables.cityStatusListReverse.end())
            clan.capturedCity=GlobalServerData::serverPrivateVariables.cityStatusListReverse.at(public_and_private_informations.clan);
        #endif
    }
    else
        GlobalServerData::serverPrivateVariables.clanList[public_and_private_informations.clan].connected_players.push_back(index_connected_player);
}

void Client::addCash(const uint64_t &cash, const bool &forceSave)
{
    if(cash==0 && !forceSave)
        return;
    //saturating add: cash is uint64_t and an unchecked += can wrap (reachable via
    //trade commit), silently destroying or manufacturing balance. Clamp instead.
    if(public_and_private_informations.cash>(0xFFFFFFFFFFFFFFFFULL-cash))
        public_and_private_informations.cash=0xFFFFFFFFFFFFFFFFULL;
    else
        public_and_private_informations.cash+=cash;
    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    GlobalServerData::serverPrivateVariables.preparedDBQueryCommon.db_query_update_cash.asyncWrite({
                std::to_string(public_and_private_informations.cash),
                std::to_string(character_id_db)
                });
    #elif CATCHCHALLENGER_DB_BLACKHOLE
    #elif CATCHCHALLENGER_DB_FILE
    #else
    #error Define what do here
    #endif
}

void Client::removeCash(const uint64_t &cash)
{
    if(cash==0)
        return;
    public_and_private_informations.cash-=cash;
    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    GlobalServerData::serverPrivateVariables.preparedDBQueryCommon.db_query_update_cash.asyncWrite({
                std::to_string(public_and_private_informations.cash),
                std::to_string(character_id_db)
                });
    #elif CATCHCHALLENGER_DB_BLACKHOLE
    #elif CATCHCHALLENGER_DB_FILE
    #else
    #error Define what do here
    #endif
}

void Client::setEvent(const uint8_t &event, const uint8_t &new_value)
{
    const uint8_t event_value=GlobalServerData::serverPrivateVariables.events.at(event);
    if(event_value==new_value)
        return;
    const uint64_t &now = sFrom1970();

    //send the network reply
    ProtocolParsingBase::tempBigBufferForOutput[0x00]=0xE2;
    ProtocolParsingBase::tempBigBufferForOutput[0x02]=event;
    ProtocolParsingBase::tempBigBufferForOutput[0x03]=new_value;

    unsigned int index=0;
    while(index<ClientList::list->size())
    {
        if(!ClientList::list->isNull(index))
        {
            Client &c=ClientList::list->rw(index);
            c.addEventInQueue(event,event_value,now);
            c.sendNewEvent(ProtocolParsingBase::tempBigBufferForOutput,4);
        }
        index++;
    }
    GlobalServerData::serverPrivateVariables.events[event]=new_value;
}

void Client::addEventInQueue(const uint8_t &event, const uint8_t &event_value, const uint64_t &currentDateTime)
{
    if(oldEvents.oldEventList.size()==0)
        oldEvents.time=currentDateTime;
    OldEvents::OldEventEntry entry;
    entry.event=event;
    entry.eventValue=event_value;
    oldEvents.oldEventList.push_back(entry);
}

void Client::removeFirstEventInQueue()
{
    if(oldEvents.oldEventList.size()==0)
    {
        errorOutput("Not event in queue to remove");
        return;
    }
    oldEvents.oldEventList.erase(oldEvents.oldEventList.begin());
    if(oldEvents.oldEventList.size()>0)
    {
        const uint64_t &now = sFrom1970();
        oldEvents.time=now;
    }
}

void Client::receiveTeleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/uint8_t &x,const /*COORD_TYPE*/uint8_t &y,const Orientation &orientation)
{
    teleportTo(mapIndex,x,y,orientation);
}

void Client::teleportValidatedTo(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/uint8_t &x,const /*COORD_TYPE*/uint8_t &y,const Orientation &orientation)
{
    normalOutput("teleportValidatedTo("+std::to_string(mapIndex)+
                                    ","+std::to_string(x)+
                                    ","+std::to_string(y)+
                                    ","+std::to_string((uint8_t)orientation)+")");
    //capture the old map BEFORE MapBasicMove::teleportValidatedTo() — it calls
    //put_on_the_map() which already sets this->mapIndex=mapIndex (the destination).
    //The previous code compared this->mapIndex against mapIndex AFTER that update,
    //so mapChange was always false: on a cross-map teleport the player was never
    //removed from the old map nor inserted on the new one, leaving a stale
    //index_on_map that later drove an out-of-bounds map_clients_id[] write on the
    //new (dynamically, differently sized) map. Mirror the map-border move path.
    const CATCHCHALLENGER_TYPE_MAPID oldMapIndex=this->mapIndex;
    MapBasicMove::teleportValidatedTo(mapIndex,x,y,orientation);
    if(GlobalServerData::serverSettings.positionTeleportSync)
        savePosition();
    bool mapChange=(oldMapIndex!=mapIndex);
    normalOutput("MapVisibilityAlgorithm_Simple_StoreOnSender::teleportValidatedTo() with mapChange: "+std::to_string(mapChange));
    if(mapChange)
    {
        //oldMapIndex==65535 means "not currently on a map"; skip the remove then.
        if(oldMapIndex<MapVisibilityAlgorithm::flat_map_list.size())
            removeClientOnMap(MapVisibilityAlgorithm::flat_map_list.at(oldMapIndex));
        insertClientOnMap(MapVisibilityAlgorithm::flat_map_list.at(mapIndex));
        //removeClientOnMap() resets this->mapIndex to 65535; restore the destination.
        this->mapIndex=mapIndex;
    }
}

Direction Client::lookToMove(const Direction &direction)
{
    switch(direction)
    {
        case Direction_look_at_top:
            return Direction_move_at_top;
        break;
        case Direction_look_at_right:
            return Direction_move_at_right;
        break;
        case Direction_look_at_bottom:
            return Direction_move_at_bottom;
        break;
        case Direction_look_at_left:
            return Direction_move_at_left;
        break;
        default:
        return direction;
    }
}

//return nullptr if can't move in this direction
const MapVisibilityAlgorithm * Client::mapAndPosIfMoveInLookingDirectionJumpColision(CATCHCHALLENGER_TYPE_MAPID &mapIndex,COORD_TYPE &x,COORD_TYPE &y)
{
    // to not apply the changes
    mapIndex=this->mapIndex;
    const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
    x=this->x;
    y=this->y;
    //resolv the object
    Direction direction=getLastDirection();
    switch(direction)
    {
        case Direction_look_at_top:
        case Direction_look_at_right:
        case Direction_look_at_bottom:
        case Direction_look_at_left:
            direction=lookToMove(direction);
            if(MoveOnTheMap::canGoTo(MapVisibilityAlgorithm::flat_map_list,direction,map,x,y,false))
            {
                if(!MoveOnTheMap::move<MapVisibilityAlgorithm>(MapVisibilityAlgorithm::flat_map_list,direction,mapIndex,x,y,false))
                {
                    const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
                    if(!MoveOnTheMap::isWalkable(map,x,y))
                    {
                        if(MoveOnTheMap::canGoTo(MapVisibilityAlgorithm::flat_map_list,direction,map,x,y,true))
                        {
                            if(!MoveOnTheMap::move<MapVisibilityAlgorithm>(MapVisibilityAlgorithm::flat_map_list,direction,mapIndex,x,y,true))
                            {}
                        }
                        else
                            return nullptr;
                    }
                    return nullptr;
                }
            }
            else
                return nullptr;
        break;
        default:
            return nullptr;
        return nullptr;
    }
    return &MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
}

const MapVisibilityAlgorithm * Client::mapAndPosJumpOneColisionMore(CATCHCHALLENGER_TYPE_MAPID &mapIndex,COORD_TYPE &x,COORD_TYPE &y)
{
    Direction direction=getLastDirection();
    switch(direction)
    {
        case Direction_look_at_top:
        case Direction_look_at_right:
        case Direction_look_at_bottom:
        case Direction_look_at_left:
            direction=lookToMove(direction);
        break;
        default:
            return nullptr;
    }
    if(mapIndex>=MapVisibilityAlgorithm::flat_map_list.size())
        return nullptr;
    const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
    //ignore collision (checkCollision=false): the target sits behind the counter, on a
    //collision tile. Never teleport across the counter.
    if(!MoveOnTheMap::canGoTo(MapVisibilityAlgorithm::flat_map_list,direction,map,x,y,false))
        return nullptr;
    if(!MoveOnTheMap::moveWithoutTeleport<MapVisibilityAlgorithm>(MapVisibilityAlgorithm::flat_map_list,direction,mapIndex,x,y,false))
        return nullptr;
    return &MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
}

bool CatchChallenger::operator==(const CatchChallenger::MonsterDrops &monsterDrops1,const CatchChallenger::MonsterDrops &monsterDrops2)
{
    if(monsterDrops1.item!=monsterDrops2.item)
        return false;
    if(monsterDrops1.luck!=monsterDrops2.luck)
        return false;
    if(monsterDrops1.quantity_min!=monsterDrops2.quantity_min)
        return false;
    if(monsterDrops1.quantity_max!=monsterDrops2.quantity_max)
        return false;
    return true;
}

//return true if validated and gift sended
bool Client::triggerDaillyGift(const uint64_t &timeRangeEventTimestamps)
{
    if(lastdaillygift==timeRangeEventTimestamps || stat!=ClientStat::CharacterSelected)
        return false;
    #ifdef CATCHCHALLENGER_HARDENED
    if(GlobalServerData::serverPrivateVariables.gift_list.empty())
    {
        std::cerr << "triggerDaillyGift can't have GlobalServerData::serverPrivateVariables.gift_list.empty()" << std::endl;
        abort();
    }
    #endif
    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    GlobalServerData::serverPrivateVariables.preparedDBQueryCommon.db_query_update_gift.asyncWrite({
                std::to_string(timeRangeEventTimestamps),
                std::to_string(character_id_db)
                });
    #elif CATCHCHALLENGER_DB_BLACKHOLE
    #elif CATCHCHALLENGER_DB_FILE
    #else
    #error Define what do here
    #endif

    const uint32_t &randomNumber=rand();
    unsigned int index=0;
    while(index<GlobalServerData::serverPrivateVariables.gift_list.size())
    {
        const ServerPrivateVariables::GiftEntry &giftEntry=GlobalServerData::serverPrivateVariables.gift_list.at(index);
        if(giftEntry.min_random_number>=randomNumber && giftEntry.max_random_number>=randomNumber)
        {
            addObjectAndSend(giftEntry.item,1);
            break;
        }
        index++;
    }
    if(index>=GlobalServerData::serverPrivateVariables.gift_list.size())
    {
        const ServerPrivateVariables::GiftEntry &giftEntry=GlobalServerData::serverPrivateVariables.gift_list.back();
        addObjectAndSend(giftEntry.item,1);
    }
    lastdaillygift=timeRangeEventTimestamps;
    return true;
}
