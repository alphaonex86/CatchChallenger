#include "SoloBots.hpp"
#include "SoloBotTransport.hpp"
#include "Api_protocol_Qt.hpp"
#include "QtDatapackClientLoader.hpp"
#include "../../general/base/cpp11addition.hpp"
#include "../../server/base/ServerStructures.hpp"
#include "../../server/qt/InternalServer.hpp"
#include "../../tools/libbot/cli/BotDatapack.hpp"
#include "../../tools/libbot/cli/BotFleet.hpp"

#include <QDateTime>
#include <iostream>

using namespace CatchChallenger;

#define SOLOBOTS_MAX 2000
#define SOLOBOTS_TICK_MS 20

SoloBots *SoloBots::soloBots=nullptr;

namespace CatchChallenger {
/// \brief the client and its internal server already loaded everything
class SoloBotDatapack : public BotDatapack
{
public:
    bool loadBase(const std::string &datapackPath) override
    {
        (void)datapackPath;
        return true;
    }
    bool loadMainSub(const std::string &mainCode,const std::string &subCode) override
    {
        (void)mainCode;
        (void)subCode;
        return !mapList()->empty();
    }
    const std::vector<CommonMap> *mapList() const override
    {
        return &QtDatapackClientLoader::datapackLoader->get_mapList();
    }
    const std::string &lastError() const override
    {
        static const std::string error("the map list of the client is not loaded");
        return error;
    }
};
}

SoloBots::SoloBots(InternalServer * const server) :
    QObject(server),
    server(server),
    datapack(new SoloBotDatapack()),
    transportFactory(new SoloBotTransportFactory(server)),
    fleet(nullptr),
    timer()
{
    soloBots=this;
    BotFleetSettings settings;
    settings.port=0;
    settings.login="solobot";
    settings.pass="solobot";
    settings.minSessionSeconds=120;
    settings.maxSessionSeconds=360;
    settings.seed=static_cast<uint32_t>(QDateTime::currentMSecsSinceEpoch());
    fleet=new BotFleet(transportFactory,datapack,settings);
    //direct: the bots have to leave before the server deletes its clients
    if(!connect(server,&QtServer::try_stop_server,this,&SoloBots::stop,Qt::DirectConnection))
        std::cerr << "SoloBots: unable to follow the stop of the server" << std::endl;
    if(!connect(&timer,&QTimer::timeout,this,&SoloBots::tick))
        std::cerr << "SoloBots: unable to connect the timer, the bots will not play" << std::endl;
}

SoloBots::~SoloBots()
{
    stop();
    delete transportFactory;
    delete datapack;
    soloBots=nullptr;
}

void SoloBots::stop()
{
    timer.stop();
    if(fleet!=nullptr)
    {
        delete fleet;
        fleet=nullptr;
    }
}

void SoloBots::prepareServer(GameServerSettings &settings)
{
    settings.max_players=SOLOBOTS_MAX+99;//99: the LAN players
    settings.mapVisibility.simple.max=254;//all what the 8 bits player index of a map allows
}

void SoloBots::tick()
{
    if(fleet==nullptr)
        return;
    if(!fleet->tick(static_cast<uint64_t>(Api_protocol::queryClockMs())))
    {
        std::cerr << "SoloBots: stopped on transport error" << std::endl;
        stop();
    }
}

std::string SoloBots::addBots(const uint32_t &count)
{
    if(fleet==nullptr)
        return "The server is stopping";
    if(count>SOLOBOTS_MAX-fleet->size())
        return "Too many bots, "+std::to_string(SOLOBOTS_MAX-fleet->size())+" more allowed";
    fleet->addBots(count);
    if(!timer.isActive())
        timer.start(SOLOBOTS_TICK_MS);
    return std::to_string(count)+" bots are coming, "+std::to_string(fleet->size())+" in total";
}

std::string SoloBots::status() const
{
    if(fleet==nullptr)
        return "The server is stopping";
    const BotFleetStats stats=fleet->getStats();
    std::string text="Bots: "+std::to_string(stats.onMap)+"/"+std::to_string(fleet->size())+" playing"
            ", reconnects="+std::to_string(stats.reconnects)+
            " errors="+std::to_string(stats.errors)+
            " steps="+std::to_string(stats.steps)+
            " fights="+std::to_string(stats.fights)+
            " chats="+std::to_string(stats.chats)+
            " events="+std::to_string(stats.eventChanges);
    if(!fleet->getLastError().empty())
        text+=" last error: "+fleet->getLastError();
    return text;
}

std::string SoloBots::runCommand(const std::string &argument)
{
    InternalServer * const internalServer=InternalServer::internalServer;
    if(internalServer==nullptr || !internalServer->isListen())
        return "Bots are only for the solo game";
    if(argument.empty())
    {
        if(soloBots==nullptr)
            return "No bot, usage: /addbots 255";
        return soloBots->status();
    }
    bool ok=false;
    const uint32_t count=stringtouint32(argument,&ok);
    if(!ok || count==0)
        return "Usage: /addbots 255";
    if(soloBots==nullptr)
        new SoloBots(internalServer);//owned by the server
    return soloBots->addBots(count);
}

bool SoloBots::chatCommand(const std::string &text,Api_protocol_Qt * const client)
{
    const std::string command("/addbots");
    if(text!=command && text.compare(0,command.size()+1,command+" ")!=0)
        return false;
    std::string argument;
    if(text.size()>command.size())
        argument=text.substr(command.size()+1);
    const std::string answer=runCommand(argument);
    client->add_system_text(Chat_type_system,answer);
    client->new_system_text(Chat_type_system,answer);
    return true;
}
