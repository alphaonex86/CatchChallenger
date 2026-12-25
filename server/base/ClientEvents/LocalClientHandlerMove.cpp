#include "../Client.hpp"
#include <iostream>
#include "../MapManagement/MapVisibilityAlgorithm.hpp"
#include "../GlobalServerData.hpp"
#include "../MapServer.hpp"

using namespace CatchChallenger;

bool Client::moveThePlayer(const uint8_t &previousMovedUnit,const Direction &direction)
{
    #ifdef CATCHCHALLENGER_HARDENED
    {
        const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
        if(this->x>=map.width)
        {
            std::cerr << "x to out of map: " << std::to_string(this->x) << " > " << std::to_string(map.width) <<" (" << mapIndex << ")" << std::endl;
            abort();
            return false;
        }
        if(this->y>=map.height)
        {
            std::cerr << "y to out of map: " << std::to_string(this->y) << " > " << std::to_string(map.height) <<" (" << mapIndex << ")" << std::endl;
            abort();
            return false;
        }
    }
    #endif

    #ifdef DEBUG_MESSAGE_CLIENT_MOVE
    std::cout << "moveThePlayer(): for player (" << std::to_string(x) << "," << std::to_string(y) << "): " << public_and_private_informations.public_informations.simplifiedId
              << ", previousMovedUnit: " << previousMovedUnit << " (" << MoveOnTheMap::directionToString(getLastDirection())
              << "), next direction: " << MoveOnTheMap::directionToString(direction) << std::endl;
    #endif
    const bool &returnValue=MapBasicMove::moveThePlayer(previousMovedUnit,direction);
    #ifdef CATCHCHALLENGER_HARDENED
    if(returnValue)
    {
        const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
        if(this->x>=map.width)
        {
            std::cerr << "x to out of map: " << std::to_string(this->x) << " > " << std::to_string(map.width) <<" (" << mapIndex << ")" << std::endl;
            abort();
            return false;
        }
        if(this->y>=map.height)
        {
            std::cerr << "y to out of map: " << std::to_string(this->y) << " > " << std::to_string(map.height) <<" (" << mapIndex << ")" << std::endl;
            abort();
            return false;
        }
    }
    #endif
    return returnValue;
}

bool Client::singleMove(const Direction &direction)
{
    #ifdef CATCHCHALLENGER_HARDENED
    {
        const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
        if(this->x>=map.width)
        {
            std::cerr << "x to out of map: " << std::to_string(this->x) << " > " << std::to_string(map.width) <<" (" << mapIndex << ")" << std::endl;
            abort();
            return false;
        }
        if(this->y>=map.height)
        {
            std::cerr << "x to out of map: " << std::to_string(this->y) << " > " << std::to_string(map.height) <<" (" << mapIndex << ")" << std::endl;
            abort();
            return false;
        }
    }
    #endif

    if(isInFight())//check if is in fight
    {
        errorOutput("error: try move when is in fight");
        return false;
    }
    //An ACCEPTED trade window freezes both players in place; a move here is a
    //protocol violation. Gate on tradeIsValidated (set when the trade is accepted,
    //cleared on finish/cancel), NOT getInTrade(): otherPlayerTrade is set the moment
    //a trade is merely REQUESTED (on the receiver too), so gating on it would let
    //anyone freeze/kick a player by spamming trade requests. tradeIsValidated is only
    //true for a player who actually accepted, so it is not griefable.
    if(tradeIsValidated)
    {
        errorOutput("error: try move when is in trade");
        return false;
    }
    #ifndef CATCHCHALLENGER_SERVER
    if(captureCityInProgress())
    {
        errorOutput("Try move when is in capture city");
        return false;
    }
    #endif
    const uint64_t &now = sFrom1970();
    if(oldEvents.oldEventList.size()>0 && (now-oldEvents.time)>30/*30s*/)
    {
        errorOutput("Try move but lost of event sync");
        return false;
    }
    COORD_TYPE x=this->x,y=this->y;
    Direction temp_direction=direction;
    (void)temp_direction;
    CATCHCHALLENGER_TYPE_MAPID mapIndex=this->mapIndex;
    {
        const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
        #ifdef DEBUG_MESSAGE_CLIENT_MOVE
        normalOutput("Client::singleMove(), go in this direction: "+MoveOnTheMap::directionToString(direction)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
        #endif
        if(!MoveOnTheMap::canGoTo<MapVisibilityAlgorithm>(MapVisibilityAlgorithm::flat_map_list,direction,map,x,y,true))
        {
            errorOutput("Client::singleMove(), can't go into this direction: "+MoveOnTheMap::directionToString(direction)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
            return false;
        }
        if(!MoveOnTheMap::moveWithoutTeleport<MapVisibilityAlgorithm>(MapVisibilityAlgorithm::flat_map_list,direction,mapIndex,x,y,false,true))
        {
            errorOutput("Client::singleMove(), can go but move failed into this direction: "+MoveOnTheMap::directionToString(direction)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
            return false;
        }
    }

    const MapVisibilityAlgorithm &teleporterMap=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
    uint8_t index_search=0;
    while(index_search<teleporterMap.teleporters.size())
    {
        const Teleporter &teleporter=teleporterMap.teleporters.at(index_search);
        if(teleporter.source_x==x && teleporter.source_y==y)
        {
            switch(teleporter.condition.type)
            {
                case CatchChallenger::MapConditionType_None:
                break;
                case CatchChallenger::MapConditionType_Clan:
                if(public_and_private_informations.clan==0)
                {
                    errorOutput("You are not in clan to try pass");
                    return false;
                }
                if(teleporterMap.zone==255)
                {
                    errorOutput("This door have no zone asigned");
                    return false;
                }
                if(GlobalServerData::serverPrivateVariables.cityStatusList.at(teleporterMap.zone).clan!=public_and_private_informations.clan)
                {
                    errorOutput("This city is not owned by you clan");
                    return false;
                }
                break;
                case CatchChallenger::MapConditionType_FightBot:
                {
                    if(!haveBeatBot(mapIndex,teleporter.condition.data.fightBot))
                    {
                        errorOutput("Need have FightBot win to use this teleporter: map "+std::to_string(mapIndex)+"/"+std::to_string(teleporter.condition.data.fightBot)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
                        return false;
                    }
                }
                break;
                case CatchChallenger::MapConditionType_Item:
                    if(public_and_private_informations.items.find(teleporter.condition.data.item)==public_and_private_informations.items.cend())
                    {
                        errorOutput("Need have item to use this teleporter: "+std::to_string(teleporter.condition.data.item)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
                        return false;
                    }
                break;
                case CatchChallenger::MapConditionType_Quest:
                    if(public_and_private_informations.quests.find(teleporter.condition.data.quest)==public_and_private_informations.quests.cend())
                    {
                        errorOutput("Need have quest to use this teleporter: "+std::to_string(teleporter.condition.data.quest)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
                        return false;
                    }
                    if(!public_and_private_informations.quests.at(teleporter.condition.data.quest).finish_one_time)
                    {
                        errorOutput("Need have finish the quest to use this teleporter: "+std::to_string(teleporter.condition.data.quest)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
                        return false;
                    }
                break;
                default:
                break;
            }
            if(teleporter.mapIndex==65535)
            {
                errorOutput("This teleporter no valid teleporter.map==NULL: "+std::to_string(teleporter.condition.data.item)+" with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
                return false;
            }
            x=teleporter.destination_x;
            y=teleporter.destination_y;
            mapIndex=teleporter.mapIndex;
            break;
        }
        index_search++;
    }

    if(this->mapIndex!=mapIndex)
    {
        removeClientOnMap(MapVisibilityAlgorithm::flat_map_list.at(this->mapIndex));
        insertClientOnMap(MapVisibilityAlgorithm::flat_map_list.at(mapIndex));
    }

    this->mapIndex=mapIndex;
    this->x=x;
    this->y=y;
    //the teleporter can have changed the map: everything below is about the destination
    const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
    {
        if(map.rescue.find(std::pair<uint8_t,uint8_t>(x,y))!=map.rescue.cend())
        {
            unvalidated_rescue.mapIndex=mapIndex;
            unvalidated_rescue.x=x;
            unvalidated_rescue.y=y;
            unvalidated_rescue.orientation=map.rescue.at(std::pair<uint8_t,uint8_t>(x,y));
        }
    }
    if(botFightCollision(mapIndex,map,x,y))
        return true;
    if(public_and_private_informations.repel_step<=0)
    {
        //merge the result event:
        std::vector<uint8_t> mergedEvents(GlobalServerData::serverPrivateVariables.events);
        //newest first: the oldest not acknowledged change have the value the client still uses
        size_t index=oldEvents.oldEventList.size();
        while(index>0)
        {
            index--;
            mergedEvents[oldEvents.oldEventList.at(index).event]=oldEvents.oldEventList.at(index).eventValue;
        }
        if(generateWildFightIfCollision(map,x,y,public_and_private_informations.items,mergedEvents))
        {
            normalOutput("Client::singleMove(), now is in front of wild monster with map: "+std::to_string(mapIndex)+"("+std::to_string(x)+","+std::to_string(y)+")");
            return true;
        }
    }
    else
        public_and_private_informations.repel_step--;

    #ifdef CATCHCHALLENGER_HARDENED
    if(this->mapIndex!=65535)
    {
        const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(mapIndex);
        if(this->x>=map.width)
        {
            std::cerr << "x to out of map: "+std::to_string(this->x)+" > "+std::to_string(map.width)+" ("+std::to_string(this->mapIndex)+")" << std::endl;
            abort();
            return false;
        }
        if(this->y>=map.height)
        {
            std::cerr << "y to out of map: "+std::to_string(this->y)+" > "+std::to_string(map.height)+" ("+std::to_string(this->mapIndex)+")" << std::endl;
            abort();
            return false;
        }
    }
    #endif

    return true;
}
