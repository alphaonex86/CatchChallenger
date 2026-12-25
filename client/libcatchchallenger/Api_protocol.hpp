#ifndef CATCHCHALLENGER_PROTOCOL_H
#define CATCHCHALLENGER_PROTOCOL_H
#if ! defined (CATCHCHALLENGER_ONLYMAPRENDER)

#include <vector>
#include <map>

#include "ClientStructures.hpp"
#include "../../general/base/GeneralStructures.hpp"
#if ! defined (CATCHCHALLENGER_ONLYMAPRENDER)
#include "../../general/base/ProtocolParsing.hpp"
#endif
#include "../../general/base/MoveOnTheMap.hpp"
#include "../../general/base/lib.h"
#include "Map_client.hpp"

namespace tinyxml2 { class XMLElement; }

namespace CatchChallenger {
class DLL_PUBLIC Api_protocol : public ProtocolParsingInputOutput, public MoveOnTheMap
{
public:
    explicit Api_protocol();
    ~Api_protocol();
    void unloadSelection();
    const ServerFromPoolForDisplay &getCurrentServer(const unsigned int &index);
    struct ChatEntry
    {
        std::string player_pseudo;
        Player_type player_type;
        Chat_type chat_type;
        std::string text;
    };
    const std::vector<ChatEntry> &getChatContent();
    void add_system_text(Chat_type chat_type,std::string text);
    void add_chat_text(Chat_type chat_type, std::string text, std::string pseudo, CatchChallenger::Player_type player_type);
    //reputation
    bool haveReputationRequirements(const std::vector<CatchChallenger::ReputationRequirements> &reputationList) const;
    //the server changes the reputation without telling the client: apply the same change locally
    struct ReputationLevelChange
    {
        uint8_t reputationId;
        bool better;
    };
    //true if the level changed, then change says how
    bool appendReputationPoint(const uint8_t &reputationId,const int32_t &point,ReputationLevelChange &change);
    std::vector<ReputationLevelChange> appendReputationRewards(const std::vector<CatchChallenger::ReputationRewards> &reputationList);
    //quest, same rules as the server; at step N (1 based) the player talks to steps[N-1]'s bot
    bool haveNextStepQuestRequirements(const CatchChallenger::Quest &quest) const;
    bool haveStartQuestRequirement(const CatchChallenger::Quest &quest) const;
    enum QuestForBot : uint8_t
    {
        QuestForBot_None,
        QuestForBot_CanStart,
        QuestForBot_InProgress
    };
    QuestForBot questForBot(const CatchChallenger::Quest &quest,const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botId) const;
    //quests this bot can start or continue, by quest id; second: in progress
    std::vector<std::pair<CATCHCHALLENGER_TYPE_QUEST,bool> > questsForBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botId) const;
    bool botHaveQuest(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botId) const;
    enum QuestStepResult : uint8_t
    {
        QuestStep_UnknownQuest,
        QuestStep_CantStart,
        QuestStep_OtherBot,
        QuestStep_CantContinue,
        QuestStep_Started,
        QuestStep_NextStep,
        QuestStep_Finished
    };
    //talking to the bot about this quest: sends start/next step/finish to the server and applies it
    //locally (step items removed via remove_to_inventory(), reputation rewards, clan creation allowed)
    QuestStepResult validateQuestStep(const CATCHCHALLENGER_TYPE_QUEST &questId,const CATCHCHALLENGER_TYPE_MAPID &mapId,
                                      const CATCHCHALLENGER_TYPE_BOTID &botId,std::vector<ReputationLevelChange> &reputationChanges);
    QuestStepResult validateQuestStep(const CatchChallenger::Quest &quest,const CATCHCHALLENGER_TYPE_MAPID &mapId,
                                      const CATCHCHALLENGER_TYPE_BOTID &botId,std::vector<ReputationLevelChange> &reputationChanges);
    //item
    uint32_t itemQuantity(const CATCHCHALLENGER_TYPE_ITEM &itemId) const;
    //fight
    void addBeatenBotFight(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botFightId);
    virtual bool haveBeatBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botFightId) const;

    //protocol command
    void hashDigest(const char * const data,const int size,char *buffer);
    bool tryLogin(const std::string &login,const std::string &pass);
    bool tryCreateAccount();
    bool sendProtocol();
    bool protocolWrong() const;
    virtual std::string socketDisconnectedForReconnect();
    const std::vector<ServerFromPoolForDisplay> &getServerOrdenedList();
    int dataToPlayerMonster(const char * const data, const unsigned int &size, PlayerMonster &monster);
    //virtual void disconnectFromHost();

    //get the stored data
    Player_private_and_public_informations &get_player_informations();
    const Player_private_and_public_informations &get_player_informations_ro() const;
    std::string getPseudo() const;

    virtual void tryDisconnect() = 0;
    virtual std::string datapackPathBase() const;
    virtual std::string datapackPathMain() const;
    virtual std::string datapackPathSub() const;
    virtual std::string mainDatapackCode() const;
    virtual std::string subDatapackCode() const;
    void setDatapackPath(const std::string &datapackPath);
    std::string toUTF8WithHeader(const std::string &text);
    void have_main_and_sub_datapack_loaded();//can now load player_informations
    bool character_select_is_send();

    enum StageConnexion
    {
        Stage1=0x01,//Connect on login server
        Stage2=0x02,//reconnexion in progress
        Stage3=0x03,//connecting on game server
        Stage4=0x04,//connected on game server
    };
    StageConnexion stage() const;
    enum DatapackStatus
    {
        Base=0x01,
        Main=0x02,
        Sub=0x03,
        Finished=0x04
    };
    DatapackStatus datapackStatus;

    //to reset all
    void resetAll();

    bool getIsLogged() const;
    bool getCaracterSelected() const;
    std::map<uint8_t,uint64_t> getQuerySendTimeList() const;
    //ms since the oldest query still waiting for its reply was sent, 0 if none
    uint32_t worstRunningQueryTime(const uint64_t &nowMs) const;
    //monotonic ms clock of querySendTime and lastReplyTime()
    static uint64_t queryClockMs();
    std::vector<uint8_t> &getEvents();
    const std::vector<uint8_t> &getStepEvents() const;

    //to manipulate the monsters
    Player_private_and_public_informations player_informations;
    //Client copy of the respawn point, synced from the server in the char-load
    //packet and tracked locally to MIRROR the server (deterministic, no per-event
    //exchange): stepping on a rescue tile sets the UNVALIDATED candidate; a
    //nurse/bot heal VALIDATES it (rescue=unvalidated_rescue). On a lost fight the
    //player respawns at `rescue`. mapIndex is the client's internal mapList index
    //(65535 = unset). Server counterpart: Client::rescue/unvalidated_rescue.
    struct RescuePoint { CATCHCHALLENGER_TYPE_MAPID mapIndex; COORD_TYPE x; COORD_TYPE y; Orientation orientation; };
    RescuePoint rescue;
    RescuePoint unvalidated_rescue;
    std::vector<uint8_t> events;
    std::vector<uint8_t> stepEvents;//when the last step was announced to the server, for its wild fight

    //when true, outgoing packets are silently dropped (used by
    //--dropsenddataafteronmap to explore datapack maps locally).
    static bool dropOutputAfterOnMap;

    enum ProxyMode
    {
        Reconnect=0x01,
        Proxy=0x02
    };
    ProxyMode proxyMode;

    bool setMapNumber(const CATCHCHALLENGER_TYPE_MAPID number_of_map);
    virtual bool disconnectClient() override;
    std::pair<PLAYER_INDEX_FOR_CONNECTED,PLAYER_INDEX_FOR_CONNECTED> getLast_number_of_player();
protected:
    std::vector<ChatEntry> chat_list;

    //status for the query
    bool haveFirstHeader;
    bool is_logged;
    bool character_selected;
    bool character_select_send;
    bool have_send_protocol;
    bool have_receive_protocol;
    bool tolerantMode;
    bool haveTheServerList;
    bool haveTheLogicalGroupList;
    PLAYER_INDEX_FOR_CONNECTED last_players_number;
    PLAYER_INDEX_FOR_CONNECTED last_max_players;
    SIMPLIFIED_PLAYER_ID_FOR_MAP playerExcludeIndex;

    LogicialGroup logicialGroup;

    StageConnexion stageConnexion;

    //to send trame
    std::vector<uint8_t> lastQueryNumber;

    #ifdef BENCHMARKMUTIPLECLIENT
    static char hurgeBufferForBenchmark[4096];
    static bool precomputeDone;
    static char hurgeBufferMove[4];
    #endif

    struct DelayedReply
    {
        uint8_t packetCode;
        uint8_t queryNumber;
        std::string data;
    };
    DelayedReply delayedLogin;
    std::vector<DelayedReply> delayedEvents;
    struct DelayedMessage
    {
        uint8_t packetCode;
        std::string data;
    };
    std::vector<DelayedMessage> delayedMessages;
protected:
    virtual void socketDestroyed();
    void parseIncommingData() override;
    virtual void readForFirstHeader() = 0;
    void sslHandcheckIsFinished();
    void connectTheExternalSocketInternal();
    #ifndef __EMSCRIPTEN__
    void saveCert(const std::string &file);
    #endif

    void errorParsingLayer(const std::string &error) override;
    void messageParsingLayer(const std::string &message) const override;

    bool parseCharacterBlockServer(const uint8_t &packetCode, const uint8_t &queryNumber, const char * const data, const int &size);
    bool parseCharacterBlockCharacter(const uint8_t &packetCode, const uint8_t &queryNumber, const char * const data, const int &size);

    /// \note This is note into server part to force to write manually the serial and improve the performance, this function is more easy but implies lot of memory copy via SIMD
    //send message without reply
    bool packOutcommingData(const uint8_t &packetCode,const char * const data,const unsigned int &size);
    //send query with reply
    bool packOutcommingQuery(const uint8_t &packetCode,const uint8_t &queryNumber,const char * const data,const unsigned int &size);
    //send reply
    bool postReplyData(const uint8_t &queryNumber, const char * const data,const int &size);
    //the internal serialiser
    void send_player_move_internal(const uint8_t &moved_unit,const CatchChallenger::Direction &direction) override;
    void Qtlogged(const std::vector<std::vector<CharacterEntry> > &characterEntryList);
protected:
    //have message without reply
    virtual bool parseMessage(const uint8_t &packetCode,const char * const data,const unsigned int &size) override;
    //have query with reply
    virtual bool parseQuery(const uint8_t &packetCode,const uint8_t &queryNumber,const char * const data,const unsigned int &size) override;
    //send reply
    virtual bool parseReplyData(const uint8_t &packetCode,const uint8_t &queryNumber,const char * const data,const unsigned int &size) override;

    //servers list
    LogicialGroup * addLogicalGroup(const std::string &path, const std::string &xml, const std::string &language);
    ServerFromPoolForDisplay *addLogicalServer(const ServerFromPoolForDisplayTemp &server, const std::string &language);

    //error
    void parseError(const std::string &userMessage, const std::string &errorString);

    //general data
    virtual void defineMaxPlayers(const uint16_t &maxPlayers) = 0;

    //stored local player info
    uint16_t max_players;
    uint16_t max_players_real;
    CATCHCHALLENGER_TYPE_MAPID number_of_map;

    //to send trame
    uint8_t queryNumber();
    static std::unordered_set<std::string> extensionAllowed;
    std::map<uint8_t,uint64_t> querySendTime;

    //inventory
    std::vector<uint16_t> lastObjectUsed;

    //datapack
    std::string mDatapackBase;
    std::string mDatapackMain;
    std::string mDatapackSub;

    //teleport list query id
    struct TeleportQueryInformation
    {
        uint8_t queryId;
        Direction direction;//for the internal set of last_direction
    };

    std::vector<TeleportQueryInformation> teleportList;

    //trade
    std::vector<uint8_t> tradeRequestId;
    bool isInTrade;
    //battle
    std::vector<uint8_t> battleRequestId;
    bool isInBattle;
    std::string token;
    std::string passHash;
    std::string loginHash;

    //delayed call info
    std::string login;
    std::string pass;

    //server list
    int32_t selectedServerIndex;
    std::vector<ServerFromPoolForDisplay> serverOrdenedList;
    std::vector<LogicialGroup *> logicialGroupIndexList;
    std::vector<std::vector<CharacterEntry> > characterListForSelection;
    std::string tokenForGameServer;
public:
    virtual void newError(const std::string &error,const std::string &detailedError) = 0;
    virtual void message(const std::string &message) = 0;
    virtual void lastReplyTime(const uint32_t &time) = 0;

    //protocol/connection info
    virtual void disconnected(const std::string &reason) = 0;
    virtual void notLogged(const std::string &reason) = 0;
    virtual void logged(const std::vector<std::vector<CharacterEntry> > &characterEntryList) = 0;//const std::vector<ServerFromPoolForDisplay> &serverOrdenedList,
    virtual void protocol_is_good() = 0;
    virtual void connectedOnLoginServer() = 0;
    virtual void connectingOnGameServer() = 0;
    virtual void connectedOnGameServer() = 0;
    virtual void haveDatapackMainSubCode() = 0;
    virtual void gatewayCacheUpdate(const uint8_t gateway,const uint8_t progression) = 0;

    //general info
    virtual void number_of_player(const PLAYER_INDEX_FOR_CONNECTED &number,const PLAYER_INDEX_FOR_CONNECTED &max_players) = 0;
    virtual void random_seeds(const std::string &data) = 0;

    //character
    virtual void newCharacterId(const uint8_t &returnCode,const uint32_t &characterId) = 0;
    virtual void haveCharacter(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const Direction &last_direction) = 0;
    //events
    virtual void setEvents(const std::vector<std::pair<uint8_t,uint8_t> > &events) = 0;
    virtual void newEvent(const uint8_t &event,const uint8_t &event_value) = 0;

    //map move
    virtual void insert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CatchChallenger::Player_public_informations &player,const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const CatchChallenger::Direction &direction) = 0;
    virtual void move_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const std::vector<std::pair<uint8_t,CatchChallenger::Direction> > &movement) = 0;
    virtual void remove_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex) = 0;
    virtual void reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction) = 0;
    virtual void full_reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE y,const CatchChallenger::Direction &direction) = 0;
    virtual void dropAllPlayerOnTheMap() = 0;
    virtual void teleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const CatchChallenger::Direction &direction) = 0;

    //crafting
    virtual void recipeUsed(const RecipeUsage &recipeUsage) = 0;
    //inventory
    virtual void objectUsed(const ObjectUsage &objectUsage) = 0;
    virtual void monsterCatch(const bool &success) = 0;

    //chat
    virtual void new_chat_text(const CatchChallenger::Chat_type &chat_type,const std::string &text,const std::string &pseudo,const CatchChallenger::Player_type &player_type) = 0;
    virtual void new_system_text(const CatchChallenger::Chat_type &chat_type,const std::string &text) = 0;

    //player info
    virtual void have_current_player_info(const CatchChallenger::Player_private_and_public_informations &informations) = 0;
    virtual void have_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items) = 0;
    virtual void add_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items) = 0;
    virtual void remove_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items) = 0;

    //datapack
    virtual void haveTheDatapack() = 0;
    virtual void haveTheDatapackMainSub() = 0;
    //base
    virtual void newFileBase(const std::string &fileName,const std::string &data) = 0;
    virtual void newHttpFileBase(const std::string &url,const std::string &fileName) = 0;
    virtual void removeFileBase(const std::string &fileName) = 0;
    virtual void datapackSizeBase(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize) = 0;
    //main
    virtual void newFileMain(const std::string &fileName,const std::string &data) = 0;
    virtual void newHttpFileMain(const std::string &url,const std::string &fileName) = 0;
    virtual void removeFileMain(const std::string &fileName) = 0;
    virtual void datapackSizeMain(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize) = 0;
    //sub
    virtual void newFileSub(const std::string &fileName,const std::string &data) = 0;
    virtual void newHttpFileSub(const std::string &url,const std::string &fileName) = 0;
    virtual void removeFileSub(const std::string &fileName) = 0;
    virtual void datapackSizeSub(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize) = 0;

    //shop
    virtual void haveShopList(const std::vector<ItemToSellOrBuy> &items) = 0;
    virtual void haveBuyObject(const BuyStat &stat,const uint32_t &newPrice) = 0;
    virtual void haveSellObject(const SoldStat &stat,const uint32_t &newPrice) = 0;

    //factory
    virtual void haveFactoryList(const uint32_t &remainingProductionTime,const std::vector<ItemToSellOrBuy> &resources,const std::vector<ItemToSellOrBuy> &products) = 0;
    virtual void haveBuyFactoryObject(const BuyStat &stat,const uint32_t &newPrice) = 0;
    virtual void haveSellFactoryObject(const SoldStat &stat,const uint32_t &newPrice) = 0;

    //trade
    virtual void tradeRequested(const std::string &pseudo,const uint8_t &skinInt) = 0;
    virtual void tradeAcceptedByOther(const std::string &pseudo,const uint8_t &skinInt) = 0;
    virtual void tradeCanceledByOther() = 0;
    virtual void tradeFinishedByOther() = 0;
    virtual void tradeValidatedByTheServer() = 0;
    virtual void tradeAddTradeCash(const uint64_t &cash) = 0;
    virtual void tradeAddTradeObject(const CATCHCHALLENGER_TYPE_ITEM &item,const uint32_t &quantity) = 0;
    virtual void tradeAddTradeMonster(const CatchChallenger::PlayerMonster &monster) = 0;

    //battle
    virtual void battleRequested(const std::string &pseudo,const uint8_t &skinInt) = 0;
    virtual void battleAcceptedByOther(const std::string &pseudo,const uint8_t &skinId,const std::vector<uint8_t> &stat,const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster) = 0;
    virtual void battleCanceledByOther() = 0;
    virtual void sendBattleReturn(const std::vector<Skill::AttackReturn> &attackReturn) = 0;

    //clan
    virtual void clanActionSuccess(const uint32_t &clanId) = 0;
    virtual void clanActionFailed() = 0;
    virtual void clanDissolved() = 0;
    virtual void clanInformations(const std::string &name) = 0;
    virtual void clanInvite(const uint32_t &clanId,const std::string &name) = 0;
    virtual void cityCapture(const uint32_t &remainingTime,const uint8_t &type) = 0;

    //city
    virtual void captureCityYourAreNotLeader() = 0;
    virtual void captureCityYourLeaderHaveStartInOtherCity(const std::string &zone) = 0;
    virtual void captureCityPreviousNotFinished() = 0;
    virtual void captureCityStartBattle(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count) = 0;
    virtual void captureCityStartBotFight(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count,const uint32_t &fightId) = 0;
    virtual void captureCityDelayedStart(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count) = 0;
    virtual void captureCityWin() = 0;
public:
    virtual std::string getLanguage() const = 0;
public:
    virtual void send_player_direction(const CatchChallenger::Direction &the_direction);
    void send_player_move(const uint8_t &moved_unit,const CatchChallenger::Direction &direction);
    //void send_move_unit(const CatchChallenger::Direction &direction);->do by MoveOnTheMap::newDirection()
    void sendChatText(const CatchChallenger::Chat_type &chatType,const std::string &text);
    void sendPM(const std::string &text,const std::string &pseudo);
    bool teleportDone();

    //character
    bool addCharacter(const uint8_t &charactersGroupIndex,const uint8_t &profileIndex, const std::string &pseudo, const uint8_t &monsterGroupId, const uint8_t &skinId);
    bool removeCharacter(const uint8_t &charactersGroupIndex,const uint32_t &characterId);
    bool selectCharacter(const uint8_t &charactersGroupIndex, const uint32_t &serverUniqueKey, const uint32_t &characterId);
    bool selectCharacter(const uint8_t &charactersGroupIndex, const uint32_t &serverUniqueKey, const uint32_t &characterId,const uint32_t &serverIndex);
    bool selectCharacter(const uint32_t &serverIndex, const uint32_t &characterId);
    LogicialGroup getLogicialGroup() const;

    //plant, can do action only if the previous is finish
    void useSeed(const CATCHCHALLENGER_TYPE_PLANT &plant_id);
    void collectMaturePlant();
    //crafting
    void useRecipe(const CATCHCHALLENGER_TYPE_ITEM &recipeId);
    void addRecipe(const CATCHCHALLENGER_TYPE_ITEM &recipeId);

    //trade
    void tradeRefused();
    void tradeAccepted();
    void tradeCanceled();
    void tradeFinish();
    void addTradeCash(const uint64_t &cash);
    void addObject(const CATCHCHALLENGER_TYPE_ITEM &item,const uint32_t &quantity);
    void addMonsterByPosition(const uint8_t &monsterPosition);

    //battle
    void battleRefused();
    void battleAccepted();

    //inventory
    void destroyObject(const CATCHCHALLENGER_TYPE_ITEM &object,const uint32_t &quantity=1);
    bool useObject(const CATCHCHALLENGER_TYPE_ITEM &object);
    bool useObjectOnMonsterByPosition(const CATCHCHALLENGER_TYPE_ITEM &object, const uint8_t &monsterPosition);
    bool wareHouseStore(const std::vector<uint8_t> &withdrawMonsters, const std::vector<uint8_t> &depositeMonsters);
    void takeAnObjectOnMap();

    //shop
    //Build the shop content directly from the bot step's inline <product> list
    //in the datapack (mirrors the server Map_loader.cpp resolution). There is no
    //server packet to fetch the list, so both clients call this to populate the
    //shop screen. Returns items with price resolved from the datapack (or the
    //product's overridePrice) and quantity=0.
    static std::vector<ItemToSellOrBuy> shopItemsFromStepXml(const tinyxml2::XMLElement *stepXml);
    //bot text step: the <text> in language, else the one without lang or in english; false if none
    static bool botStepText(const tinyxml2::XMLElement *stepXml,const std::string &language,std::string &text);
    enum BotLinkType : uint8_t
    {
        BotLink_Invalid,
        BotLink_Url,//the link itself
        BotLink_Quest,//value: quest id
        BotLink_ClanCreate,
        BotLink_Close,
        BotLink_NextQuestStep,
        BotLink_Step,//value: bot step to go
        BotLink_QuestText//value: quest text to show
    };
    struct BotLink
    {
        BotLinkType type;
        uint16_t value;
    };
    //one link of a bot dialog (the dialog links are ';' separated); lastStep is the bot step shown, 0 if none
    static BotLink parseBotLink(const std::string &link,const bool &inQuest,const uint8_t &lastStep);
    void getShopList();/// \see CommonMap, std::unordered_map<std::pair<uint8_t,uint8_t>,std::vector<uint16_t>, pairhash> shops;
    void buyObject(const CATCHCHALLENGER_TYPE_ITEM &objectId,const uint32_t &quantity,const uint32_t &price);/// \see CommonMap, std::unordered_map<std::pair<uint8_t,uint8_t>,std::vector<uint16_t>, pairhash> shops;
    void sellObject(const CATCHCHALLENGER_TYPE_ITEM &objectId, const uint32_t &quantity, const uint32_t &price);/// \see CommonMap, std::unordered_map<std::pair<uint8_t,uint8_t>,std::vector<uint16_t>, pairhash> shops;

    //factory
    void getFactoryList();
    void buyFactoryProduct(const CATCHCHALLENGER_TYPE_ITEM &objectId,const uint32_t &quantity,const uint32_t &price);
    void sellFactoryResource(const CATCHCHALLENGER_TYPE_ITEM &objectId, const uint32_t &quantity, const uint32_t &price);

    //fight
    void sendTryEscape();
    void useSkill(const CATCHCHALLENGER_TYPE_SKILL &skill);
    void heal();
    void requestFight();
    void changeOfMonsterInFightByPosition(const uint8_t &monsterPosition);

    //monster
    void learnSkillByPosition(const uint8_t &monsterPosition, const CATCHCHALLENGER_TYPE_SKILL &skill);
    void monsterMoveDown(const uint8_t &number);
    void monsterMoveUp(const uint8_t &number);
    void confirmEvolutionByPosition(const uint8_t &monterPosition);

    //quest
    void startQuest(const CATCHCHALLENGER_TYPE_QUEST &questId);
    void finishQuest(const CATCHCHALLENGER_TYPE_QUEST &questId);
    void cancelQuest(const CATCHCHALLENGER_TYPE_QUEST &questId);
    void nextQuestStep(const CATCHCHALLENGER_TYPE_QUEST &questId);

    //clan
    void createClan(const std::string &name);
    void leaveClan();
    void dissolveClan();
    void inviteClan(const std::string &pseudo);
    void ejectClan(const std::string &pseudo);
    void inviteAccept(const bool &accept);
    void waitingForCityCapture(const bool &cancel);

    //warehouse
    void addPlayerMonsterWarehouse(const PlayerMonster &playerMonster);
    bool removeMonsterWarehouseByPosition(const uint8_t &monsterPosition);
};
}

#endif
#endif // CATCHCHALLENGER_PROTOCOL_H
