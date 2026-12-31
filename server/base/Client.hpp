#ifndef CATCHCHALLENGER_CLIENT_H
#define CATCHCHALLENGER_CLIENT_H

#include "ServerStructures.hpp"
#include "MapManagement/ClientMapManagement.hpp"
#include "BaseServer/BaseServerMasterSendDatapack.hpp"
#include "../../general/base/GeneralStructures.hpp"
#include "../../general/base/fight/CommonFightEngine.hpp"
#include "../../general/base/ProtocolParsing.hpp"
#include "DdosBuffer.hpp"
#include "VectorFifo.hpp"
#include "../../general/base/GeneralVariable.hpp"
#include <unordered_map>
#include <vector>
#include <queue>
#include <iostream>

#ifdef CATCHCHALLENGER_DB_FILE
#ifdef CATCHCHALLENGER_CACHE_HPS
#include "../../general/hps_quiet.hpp"
#endif
#endif

#ifdef CATCHCHALLENGER_SERVER
    #ifdef CATCHCHALLENGER_SERVER_DATAPACK_MIN_FILEPURGE_KB
        //BIGBUFFERSIZE only needs to fit one wire packet (already enforced
        //against CATCHCHALLENGER_MAX_PACKET_SIZE in ProtocolParsing.hpp).
        //The XZ_COMPRESSEDFILEPURGE / DONT_COMPRESS_GREATER_THAN constants
        //are runtime thresholds for the datapack flush logic and were
        //historically over-strict guards: a 3-8 MB raw bundle threshold
        //feeds compression whose output is then bounded by MAX_PACKET_SIZE,
        //so the buffer itself never needs that much space. Streaming
        //compression (ZSTD_compressStream2) makes this even tighter.
        #if CATCHCHALLENGER_BIGBUFFERSIZE < CATCHCHALLENGER_SERVER_DATAPACK_MIN_FILEPURGE_KB*1024
        #error CATCHCHALLENGER_BIGBUFFERSIZE can t be lower than CATCHCHALLENGER_SERVER_DATAPACK_MIN_FILEPURGE_KB
        #endif
        #if CATCHCHALLENGER_BIGBUFFERSIZE < CATCHCHALLENGER_SERVER_DATAPACK_MAX_FILEPURGE_KB*1024
        #error CATCHCHALLENGER_BIGBUFFERSIZE can t be lower than CATCHCHALLENGER_SERVER_DATAPACK_MAX_FILEPURGE_KB
        #endif
        #if CATCHCHALLENGER_BIGBUFFERSIZE < CATCHCHALLENGER_SERVER_DATAPACK_ZLIB_COMPRESSEDFILEPURGE_KB*1024
        #error CATCHCHALLENGER_BIGBUFFERSIZE can t be lower than CATCHCHALLENGER_SERVER_DATAPACK_ZLIB_COMPRESSEDFILEPURGE_KB
        #endif
    #endif
#endif

//Forward-decl in the global namespace so Client::asBaseClassSwitch()
//can return ::BaseClassSwitch * without dragging cli/BaseClassSwitch.hpp
//into shared server/base headers.
class BaseClassSwitch;

namespace CatchChallenger {

//herit from EventLoop into server/cli/ClientMapManagementEpoll.hpp ... for eatch implementation, then this code here is free of unix/Qt structre
//The character records live in memory with DB_INTERNAL_VARS (fileless ESP32):
//string buffers there, 1KB of stack where hps::Stream*Buffer puts 64KB -- more
//than an ESP32 task has left at the end of the character-select call chain.
#if defined(CATCHCHALLENGER_DB_FILE) && defined(CATCHCHALLENGER_CACHE_HPS)
#ifdef CATCHCHALLENGER_DB_INTERNAL_VARS
typedef hps::StringOutputBuffer CcDbOutputBuffer;
typedef hps::StringInputBuffer CcDbInputBuffer;
#else
typedef hps::StreamOutputBuffer CcDbOutputBuffer;
typedef hps::StreamInputBuffer CcDbInputBuffer;
#endif
#endif

class Client : public ProtocolParsingInputOutput, public CommonFightEngine, public ClientMapManagement, public ClientBase
{
public:
    //this say if is free slot or not
    enum ClientStat : uint8_t
    {
        Free=0x00,
        None=0x01,
        ProtocolGood=0x02,
        LoginInProgress=0x03,
        Logged=0x04,
        LoggedStatClient=0x05,
        CharacterSelecting=0x06,
        CharacterSelected=0x07,
    };
public:
    #ifdef CATCHCHALLENGER_DB_FILE
    #ifdef CATCHCHALLENGER_CACHE_HPS
    void serialize(CcDbOutputBuffer& buf) const;
    void parse(CcDbInputBuffer& buf);
    void serializeServerPart(CcDbOutputBuffer& buf) const;
    void parseServerPart(CcDbInputBuffer& buf);
    void saveCharacterFiles() const;
    bool loadCharacterServerFile();
private:
    static CATCHCHALLENGER_TYPE_MAPID mapIndexFromDatabase(const CATCHCHALLENGER_TYPE_MAPID &databaseId,const uint8_t &x,const uint8_t &y);
    static void parsePosition(CcDbInputBuffer& buf,PlayerOnMap &position);
    void usePlayerPositionIfNotFound(PlayerOnMap &position) const;
    //what another datapack could have written into the character
    static bool monsterIsIntoDatapack(const PlayerMonster &monster);
    void dropMonstersNotIntoDatapack(std::vector<PlayerMonster> &monsters) const;
    void dropContentNotIntoDatapack();
public:
    #endif
    #endif
    friend class BaseServer;
    friend class PlayerUpdaterBase;
    explicit Client(const PLAYER_INDEX_FOR_CONNECTED &index_connected_player);
    virtual void setToDefault();
    virtual ~Client();
    PLAYER_INDEX_FOR_CONNECTED getIndexConnect() const;
    ClientStat getClientStat() const;
    //to get some info
    virtual bool isValid() = 0;
    std::string getPseudo() const;
    void savePosition();
    static bool characterConnected_db(const uint32_t &characterId_db);
    bool disconnectClient() override;
    static void disconnectClientById_db(const uint32_t &characterId_db);
    bool haveBeatBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botId) const override;
    PLAYER_INDEX_FOR_CONNECTED getClientFight() const;//65535 if not in fight
    bool triggerDaillyGift(const uint64_t &timeRangeEventTimestamps);//return true if validated and gift sended
    #ifdef CATCHCHALLENGER_DDOS_FILTER
    void doDDOSCompute();
    void doDDOSReset();
    #endif
    void breakNeedMoreData() override;
    void receive_instant_player_number(const uint16_t &connected_players, const char * const data, const uint8_t &size);
    virtual void parseIncommingData() override;
    static void startTheCityCapture();
    static void setEvent(const uint8_t &event, const uint8_t &new_value);
    #ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    static char * addAuthGetToken(const uint32_t &characterId,const uint32_t &accountIdRequester);
    static void purgeTokenAuthList();
    #endif
    static void timeRangeEvent(const uint64_t &timestamps);
    // Inlined: hot in MapVisibilityAlgorithm::min_balanced (profiled ~1% Ir
    // as an out-of-line call). In-class body sees all members regardless of
    // declaration order.
    inline uint32_t getPlayerId() const
    {
        if(stat==ClientStat::CharacterSelected)
            return character_id_db;
        return 0;
    }
    uint32_t getMaxClanId() const;
    bool haveAClan() const;

    bool sendRawBlock(const char * const data,const unsigned int &size);

    void sendPing();
    size_t sendPing(char * output);
    uint8_t pingCountInProgress() const;

    static DdosBuffer<uint16_t,3> generalChatDrop;
    static DdosBuffer<uint16_t,3> clanChatDrop;
    static DdosBuffer<uint16_t,3> privateChatDrop;
    #ifndef CATCHCHALLENGER_SERVER_DATAPACK_ONLYBYMIRROR
    static uint64_t datapack_list_cache_timestamp_base,datapack_list_cache_timestamp_main,datapack_list_cache_timestamp_sub;
    #endif

    static bool timeRangeEventNew;
    static uint64_t timeRangeEventTimestamps;

    static unsigned char protocolReplyProtocolNotSupported[7];
    static unsigned char protocolReplyServerFull[7];
    static unsigned char *characterIsRightFinalStepHeader;
    static uint32_t characterIsRightFinalStepHeaderSize;
    bool mapSyncMiss;
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    /// \todo group all reply in one
    static unsigned char protocolReplyCompressionNone[7+CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER];
    #ifndef CATCHCHALLENGER_SERVER_NO_COMPRESSION
    static unsigned char protocolReplyCompresssionZstandard[7+CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER];
    #endif
    //static std::vector<Client *> stat_client_list;-> see ClientList.hpp:    std::unordered_set<SIMPLIFIED_PLAYER_INDEX_FOR_CONNECTED> clientForStatus;
    static unsigned char private_token_statclient[CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER+CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER];

    static unsigned char *protocolReplyCharacterList;
    static uint16_t protocolReplyCharacterListSize;
private:
    static unsigned char *protocolMessageLogicalGroupAndServerList;
    static uint16_t protocolMessageLogicalGroupAndServerListSize;
    static uint16_t protocolMessageLogicalGroupAndServerListPosPlayerNumber;
public:
    #else
    static unsigned char protocolReplyCompressionNone[7];
    static unsigned char protocolReplyCompresssionZstandard[7];
    #endif

    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    static unsigned char loginIsWrongBuffer[7];
    #endif

    static const unsigned char protocolHeaderToMatch[5];

    #ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    struct TokenAuth
    {
        char *token;
        uint32_t characterId;
        uint32_t accountIdRequester;
        uint64_t createTime;
    };
    static std::vector<TokenAuth> tokenAuthList;
    #endif
protected:
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    //bool stat_client;-> replace by stat==ClientStat::LoggedStatClient;
    #endif
    ClientStat stat;
    uint64_t lastdaillygift;//datalocallity with ClientStat stat

    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    #ifdef CATCHCHALLENGER_LOWRAM
    VectorFifo<CatchChallenger::DatabaseBaseCallBack *> callbackRegistred;
    #else
    std::queue<CatchChallenger::DatabaseBaseCallBack *> callbackRegistred;
    #endif
    #elif CATCHCHALLENGER_DB_BLACKHOLE
    #else
    #endif

    struct ClanActionParam
    {
        uint8_t query_id;
        uint8_t action;
        std::string text;
    };
    struct AddCharacterParam
    {
        uint8_t query_id;
        uint8_t profileIndex;
        std::string pseudo;
        uint8_t monsterGroupId;
        uint8_t skinId;
    };
    struct RemoveCharacterParam
    {
        uint8_t query_id;
        uint32_t characterId;
    };
    struct DeleteCharacterNow
    {
        uint32_t characterId;
    };
    struct AskLoginParam
    {
        uint8_t query_id;
        char login[CATCHCHALLENGER_HASH_SIZE];
        char pass[CATCHCHALLENGER_HASH_SIZE];
        //to store the reply to the char, and do another query
        std::vector<char> characterOutputData;
    };
    struct SelectCharacterParam
    {
        uint8_t query_id;
        uint32_t characterId;
    };
    struct SelectIndexParam
    {
        uint32_t index;
    };
    uint8_t pingInProgress;
    PLAYER_INDEX_FOR_CONNECTED index_on_map;//can have 1000 connected player on a map where visibility is 10, 65535 if not on map
    PLAYER_INDEX_FOR_CONNECTED index_connected_player;//always set
private:
    //-------------------
    uint32_t account_id_db;//0 if not logged
    uint32_t character_id_db;//0 if not selected
    #ifndef CATCHCHALLENGER_SERVER
    bool isConnected;
    #endif
    uint16_t randomIndex,randomSize;
    uint8_t number_of_character;

    PlayerOnMap map_entry;
    PlayerOnMap rescue;
    PlayerOnMap unvalidated_rescue;
    std::unordered_map<uint8_t/*quest id*/,std::vector<MonsterDrops> > questsDrop;
    uint64_t connectedSince;
    struct OldEvents
    {
        struct OldEventEntry
        {
            uint8_t event;
            uint8_t eventValue;
        };
        uint64_t time;
        std::vector<OldEventEntry> oldEventList;
        #ifdef CATCHCHALLENGER_DB_FILE
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << oldEventList << time;
        }
        template <class B>
        void parse(B& buf) {
            buf >> oldEventList >> time;
        }
        #endif
        #endif
    };
    OldEvents oldEvents;

    enum DatapackStatus : uint8_t
    {
        Base=0x01,
        Main=0x02,
        Sub=0x03,
        Finished=0x04
    };
    DatapackStatus datapackStatus;

    int32_t last_sended_connected_players;//it's th last number of connected player send
    //LOWRAM: no heap while empty (a std::deque holds ~550 B per queue per
    //preallocated client slot), else the fastest one (benchmarkcontainers)
    #ifdef CATCHCHALLENGER_LOWRAM
    VectorFifo<void *> paramToPassToCallBack;
    #else
    std::queue<void *> paramToPassToCallBack;
    #endif
    #ifdef CATCHCHALLENGER_HARDENED
    std::queue<std::string > paramToPassToCallBackType;
    #endif
    std::vector<uint8_t> selectCharacterQueryId;

    // for status
    bool stopIt;
    #ifdef CATCHCHALLENGER_DDOS_FILTER
    DdosBuffer<uint8_t,3> movePacketKick;
    DdosBuffer<uint8_t,3> chatPacketKick;
    DdosBuffer<uint8_t,3> otherPacketKick;
    #endif
    uint8_t profileIndex;
    #ifdef CATCHCHALLENGER_LOWRAM
    VectorFifo<PlayerOnMap> lastTeleportation;
    #else
    std::queue<PlayerOnMap> lastTeleportation;
    #endif
    //free query numbers, used as a stack (dynamic, non-sense when the client is not connected, never stored to database)
    //fixed array: no heap block per preallocated client slot
    uint8_t queryIdPool[CATCHCHALLENGER_MAXPROTOCOLQUERY];
    uint8_t queryIdPoolSize;
    void queryIdPoolPush(const uint8_t &queryNumber);

    PLAYER_INDEX_FOR_CONNECTED otherPlayerBattle;//65535 is not in battle
    bool battleIsValidated;
    //move hot-path guard cluster: singleMove() checks isInFight() (reads
    //otherPlayerBattle/battleIsValidated here) then tradeIsValidated. Keeping
    //tradeIsValidated adjacent puts it on the SAME cache line isInFight() already
    //loads (it fills the 1-byte hole after battleIsValidated -> zero size cost).
    //Body-initialised in setToDefault(), so this reorder does not touch the ctor.
    bool tradeIsValidated;
    uint16_t mCurrentSkillId;
    bool mHaveCurrentSkill,mMonsterChange;
    std::pair<CATCHCHALLENGER_TYPE_MAPID/*mapId*/,uint8_t/*botId*/> botFight;//pending fight, mapId=65535,botId=255 if empty
    bool isInCityCapture;
    std::vector<Skill::AttackReturn> attackReturn;
    //std::unordered_map<uint32_t/*currentMonster->id*/, std::unordered_map<uint32_t/*skill*/,uint32_t> > deferedEnduranceSync;
    std::unordered_set<PlayerMonster *> deferedEnduranceSync;

    #ifndef CATCHCHALLENGER_SERVER_DATAPACK_ONLYBYMIRROR
    static uint8_t tempDatapackListReplySize;
    static std::vector<char> tempDatapackListReplyArray;
    static uint8_t tempDatapackListReply;
    static unsigned int tempDatapackListReplyTestCount;
    //static std::unordered_map<std::string,uint32_t> datapack_file_list_cache_base,datapack_file_list_cache_main,datapack_file_list_cache_sub;//same than above
    static catchchallenger_datapack_map<std::string,BaseServerMasterSendDatapack::DatapackCacheFile> /*do into BaseServerMasterSendDatapack::datapack_file_hash_cache_base,*/datapack_file_hash_cache_main,datapack_file_hash_cache_sub;
    #endif
    static std::regex fileNameStartStringRegex;

    //info linked
    static std::unordered_map<ZONE_TYPE,std::vector<PLAYER_INDEX_FOR_CONNECTED> > captureCity;
    static std::unordered_map<ZONE_TYPE,CaptureCityValidated> captureCityValidatedList;
    static std::unordered_map<uint32_t,uint64_t> characterCreationDateList;

    //socket related
    #ifndef CATCHCHALLENGER_SERVER
    //void connectionError(QAbstractSocket::SocketError);
    #endif

    #ifndef CATCHCHALLENGER_SERVER
    /// \warning it need be complete protocol trame
    void fake_receive_data(std::vector<char> data);
    #endif
    //global slot
    bool sendPM(const std::string &text,const std::string &pseudo);
    bool receiveChatText(const Chat_type &chatType, const std::string &text, const Client &sender_informations);
    bool receiveSystemText(const std::string &text,const bool &important=false);
    bool sendChatText(const Chat_type &chatType,const std::string &text);
    void sendBroadCastCommand(const std::string &command,const std::string &extraText);
    void setRights(const Player_type& type);
    //normal slots
    void sendSystemMessage(const std::string &text,const bool &important=false,const bool &playerInclude=false);
    //clan
    void clanChangeWithoutDb(const CLAN_ID_TYPE &clanId);

    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    bool askLogin(const uint8_t &query_id, const char *rawdata);
    bool createAccount(const uint8_t &query_id, const char *rawdata);
    static void createAccount_static(void *object);
    void createAccount_object();
    void createAccount_return(AskLoginParam *askLoginParam);
    static void askLogin_static(void *object);
    void askLogin_object();
    void askLogin_return(AskLoginParam *askLoginParam);
    static void character_list_static(void *object);
    void character_list_object();
    uint32_t send_characterEntryList(const std::vector<CharacterEntry> &characterEntryList,char * data,const uint8_t &query_id);
    uint32_t character_list_return(char *data, const uint8_t &query_id);
    bool server_list();
    static void server_list_static(void *object);
    void server_list_object();
    void server_list_return(const uint8_t &query_id, const char * const characterOutputData, const uint32_t &characterOutputDataSize);
    void deleteCharacterNow(const uint32_t &characterId);
    static void deleteCharacterNow_static(void *object);
    void deleteCharacterNow_object();
    void deleteCharacterNow_return(const uint32_t &characterId);
    #endif
    static catchchallenger_datapack_map<std::string,BaseServerMasterSendDatapack::DatapackCacheFile> datapack_file_list(const std::string &path,const std::string &exclude,const bool withHash=true);//used into BaseServer to do the hash
    #ifndef CATCHCHALLENGER_SERVER_DATAPACK_ONLYBYMIRROR
    //check each element of the datapack, determine if need be removed, updated, add as new file all the missing file
    void datapackList(const uint8_t &query_id, const std::vector<std::string > &files, const std::vector<uint32_t> &partialHashList);
    catchchallenger_datapack_map<std::string,BaseServerMasterSendDatapack::DatapackCacheFile> datapack_file_list_cached_base();
    catchchallenger_datapack_map<std::string,BaseServerMasterSendDatapack::DatapackCacheFile> datapack_file_list_cached_main();
    catchchallenger_datapack_map<std::string,BaseServerMasterSendDatapack::DatapackCacheFile> datapack_file_list_cached_sub();
    void addDatapackListReply(const bool &fileRemove);
    void purgeDatapackListReply(const uint8_t &query_id);
    void sendFileContent();
    #ifndef CATCHCHALLENGER_SERVER_NO_COMPRESSION
    void sendCompressedFileContent();
    #endif
    #endif
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    void dbQueryWriteLogin(const std::string &queryText);
    #endif
    void dbQueryWriteCommon(const std::string &queryText);
    void dbQueryWriteServer(const std::string &queryText);
    //character
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    void addCharacter(const uint8_t &query_id, const uint8_t &profileIndex, const std::string &pseudo, const uint8_t &monsterGroupId, const uint8_t &skinId);
    static void addCharacter_static(void *object);
    void addCharacter_object();
    void addCharacter_return(const uint8_t &query_id, const uint8_t &profileIndex, const std::string &pseudo, const uint8_t &monsterGroupId, const uint8_t &skinId);
    void removeCharacterLater(const uint8_t &query_id, const uint32_t &characterId);
    static void removeCharacterLater_static(void *object);
    void removeCharacterLater_object();
    void removeCharacterLater_return(const uint8_t &query_id, const uint32_t &characterId);
    void removeCharacterReply(const uint8_t &query_id, const uint8_t &returnCode);
    #endif
    void selectCharacter(const uint8_t &query_id, const uint32_t &characterId);
    #ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    void selectCharacter(const uint8_t &query_id, const char * const token);
    #endif
    static void selectCharacter_static(void *object);
    void selectCharacter_object();
    void selectCharacter_return(const uint8_t &query_id, const uint32_t &characterId);
    void selectCharacterServer(const uint8_t &query_id, const uint32_t &characterId, const uint64_t &characterCreationDate);
    static void selectCharacterServer_static(void *object);
    void selectCharacterServer_object();
    void selectCharacterServer_return(const uint8_t &query_id, const uint32_t &characterId);

    static void selectClan_static(void *object);
    void selectClan_object();
    void selectClan_return();

    void fake_receive_data(const std::vector<char> &);
    void purgeReadBuffer();

    void sendNewEvent(char * const data, const uint32_t &size);
    void teleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/uint8_t &x,const /*COORD_TYPE*/uint8_t &y,const Orientation &orientation);
    void sendTradeRequest(char * const data,const uint32_t &size);
    void sendBattleRequest(char * const data,const uint32_t &size);

    //chat
    void sendLocalChatText(const std::string &text);
    //seed
    void seedValidated(const uint8_t &plant_id,const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y);
    void plantSeed(const CATCHCHALLENGER_TYPE_PLANT &plant_id);
    void collectPlant();

    void createMemoryClan();
    Direction lookToMove(const Direction &direction);
    //seed
    void useSeed(const CATCHCHALLENGER_TYPE_PLANT &plant_id,const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y);
    //crafting
    void useRecipe(const uint8_t &query_id, const uint16_t &recipe_id);
    void takeAnObjectOnMap();
    //inventory
    void addObjectAndSend(const uint16_t &item,const uint32_t &quantity=1);
    void addObject(const uint16_t &item,const uint32_t &quantity=1,const bool databaseSync=true);
    void saveObjectRetention(const uint16_t &item);
    uint32_t removeObject(const uint16_t &item,const uint32_t &quantity=1,const bool databaseSync=true);
    void sendRemoveObject(const uint16_t &item,const uint32_t &quantity=1);
    void updateObjectInDatabase();
    //void updateMonsterInDatabase();
    //void updateMonsterInWarehouseDatabase();
    void updateObjectInDatabaseAndEncyclopedia();
    void updateMonsterInDatabaseEncyclopedia();
    uint32_t objectQuantity(const uint16_t &item) const;
    void addCash(const uint64_t &cash,const bool &forceSave=false);
    void removeCash(const uint64_t &cash);

    bool haveReputationRequirements(const std::vector<ReputationRequirements> &reputationList) const;
    void confirmEvolution(const uint8_t &monsterPosition);
    void sendHandlerCommand(const std::string &command,const std::string &extraText);
    void addEventInQueue(const uint8_t &event, const uint8_t &event_value, const uint64_t &currentDateTime);
    void removeFirstEventInQueue();
    //inventory
    void destroyObject(const uint16_t &itemId,const uint32_t &quantity);
    void useObject(const uint8_t &query_id,const uint16_t &itemId);
    bool useObjectOnMonsterByPosition(const uint16_t &object, const uint8_t &monsterPosition) override;
    //teleportation
    void receiveTeleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/uint8_t &x,const /*COORD_TYPE*/uint8_t &y,const Orientation &orientation);
    //shop
    void getShopList(const uint8_t &query_id);
    void buyObject(const uint8_t &query_id, const CATCHCHALLENGER_TYPE_ITEM &objectId, const CATCHCHALLENGER_TYPE_ITEM_QUANTITY &quantity, const uint32_t &price);
    void sellObject(const uint8_t &query_id,const CATCHCHALLENGER_TYPE_ITEM &objectId,const CATCHCHALLENGER_TYPE_ITEM_QUANTITY &quantity,const uint32_t &price);
    //trade
    void tradeCanceled();
    void tradeAccepted();
    void tradeFinished();
    void tradeAddTradeCash(const uint64_t &cash);
    void tradeAddTradeObject(const uint16_t &item,const uint32_t &quantity);
    void tradeAddTradeMonster(const uint8_t &monsterPosition);
    //quest
    void newQuestAction(const QuestAction &action, const CATCHCHALLENGER_TYPE_QUEST &questId);
    void syncDatabaseAllow();
    //plant
    bool syncDatabasePlant();
    //item on map
    bool syncDatabaseItemOnMap();
    //reputation
    void appendReputationPoint(const uint8_t &reputationId, const int32_t &point);
    void appendReputationRewards(const std::vector<ReputationRewards> &reputationList);
    void syncDatabaseReputation();
    //bot
    void syncBotAlreadyBeaten(const CATCHCHALLENGER_TYPE_MAPID &mapId);
    //industries
    void syncIndustries(const CATCHCHALLENGER_TYPE_MAPID &mapId);
    //battle
    void battleCanceled();
    void battleAccepted();
    virtual bool tryEscape() override;
    void heal();
    void requestFight();
    bool learnSkillByMonsterPosition(const uint8_t &monsterPosition,const uint16_t &skill);
    PLAYER_INDEX_FOR_CONNECTED getLocalClientHandlerFight();//65535 if not in fight
    //clan
    void clanAction(const uint8_t &query_id,const uint8_t &action,const std::string &text);
    void addClan_return(const uint8_t &query_id, const uint8_t &action, const std::string &text);
    void addClan_object();
    static void addClan_static(void *object);
    void haveClanInfo(const uint32_t &clanId, const std::string &clanName, const uint64_t &cash);
    void sendClanInfo();
    void clanInvite(const bool &accept);
    uint32_t getClanId() const;
    void removeFromClan();
    void waitingForCityCaputre(const bool &cancel);
    void previousCityCaptureNotFinished();
    void leaveTheCityCapture();
    void cityCaptureBattle(const uint16_t &number_of_player,const uint16_t &number_of_clan);
    void cityCaptureBotFight(const uint16_t &number_of_player, const uint16_t &number_of_clan, const std::pair<CATCHCHALLENGER_TYPE_MAPID/*mapId*/,uint8_t/*botId*/> &fight);
    void cityCaptureInWait(const uint16_t &number_of_player,const uint16_t &number_of_clan);
    void cityCaptureWin();
    static void cityCaptureSendInWait(const CaptureCityValidated &captureCityValidated,const uint16_t &number_of_player,const uint16_t &number_of_clan);
    static uint16_t cityCapturePlayerCount(const CaptureCityValidated &captureCityValidated);
    static uint16_t cityCaptureClanCount(const CaptureCityValidated &captureCityValidated);
    void setInCityCapture(const bool &isInCityCapture);
    //map move
    bool captureCityInProgress();
    void fightOrBattleFinish(const bool &win, const std::pair<CATCHCHALLENGER_TYPE_MAPID/*mapId*/,uint8_t/*botId*/> &fight);//fightId == 0 if is in battle
    void moveMonster(const bool &up,const uint8_t &number);

    Player_private_and_public_informations &get_public_and_private_informations() override;
    const Player_private_and_public_informations &get_public_and_private_informations_ro() const override;
    static std::string directionToStringToSave(const Direction &direction);
    static std::string orientationToStringToSave(const Orientation &orientation);
    //quest
    bool haveNextStepQuestRequirements(const Quest &quest);
    bool haveStartQuestRequirement(const Quest &quest);
    bool nextStepQuest(const Quest &quest);
    bool startQuest(const Quest &quest);
    void addQuestStepDrop(const CATCHCHALLENGER_TYPE_QUEST &questId,const uint8_t &questStep);
    void removeQuestStepDrop(const CATCHCHALLENGER_TYPE_QUEST &questId,const uint8_t &questStep);
    void syncDatabaseQuest();
    void cancelQuest(const CATCHCHALLENGER_TYPE_QUEST &questId);

    bool checkCollision();

    bool getBattleIsValidated();
    bool isInFight() const override;
    void saveCurrentMonsterStat();
    void saveMonsterStat(const PlayerMonster &monster);
    void syncMonsterSkillAndEndurance(const PlayerMonster &monster);
    void syncMonsterEndurance(const PlayerMonster &monster);
    void syncMonsterBuff(const PlayerMonster &monster);
    bool checkLoose(bool withTeleport=true);
    bool isInBattle() const override;
    bool learnSkillInternal(const uint8_t &monsterPosition,const uint16_t &skill);
    void getRandomNumberIfNeeded() const;
    bool botFightCollision(const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const MapVisibilityAlgorithm &map, const COORD_TYPE &x, const COORD_TYPE &y);
    bool checkFightCollision(const MapVisibilityAlgorithm &map,const COORD_TYPE &x,const COORD_TYPE &y);
    void registerBattleRequest(Client &otherPlayerBattle);
    void saveAllMonsterPosition();

    void battleFinished();
    void battleFinishedReset();
    PLAYER_INDEX_FOR_CONNECTED getOtherPlayerBattle() const;//if not in fight
    bool finishTheTurn(const bool &isBot);
    #ifdef CATCHCHALLENGER_DEBUG_FIGHT
    void displayCurrentStatus();
    #endif
    bool useSkill(const uint16_t &skill) override;
    bool currentMonsterAttackFirst(const PlayerMonster * currentMonster,const PublicPlayerMonster * otherMonster) const override;
    void healAllMonsters() override;
    void battleFakeAccepted(Client &otherPlayer);
    void battleFakeAcceptedInternal(Client &otherPlayer);
    bool botFightStart(const std::pair<CATCHCHALLENGER_TYPE_MAPID/*mapId*/,uint8_t/*botId*/> &botFight);
    int addCurrentBuffEffect(const Skill::BuffEffect &effect) override;
    bool moveUpMonster(const uint8_t &number) override;
    bool moveDownMonster(const uint8_t &number) override;
    void saveMonsterPosition(const uint32_t &monsterId,const uint8_t &monsterPosition);
    bool doTheOtherMonsterTurn() override;
    Skill::AttackReturn generateOtherAttack() override;
    Skill::AttackReturn doTheCurrentMonsterAttack(const uint16_t &skill, const uint8_t &skillLevel) override;
    uint8_t decreaseSkillEndurance(PlayerMonster::PlayerSkill * skill) override;
    void emitBattleWin();
    void hpChange(PlayerMonster * currentMonster, const uint32_t &newHpValue) override;
    bool removeBuffOnMonster(PlayerMonster * currentMonster, const uint32_t &buffId) override;
    bool removeAllBuffOnMonster(PlayerMonster * currentMonster) override;
    bool addLevel(PlayerMonster * monster, const uint8_t &numberOfLevel=1) override;

    bool checkKOCurrentMonsters();
    void syncForEndOfTurn();
    void saveStat();
    bool buffIsValid(const Skill::BuffEffect &buffEffect);
    bool haveBattleAction() const;
    void resetBattleAction();
    uint8_t getOtherSelectedMonsterNumber() const;
    void haveUsedTheBattleAction();
    void sendBattleReturn();
    void sendBattleMonsterChange();
    uint8_t selectedMonsterNumberToMonsterPlace(const uint8_t &selectedMonsterNumber);
    void internalBattleCanceled(const bool &send);
    void internalBattleAccepted(const bool &send);
    void resetTheBattle();
    PublicPlayerMonster *getOtherMonster() override;
    void fightFinished() override;
    bool giveXP(int xp) override;
    bool useSkillAgainstBotMonster(const uint16_t &skill, const uint8_t &skillLevel);
    void wildDrop(const uint16_t &monster) override;
    uint8_t getOneSeed(const uint8_t &max) override;
    bool bothRealPlayerIsReady() const;
    bool checkIfCanDoTheTurn();
    bool dropKOOtherMonster() override;
    uint32_t catchAWild(const bool &toStorage, const PlayerMonster &newMonster) override;
    bool haveCurrentSkill() const;
    uint16_t getCurrentSkill() const;
    bool haveMonsterChange() const;
    bool addSkill(PlayerMonster * currentMonster,const PlayerMonster::PlayerSkill &skill) override;
    bool setSkillLevel(PlayerMonster * currentMonster,const unsigned int &index,const uint8_t &level) override;
    bool removeSkill(PlayerMonster * currentMonster,const unsigned int &index) override;

    //return nullptr if can't move in this direction
    const MapVisibilityAlgorithm *mapAndPosIfMoveInLookingDirectionJumpColision(CATCHCHALLENGER_TYPE_MAPID &mapIndex,COORD_TYPE &x,COORD_TYPE &y);
    //(mapIndex,x,y) is the faced tile returned above (a collision). Step ONE MORE tile
    //in the look direction, ignoring collision, so a shop/bot sitting directly behind a
    //single COUNTER tile is reachable (a PokeMart clerk behind the counter). Returns
    //nullptr if it can't step. Callers use it only after the 1-tile lookup found no
    //target AND that tile is a hard-block counter.
    const MapVisibilityAlgorithm *mapAndPosJumpOneColisionMore(CATCHCHALLENGER_TYPE_MAPID &mapIndex,COORD_TYPE &x,COORD_TYPE &y);
    //Faced SHOP: the shop tile the player looks at, either directly adjacent (the
    //normal clerk-on-a-collision case) or ONE counter tile behind (a PokeMart clerk
    //behind the counter). Sets mapIndex/x/y to the shop tile and returns its map, or
    //nullptr when no shop is faced. Used by getShopList/buyObject/sellObject.
    const MapVisibilityAlgorithm *facedShop(CATCHCHALLENGER_TYPE_MAPID &mapIndex,COORD_TYPE &x,COORD_TYPE &y);

    //trade
    PLAYER_INDEX_FOR_CONNECTED otherPlayerTrade;
    //tradeIsValidated lives up with the battle guards (move hot-path cluster) so the
    //singleMove() trade check shares isInFight()'s cache line -- see near battleIsValidated.
    bool tradeIsFreezed;
    uint64_t tradeCash;
    std::unordered_map<uint16_t,uint32_t> tradeObjects;
    std::vector<PlayerMonster> tradeMonster;
    //team positions received by the last trade with a trade evolution, valid until the next action
    std::vector<uint8_t> tradeEvolutionPositions;
    std::vector<uint32_t> inviteToClanList;
    //Clan *clan;->public_and_private_informations.clan + clanList
    PLAYER_INDEX_FOR_CONNECTED otherCityPlayerBattle;
public:
    #ifdef CATCHCHALLENGER_SERVER
    char *socketString;
    int socketStringSize;
    #endif

private:
    //trade
    void internalTradeCanceled(const bool &send);
    void internalTradeAccepted(const bool &send);
    //other
    static MonsterDrops questItemMonsterToMonsterDrops(const Quest::ItemMonster &questItemMonster);
    bool otherPlayerIsInRange(Client &otherPlayer);

    #ifndef CATCHCHALLENGER_DB_FILE
    static uint32_t getMonsterId(bool * const ok);
    #endif
    static uint32_t getMaxClanId(bool * const ok);
    bool getInTrade() const;
    void registerTradeRequest(Client &otherPlayerTrade);
    bool getIsFreezed() const;
    uint64_t getTradeCash() const;
    std::unordered_map<uint16_t, uint32_t> getTradeObjects() const;
    std::vector<PlayerMonster> getTradeMonster() const;
    void resetTheTrade();
    void transferExistingMonster(std::vector<PlayerMonster> tradeMonster);
    PlayerMonster &getSelectedMonster();
    uint8_t getSelectedMonsterNumber();
    PlayerMonster& getEnemyMonster();
    void dissolvedClan();
    bool inviteToClan(const uint32_t &clanId);
    void insertIntoAClan(const uint32_t &clanId);
    void ejectToClan();

    void insertClientOnMap(MapVisibilityAlgorithm &map);
    void removeClientOnMap(MapVisibilityAlgorithm &map);

    void errorFightEngine(const std::string &error) override;
    void messageFightEngine(const std::string &message) const override;

    /* why this structure exists ?
    struct PlantInWaiting
    {
        uint8_t plant_id;
        CATCHCHALLENGER_TYPE_MAPID mapIndex;
        uint8_t x,y;
    };
    std::queue<PlantInWaiting> plant_list_in_waiting;*/

    bool parseInputBeforeLogin(const uint8_t &packetCode, const uint8_t &queryNumber, const char * const data,const unsigned int &size);
    //have message without reply
    bool parseMessage(const uint8_t &packetCode,const char * const data,const unsigned int &size) override;
    //have query with reply
    bool parseQuery(const uint8_t &packetCode,const uint8_t &queryNumber,const char * const data,const unsigned int &size) override;
    //send reply
    bool parseReplyData(const uint8_t &packetCode,const uint8_t &queryNumber,const char * const data,const unsigned int &size) override;

    #ifdef CATCHCHALLENGER_SERVER
    #if defined(CATCHCHALLENGER_CLASS_ALLINONESERVER) || defined(CATCHCHALLENGER_CLASS_ONLYGAMESERVER)
    void moveClientFastPath(const uint8_t &previousMovedUnit,const uint8_t &direction) override;
    #else
    void moveClientFastPath(const uint8_t &previousMovedUnit,const uint8_t &direction);
    #endif
    #else
    void moveClientFastPath(const uint8_t &previousMovedUnit,const uint8_t &direction);
    #endif

    // ------------------------------
    bool sendFile(const std::string &datapackPath,const std::string &fileName);

    void characterIsRight(const uint8_t &query_id, uint32_t characterId, const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const /*COORD_TYPE*/ uint8_t &x, const /*COORD_TYPE*/ uint8_t &y, const Orientation &orientation);
    void characterIsRightWithParsedRescue(const uint8_t &query_id, uint32_t characterId, const CATCHCHALLENGER_TYPE_MAPID &mapIndex, const /*COORD_TYPE*/ uint8_t &x, const /*COORD_TYPE*/ uint8_t &y, const Orientation &orientation,
                                          const uint16_t &rescue_map, const /*COORD_TYPE*/ uint8_t &rescue_x, const /*COORD_TYPE*/ uint8_t &rescue_y, const Orientation &rescue_orientation,
                                          const uint16_t &unvalidated_rescue_map, const /*COORD_TYPE*/ uint8_t &unvalidated_rescue_x, const /*COORD_TYPE*/ uint8_t &unvalidated_rescue_y, const Orientation &unvalidated_rescue_orientation
                                          );
    void characterIsRightWithRescue(const uint8_t &query_id,uint32_t characterId,const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/ uint8_t &x,const /*COORD_TYPE*/ uint8_t &y,const Orientation &orientation,
                      const std::string &rescue_map,const std::string &rescue_x,const std::string &rescue_y,const std::string &rescue_orientation,
                      const std::string &unvalidated_rescue_map,const std::string &unvalidated_rescue_x,const std::string &unvalidated_rescue_y,const std::string &unvalidated_rescue_orientation
                      );
    void characterIsRightSendData();
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    void loginIsWrong(const uint8_t &query_id,const uint8_t &returnCode,const std::string &debugMessage);
    void askStatClient(const uint8_t &query_id,const char *rawdata);
    #endif
    void characterSelectionIsWrong(const uint8_t &query_id,const uint8_t &returnCode,const std::string &debugMessage);
    bool registerCharacterId_db(const uint8_t &query_id,const uint32_t &characterId);
    //the profile of the character is no longer into the datapack: use the first valid one, false if none
    bool fixProfileIndex();
    void unregisterCharacterId_db();
    //load linked data (like item, quests, ...)
    //void loadLinkedData();

    void loadMonsters();
    static void loadMonsters_static(void *object);
    void loadMonsters_return();

    void loadCharacterByMap();
    static void loadCharacterByMap_static(void *object);
    void loadCharacterByMap_return();

    static PlayerMonster loadMonsters_DatabaseReturn_to_PlayerMonster(bool &ok);
    static bool loadBuffBlock(const std::string &dataHexa,PlayerMonster &playerMonster);
    static bool loadSkillBlock(const std::string &dataHexa,PlayerMonster &playerMonster);
    static bool loadSkillEnduranceBlock(const std::string &dataHexa,PlayerMonster &playerMonster);

    /*void loadItems();
    void loadItemsWarehouse();
    void loadRecipes();
    void loadReputation();
    void loadQuests();
    void loadBotAlreadyBeaten();
    void loadPlayerMonsterBuffs(const uint32_t &index);
    void loadPlayerMonsterSkills(const uint32_t &index);
    void loadPlayerAllow();

    static void loadItems_static(void *object);
    void loadItems_return();
    static void loadItemsWarehouse_static(void *object);
    void loadItemsWarehouse_return();
    static void loadRecipes_static(void *object);
    void loadRecipes_return();
    static void loadMonstersWarehouse_static(void *object);
    void loadMonstersWarehouse_return();
    static void loadReputation_static(void *object);
    void loadReputation_return();
    static void loadQuests_static(void *object);
    void loadQuests_return();
    static void loadBotAlreadyBeaten_static(void *object);
    void loadBotAlreadyBeaten_return();
    static void loadPlayerAllow_static(void *object);
    void loadPlayerAllow_return();
    void loadItemOnMap();
    static void loadItemOnMap_static(void *object);
    void loadItemOnMap_return();
    void loadPlantOnMap();
    static void loadPlantOnMap_static(void *object);
    void loadPlantOnMap_return();

    static void loadPlayerMonsterBuffs_static(void *object);
    void loadPlayerMonsterBuffs_object();
    void loadPlayerMonsterBuffs_return(const uint32_t &index);
    static void loadPlayerMonsterSkills_static(void *object);
    void loadPlayerMonsterSkills_object();
    void loadPlayerMonsterSkills_return(const uint32_t &index);
*/

    uint32_t tryCapture(const uint16_t &item) override;
    bool changeOfMonsterInFight(const uint8_t &monsterPosition) override;
    void confirmEvolutionTo(PlayerMonster * playerMonster,const uint16_t &monster) override;
    std::vector<uint8_t> addPlayerMonster(const std::vector<PlayerMonster> &playerMonster) override;
    std::vector<uint8_t> addPlayerMonster(const PlayerMonster &playerMonster) override;
    bool addPlayerMonsterWithChange(const PlayerMonster &playerMonster);
    bool addToEncyclopedia(const uint16_t &monster);

    bool sendInventory();

    void generateRandomNumber();
    uint32_t randomSeedsSize() const override;

    #if defined(CATCHCHALLENGER_SERVER) && defined(CATCHCHALLENGER_IO_URING)
public:
    //Phase 3 — per-client async datapack send state.
    //splice_pipe_{r,w}: lazily created pipe2(O_CLOEXEC) used by the
    //io_uring splice chain (file -> pipe -> sock). Kept open for the
    //connection's life; closed in disconnectClient().
    //async_send_in_progress: guards against re-entering sendFileContent
    //while a chain is still draining (callers fall back to sync send).
    int splice_pipe_read;
    int splice_pipe_write;
    bool async_send_in_progress;
    //Phase 3 completion handler. Not virtual: ClientWithMapEventLoop's
    //BaseClassSwitch::onAsyncSendChainComplete override forwards here
    //(Client doesn't inherit BaseClassSwitch — the cli subclass does).
    void onAsyncSendChainCompleteImpl(bool success);
    //Subclasses (cli ClientWithMapEventLoop) provide the underlying
    //socket fd and BaseClassSwitch downcast so sendFileContent() can
    //submit the SQE chain without pulling cli/EventLoopClient into
    //server/base. Defaults to -1/nullptr (no-op fallback).
    virtual int getEventLoopFd() const { return -1; }
    virtual ::BaseClassSwitch *asBaseClassSwitch() { return nullptr; }
private:
    #endif
protected:
    //normal management related
    void errorOutput(const std::string &errorString) override;
    void kick();
    void normalOutput(const std::string &message) const override;
    std::string headerOutput() const;
    //drop all clients
    void dropAllClients();
    void dropAllBorderClients();
    //input/ouput layer
    void errorParsingLayer(const std::string &error) override;
    void messageParsingLayer(const std::string &message) const override;
    //map move
    virtual bool singleMove(const Direction &direction) override;
    //CATCHCHALLENGER_TYPE_MAPID sendedMap;//see mapIndex -> not need change directly, Client::removeClientOnMap(() Client::singleMove()
    virtual void put_on_the_map(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/uint8_t &x,const /*COORD_TYPE*/uint8_t &y,const Orientation &orientation) override;
    virtual void teleportValidatedTo(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const /*COORD_TYPE*/uint8_t &x,const /*COORD_TYPE*/uint8_t &y,const Orientation &orientation) override;
    virtual bool moveThePlayer(const uint8_t &previousMovedUnit,const Direction &direction) override;
    //virtual void extraStop() = 0;//why this?
};
}

#endif // CLIENT_H
