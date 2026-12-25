#ifndef CATCHCHALLENGER_CLI_BOTPLAYER_H
#define CATCHCHALLENGER_CLI_BOTPLAYER_H

#include <string>
#include <unordered_set>
#include <vector>

#include "CliApiClient.hpp"
#include "../../../general/base/fight/CommonFightEngine.hpp"

namespace CatchChallenger {

/// \brief what a bot knows of the other ones, shared by the whole fleet
struct BotNeighbourhood
{
    std::unordered_set<std::string> pseudos;//a bot never answers to a bot
    uint32_t onMap;
};

/** \brief A bot playing alone: walk, change of map, wild fight, chat.
 *
 * Fully driven by play(): no thread, no timer, no sleep. The packet rate stays
 * at half of the default anti DDOS limits of the server. */
class BotPlayer : public CliApiClient, public CommonFightEngine
{
public:
    BotPlayer(BotTransport * const transport,BotDatapack * const datapack,
              const BotNeighbourhood &neighbourhood,const std::string &pseudo,const uint32_t &seed);

    /// \brief to call regularly, does something only when it is time for
    void play(const uint64_t &nowMs);
    uint64_t getSteps() const;
    uint32_t getFights() const;
    uint32_t getChats() const;
    uint32_t getEventChanges() const;

    /// \brief leaving the server now would lose nothing
    bool canLeave() const;

    bool isInBattle() const override;
    bool haveBeatBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botFightId) const override;

    void random_seeds(const std::string &data) override;
    void newEvent(const uint8_t &event,const uint8_t &event_value) override;
    void haveCharacter(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,
                       const COORD_TYPE &y,const Direction &last_direction) override;
    void teleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const Direction &direction) override;
    void new_chat_text(const Chat_type &chat_type,const std::string &text,const std::string &pseudo,const Player_type &player_type) override;
    void tradeRequested(const std::string &pseudo,const uint8_t &skinInt) override;
    void battleRequested(const std::string &pseudo,const uint8_t &skinInt) override;
protected:
    void customizeCharacter(const Profile &profile,std::string &pseudo,uint8_t &skinId,uint8_t &monsterGroup) override;
    bool chooseOtherPseudo() override;
    void send_player_move_internal(const uint8_t &moved_unit,const Direction &the_new_direction) override;

    //CommonFightEngine
    Player_private_and_public_informations &get_public_and_private_informations() override;
    const Player_private_and_public_informations &get_public_and_private_informations_ro() const override;
    uint8_t getOneSeed(const uint8_t &max) override;
    uint32_t randomSeedsSize() const override;
    uint32_t catchAWild(const bool &toStorage,const PlayerMonster &newMonster) override;
    void errorFightEngine(const std::string &error) override;
    void messageFightEngine(const std::string &message) const override;
private:
    uint32_t randomNumber(const uint32_t &max);//0 to max-1
    void walk();
    bool tryStep(const Direction &direction);
    bool canStandOn(const CommonMap &map,const COORD_TYPE &x,const COORD_TYPE &y) const;
    void fight();
    static uint16_t bestSkill(const PlayerMonster &monster);
    bool replaceKOMonster();
    void talk();
    static Direction randomDirectionFrom(const uint32_t &value);

    const BotNeighbourhood &neighbourhood;
    std::string characterPseudo;
    uint32_t randomState;
    uint64_t nowMs;
    uint64_t nextStepMs;
    uint64_t lastMovePacketMs;
    uint64_t nextFightMs;
    uint64_t nextIdleTalkMs;
    uint64_t lastChatMs;
    uint64_t replyMs;
    std::string replyText;
    std::string replyPseudo;//empty to reply to all the map
    Direction walkDirection;
    uint8_t remainingSteps;
    uint64_t rescueTimeoutMs;//0 when not waiting the teleport of a lost fight
    std::string randomSeeds;
    size_t randomSeedsCursor;
    uint64_t steps;
    uint32_t fights;
    uint32_t chats;
    uint32_t eventChanges;
};

}

#endif // CATCHCHALLENGER_CLI_BOTPLAYER_H
