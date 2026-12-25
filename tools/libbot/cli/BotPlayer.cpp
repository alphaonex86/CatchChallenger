#include "BotPlayer.hpp"
#include "BotChat.hpp"

#include "../../../general/base/CommonDatapack.hpp"
#include "../../../general/base/CommonSettingsCommon.hpp"

#include <iostream>

using namespace CatchChallenger;

#define BOTPLAYER_STEP_MS 250
//the server kicks above 60 moves by 30s
#define BOTPLAYER_MIN_MOVE_PACKET_MS 1000
#define BOTPLAYER_MAX_GROUPED_STEPS 16
//the server kicks above 5 chats by 30s
#define BOTPLAYER_MIN_CHAT_MS 10000
//a whole fight turn takes only a few seeds, the server refills under 32
#define BOTPLAYER_MIN_SEEDS 64
#define BOTPLAYER_RESCUE_TIMEOUT_MS 30000

BotPlayer::BotPlayer(BotTransport * const transport,BotDatapack * const datapack,
                     const BotNeighbourhood &neighbourhood,const std::string &pseudo,const uint32_t &seed) :
    CliApiClient(transport,datapack),
    CommonFightEngine(),
    neighbourhood(neighbourhood),
    characterPseudo(pseudo),
    randomState(seed|1),//xorshift never leaves 0
    nowMs(0),
    nextStepMs(0),
    lastMovePacketMs(0),
    nextFightMs(0),
    nextIdleTalkMs(0),
    lastChatMs(0),
    replyMs(0),
    replyText(),
    replyPseudo(),
    walkDirection(Direction_move_at_bottom),
    remainingSteps(0),
    rescueTimeoutMs(0),
    randomSeeds(),
    randomSeedsCursor(0),
    steps(0),
    fights(0),
    chats(0),
    eventChanges(0)
{
}

uint32_t BotPlayer::randomNumber(const uint32_t &max)
{
    randomState^=randomState<<13;
    randomState^=randomState>>17;
    randomState^=randomState<<5;
    return randomState%max;
}

Direction BotPlayer::randomDirectionFrom(const uint32_t &value)
{
    return static_cast<Direction>(static_cast<uint8_t>(Direction_move_at_top)+value%4);
}

uint64_t BotPlayer::getSteps() const
{
    return steps;
}

uint32_t BotPlayer::getFights() const
{
    return fights;
}

uint32_t BotPlayer::getChats() const
{
    return chats;
}

uint32_t BotPlayer::getEventChanges() const
{
    return eventChanges;
}

void BotPlayer::newEvent(const uint8_t &event,const uint8_t &event_value)
{
    (void)event;
    (void)event_value;
    eventChanges++;
}

bool BotPlayer::canLeave() const
{
    return !isInFight() && rescueTimeoutMs==0;
}

void BotPlayer::customizeCharacter(const Profile &profile,std::string &pseudo,uint8_t &skinId,uint8_t &monsterGroup)
{
    const uint8_t maxPseudoSize=CommonSettingsCommon::commonSettingsCommon.max_pseudo_size;
    if(maxPseudoSize==0 || characterPseudo.size()<=maxPseudoSize)
        pseudo=characterPseudo;
    if(!profile.forcedskin.empty())
        skinId=profile.forcedskin.at(randomNumber(profile.forcedskin.size()));
    else
        skinId=static_cast<uint8_t>(randomNumber(CommonDatapack::commonDatapack.get_skins().size()));
    if(!profile.monstergroup.empty())
        monsterGroup=static_cast<uint8_t>(randomNumber(profile.monstergroup.size()));
}

bool BotPlayer::chooseOtherPseudo()
{
    characterPseudo+=std::to_string(randomNumber(10));
    const uint8_t maxPseudoSize=CommonSettingsCommon::commonSettingsCommon.max_pseudo_size;
    return maxPseudoSize==0 || characterPseudo.size()<=maxPseudoSize;
}

void BotPlayer::haveCharacter(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,
                              const COORD_TYPE &y,const Direction &last_direction)
{
    CliApiClient::haveCharacter(mapIndex,x,y,last_direction);
    updateCanDoFight();
}

void BotPlayer::play(const uint64_t &nowMs)
{
    this->nowMs=nowMs;
    if(getState()!=State_OnMap)
        return;
    if(nextIdleTalkMs==0)
    {
        //spread the first actions, the bots of a wave land together
        nextIdleTalkMs=nowMs+BOTPLAYER_MIN_CHAT_MS+randomNumber(30000);
        nextStepMs=nowMs+randomNumber(2000);
    }
    if(rescueTimeoutMs!=0)
    {
        if(nowMs>rescueTimeoutMs)
            fail("fight lost but the server never teleported to the rescue point");
    }
    else
    {
        if(isInFight())
        {
            if(nowMs>=nextFightMs)
            {
                nextFightMs=nowMs+1000+randomNumber(1000);
                fight();
            }
        }
        else
        {
            if(nowMs>=nextStepMs)
                walk();
        }
    }
    if(getState()==State_OnMap)
        talk();
}

//---- walk -------------------------------------------------------------------
void BotPlayer::walk()
{
    nextStepMs+=BOTPLAYER_STEP_MS;
    if(nextStepMs<nowMs)//late: never catch up with a burst
        nextStepMs=nowMs+BOTPLAYER_STEP_MS;
    if(remainingSteps>0)
    {
        remainingSteps--;
        if(!tryStep(walkDirection))
            remainingSteps=0;
        return;
    }
    if(nowMs<lastMovePacketMs+BOTPLAYER_MIN_MOVE_PACKET_MS)
        return;
    if(last_step>=BOTPLAYER_MAX_GROUPED_STEPS || randomNumber(4)==0)
    {
        stopMove();
        nextStepMs=nowMs+500+randomNumber(4000);
        return;
    }
    const uint32_t firstDirection=randomNumber(4);
    uint8_t index=0;
    while(index<4)
    {
        walkDirection=randomDirectionFrom(firstDirection+index);
        if(tryStep(walkDirection))
        {
            remainingSteps=static_cast<uint8_t>(1+randomNumber(8));
            return;
        }
        index++;
    }
    stopMove();
    nextStepMs=nowMs+2000;
}

bool BotPlayer::canStandOn(const CommonMap &map,const COORD_TYPE &x,const COORD_TYPE &y) const
{
    if(x>=map.width || y>=map.height)
        return false;
    const uint8_t zoneCode=map.flat_simplified_map.at(x+y*map.width);
    if(zoneCode>=200)//wall, ledge, dirt
        return false;
    //a trainer fight is another game mode, only wild fights here
    if(map.botsFightTrigger.find(std::pair<uint8_t,uint8_t>(x,y))!=map.botsFightTrigger.cend())
        return false;
    if(zoneCode<map.zones.size())
    {
        const MonstersCollisionValue &zone=map.zones.at(zoneCode);
        size_t index=0;
        while(index<zone.walkOn.size())
        {
            const MonstersCollision &collision=CommonDatapack::commonDatapack.get_monstersCollision().at(zone.walkOn.at(index));
            if(collision.item!=0 && player_informations.items.find(collision.item)==player_informations.items.cend())
                return false;
            index++;
        }
        if(!zone.walkOn.empty() && (!getAbleToFight() || randomSeedsSize()<BOTPLAYER_MIN_SEEDS))
            return false;
    }
    return true;
}

bool BotPlayer::tryStep(const Direction &direction)
{
    const std::vector<CommonMap> &maps=*datapack->mapList();
    CATCHCHALLENGER_TYPE_MAPID newMapIndex=mapIndex;
    COORD_TYPE newX=x;
    COORD_TYPE newY=y;
    if(!MoveOnTheMap::moveWithoutTeleport<CommonMap>(maps,direction,newMapIndex,newX,newY,true,true))
        return false;
    const int8_t teleporterIndex=MoveOnTheMap::indexOfTeleporter(maps.at(newMapIndex),newX,newY);
    if(teleporterIndex>=0)
    {
        const Teleporter &teleporter=maps.at(newMapIndex).teleporters.at(teleporterIndex);
        if(teleporter.condition.type!=MapConditionType_None || teleporter.mapIndex>=maps.size() || randomNumber(4)!=0)
            return false;
        newMapIndex=teleporter.mapIndex;
        newX=teleporter.destination_x;
        newY=teleporter.destination_y;
    }
    if(!canStandOn(maps.at(newMapIndex),newX,newY))
        return false;
    newDirection(direction);
    mapIndex=newMapIndex;
    x=newX;
    y=newY;
    steps++;
    //same call at the same place as the server: both consume the same seeds
    if(generateWildFightIfCollision(maps.at(mapIndex),x,y,player_informations.items,events))
    {
        fights++;
        remainingSteps=0;
        nextFightMs=nowMs+1000+randomNumber(1000);
        stopMove();//the server starts the fight when it gets the grouped steps
        return true;
    }
    if(teleporterIndex>=0)
    {
        remainingSteps=0;
        stopMove();
    }
    return true;
}

void BotPlayer::send_player_move_internal(const uint8_t &moved_unit,const Direction &the_new_direction)
{
    //without the trace of Api_protocol: thousands of bots would flood the output
    lastMovePacketMs=nowMs;
    char buffer[2];
    buffer[0]=static_cast<char>(moved_unit);
    buffer[1]=static_cast<char>(the_new_direction);
    if(!packOutcommingData(0x02,buffer,sizeof(buffer)))
        fail("the protocol layer refused the move packet");
}

void BotPlayer::teleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const Direction &direction)
{
    CliApiClient::teleportTo(mapId,x,y,direction);
    remainingSteps=0;
    nextStepMs=nowMs+1000+randomNumber(2000);
    if(rescueTimeoutMs!=0)
    {
        //the server healed the team before the teleport
        rescueTimeoutMs=0;
        healAllMonsters();
        fightFinished();
    }
}

//---- fight ------------------------------------------------------------------
uint16_t BotPlayer::bestSkill(const PlayerMonster &monster)
{
    uint16_t best=0;//the default attack, the server accepts it only without endurance
    int32_t bestDamage=-1;
    size_t index=0;
    while(index<monster.skills.size())
    {
        const PlayerMonster::PlayerSkill &playerSkill=monster.skills.at(index);
        if(playerSkill.endurance>0 && playerSkill.level>0 && CommonDatapack::commonDatapack.has_monsterSkill(playerSkill.skill))
        {
            const Skill &skill=CommonDatapack::commonDatapack.get_monsterSkill(playerSkill.skill);
            int32_t damage=0;
            if(playerSkill.level<=skill.level.size())
            {
                const std::vector<Skill::Life> &lifeList=skill.level.at(playerSkill.level-1).life;
                size_t lifeIndex=0;
                while(lifeIndex<lifeList.size())
                {
                    const Skill::LifeEffect &effect=lifeList.at(lifeIndex).effect;
                    if(effect.quantity<0 && (effect.on==ApplyOn_AloneEnemy || effect.on==ApplyOn_AllEnemy))
                        damage-=effect.quantity;
                    lifeIndex++;
                }
            }
            if(damage>bestDamage)
            {
                bestDamage=damage;
                best=playerSkill.skill;
            }
        }
        index++;
    }
    return best;
}

/// \return false when the whole team is KO
bool BotPlayer::replaceKOMonster()
{
    dropKOCurrentMonster();
    uint8_t index=0;
    while(index<player_informations.monsters.size())
    {
        if(!monsterIsKO(player_informations.monsters.at(index)))
        {
            Api_protocol::changeOfMonsterInFightByPosition(index);
            if(!changeOfMonsterInFight(index))
                fail("change of monster refused by the local fight engine");
            return true;
        }
        index++;
    }
    return false;
}

void BotPlayer::fight()
{
    if(currentMonsterIsKO())
    {
        if(!replaceKOMonster())
            rescueTimeoutMs=nowMs+BOTPLAYER_RESCUE_TIMEOUT_MS;
        return;
    }
    const PlayerMonster * const monster=getCurrentMonster();
    if(monster==NULL)
    {
        fail("in fight without current monster");
        return;
    }
    const uint16_t skill=bestSkill(*monster);
    Api_protocol::useSkill(skill);
    if(!CommonFightEngine::useSkill(skill))
    {
        fail("skill "+std::to_string(skill)+" refused by the local fight engine");
        return;
    }
    if(currentMonsterIsKO())
    {
        if(!haveAnotherMonsterOnThePlayerToFight())
            rescueTimeoutMs=nowMs+BOTPLAYER_RESCUE_TIMEOUT_MS;
    }
    else
    {
        if(otherMonsterIsKO())
        {
            dropKOOtherMonster();
            nextStepMs=nowMs+1000;
        }
    }
}

bool BotPlayer::isInBattle() const
{
    return false;//every battle request is refused
}

bool BotPlayer::haveBeatBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botFightId) const
{
    return Api_protocol::haveBeatBot(mapId,botFightId);
}

void BotPlayer::random_seeds(const std::string &data)
{
    randomSeeds.erase(0,randomSeedsCursor);
    randomSeedsCursor=0;
    randomSeeds+=data;
}

uint8_t BotPlayer::getOneSeed(const uint8_t &max)
{
    if(randomSeedsCursor>=randomSeeds.size())
    {
        fail("no more random seed");
        return 0;
    }
    const uint8_t number=static_cast<uint8_t>(randomSeeds.at(randomSeedsCursor));
    randomSeedsCursor++;
    return static_cast<uint8_t>(number%(static_cast<uint16_t>(max)+1));
}

uint32_t BotPlayer::randomSeedsSize() const
{
    return static_cast<uint32_t>(randomSeeds.size()-randomSeedsCursor);
}

uint32_t BotPlayer::catchAWild(const bool &toStorage,const PlayerMonster &newMonster)
{
    (void)toStorage;
    (void)newMonster;
    fail("catchAWild() called but a bot never uses a trap");
    return 0;
}

void BotPlayer::errorFightEngine(const std::string &error)
{
    fail("fight engine: "+error);
}

void BotPlayer::messageFightEngine(const std::string &message) const
{
    (void)message;
}

Player_private_and_public_informations &BotPlayer::get_public_and_private_informations()
{
    return player_informations;
}

const Player_private_and_public_informations &BotPlayer::get_public_and_private_informations_ro() const
{
    return player_informations;
}

//---- chat -------------------------------------------------------------------
void BotPlayer::new_chat_text(const Chat_type &chat_type,const std::string &text,const std::string &pseudo,const Player_type &player_type)
{
    CliApiClient::new_chat_text(chat_type,text,pseudo,player_type);
    if(!replyText.empty() || pseudo.empty() || neighbourhood.pseudos.find(pseudo)!=neighbourhood.pseudos.cend())
        return;
    bool forMe=false;
    switch(chat_type)
    {
        case Chat_type_pm:
            forMe=true;
        break;
        case Chat_type_local:
        case Chat_type_all:
            if(text.find(getPseudo())!=std::string::npos)
                forMe=true;
            else//around one bot answers, whatever their number
                forMe=neighbourhood.onMap>0 && randomNumber(neighbourhood.onMap)==0;
        break;
        default:
        break;
    }
    if(forMe)
    {
        replyText=BotChat::reply(text,pseudo,randomNumber(1000));
        replyPseudo.clear();
        if(chat_type==Chat_type_pm)
            replyPseudo=pseudo;
        replyMs=nowMs+1500+randomNumber(2500);
    }
}

void BotPlayer::talk()
{
    if(lastChatMs!=0 && nowMs<lastChatMs+BOTPLAYER_MIN_CHAT_MS)
        return;
    if(!replyText.empty())
    {
        if(nowMs>=replyMs)
        {
            if(replyPseudo.empty())
                sendChatText(Chat_type_local,replyText);
            else
                sendPM(replyText,replyPseudo);
            replyText.clear();
            lastChatMs=nowMs;
            chats++;
        }
    }
    else
    {
        if(nowMs>=nextIdleTalkMs)
        {
            sendChatText(Chat_type_local,BotChat::idleTalk(randomNumber(1000)));
            //the whole fleet says about one sentence by second, whatever its size
            nextIdleTalkMs=nowMs+30000+randomNumber(30000+2000*neighbourhood.onMap);
            lastChatMs=nowMs;
            chats++;
        }
    }
}

void BotPlayer::tradeRequested(const std::string &pseudo,const uint8_t &skinInt)
{
    CliApiClient::tradeRequested(pseudo,skinInt);
    tradeRefused();
}

void BotPlayer::battleRequested(const std::string &pseudo,const uint8_t &skinInt)
{
    CliApiClient::battleRequested(pseudo,skinInt);
    battleRefused();
}
