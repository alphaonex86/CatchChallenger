#include "Client.hpp"
#include <iostream>
#include "MapManagement/ClientWithMap.hpp"
#include "ClientList.hpp"
#include "GlobalServerData.hpp"
#include "../base/SQL/PreparedDBQuery.hpp"
#if defined(CATCHCHALLENGER_SERVER) && defined(CATCHCHALLENGER_IO_URING)
#include <unistd.h>
#endif
#ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
#include "../game-server-alone/LinkToMaster.hpp"
#else
#include "../../general/base/CatchChallenger_Hash.hpp"
#endif
#include "../../general/base/CommonSettingsServer.hpp"
#include "../../general/base/cpp11addition.hpp"
#include "../../general/base/CCGuiStats.hpp"

#include "BaseServer/BaseServerLogin.hpp"
#include "MapManagement/MapVisibilityAlgorithm.hpp"

#ifdef CATCHCHALLENGER_DB_FILE
#include <fstream>
#include <sstream>
#include <string>
#include "../../general/hps_quiet.hpp"
#include "../../general/base/FacilityLibGeneral.hpp"
#include "../../general/base/CommonDatapack.hpp"
#include "../../general/base/CommonDatapackServerSpec.hpp"
#include "DictionaryServer.hpp"
#endif

#include <chrono>
#include <cstring>

using namespace CatchChallenger;

/// \warning never cross the signals from and to the different client, complexity ^2
/// \todo drop instant player number notification, and before do the signal without signal/slot, check if the number have change
/// \todo change push position recording, from ClientMapManagement to ClientLocalCalcule, to disable ALL operation for MapVisibilityAlgorithm_None

Client::Client(const uint16_t &index_connected_player) :
    ProtocolParsingInputOutput(
        #ifndef CATCHCHALLENGERSERVERDROPIFCLENT
        PacketModeTransmission_Server
        #endif
        )
    #if defined(CATCHCHALLENGER_SERVER) && defined(CATCHCHALLENGER_IO_URING)
    , splice_pipe_read(-1)
    , splice_pipe_write(-1)
    , async_send_in_progress(false)
    #endif
{
    this->index_connected_player=index_connected_player;
    #ifdef CATCHCHALLENGER_SERVER
    //init BEFORE setToDefault() so its delete[] frees nothing on the
    //ctor's own call -- the member is otherwise uninitialised here.
    socketString=NULL;
    socketStringSize=0;
    #endif
    setToDefault();
    #ifdef CATCHCHALLENGER_HARDENED
    ClientBase::public_and_private_informations_solo=&public_and_private_informations;
    #endif
    queryIdPoolSize=0;
    {
        uint8_t index=0;
        while(index<CATCHCHALLENGER_MAXPROTOCOLQUERY)
        {
            queryIdPoolPush(index);
            index++;
        }
    }
#ifdef CATCHCHALLENGER_GUI_STATS
    // Bump the "live connected players" counter for the admin GUI
    // dashboard.  Only compiled when CATCHCHALLENGER_GUI_STATS is on
    // (catchchallenger-server-gui only); other binaries see this as a
    // no-op block.  Decrement happens in ~Client.
    CatchChallenger::gui_stats::players_connected.fetch_add(1, std::memory_order_relaxed);
    CatchChallenger::gui_stats::players_logged_total.fetch_add(1, std::memory_order_relaxed);
    CatchChallenger::gui_stats::push_event("connected", std::string());
#endif
}

void Client::queryIdPoolPush(const uint8_t &queryNumber)
{
    //a reply is only accepted for a registered query, so this never overflows
    if(queryIdPoolSize>=CATCHCHALLENGER_MAXPROTOCOLQUERY)
    {
        std::cerr << "Client::queryIdPoolPush() pool already full, drop query number " << std::to_string(queryNumber) << std::endl;
        return;
    }
    queryIdPool[queryIdPoolSize]=queryNumber;
    queryIdPoolSize++;
}

void Client::setToDefault()
{
    //protocol
    #ifdef CATCHCHALLENGER_HARDENED
    parseIncommingDataCount=0;
    #endif
    #ifndef CATCHCHALLENGER_SERVER
    RXSize=0;
    TXSize=0;
    #endif
    memset(inputQueryNumberToPacketCode,0x00,sizeof(inputQueryNumberToPacketCode));
    memset(outputQueryNumberToPacketCode,0x00,sizeof(outputQueryNumberToPacketCode));

    //map move
    mapIndex=65535;
    x=0;
    y=0;
    last_direction=Direction_look_at_bottom;

    //player info
    public_and_private_informations.public_informations.monsterId=0;
    public_and_private_informations.public_informations.pseudo.clear();
    public_and_private_informations.public_informations.skinId=0;
    public_and_private_informations.public_informations.type=Player_type_normal;
    public_and_private_informations.cash=0;
    public_and_private_informations.recipes=nullptr;
    public_and_private_informations.monsters.clear();
    public_and_private_informations.warehouse_monsters.clear();
    public_and_private_informations.clan=0;
    public_and_private_informations.encyclopedia_monster=nullptr;
    public_and_private_informations.encyclopedia_item=nullptr;
    public_and_private_informations.repel_step=0;
    public_and_private_informations.clan_leader=false;
    public_and_private_informations.mapData.clear();
    public_and_private_informations.allow_create_clan=false;
    public_and_private_informations.quests.clear();
    public_and_private_informations.reputation.clear();
    public_and_private_informations.items.clear();

    //Fight engine
    CommonFightEngine::resetAll();
    botFight.first=65535;
    botFight.second=0;

    //local
    mapSyncMiss=false;
    stat=ClientStat::Free;
    lastdaillygift=0;
    pingInProgress=0;
    otherPlayerBattle=PLAYER_INDEX_FOR_CONNECTED_MAX;
    otherPlayerTrade=PLAYER_INDEX_FOR_CONNECTED_MAX;

    //disable reserve
    if(otherPlayerBattle!=PLAYER_INDEX_FOR_CONNECTED_MAX)
    {
        if(ClientList::list==nullptr)
        {
            std::cerr << "ERROR ClientList::list is not initialized yet" << std::endl;
            abort();
        }
        if(!ClientList::list->isNull(this->otherPlayerTrade))
        {
            Client &otherPlayerTrade=ClientList::list->rw(this->otherPlayerTrade);
            otherPlayerTrade.battleCanceled();
            otherPlayerTrade.otherPlayerBattle=PLAYER_INDEX_FOR_CONNECTED_MAX;
            otherPlayerBattle=PLAYER_INDEX_FOR_CONNECTED_MAX;
        }
    }

    index_on_map=PLAYER_INDEX_FOR_CONNECTED_MAX;
    account_id_db=0;
    character_id_db=0;
    #ifndef CATCHCHALLENGER_SERVER
    isConnected=true;
    #endif
    randomIndex=0;
    randomSize=0;
    number_of_character=0;
    #ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    datapackStatus=DatapackStatus::Main;
    #else
    datapackStatus=DatapackStatus::Base;
    #endif
    map_entry.mapIndex=65535;
    map_entry.orientation=Orientation_bottom;
    map_entry.x=0;
    map_entry.y=0;
    rescue.mapIndex=65535;
    rescue.orientation=Orientation_bottom;
    rescue.x=0;
    rescue.y=0;
    unvalidated_rescue.mapIndex=65535;
    unvalidated_rescue.orientation=Orientation_bottom;
    unvalidated_rescue.x=0;
    unvalidated_rescue.y=0;
    #ifdef CATCHCHALLENGER_DDOS_FILTER
    movePacketKick.reset();
    chatPacketKick.reset();
    otherPacketKick.reset();
    #endif
    while(!lastTeleportation.empty())
        lastTeleportation.pop();
    queryIdPoolSize=0;
    botFight.first=65535;
    botFight.second=255;
    attackReturn.clear();
    deferedEnduranceSync.clear();
    tradeObjects.clear();
    tradeMonster.clear();
    tradeEvolutionPositions.clear();
    inviteToClanList.clear();
    questsDrop.clear();
    connectedSince=0;
    last_sended_connected_players=0;
    stopIt=false;
    profileIndex=0;
    battleIsValidated=false;
    mCurrentSkillId=0;
    mHaveCurrentSkill=false;
    mMonsterChange=false;

    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    //a query still in flight (client gone during its character load) must not
    //answer into this slot: it is free now, or already serves another client
    while(!callbackRegistred.empty())
    {
        callbackRegistred.front()->object=NULL;
        callbackRegistred.pop();
    }
    #endif
    while(!paramToPassToCallBack.empty())
        paramToPassToCallBack.pop();
    #ifdef CATCHCHALLENGER_HARDENED
    while(!paramToPassToCallBackType.empty())
        paramToPassToCallBackType.pop();
    #endif

    //botFight already set above to the wild-fight sentinel (65535); a stray
    //duplicate here set it to map 0 -> finishTheTurn() routed every WILD fight
    //through the bot-fight branch (botFights.find(0) fails) and the server never
    //finalized the fight: no syncForEndOfTurn on win, no rescue on total loss,
    //fight stuck open -> post-fight desync/teardown
    #ifndef CATCHCHALLENGER_SERVER
    isInCityCapture=false;
    #endif
    tradeIsValidated=false;
    #ifdef CATCHCHALLENGER_SERVER
    //free here (slot back to Free) -- allocated in main-unix.cpp accept path
    //with new char[]; bare re-null leaked the last generation at exit
    //(valgrind: 656 bytes in 41 blocks definitely lost)
    if(socketString!=NULL)
        delete[] socketString;
    socketString=NULL;
    socketStringSize=0;
    #endif
    #ifndef CATCHCHALLENGER_SERVER
    otherCityPlayerBattle=PLAYER_INDEX_FOR_CONNECTED_MAX;
    #endif
}

//need be call after isReadyToDelete() emited
Client::~Client()
{
#ifdef CATCHCHALLENGER_GUI_STATS
    // Pair with the bump in Client::Client.  No fetch_sub overflow
    // guard — the ctor/dtor pairing is invariant; if we ever hit
    // underflow that's a real refcount bug, not a counter issue.
    CatchChallenger::gui_stats::players_connected.fetch_sub(1, std::memory_order_relaxed);
    CatchChallenger::gui_stats::push_event("disconnected", std::string());
#endif
    #ifdef CATCHCHALLENGER_SERVER
    std::cerr << "should never pass here, client now should just set to free slot" << std::endl;
    abort();
    #endif
    #ifdef CATCHCHALLENGER_HARDENED
    ClientBase::public_and_private_informations_solo=NULL;
    #endif
    #ifdef DEBUG_MESSAGE_CLIENT_COMPLEXITY_LINEARE
    //normalOutput("Destroyed client");
    #endif
    /*#ifndef CATCHCHALLENGER_SERVER
    if(socket!=NULL)
    {
        delete socket;
        socket=NULL;
    }
    #else
    if(socketString!=NULL)
        delete socketString;
    #endif*/
    //SQL
    {
        #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
        while(!callbackRegistred.empty())
        {
            callbackRegistred.front()->object=NULL;
            callbackRegistred.pop();
        }
        //crash with heap-buffer-overflow if not flush before the end of destructor
        while(!callbackRegistred.empty())
            callbackRegistred.pop();
        #elif CATCHCHALLENGER_DB_BLACKHOLE
        #elif CATCHCHALLENGER_DB_FILE
        #else
        #error Define what do here
        #endif
        while(!paramToPassToCallBack.empty())
            paramToPassToCallBack.pop();
    }
}

PLAYER_INDEX_FOR_CONNECTED Client::getIndexConnect() const
{
    return index_connected_player;
}

Client::ClientStat Client::getClientStat() const
{
    return stat;
}

#if defined(CATCHCHALLENGER_SERVER) && defined(CATCHCHALLENGER_IO_URING)
void Client::onAsyncSendChainCompleteImpl(bool success)
{
    //Phase 3: a previously-submitted datapack-send chain has fully drained.
    //Clear the in-progress flag so subsequent sendFileContent calls can
    //submit again. On failure, drop the link — bytes may have been only
    //partially written.
    async_send_in_progress=false;
    if(!success)
    {
        errorOutput("async datapack send chain failed; disconnecting");
        disconnectClient();
    }
}
#endif

/// \warning called in one other thread!!!
bool Client::disconnectClient()
{
    //closeSocket();-> done into above layer
    #if defined(CATCHCHALLENGER_SERVER) && defined(CATCHCHALLENGER_IO_URING)
    //Tear down the per-client splice pipe before the socket goes away.
    //Idempotent — safe to call multiple times during teardown.
    if(splice_pipe_read>=0)
    {
        ::close(splice_pipe_read);
        splice_pipe_read=-1;
    }
    if(splice_pipe_write>=0)
    {
        ::close(splice_pipe_write);
        splice_pipe_write=-1;
    }
    #endif
    if(stat==ClientStat::None)
    {
        closeSocket();
        return false;
    }
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    {
        //A protocol handshake owns a token before it owns an account.
        uint32_t index=0;
        while(index<BaseServerLogin::tokenForAuthSize)
        {
            const BaseServerLogin::TokenLink &tokenLink=BaseServerLogin::tokenForAuth[index];
            if(tokenLink.client==this)
            {
                BaseServerLogin::tokenForAuthSize--;
                while(index<BaseServerLogin::tokenForAuthSize)
                {
                    BaseServerLogin::tokenForAuth[index]=BaseServerLogin::tokenForAuth[index+1];
                    index++;
                }
                #ifdef CATCHCHALLENGER_HARDENED
                if(BaseServerLogin::tokenForAuthSize>0 && BaseServerLogin::tokenForAuth[0].client==NULL)
                    abort();
                #endif
                break;
            }
            index++;
        }
    }
    #endif
    if(account_id_db==0)
    {
        closeSocket();
        return false;
    }
    account_id_db=0;
    #ifdef DEBUG_MESSAGE_CLIENT_COMPLEXITY_LINEARE
    if(character_id!=0)
        normalOutput("Disconnected client");
    #endif
    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    /// \warning global clear from client call?
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    GlobalServerData::serverPrivateVariables.db_login->clear();
    GlobalServerData::serverPrivateVariables.db_base->clear();
    #endif
    GlobalServerData::serverPrivateVariables.db_common->clear();
    GlobalServerData::serverPrivateVariables.db_server->clear();
    #elif CATCHCHALLENGER_DB_BLACKHOLE
    #elif CATCHCHALLENGER_DB_FILE
    #else
    #error Define what do here
    #endif
    #ifndef CATCHCHALLENGER_SERVER
    isConnected=false;
    /*if(socket!=NULL)
    {
        socket->disconnectFromHost();
        socket=NULL;
    }*/
    #endif
    #ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
    /*if(stat==ClientStat::LoggedStatClient)
    {
        done into ClientList::remove(const Client &client)
         * unsigned int index=0;
        while(index<stat_client_list.size())
        {
            const Client * const client=stat_client_list.at(index);
            if(this==client)
            {
                stat_client_list.erase(stat_client_list.begin()+index);
                break;
            }
            index++;
        }
    }*/
    #endif

    if(stat==ClientStat::CharacterSelecting)
    {
        stat=ClientStat::CharacterSelected;//to block the new connection util th destructor is invocked
        unregisterCharacterId_db();
        //simplifiedIdList.push_back(public_and_private_informations.public_informations.simplifiedId);
        #ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
        if(character_id_db==0)
            std::cerr << "character_id_db==0, set it before to correctly unload to master" << std::endl;
        else
            LinkToMaster::linkToMaster->characterDisconnected(character_id_db);
        #endif
    }
    else if(stat==ClientStat::CharacterSelected)
    {
        #ifdef CATCHCHALLENGER_DB_FILE
        #ifdef CATCHCHALLENGER_CACHE_HPS
        //Persist character state before any disconnect-time cleanup wipes it.
        saveCharacterFiles();
        #endif
        #endif
        //const std::string &character_id_string=std::to_string(character_id_db);
        //Save position BEFORE removeClientOnMap() runs: that function resets
        //this->mapIndex to 65535 (see ClientLocalBroadcast.cpp), which would
        //then make the `if(mapIndex<65535) savePosition();` check near the end
        //of this function silently skip the write.
        #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
        if(mapIndex<65535)
        {
            if(isInFight())
                saveCurrentMonsterStat();
            savePosition();
        }
        #endif
        if(mapIndex<65535)
            removeClientOnMap(MapVisibilityAlgorithm::flat_map_list[mapIndex]);
        /*        if(!vectorremoveOne(clientBroadCastList,this))
            std::cout << "Client::disconnectClient(): vectorremoveOne(clientBroadCastList,this)" << std::endl;*/
        if(GlobalServerData::serverSettings.sendPlayerNumber)
            GlobalServerData::serverPrivateVariables.player_updater->removeConnectedPlayer();
        //extraStop();
        tradeCanceled();
        battleCanceled();
        removeFromClan();
        //simplifiedIdList.push_back(public_and_private_informations.public_informations.simplifiedId);
        unregisterCharacterId_db();
        #ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
        LinkToMaster::linkToMaster->characterDisconnected(character_id_db);
        #endif
        //playerByPseudo.erase(public_and_private_informations.public_informations.pseudo); done by ClientList::remove(const Client &client)
        clanChangeWithoutDb(0);
        ClientList::list->remove(*this);
        /*playerByPseudo.erase(public_and_private_informations.public_informations.pseudo);
        playerById_db.erase(character_id_db);
        characterCreationDateList.erase(character_id_db);*/
        #ifndef CATCHCHALLENGER_SERVER
        leaveTheCityCapture();
        #endif
        const uint64_t &addTime=sFrom1970()-connectedSince;
        if(addTime>5)
        {
            #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
            GlobalServerData::serverPrivateVariables.preparedDBQueryCommon.db_query_played_time.asyncWrite({
                        std::to_string(addTime),
                        std::to_string(character_id_db)
                        });
            #ifdef CATCHCHALLENGER_CLASS_ALLINONESERVER
            GlobalServerData::serverPrivateVariables.preparedDBQueryCommon.db_query_update_server_time_played_time.asyncWrite({
                        std::to_string(addTime),
                        std::to_string(0),
                        std::to_string(character_id_db)
                        });
            #endif
            #elif CATCHCHALLENGER_DB_BLACKHOLE
            #elif CATCHCHALLENGER_DB_FILE
            #else
            #error Define what do here
            #endif
        }
        //save the monster
        if(isInFight())
            saveCurrentMonsterStat();
        if(mapIndex<65535)
            savePosition();
        //Release the per-character heap bitmaps (malloc'd in Client::parse and
        //selectCharacter). The Client object is POOLED and reused — ~Client
        //aborts under CATCHCHALLENGER_SERVER — so without freeing here they
        //leaked on every login (and lingered into the next occupant's slot).
        //free() (they are malloc'd, not new'd); done AFTER saveCharacterFiles()
        //and savePosition() have persisted them.
        if(public_and_private_informations.recipes!=NULL)
        {
            free(public_and_private_informations.recipes);
            public_and_private_informations.recipes=NULL;
        }
        if(public_and_private_informations.encyclopedia_monster!=NULL)
        {
            free(public_and_private_informations.encyclopedia_monster);
            public_and_private_informations.encyclopedia_monster=NULL;
        }
        if(public_and_private_informations.encyclopedia_item!=NULL)
        {
            free(public_and_private_informations.encyclopedia_item);
            public_and_private_informations.encyclopedia_item=NULL;
        }
        mapIndex=65535;
        character_id_db=0;
        stat=ClientStat::None;
    }

    #ifdef DEBUG_MESSAGE_CLIENT_COMPLEXITY_LINEARE
    if(character_id!=0)
        normalOutput("Disconnected client done");
    #endif

    return true;
}

//input/ouput layer
void Client::errorParsingLayer(const std::string &error)
{
    errorOutput(error);
    //A parse-layer failure is the one kick path whose socket was never closed:
    //disconnectClient() defers closeSocket() to the caller ("done into above
    //layer"), the stat==None branch self-closes, but the CharacterSelected
    //branch does not, and the CLI epoll loop only releases a connection on
    //EPOLLRDHUP/HUP or isValid()==false (infd==-1). Without this close the
    //KICKED client's fd stayed open forever — a zombie that still held its
    //connection slot (and the fd) until the remote side chose to disconnect:
    //a remote slot/file-descriptor exhaustion vector. The stat==None kick path
    //already re-closes after disconnectClient() for exactly this reason.
    closeSocket();
}

void Client::messageParsingLayer(const std::string &message) const
{
    normalOutput(message);
}

//* do the message by the general broadcast */
void Client::errorOutput(const std::string &errorString)
{
    if(stat==ClientStat::None)
    {
        #ifdef CATCHCHALLENGER_SOLO
        std::cerr << headerOutput() << "Kicked when stat==ClientStat::None by: " << sanitizeUtf8String(errorString) << std::endl;//silent if protocol not passed, to not flood the log if other client like http client (browser) is connected
        #endif
        disconnectClient();//include closeSocket();, but do it again:
        closeSocket();
        return;
    }
    if(stat==ClientStat::CharacterSelected)
        sendSystemMessage(public_and_private_informations.public_informations.pseudo+" have been kicked from server, have try hack",false);

    std::cerr << headerOutput() << "Kicked by: " << sanitizeUtf8String(errorString) << std::endl;
    disconnectClient();
}

void Client::kick()
{
    std::cerr << headerOutput() << "kicked()" << std::endl;
    disconnectClient();
}

std::string Client::headerOutput() const
{
    if(!public_and_private_informations.public_informations.pseudo.empty())
    {
        if(GlobalServerData::serverSettings.anonymous)
            return std::to_string(character_id_db)+": ";
        else
            return sanitizeUtf8String(public_and_private_informations.public_informations.pseudo)+": ";
    }
    else
    {
        #ifndef CATCHCHALLENGER_SERVER
        /*std::string ip;
        if(socket==NULL)
            ip="unknown";
        else
        {
            QHostAddress hostAddress=socket->peerAddress();
            if(hostAddress==QHostAddress::LocalHost || hostAddress==QHostAddress::LocalHostIPv6)
                ip="localhost:"+std::to_string(socket->peerPort());
            else if(hostAddress==QHostAddress::Null || hostAddress==QHostAddress::Any || hostAddress==QHostAddress::AnyIPv4 || hostAddress==QHostAddress::AnyIPv6 || hostAddress==QHostAddress::Broadcast)
                ip="internal";
            else
                ip=hostAddress.toString().toStdString()+":"+std::to_string(socket->peerPort());
        }
        return ip+": ";*/
        return "";
        #else
        std::string ip;
        if(socketString==NULL)
            ip="";
        else
            ip=socketString;
        return ip+": ";
        #endif
    }
}

void Client::normalOutput(const std::string &message) const
{
    std::cout << headerOutput() << sanitizeUtf8String(message) << std::endl;
}

std::string Client::getPseudo() const
{
    return public_and_private_informations.public_informations.pseudo;
}

void Client::dropAllClients()
{
    ProtocolParsingBase::tempBigBufferForOutput[0x00]=0x65;
    sendRawBlock(ProtocolParsingBase::tempBigBufferForOutput,0x01);
}

void Client::dropAllBorderClients()
{
    std::cerr << "seam buggy function, see client/libcatchchallenger/Api_protocol_message.cpp" << std::endl;
    abort();
    ProtocolParsingBase::tempBigBufferForOutput[0x00]=0x67;
    sendRawBlock(ProtocolParsingBase::tempBigBufferForOutput,0x01);
}

#ifndef CATCHCHALLENGER_SERVER
/*void Client::fake_receive_data(std::vector<char> data)
{
    fake_send_received_data(data);
}*/
#endif

void Client::parseIncommingData()
{
    ProtocolParsingInputOutput::parseIncommingData();
}

void Client::errorFightEngine(const std::string &error)
{
    errorOutput(error);
}

void Client::messageFightEngine(const std::string &message) const
{
    normalOutput(message);
}

#ifdef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
char *Client::addAuthGetToken(const uint32_t &characterId, const uint32_t &accountIdRequester)
{
    if(characterId==0)
        std::cerr << "Client::addAuthGetToken() call with characterId=0" << std::endl;
    TokenAuth newEntry;
    newEntry.characterId=characterId;
    newEntry.accountIdRequester=accountIdRequester;
    newEntry.createTime=sFrom1970();
    newEntry.token=new char[CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER];
    const int &returnedSize=static_cast<int32_t>(fread(newEntry.token,1,CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER,BaseServerLogin::fpRandomFile));
    if(returnedSize!=CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER)
    {
        std::cerr << "sizeof(newEntry.token) don't match with random size: " << returnedSize << std::endl;
        delete[] newEntry.token;
        return NULL;
    }
    tokenAuthList.push_back(newEntry);

    if(tokenAuthList.size()>50)
    {
        LinkToMaster::linkToMaster->characterDisconnected(tokenAuthList.at(0).characterId);
        tokenAuthList.erase(tokenAuthList.begin());
    }
    return newEntry.token;
}

#ifndef CATCHCHALLENGER_DB_FILE
uint32_t Client::getMonsterId(bool * const ok)
{
    if(GlobalServerData::serverPrivateVariables.maxMonsterId.size()==0)
    {
        if(ok!=NULL)
            *ok=false;
        return 0;
    }
    if(ok!=NULL)
        *ok=true;
    const uint32_t monsterId=GlobalServerData::serverPrivateVariables.maxMonsterId.front();
    GlobalServerData::serverPrivateVariables.maxMonsterId.erase(GlobalServerData::serverPrivateVariables.maxMonsterId.begin());
    if(GlobalServerData::serverPrivateVariables.maxMonsterId.size()<CATCHCHALLENGER_SERVER_MINIDBLOCK)
        LinkToMaster::linkToMaster->askMoreMaxMonsterId();
    return monsterId;
}
#endif

uint32_t Client::getMaxClanId(bool * const ok)
{
    if(GlobalServerData::serverPrivateVariables.maxClanId.size()==0)
    {
        if(ok!=NULL)
            *ok=false;
        return 0;
    }
    if(ok!=NULL)
        *ok=true;
    const uint32_t clanId=GlobalServerData::serverPrivateVariables.maxClanId.front();
    GlobalServerData::serverPrivateVariables.maxClanId.erase(GlobalServerData::serverPrivateVariables.maxClanId.begin());
    if(GlobalServerData::serverPrivateVariables.maxClanId.size()<CATCHCHALLENGER_SERVER_MINCLANIDBLOCK)
        LinkToMaster::linkToMaster->askMoreMaxClanId();
    return clanId;
}
#else
#ifndef CATCHCHALLENGER_DB_FILE
uint32_t Client::getMonsterId(bool * const ok)
{
    *ok=true;
    const uint32_t monsterId=GlobalServerData::serverPrivateVariables.maxMonsterId;
    GlobalServerData::serverPrivateVariables.maxMonsterId++;
    return monsterId;
}
#endif

uint32_t Client::getMaxClanId(bool * const ok)
{
    *ok=true;
    const uint32_t clanId=GlobalServerData::serverPrivateVariables.maxClanId;
    GlobalServerData::serverPrivateVariables.maxClanId++;
    return clanId;
}
#endif

bool Client::characterConnected_db(const uint32_t &characterId_db)
{
    return GlobalServerData::serverPrivateVariables.playerById_db.find(characterId_db)!=GlobalServerData::serverPrivateVariables.playerById_db.cend();
}

bool Client::fixProfileIndex()
{
    const std::vector<ServerProfileInternal> &profiles=GlobalServerData::serverPrivateVariables.serverProfileInternalList;
    if(profileIndex<profiles.size() && profiles.at(profileIndex).valid)
        return true;
    unsigned int index=0;
    while(index<profiles.size() && !profiles.at(index).valid)
        index++;
    if(index>=profiles.size())
        return false;
    normalOutput("The start profile of the character is not into the datapack, replaced by the first one");
    profileIndex=static_cast<uint8_t>(index);
    return true;
}

//false (and the client refused with 0x03) when the character is already selecting or on this server
bool Client::registerCharacterId_db(const uint8_t &query_id,const uint32_t &characterId)
{
    std::unordered_map<uint32_t,PLAYER_INDEX_FOR_CONNECTED> &playerById_db=GlobalServerData::serverPrivateVariables.playerById_db;
    if(playerById_db.find(characterId)!=playerById_db.cend())
    {
        characterSelectionIsWrong(query_id,0x03,"Already logged");
        return false;
    }
    playerById_db[characterId]=index_connected_player;
    return true;
}

//only our own entry: a select refused with "Already logged" must not drop the connected one
void Client::unregisterCharacterId_db()
{
    std::unordered_map<uint32_t,PLAYER_INDEX_FOR_CONNECTED> &playerById_db=GlobalServerData::serverPrivateVariables.playerById_db;
    const std::unordered_map<uint32_t,PLAYER_INDEX_FOR_CONNECTED>::const_iterator it=playerById_db.find(character_id_db);
    if(it!=playerById_db.cend() && it->second==index_connected_player)
        playerById_db.erase(it);
}

void Client::disconnectClientById_db(const uint32_t &characterId_db)
{
    if(GlobalServerData::serverPrivateVariables.playerById_db.find(characterId_db)!=GlobalServerData::serverPrivateVariables.playerById_db.cend())
    {
        const PLAYER_INDEX_FOR_CONNECTED &index=GlobalServerData::serverPrivateVariables.playerById_db.at(characterId_db);
        if(!ClientList::list->isNull(index))
            ClientList::list->rw(index).disconnectClient();
    }
}

bool Client::haveBeatBot(const CATCHCHALLENGER_TYPE_MAPID &mapId,const CATCHCHALLENGER_TYPE_BOTID &botId) const
{
    if(public_and_private_informations.mapData.find(mapId)==public_and_private_informations.mapData.cend())
        return false;
    const Player_private_and_public_informations_Map &tempMapData=public_and_private_informations.mapData.at(mapId);
    if(tempMapData.bots_beaten.find(botId)==tempMapData.bots_beaten.cend())
        return false;
    return true;
}

#ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
void Client::askStatClient(const uint8_t &query_id,const char *rawdata)
{
    #if defined(CATCHCHALLENGER_DB_MYSQL) || defined(CATCHCHALLENGER_DB_POSTGRESQL) || defined(CATCHCHALLENGER_DB_SQLITE)
    #ifdef CATCHCHALLENGER_HARDENED
    if(PreparedDBQueryLogin::db_query_login.empty())
    {
        errorParsingLayer("askLogin() Query login is empty, bug");
        return;
    }
    #endif
    #elif CATCHCHALLENGER_DB_BLACKHOLE
    #elif CATCHCHALLENGER_DB_FILE
    #else
    #error Define what do here
    #endif

    #ifdef CATCHCHALLENGER_HARDENED
    std::vector<char> tempAddedToken;
    std::vector<char> secretTokenBinary;
    #endif
    {
        int32_t tokenForAuthIndex=0;
        while((uint32_t)tokenForAuthIndex<BaseServerLogin::tokenForAuthSize)
        {
            const BaseServerLogin::TokenLink &tokenLink=BaseServerLogin::tokenForAuth[tokenForAuthIndex];
            if(tokenLink.client==this)
            {
                //append the token
                memcpy(Client::private_token_statclient+CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER,tokenLink.value,CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER);

                #ifdef CATCHCHALLENGER_HARDENED
                secretTokenBinary.resize(CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER);
                memcpy(secretTokenBinary.data(),tokenLink.value,CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER);
                tempAddedToken.resize(CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER);
                memcpy(tempAddedToken.data(),tokenLink.value,CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER);
                if(secretTokenBinary.size()!=(CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER))
                {
                    std::cerr << "secretTokenBinary.size()!=(CATCHCHALLENGER_HASH_SIZE+CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER)" << std::endl;
                    abort();
                }
                #endif
                CatchChallenger::Hash ctx;
                ctx.update(Client::private_token_statclient,CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER+CATCHCHALLENGER_TOKENSIZE_CONNECTGAMESERVER);
                ctx.final(reinterpret_cast<unsigned char *>(ProtocolParsingBase::tempBigBufferForOutput));

                BaseServerLogin::tokenForAuthSize--;
                //see to do with SIMD
                if(BaseServerLogin::tokenForAuthSize>0)
                {
                    while((uint32_t)tokenForAuthIndex<BaseServerLogin::tokenForAuthSize)
                    {
                        BaseServerLogin::tokenForAuth[tokenForAuthIndex]=BaseServerLogin::tokenForAuth[tokenForAuthIndex+1];
                        tokenForAuthIndex++;
                    }
                    //don't work:memmove(BaseServerLogin::tokenForAuth+index*sizeof(TokenLink),BaseServerLogin::tokenForAuth+index*sizeof(TokenLink)+sizeof(TokenLink),sizeof(TokenLink)*(BaseServerLogin::tokenForAuthSize-index));
                    #ifdef CATCHCHALLENGER_HARDENED
                    if(BaseServerLogin::tokenForAuth[0].client==NULL)
                        abort();
                    #endif
                }
                tokenForAuthIndex--;
                break;
            }
            tokenForAuthIndex++;
        }
        if(tokenForAuthIndex>=(int32_t)BaseServerLogin::tokenForAuthSize)
        {
            removeFromQueryReceived(query_id);//all list dropped at client destruction
            ProtocolParsingBase::tempBigBufferForOutput[0x00]=CATCHCHALLENGER_PROTOCOL_REPLY_SERVER_TO_CLIENT;
            ProtocolParsingBase::tempBigBufferForOutput[0x01]=query_id;
            ProtocolParsingBase::tempBigBufferForOutput[0x02]=0x02;
            internalSendRawSmallPacket(reinterpret_cast<char *>(ProtocolParsingBase::tempBigBufferForOutput),3);
            errorParsingLayer("No temp auth token found");
            return;
        }
    }
    if(memcmp(ProtocolParsingBase::tempBigBufferForOutput,rawdata,CATCHCHALLENGER_HASH_SIZE)!=0)
    {
        removeFromQueryReceived(query_id);//all list dropped at client destruction
        ProtocolParsingBase::tempBigBufferForOutput[0x00]=CATCHCHALLENGER_PROTOCOL_REPLY_SERVER_TO_CLIENT;
        ProtocolParsingBase::tempBigBufferForOutput[0x01]=query_id;
        ProtocolParsingBase::tempBigBufferForOutput[0x02]=0x02;
        internalSendRawSmallPacket(reinterpret_cast<char *>(ProtocolParsingBase::tempBigBufferForOutput),3);
        #ifdef CATCHCHALLENGER_HARDENED
        errorParsingLayer("Password wrong: "+
                     binarytoHexa(secretTokenBinary)+
                     " + token "+
                     binarytoHexa(tempAddedToken)+
                     " = "+
                     " hashedToken: "+
                     binarytoHexa(ProtocolParsingBase::tempBigBufferForOutput,CATCHCHALLENGER_HASH_SIZE)+
                     "sended pass + token: "+
                     binarytoHexa(rawdata,CATCHCHALLENGER_HASH_SIZE)
                     );
        #else
        errorParsingLayer("Password wrong: "+
                     binarytoHexa(rawdata,CATCHCHALLENGER_HASH_SIZE)
                     );
        #endif
        return;
    }
    else
    {
        removeFromQueryReceived(query_id);//all list dropped at client destruction
        ProtocolParsingBase::tempBigBufferForOutput[0x00]=CATCHCHALLENGER_PROTOCOL_REPLY_SERVER_TO_CLIENT;
        ProtocolParsingBase::tempBigBufferForOutput[0x01]=query_id;
        ProtocolParsingBase::tempBigBufferForOutput[0x02]=0x01;
        internalSendRawSmallPacket(reinterpret_cast<char *>(ProtocolParsingBase::tempBigBufferForOutput),3);
        internalSendRawSmallPacket((char *)Client::protocolMessageLogicalGroupAndServerList,Client::protocolMessageLogicalGroupAndServerListSize);

        //stat_client=true;
        //flags|=0x08;->just listen

        stat=ClientStat::LoggedStatClient;
    }
}
#endif

void Client::breakNeedMoreData()
{
    if(stat==Client::None)
    {
        disconnectClient();
        return;
    }
    #ifdef CATCHCHALLENGER_HARDENED
    //std::cerr << "Break due to need more in parse data" << std::endl;
    #endif
}

//Client::sendPing() can be call by another function using the buffer like MapVisibilityAlgorithm::purgeBuffer(), then use their own
void Client::sendPing()
{
    if(queryIdPoolSize==0)
    {
        errorOutput("Sorry, no free query number to send this query of teleportation");
        return;
    }

    if(pingInProgress<255)
        pingInProgress++;

    //send the network reply
    char buffer[2];//Client::sendPing() can be call by another function using the buffer like MapVisibilityAlgorithm::purgeBuffer(), then use their own
    buffer[0x00]=0xE3;
    buffer[0x01]=queryIdPool[queryIdPoolSize-1];
    registerOutputQuery(queryIdPool[queryIdPoolSize-1],0xE3);

    sendRawBlock(buffer,sizeof(buffer));

    queryIdPoolSize--;
}

size_t Client::sendPing(char * output)
{
    if(queryIdPoolSize==0)
    {
        errorOutput("Sorry, no free query number to send this query of teleportation");
        return 0;
    }

    if(pingInProgress<255)
        pingInProgress++;

    //send the network reply
    output[0x00]=0xE3;
    output[0x01]=queryIdPool[queryIdPoolSize-1];
    registerOutputQuery(queryIdPool[queryIdPoolSize-1],0xE3);

    queryIdPoolSize--;
    return 2;
}

uint8_t Client::pingCountInProgress() const
{
    return pingInProgress;
}

#ifdef CATCHCHALLENGER_DB_FILE
#ifdef CATCHCHALLENGER_CACHE_HPS
void Client::serialize(CcDbOutputBuffer& buf) const {
    /// \warning use dictionary
    /// This is the non-map-linked part of the character, stored in
    /// database/common/characters/{pseudo_hex}. Map-linked data (mapData, quests)
    /// lives in database/server/characters/{pseudo_hex} and is handled by
    /// serializeServerPart/parseServerPart.

    buf << character_id_db;
    std::string recipesS;
    if(public_and_private_informations.recipes!=nullptr)
        recipesS=std::string(public_and_private_informations.recipes,CommonDatapack::commonDatapack.get_craftingRecipesMaxId()/8+1);
    std::string encyclopedia_monsterS;
    if(public_and_private_informations.encyclopedia_monster!=nullptr)
        encyclopedia_monsterS=std::string(public_and_private_informations.encyclopedia_monster,CommonDatapack::commonDatapack.get_monstersMaxId()/8+1);
    std::string encyclopedia_itemS;
    if(public_and_private_informations.encyclopedia_item!=nullptr)
        //save the FULL bitmap (sized by max item id, see the alloc below) — using
        //get_items_size() here truncated the high-id encyclopedia bits on save.
        encyclopedia_itemS=std::string(public_and_private_informations.encyclopedia_item,CommonDatapack::commonDatapack.get_itemMaxId()/8+1);

    buf << public_and_private_informations.public_informations << public_and_private_informations.cash << recipesS
        << public_and_private_informations.monsters << public_and_private_informations.warehouse_monsters << encyclopedia_monsterS << encyclopedia_itemS
        << public_and_private_informations.repel_step << public_and_private_informations.clan_leader << public_and_private_informations.clan
        << public_and_private_informations.reputation
        << public_and_private_informations.items;
    buf << public_and_private_informations.allow_create_clan;

    //ableToFight/wildMonsters/botFightMonsters/stepFight/selectedMonster/
    //doTurnIfChangeOfMonster live in CommonFightEngine and are dynamic mid-fight
    //state - meaningless for a disconnected player. They are reset by the
    //CommonFightEngine ctor (resetAll) on every new Client, so they are never
    //serialised. Same applies to queryIdPool, botFight and isInCityCapture.
    buf << randomIndex << randomSize << number_of_character;
    buf << questsDrop << connectedSince << profileIndex;

    CATCHCHALLENGER_TYPE_MAPID map_file_database_id=0;
    CATCHCHALLENGER_TYPE_MAPID rescue_map_file_database_id=0;
    CATCHCHALLENGER_TYPE_MAPID unvalidated_rescue_map_file_database_id=0;
    map_file_database_id=MapVisibilityAlgorithm::flat_map_list.at(map_entry.mapIndex).id_db;
    rescue_map_file_database_id=MapVisibilityAlgorithm::flat_map_list.at(rescue.mapIndex).id_db;
    unvalidated_rescue_map_file_database_id=MapVisibilityAlgorithm::flat_map_list.at(unvalidated_rescue.mapIndex).id_db;
    buf << map_file_database_id << map_entry.x << map_entry.y << (uint8_t)map_entry.orientation;
    buf << rescue_map_file_database_id << rescue.x << rescue.y << (uint8_t)rescue.orientation;
    buf << unvalidated_rescue_map_file_database_id << unvalidated_rescue.x << unvalidated_rescue.y << (uint8_t)unvalidated_rescue.orientation;

    CATCHCHALLENGER_TYPE_MAPID map_id=0;
    map_id=MapVisibilityAlgorithm::flat_map_list.at(mapIndex).id_db;
    buf << map_id << x << y << (uint8_t)last_direction;
}

void Client::parse(CcDbInputBuffer& buf) {
    /// \warning use dictionary

    uint32_t temp_character_id=character_id_db;
    buf >> temp_character_id;
    std::string recipesS;
    std::string encyclopedia_monsterS;
    std::string encyclopedia_itemS;
    buf >> public_and_private_informations.public_informations >> public_and_private_informations.cash
        >> recipesS >> public_and_private_informations.monsters >> public_and_private_informations.warehouse_monsters
        >> encyclopedia_monsterS >> encyclopedia_itemS
        >> public_and_private_informations.repel_step >> public_and_private_informations.clan_leader >> public_and_private_informations.clan;
    buf >> public_and_private_informations.reputation >> public_and_private_informations.items;
    buf >> public_and_private_informations.allow_create_clan;
    public_and_private_informations.recipes=(char *)malloc(CommonDatapack::commonDatapack.get_craftingRecipesMaxId()/8+1);
    memset(public_and_private_informations.recipes,0x00,CommonDatapack::commonDatapack.get_craftingRecipesMaxId()/8+1);
    size_t min=CommonDatapack::commonDatapack.get_craftingRecipesMaxId()/8+1;
    if(min>recipesS.size())
        min=recipesS.size();
    memcpy(public_and_private_informations.recipes,recipesS.data(),min);
    public_and_private_informations.encyclopedia_monster=(char *)malloc(CommonDatapack::commonDatapack.get_monstersMaxId()/8+1);
    memset(public_and_private_informations.encyclopedia_monster,0x00,CommonDatapack::commonDatapack.get_monstersMaxId()/8+1);
    min=CommonDatapack::commonDatapack.get_monstersMaxId()/8+1;
    if(min>encyclopedia_monsterS.size())
        min=encyclopedia_monsterS.size();
    memcpy(public_and_private_informations.encyclopedia_monster,encyclopedia_monsterS.data(),min);
    //encyclopedia_item is a BITMAP indexed by item ID (bit set at item.id/8 in
    //LocalClientHandlerObject/SelectCharCommon, serialized as itemMaxId/8+1 in
    //ClientHeavyLoadSelectCharFinal). It MUST be sized by the MAX item id, not the
    //item COUNT: with sparse ids (itemMaxId>items_size, e.g. the gba2cc maincodes)
    //get_items_size() under-allocated, causing a heap over-read at serialization
    //(walking into the freed character ifstream buffer -> UAF + client info-leak)
    //and a heap over-WRITE when a high-id item's bit is set. Mirror recipes /
    //encyclopedia_monster, which correctly use their *MaxId.
    public_and_private_informations.encyclopedia_item=(char *)malloc(CommonDatapack::commonDatapack.get_itemMaxId()/8+1);
    memset(public_and_private_informations.encyclopedia_item,0x00,CommonDatapack::commonDatapack.get_itemMaxId()/8+1);
    min=CommonDatapack::commonDatapack.get_itemMaxId()/8+1;
    if(min>encyclopedia_itemS.size())
        min=encyclopedia_itemS.size();
    memcpy(public_and_private_informations.encyclopedia_item,encyclopedia_itemS.data(),min);

    //ableToFight/wildMonsters/botFightMonsters/stepFight/selectedMonster/
    //doTurnIfChangeOfMonster are dynamic CommonFightEngine state - already reset
    //by its ctor on this Client, so we don't read them from disk.
    buf >> randomIndex >> randomSize >> number_of_character;
    buf >> questsDrop >> connectedSince >> profileIndex;
    //queryIdPool is runtime-only, initialize full pool
    queryIdPoolSize=0;
    for(uint8_t i=0;i<CATCHCHALLENGER_MAXPROTOCOLQUERY;i++)
        queryIdPoolPush(i);
    //botFight and isInCityCapture are runtime-only and not serialised

    parsePosition(buf,map_entry);
    parsePosition(buf,rescue);
    parsePosition(buf,unvalidated_rescue);
    CATCHCHALLENGER_TYPE_MAPID map_id=0;
    uint8_t temp_direction=0;
    buf >> map_id >> x >> y >> temp_direction;
    last_direction=(Direction)temp_direction;
    mapIndex=mapIndexFromDatabase(map_id,x,y);

    dropContentNotIntoDatapack();
    if(!fixProfileIndex())
    {
        mapIndex=65535;//no start point: refused by selectCharacter_return()
        return;
    }
    if(mapIndex==65535 && GlobalServerData::serverSettings.teleportIfMapNotFoundOrOutOfMap)
    {
        const ServerProfileInternal &profile=GlobalServerData::serverPrivateVariables.serverProfileInternalList.at(profileIndex);
        normalOutput("The map of the character is not into the datapack, go to the start point");
        mapIndex=profile.mapIndex;
        x=profile.x;
        y=profile.y;
        last_direction=static_cast<Direction>(profile.orientation);
    }
    usePlayerPositionIfNotFound(map_entry);
    usePlayerPositionIfNotFound(rescue);
    usePlayerPositionIfNotFound(unvalidated_rescue);
}

//65535 if this cell is not into the datapack (another mainDatapackCode, map changed)
CATCHCHALLENGER_TYPE_MAPID Client::mapIndexFromDatabase(const CATCHCHALLENGER_TYPE_MAPID &databaseId,const uint8_t &x,const uint8_t &y)
{
    if(databaseId>=DictionaryServer::dictionary_map_database_to_internal.size())
        return 65535;
    const CATCHCHALLENGER_TYPE_MAPID index=DictionaryServer::dictionary_map_database_to_internal.at(databaseId);
    if(index>=MapVisibilityAlgorithm::flat_map_list.size())
        return 65535;
    const MapVisibilityAlgorithm &map=MapVisibilityAlgorithm::flat_map_list.at(index);
    if(x>=map.width || y>=map.height || !MoveOnTheMap::isWalkable(map,x,y))
        return 65535;
    return index;
}

void Client::parsePosition(CcDbInputBuffer& buf,PlayerOnMap &position)
{
    CATCHCHALLENGER_TYPE_MAPID databaseId=0;
    uint8_t orientation=0;
    buf >> databaseId >> position.x >> position.y >> orientation;
    position.orientation=static_cast<Orientation>(orientation);
    position.mapIndex=mapIndexFromDatabase(databaseId,position.x,position.y);
}

void Client::usePlayerPositionIfNotFound(PlayerOnMap &position) const
{
    if(position.mapIndex==65535)
    {
        position.mapIndex=mapIndex;
        position.x=x;
        position.y=y;
        position.orientation=Orientation_bottom;
    }
}

//same rules as loadMonsters_DatabaseReturn_to_PlayerMonster(), the character can come from another datapack
bool Client::monsterIsIntoDatapack(const PlayerMonster &monster)
{
    const CommonDatapack &datapack=CommonDatapack::commonDatapack;
    if(!datapack.has_monster(monster.monster) || monster.level<1 || monster.level>CATCHCHALLENGER_MONSTER_LEVEL_MAX ||
            monster.level>datapack.get_levelToXp(datapack.get_monster(monster.monster)).size())
        return false;
    unsigned int index=0;
    while(index<monster.skills.size())
    {
        const PlayerMonster::PlayerSkill &skill=monster.skills.at(index);
        if(!datapack.has_monsterSkill(skill.skill) || skill.level<1 || skill.level>datapack.get_monsterSkill(skill.skill).level.size())
            return false;
        index++;
    }
    return true;
}

void Client::dropMonstersNotIntoDatapack(std::vector<PlayerMonster> &monsters) const
{
    const CommonDatapack &datapack=CommonDatapack::commonDatapack;
    unsigned int index=0;
    while(index<monsters.size())
    {
        PlayerMonster &monster=monsters.at(index);
        if(!monsterIsIntoDatapack(monster))
        {
            normalOutput("monster "+std::to_string(monster.monster)+" is not into the datapack, dropped");
            monsters.erase(monsters.begin()+index);
        }
        else
        {
            unsigned int buffIndex=0;
            while(buffIndex<monster.buffs.size())
            {
                const PlayerBuff &buff=monster.buffs.at(buffIndex);
                if(!datapack.has_monsterBuff(buff.buff) || buff.level<1 || buff.level>datapack.get_monsterBuff(buff.buff).level.size())
                    monster.buffs.erase(monster.buffs.begin()+buffIndex);
                else
                    buffIndex++;
            }
            const uint32_t maxHp=CommonFightEngine::getStat(datapack.get_monster(monster.monster),monster.level).hp;
            if(monster.hp>maxHp)
                monster.hp=maxHp;
            index++;
        }
    }
}

void Client::dropContentNotIntoDatapack()
{
    const CommonDatapack &datapack=CommonDatapack::commonDatapack;
    if(public_and_private_informations.public_informations.skinId>=GlobalServerData::serverPrivateVariables.skinList.size())
        public_and_private_informations.public_informations.skinId=0;
    dropMonstersNotIntoDatapack(public_and_private_informations.monsters);
    dropMonstersNotIntoDatapack(public_and_private_informations.warehouse_monsters);
    std::map<CATCHCHALLENGER_TYPE_ITEM,CATCHCHALLENGER_TYPE_ITEM_QUANTITY>::iterator item=public_and_private_informations.items.begin();
    while(item!=public_and_private_informations.items.end())
    {
        if(datapack.has_item(item->first))
            ++item;
        else
        {
            normalOutput("item "+std::to_string(item->first)+" is not into the datapack, dropped");
            item=public_and_private_informations.items.erase(item);
        }
    }
    std::map<uint8_t,PlayerReputation>::iterator reputation=public_and_private_informations.reputation.begin();
    while(reputation!=public_and_private_informations.reputation.end())
    {
        bool found=reputation->first<datapack.get_reputation().size();
        if(found)
        {
            const Reputation &rule=datapack.get_reputation().at(reputation->first);
            const int level=reputation->second.level;
            if(level>=0)
                found=static_cast<unsigned int>(level)<rule.reputation_positive.size();
            else
                found=static_cast<unsigned int>(-level)<=rule.reputation_negative.size();
        }
        if(found)
            ++reputation;
        else
            reputation=public_and_private_informations.reputation.erase(reputation);
    }
}

void Client::serializeServerPart(CcDbOutputBuffer& buf) const {
    //Per-map data (Player_private_and_public_informations_Map) and quests.
    //Keys of mapData are internal mapIndex at runtime; convert to db_id on disk.
    const std::map<CATCHCHALLENGER_TYPE_MAPID,Player_private_and_public_informations_Map> &mapData=public_and_private_informations.mapData;
    size_t mapDataCount=mapData.size();
    buf << mapDataCount;
    for(const std::pair<const CATCHCHALLENGER_TYPE_MAPID,Player_private_and_public_informations_Map> &entry : mapData)
    {
        const CATCHCHALLENGER_TYPE_MAPID internalId=entry.first;
        if(internalId>=MapVisibilityAlgorithm::flat_map_list.size())
        {
            std::cerr << "serializeServerPart mapData internalId out of range " << __FILE__ << ":" << __LINE__ << std::endl;
            abort();
        }
        const uint32_t db_id=MapVisibilityAlgorithm::flat_map_list.at(internalId).id_db;
        buf << db_id << entry.second;
    }
    buf << public_and_private_informations.quests;
}

void Client::parseServerPart(CcDbInputBuffer& buf) {
    std::map<CATCHCHALLENGER_TYPE_MAPID,Player_private_and_public_informations_Map> &mapData=public_and_private_informations.mapData;
    mapData.clear();
    size_t mapDataCount=0;
    buf >> mapDataCount;
    for(size_t i=0;i<mapDataCount;i++)
    {
        uint32_t db_id=0;
        Player_private_and_public_informations_Map value;
        buf >> db_id >> value;
        CATCHCHALLENGER_TYPE_MAPID internalId=65535;
        if(db_id<DictionaryServer::dictionary_map_database_to_internal.size())
            internalId=DictionaryServer::dictionary_map_database_to_internal.at(db_id);
        if(internalId<MapVisibilityAlgorithm::flat_map_list.size())
        {
            std::map<std::pair<COORD_TYPE,COORD_TYPE>,PlayerPlant>::iterator plant=value.plants.begin();
            while(plant!=value.plants.end())
            {
                if(CommonDatapack::commonDatapack.has_plant(plant->second.plant))
                    ++plant;
                else
                    plant=value.plants.erase(plant);
            }
            mapData[internalId]=std::move(value);
        }
        else
            normalOutput("map "+std::to_string(db_id)+" of the character is not into the datapack, its progress is dropped");
    }
    buf >> public_and_private_informations.quests;
    std::map<CATCHCHALLENGER_TYPE_QUEST,PlayerQuest>::iterator quest=public_and_private_informations.quests.begin();
    while(quest!=public_and_private_informations.quests.end())
    {
        if(CommonDatapackServerSpec::commonDatapackServerSpec.has_quest(quest->first) &&
                quest->second.step<=CommonDatapackServerSpec::commonDatapackServerSpec.get_quest(quest->first).steps.size())
            ++quest;
        else
        {
            questsDrop.erase(static_cast<uint8_t>(quest->first));
            quest=public_and_private_informations.quests.erase(quest);
        }
    }
}

void Client::saveCharacterFiles() const {
    if(public_and_private_informations.public_informations.pseudo.empty())
    {
        std::cerr << "saveCharacterFiles called with empty pseudo " << __FILE__ << ":" << __LINE__ << std::endl;
        return;
    }
    const std::string hexa=binarytoHexa(
        public_and_private_informations.public_informations.pseudo.c_str(),
        (uint32_t)public_and_private_informations.public_informations.pseudo.size());
    {
        //Compose in memory (both DB modes), then persist: RAM store for
        //DB_INTERNAL_VARS, else whole-file write (routed through io_uring when
        //the server installed the ring writer, blocking fopen otherwise).
#ifdef CATCHCHALLENGER_DB_INTERNAL_VARS
        std::string _s;
        {
            hps::StringOutputBuffer out(_s);
            serialize(out);
            out.flush();
        }
#else
        std::ostringstream out_file;
        hps::to_stream(*this, out_file);
        const std::string _s=out_file.str();
#endif
#ifdef CATCHCHALLENGER_DB_INTERNAL_VARS
        CatchChallenger::dbInternalVarsStore[std::string("database/common/characters/")+hexa]=
            std::vector<uint8_t>(reinterpret_cast<const uint8_t *>(_s.data()),
                                 reinterpret_cast<const uint8_t *>(_s.data())+_s.size());
#else
        if(!FacilityLibGeneral::writeWholeFile(CATCHCHALLENGER_DB_FILE_PATH(std::string("database/common/characters/")+hexa),_s.data(),_s.size()))
        {
            std::cerr << "unable to open database/common/characters/"+hexa+" for write " << __FILE__ << ":" << __LINE__ << std::endl;
            return;
        }
#endif
    }
    {
#ifdef CATCHCHALLENGER_DB_INTERNAL_VARS
        std::string _s;
        {
            hps::StringOutputBuffer s(_s);
            serializeServerPart(s);
            s.flush();
        }
#else
        std::ostringstream out_file;
        hps::StreamOutputBuffer s(out_file);
        serializeServerPart(s);
        s.flush();
        const std::string _s=out_file.str();
#endif
#ifdef CATCHCHALLENGER_DB_INTERNAL_VARS
        CatchChallenger::dbInternalVarsStore[std::string("database/server/characters/")+hexa]=
            std::vector<uint8_t>(reinterpret_cast<const uint8_t *>(_s.data()),
                                 reinterpret_cast<const uint8_t *>(_s.data())+_s.size());
#else
        if(!FacilityLibGeneral::writeWholeFile(CATCHCHALLENGER_DB_FILE_PATH(std::string("database/server/characters/")+hexa),_s.data(),_s.size()))
        {
            std::cerr << "unable to open database/server/characters/"+hexa+" for write " << __FILE__ << ":" << __LINE__ << std::endl;
            return;
        }
#endif
    }
}

bool Client::loadCharacterServerFile() {
    if(public_and_private_informations.public_informations.pseudo.empty())
    {
        std::cerr << "loadCharacterServerFile called with empty pseudo " << __FILE__ << ":" << __LINE__ << std::endl;
        return false;
    }
    const std::string hexa=binarytoHexa(
        public_and_private_informations.public_informations.pseudo.c_str(),
        (uint32_t)public_and_private_informations.public_informations.pseudo.size());
#ifdef CATCHCHALLENGER_DB_INTERNAL_VARS
    if(CatchChallenger::dbInternalVarsStore.count(std::string("database/server/characters/")+hexa)==0)
        return false;
    const std::vector<uint8_t> &_d=CatchChallenger::dbInternalVarsStore.at(std::string("database/server/characters/")+hexa);
    //Empty record → treat as "no per-map state yet" (same guard as the
    //empty-file check on the disk path below).
    if(_d.empty())
        return false;
    const std::string in_data(reinterpret_cast<const char *>(_d.data()),_d.size());
    hps::StringInputBuffer s(in_data);
    parseServerPart(s);
    return true;
#else
    std::ifstream in_file(CATCHCHALLENGER_DB_FILE_PATH(std::string("database/server/characters/")+hexa), std::ifstream::binary);
    if(!in_file.good() || !in_file.is_open())
        return false;
    //Empty file → treat as "no per-map state yet". Without this check,
    //hps::StreamInputBuffer would parse from an uninitialized 64KB stack
    //buffer and walk garbage memory.
    in_file.seekg(0, std::ifstream::end);
    if(in_file.tellg()<=0)
        return false;
    in_file.seekg(0, std::ifstream::beg);
    hps::StreamInputBuffer s(in_file);
    parseServerPart(s);
    return true;
#endif
}
#endif
#endif
