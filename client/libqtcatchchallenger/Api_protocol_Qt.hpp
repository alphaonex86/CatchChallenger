#ifndef API_PROTOCOL_QT_H
#define API_PROTOCOL_QT_H
#if ! defined (CATCHCHALLENGER_ONLYMAPRENDER)

#include <QObject>
#include "../libcatchchallenger/ClientStructures.hpp"
#include "../../general/base/GeneralStructures.hpp"
#include "../../general/base/fight/CommonFightEngine.hpp"
#include "../../general/base/lib.h"
#include "../libcatchchallenger/Api_protocol.hpp"
#include "ConnectedSocket.hpp"

namespace CatchChallenger {
class DLL_PUBLIC Api_protocol_Qt : public QObject, public Api_protocol, public CommonFightEngine
{
    Q_OBJECT
public:
    struct FightInProgressType
    {
        CATCHCHALLENGER_TYPE_MAPID mapId;//65535 no map defined
        CATCHCHALLENGER_TYPE_BOTID botId;//255 no bot defined
    };
    explicit Api_protocol_Qt(ConnectedSocket *socket);
    ~Api_protocol_Qt();
    virtual void stateChanged(QAbstractSocket::SocketState socketState);
    bool disconnectClient() override;
    Player_private_and_public_informations &get_public_and_private_informations() override;
    const Player_private_and_public_informations &get_public_and_private_informations_ro() const override;

    void QtsocketDestroyed();
    void socketDestroyed() override;
    void resetAll() override;
    void disconnectFromHost();
    void connectTheExternalSocketInternal();
    bool tryLogin(const std::string &login, const std::string &pass);
    std::string socketDisconnectedForReconnect() override;
    void parseIncommingData() override;
    void sslHandcheckIsFinished();
    void closeSocket() override;
    void errorFromFightEngine(const std::string &error);
    bool haveBeatBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botFightId) const override;
    #ifdef CATCHCHALLENGER_BOTS
    //hide the Api_protocol one: catch the /addbots command
    void sendChatText(const CatchChallenger::Chat_type &chatType,const std::string &text);
    #endif

    //facility to call from logged() signal if cache hash is not matched and just call Api_client_real/Api_client_virtual implementation
    virtual void sendDatapackContentBase(const std::string &hashBase=std::string()) = 0;
    virtual void sendDatapackContentMainSub(const std::string &hashMain=std::string(),const std::string &hashSub=std::string()) = 0;
    
    ssize_t readFromSocket(char * data, const size_t &size) override;
    ssize_t writeToSocket(const char * const data, const size_t &size) override;
#ifndef CATCHCHALLENGER_NO_TCPSOCKET
protected:
    void saveCert(const std::string &file);
#endif
public:
    void send_player_direction(const CatchChallenger::Direction &the_direction) override;
    void newError(const std::string &error,const std::string &detailedError) override;
    void message(const std::string &message) override;
    void lastReplyTime(const uint32_t &time) override;

    void useSeed(const CATCHCHALLENGER_TYPE_PLANT &plant_id);
    void collectMaturePlant();
    void destroyObject(const CATCHCHALLENGER_TYPE_ITEM &object,const uint32_t &quantity=1);

    //protocol/connection info
    virtual void readForFirstHeader() override;
    void disconnected(const std::string &reason) override;
    void notLogged(const std::string &reason) override;
    void logged(const std::vector<std::vector<CharacterEntry> > &characterEntryList) override;
    virtual void tryDisconnect() override;
    void protocol_is_good() override;
    void connectedOnLoginServer() override;
    void connectingOnGameServer() override;
    void connectedOnGameServer() override;
    void haveDatapackMainSubCode() override;
    void gatewayCacheUpdate(const uint8_t gateway,const uint8_t progression) override;

    //general info
    void number_of_player(const PLAYER_INDEX_FOR_CONNECTED &number,const PLAYER_INDEX_FOR_CONNECTED &max_players) override;
    void random_seeds(const std::string &data) override;

    //character
    void newCharacterId(const uint8_t &returnCode,const uint32_t &characterId) override;
    void haveCharacter(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const Direction &last_direction) override;
    //events
    void setEvents(const std::vector<std::pair<uint8_t,uint8_t> > &events) override;
    void newEvent(const uint8_t &event,const uint8_t &event_value) override;

    //map move
    void insert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CatchChallenger::Player_public_informations &player,const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const CatchChallenger::Direction &direction) override;
    void move_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const std::vector<std::pair<uint8_t,CatchChallenger::Direction> > &movement) override;
    void remove_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex) override;
    void reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction) override;
    void full_reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE y,const CatchChallenger::Direction &direction) override;
    void dropAllPlayerOnTheMap() override;
    void teleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const CatchChallenger::Direction &direction) override;

    //crafting
    void recipeUsed(const RecipeUsage &recipeUsage) override;
    //inventory
    void objectUsed(const ObjectUsage &objectUsage) override;
    void monsterCatch(const bool &success) override;

    //chat
    void new_chat_text(const CatchChallenger::Chat_type &chat_type,const std::string &text,
                       const std::string &pseudo,const CatchChallenger::Player_type &player_type) override;
    void new_system_text(const CatchChallenger::Chat_type &chat_type,const std::string &text) override;

    //player info
    void have_current_player_info(const CatchChallenger::Player_private_and_public_informations &informations) override;
    void have_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items) override;
    void add_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items) override;
    void remove_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items) override;

    //datapack
    void haveTheDatapack() override;
    void haveTheDatapackMainSub() override;
    //base
    void newFileBase(const std::string &fileName,const std::string &data) override;
    void newHttpFileBase(const std::string &url,const std::string &fileName) override;
    void removeFileBase(const std::string &fileName) override;
    void datapackSizeBase(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize) override;
    //main
    void newFileMain(const std::string &fileName,const std::string &data) override;
    void newHttpFileMain(const std::string &url,const std::string &fileName) override;
    void removeFileMain(const std::string &fileName) override;
    void datapackSizeMain(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize) override;
    //sub
    void newFileSub(const std::string &fileName,const std::string &data) override;
    void newHttpFileSub(const std::string &url,const std::string &fileName) override;
    void removeFileSub(const std::string &fileName) override;
    void datapackSizeSub(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize) override;

    //shop
    void haveShopList(const std::vector<ItemToSellOrBuy> &items) override;
    void haveBuyObject(const BuyStat &stat,const uint32_t &newPrice) override;
    void haveSellObject(const SoldStat &stat,const uint32_t &newPrice) override;

    //factory
    void haveFactoryList(const uint32_t &remainingProductionTime,const std::vector<ItemToSellOrBuy> &resources,
                         const std::vector<ItemToSellOrBuy> &products) override;
    void haveBuyFactoryObject(const BuyStat &stat,const uint32_t &newPrice) override;
    void haveSellFactoryObject(const SoldStat &stat,const uint32_t &newPrice) override;

    //trade
    void tradeRequested(const std::string &pseudo,const uint8_t &skinInt) override;
    void tradeAcceptedByOther(const std::string &pseudo,const uint8_t &skinInt) override;
    void tradeCanceledByOther() override;
    void tradeFinishedByOther() override;
    void tradeValidatedByTheServer() override;
    void tradeAddTradeCash(const uint64_t &cash) override;
    void tradeAddTradeObject(const CATCHCHALLENGER_TYPE_ITEM &item,const uint32_t &quantity) override;
    void tradeAddTradeMonster(const CatchChallenger::PlayerMonster &monster) override;

    //battle
    void battleRequested(const std::string &pseudo,const uint8_t &skinInt) override;
    void battleAcceptedByOther(const std::string &pseudo,const uint8_t &skinId,
                               const std::vector<uint8_t> &stat,const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster) override;
    void battleCanceledByOther() override;
    void sendBattleReturn(const std::vector<Skill::AttackReturn> &attackReturn) override;

    //clan
    void clanActionSuccess(const uint32_t &clanId) override;
    void clanActionFailed() override;
    void clanDissolved() override;
    void clanInformations(const std::string &name) override;
    void clanInvite(const uint32_t &clanId,const std::string &name) override;
    void cityCapture(const uint32_t &remainingTime,const uint8_t &type) override;

    //city
    void captureCityYourAreNotLeader() override;
    void captureCityYourLeaderHaveStartInOtherCity(const std::string &zone) override;
    void captureCityPreviousNotFinished() override;
    void captureCityStartBattle(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count) override;
    void captureCityStartBotFight(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count,const uint32_t &fightId) override;
    void captureCityDelayedStart(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count) override;
    void captureCityWin() override;

    void error(const std::string &error);
signals:
    void QtnewError(const std::string &error,const std::string &detailedError);
    void Qtmessage(const std::string &message);
    void QtlastReplyTime(const uint32_t &time);

    //protocol/connection info
    void Qtdisconnected(const std::string &reason);
    void QtnotLogged(const std::string &reason);
    void Qtlogged(const std::vector<std::vector<CatchChallenger::CharacterEntry> > &characterEntryList);
    void Qtprotocol_is_good();
    void QtconnectedOnLoginServer();
    void QtconnectingOnGameServer();
    void QtconnectedOnGameServer();
    void QthaveDatapackMainSubCode();
    void QtgatewayCacheUpdate(const uint8_t gateway,const uint8_t progression);

    //general info
    void Qtnumber_of_player(const PLAYER_INDEX_FOR_CONNECTED &number,const PLAYER_INDEX_FOR_CONNECTED &max_players);
    void Qtrandom_seeds(const std::string &data);

    //character
    void QtnewCharacterId(const uint8_t &returnCode,const uint32_t &characterId);
    void QthaveCharacter(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const Direction &last_direction);
    //events
    void QtsetEvents(const std::vector<std::pair<uint8_t,uint8_t> > &events);
    void QtnewEvent(const uint8_t &event,const uint8_t &event_value);

    //map move
    void Qtinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CatchChallenger::Player_public_informations &player,const SIMPLIFIED_PLAYER_ID_FOR_MAP &mapId,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction);
    void Qtmove_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const std::vector<std::pair<uint8_t,CatchChallenger::Direction> > &movement);
    void Qtremove_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex);
    void Qtreinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction);
    void Qtfull_reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const SIMPLIFIED_PLAYER_ID_FOR_MAP &mapId,const uint8_t &x,const uint8_t y,const CatchChallenger::Direction &direction);
    void QtdropAllPlayerOnTheMap();
    void QtteleportTo(const SIMPLIFIED_PLAYER_ID_FOR_MAP &mapId,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction);

    //crafting
    void QtrecipeUsed(const RecipeUsage &recipeUsage);
    //inventory
    void QtobjectUsed(const ObjectUsage &objectUsage);
    void QtmonsterCatch(const bool &success);

    //chat
    void Qtnew_chat_text(const CatchChallenger::Chat_type &chat_type,const std::string &text,const std::string &pseudo,const CatchChallenger::Player_type &player_type);
    void Qtnew_system_text(const CatchChallenger::Chat_type &chat_type,const std::string &text);

    //player info
    void Qthave_current_player_info(const CatchChallenger::Player_private_and_public_informations &informations);
    void Qthave_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items);
    void Qtadd_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items);
    void Qtremove_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items);

    //datapack
    void QthaveTheDatapack();
    void QthaveTheDatapackMainSub();
    //base
    void QtnewFileBase(const std::string &fileName,const std::string &data);
    void QtnewHttpFileBase(const std::string &url,const std::string &fileName);
    void QtremoveFileBase(const std::string &fileName);
    void QtdatapackSizeBase(const uint32_t &datapckFileNumber,const uint32_t &datapckFileSize);
    //main
    void QtnewFileMain(const std::string &fileName,const std::string &data);
    void QtnewHttpFileMain(const std::string &url,const std::string &fileName);
    void QtremoveFileMain(const std::string &fileName);
    void QtdatapackSizeMain(const uint32_t &datapckFileNumber,const uint32_t &datapckFileSize);
    //sub
    void QtnewFileSub(const std::string &fileName,const std::string &data);
    void QtnewHttpFileSub(const std::string &url,const std::string &fileName);
    void QtremoveFileSub(const std::string &fileName);
    void QtdatapackSizeSub(const uint32_t &datapckFileNumber,const uint32_t &datapckFileSize);

    //shop
    void QthaveShopList(const std::vector<CatchChallenger::ItemToSellOrBuy> &items);
    void QthaveBuyObject(const BuyStat &stat,const uint32_t &newPrice);
    void QthaveSellObject(const SoldStat &stat,const uint32_t &newPrice);

    //factory
    void QthaveFactoryList(const uint32_t &remainingProductionTime,const std::vector<CatchChallenger::ItemToSellOrBuy> &resources,const std::vector<CatchChallenger::ItemToSellOrBuy> &products);
    void QthaveBuyFactoryObject(const BuyStat &stat,const uint32_t &newPrice);
    void QthaveSellFactoryObject(const SoldStat &stat,const uint32_t &newPrice);

    //trade
    void QttradeRequested(const std::string &pseudo,const uint8_t &skinInt);
    void QttradeAcceptedByOther(const std::string &pseudo,const uint8_t &skinInt);
    void QttradeCanceledByOther();
    void QttradeFinishedByOther();
    void QttradeValidatedByTheServer();
    void QttradeAddTradeCash(const uint64_t &cash);
    void QttradeAddTradeObject(const CATCHCHALLENGER_TYPE_ITEM &item,const uint32_t &quantity);
    void QttradeAddTradeMonster(const CatchChallenger::PlayerMonster &monster);

    //battle
    void QtbattleRequested(const std::string &pseudo,const uint8_t &skinInt);
    void QtbattleAcceptedByOther(const std::string &pseudo,const uint8_t &skinId,const std::vector<uint8_t> &stat,const uint8_t &monsterPlace,const CatchChallenger::PublicPlayerMonster &publicPlayerMonster);
    void QtbattleCanceledByOther();
    void QtsendBattleReturn(const std::vector<Skill::AttackReturn> &attackReturn);

    //clan
    void QtclanActionSuccess(const uint32_t &clanId);
    void QtclanActionFailed();
    void QtclanDissolved();
    void QtclanInformations(const std::string &name);
    void QtclanInvite(const uint32_t &clanId,const std::string &name);
    void QtcityCapture(const uint32_t &remainingTime,const uint8_t &type);

    //city
    void QtcaptureCityYourAreNotLeader();
    void QtcaptureCityYourLeaderHaveStartInOtherCity(const std::string &zone);
    void QtcaptureCityPreviousNotFinished();
    void QtcaptureCityStartBattle(const SIMPLIFIED_PLAYER_ID_FOR_MAP &player_count,const uint16_t &clan_count);
    void QtcaptureCityStartBotFight(const SIMPLIFIED_PLAYER_ID_FOR_MAP &player_count,const uint16_t &clan_count,const uint32_t &fightId);
    void QtcaptureCityDelayedStart(const SIMPLIFIED_PLAYER_ID_FOR_MAP &player_count,const uint16_t &clan_count);
    void QtcaptureCityWin();

public:
    std::string getLanguage() const override;
protected:
    ConnectedSocket *socket;

//fight engine
public:
    struct MonsterSkillEffect
    {
        uint32_t skill;
    };
    virtual bool isInFight() const override;
    bool useObjectOnMonsterByPosition(const CATCHCHALLENGER_TYPE_ITEM &object, const uint8_t &monsterPosition) override;
    void errorFightEngine(const std::string &error) override;
    void messageFightEngine(const std::string &message) const override;
    std::vector<uint8_t> addPlayerMonster(const std::vector<PlayerMonster> &playerMonster) override;
    std::vector<uint8_t> addPlayerMonster(const PlayerMonster &playerMonster) override;
    //current fight
    std::vector<PublicPlayerMonster> battleCurrentMonster;
    std::vector<uint8_t> battleStat,botMonstersStat;
    std::vector<uint8_t> battleMonsterPlace;//is number with range of 1-max (2 if have 2 monster)
    std::vector<CATCHCHALLENGER_TYPE_SKILL> otherMonsterAttack;
    std::vector<PlayerMonster> playerMonster_catchInProgress;
    virtual void fightFinished() override;
    void setBattleMonster(const std::vector<uint8_t> &stat,const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster);
    void setBotMonster(const std::vector<PlayerMonster> &publicPlayerMonster, const FightInProgressType &fightInProgress);
    bool addBattleMonster(const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster);
    bool haveWin();
    void addAndApplyAttackReturnList(const std::vector<Skill::AttackReturn> &fightEffectList);
    std::vector<Skill::AttackReturn> getAttackReturnList() const;
    Skill::AttackReturn getFirstAttackReturn() const;
    void removeTheFirstLifeEffectAttackReturn();
    void removeTheFirstBuffEffectAttackReturn();
    void removeTheFirstAddBuffEffectAttackReturn();
    void removeTheFirstRemoveBuffEffectAttackReturn();
    void removeTheFirstAttackReturn();
    bool firstAttackReturnHaveMoreEffect();
    bool firstLifeEffectQuantityChange(int32_t quantity);
    virtual PublicPlayerMonster *getOtherMonster() override;
    uint8_t getOtherSelectedMonsterNumber() const;
    Skill::AttackReturn generateOtherAttack() override;
    bool isInBattle() const override;
    bool haveBattleOtherMonster() const;
    virtual bool useSkill(const CATCHCHALLENGER_TYPE_SKILL &skill) override;
    bool finishTheTurn(const bool &isBot);
    bool dropKOOtherMonster() override;
    bool tryCatchClient(const uint16_t &item);
    bool catchInProgress() const;
    virtual uint32_t catchAWild(const bool &toStorage, const PlayerMonster &newMonster) override;
    void catchIsDone();
    bool doTheOtherMonsterTurn() override;
    struct PendingEvolution
    {
        uint8_t monsterPosition;
        CATCHCHALLENGER_TYPE_MONSTER from;
        CATCHCHALLENGER_TYPE_MONSTER to;
        bool traded;
    };
    //pop the next queued evolution still valid (level up or trade); false when none
    bool nextEvolution(PendingEvolution &evolution);
    //the monsters received by a trade, evolve if they have a trade evolution
    void addTradeEvolutions(const std::vector<uint8_t> &monsterPositions);
    //tell the server and apply it locally; a cancelled evolution is just not confirmed, it comes back at the next level up
    void confirmEvolution(const PendingEvolution &evolution);
    void addToEncyclopedia(const uint16_t &monster);
    //bool giveXPSP(int xp,int sp) override;
    uint32_t lastGivenXP();
    void newRandomNumber(const std::string &data);
    bool dropKOCurrentMonster();
private:
    uint32_t randomSeedsSize() const override;
private:
    bool socketDisconnectedForReconnectFirstTry;
    uint32_t mLastGivenXP;
    std::vector<PendingEvolution> pendingEvolutions;
    std::vector<Skill::AttackReturn> fightEffectList;
    Player_private_and_public_informations player_informations_local;
    std::string randomSeeds;
    FightInProgressType fightInProgress;
    Skill::AttackReturn doTheCurrentMonsterAttack(const uint16_t &skill, const uint8_t &skillLevel) override;
    bool applyCurrentLifeEffectReturn(const Skill::LifeEffectReturn &effectReturn);
    bool internalTryEscape() override;
    void levelUp(const uint8_t &level,const uint8_t &monsterIndex) override;
    void confirmEvolutionTo(PlayerMonster * playerMonster,const uint16_t &monster) override;
    void queueEvolution(const uint8_t &monsterPosition,const bool &traded);
    bool applyObjectOnMonsterByPosition(const uint16_t &object, const uint8_t &monsterPosition);
    void addXPSP();
    uint8_t getOneSeed(const uint8_t &max) override;
};
}

#endif
#endif // API_PROTOCOL_QT_H
