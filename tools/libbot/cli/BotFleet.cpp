#include "BotFleet.hpp"

#include <iostream>

using namespace CatchChallenger;

//the server drops the oldest pending login above 50, see
//CATCHCHALLENGER_SERVER_MAXNOTLOGGEDCONNECTION
#define BOTFLEET_MAX_PENDING_LOGINS 24
#define BOTFLEET_LOGIN_TIMEOUT_MS 60000
#define BOTFLEET_RECONNECT_MS 3000

BotFleet::BotFleet(BotTransportFactory * const transportFactory,BotDatapack * const datapack,const BotFleetSettings &settings) :
    transportFactory(transportFactory),
    datapack(datapack),
    settings(settings),
    botSlots(),
    pendingLogins(0),
    randomCounter(settings.seed),
    neighbourhood(),
    stats(),
    lastError()
{
}

void BotFleet::addBots(const uint32_t &count)
{
    Slot slot;
    slot.bot=NULL;
    slot.connectMs=0;
    slot.deadlineMs=0;
    slot.onMap=false;
    slot.connectedOnce=false;
    botSlots.resize(botSlots.size()+count,slot);
}

uint32_t BotFleet::size() const
{
    return static_cast<uint32_t>(botSlots.size());
}

BotFleet::~BotFleet()
{
    size_t index=0;
    while(index<botSlots.size())
    {
        if(botSlots.at(index).bot!=NULL)
            delete botSlots.at(index).bot;
        index++;
    }
}

std::string BotFleet::pseudoOf(const uint32_t &number)
{
    static const char * const starts[]={"Bra","Kel","Mio","Tor","Lun","Sev","Dax","Niv","Ory","Pel","Ruk","Zan","Fio","Gal","Hes","Jun"};
    static const char * const ends[]={"do","ra","mir","lek","no","sha","vin","tus","ka","wen","ris","bel","zo","dan","mi","lor"};
    //the 256 names first, then the same ones with a number: always unique
    std::string pseudo=std::string(starts[number%16])+ends[(number/16+number)%16];
    if(number>=256)
        pseudo+=std::to_string(number/256);
    return pseudo;
}

const std::string &BotFleet::getLastError() const
{
    return lastError;
}

BotFleetStats BotFleet::getStats() const
{
    BotFleetStats total=stats;
    total.onMap=neighbourhood.onMap;
    size_t index=0;
    while(index<botSlots.size())
    {
        const BotPlayer * const bot=botSlots.at(index).bot;
        if(bot!=NULL)
        {
            total.steps+=bot->getSteps();
            total.fights+=bot->getFights();
            total.chats+=bot->getChats();
            total.eventChanges+=bot->getEventChanges();
        }
        index++;
    }
    return total;
}

void BotFleet::connectBot(const uint32_t &number,const uint64_t &nowMs)
{
    Slot &slot=botSlots[number];
    randomCounter=randomCounter*1103515245+12345+number;
    slot.bot=new BotPlayer(transportFactory->create(),datapack,neighbourhood,pseudoOf(number),randomCounter);
    slot.bot->setLabel("bot"+std::to_string(number));
    slot.bot->setIdentity(settings.login+std::to_string(number),settings.pass,settings.datapackPath);
    slot.deadlineMs=nowMs+BOTFLEET_LOGIN_TIMEOUT_MS;
    slot.onMap=false;
    pendingLogins++;
    slot.bot->connectToLoginServer(settings.host,settings.port);//a failure is seen by driveBot()
}

void BotFleet::removeBot(const uint32_t &number,const uint64_t &nowMs)
{
    Slot &slot=botSlots[number];
    stats.steps+=slot.bot->getSteps();
    stats.fights+=slot.bot->getFights();
    stats.chats+=slot.bot->getChats();
    stats.eventChanges+=slot.bot->getEventChanges();
    if(slot.onMap)
        neighbourhood.onMap--;
    else
        pendingLogins--;
    delete slot.bot;
    slot.bot=NULL;
    slot.onMap=false;
    slot.connectMs=nowMs+BOTFLEET_RECONNECT_MS;
}

void BotFleet::driveBot(const uint32_t &number,const uint64_t &nowMs)
{
    Slot &slot=botSlots[number];
    BotPlayer &bot=*slot.bot;
    BotTransport &transport=bot.getSocket();
    if(transport.isValid())
    {
        if(transport.isConnecting())
        {
            if(transport.canWrite())
                bot.socketWritable();
        }
        else
        {
            if(transport.canRead())
                bot.socketReadyRead();
            if(bot.wantWrite() && transport.canWrite() && !bot.flushOutput())
                std::cerr << "[" << bot.getLabel() << "] unable to send" << std::endl;
        }
    }
    if(bot.getPendingWork()!=CliApiClient::PendingWork_None)
        bot.runPendingWork();//a failure sets State_Failed
    if(bot.getState()==CliApiClient::State_OnMap)
    {
        if(!slot.onMap)
        {
            slot.onMap=true;
            pendingLogins--;
            neighbourhood.onMap++;
            neighbourhood.pseudos.insert(bot.getPseudo());
            stats.logins++;
            if(slot.connectedOnce)
                stats.reconnects++;
            slot.connectedOnce=true;
            slot.deadlineMs=0;
            if(settings.maxSessionSeconds>0)
            {
                randomCounter=randomCounter*1103515245+12345;
                const uint32_t range=settings.maxSessionSeconds-settings.minSessionSeconds+1;
                slot.deadlineMs=nowMs+(static_cast<uint64_t>(settings.minSessionSeconds)+(randomCounter>>8)%range)*1000;
            }
        }
        bot.play(nowMs);
    }
    if(bot.getState()==CliApiClient::State_Failed || !transport.isValid())
    {
        if(bot.getState()!=CliApiClient::State_NeedReconnect)
        {
            lastError="["+bot.getLabel()+" "+bot.getPseudo()+"] "+bot.getFailReason();
            std::cerr << "bot error: " << lastError << std::endl;
            stats.errors++;
            removeBot(number,nowMs);
        }
        return;
    }
    if(slot.deadlineMs!=0 && nowMs>=slot.deadlineMs)
    {
        if(!slot.onMap)
        {
            lastError="["+bot.getLabel()+"] login timeout into the state "+CliApiClient::stateToString(bot.getState());
            std::cerr << "bot error: " << lastError << std::endl;
            stats.errors++;
            removeBot(number,nowMs);
        }
        else
        {
            if(bot.canLeave())
                removeBot(number,nowMs);
        }
    }
}

bool BotFleet::tick(const uint64_t &nowMs)
{
    if(!transportFactory->pump())
        return false;
    uint32_t number=0;
    while(number<botSlots.size())
    {
        const Slot &slot=botSlots.at(number);
        if(slot.bot!=NULL)
            driveBot(number,nowMs);
        else
        {
            if(nowMs>=slot.connectMs && pendingLogins<BOTFLEET_MAX_PENDING_LOGINS)
                connectBot(number,nowMs);
        }
        number++;
    }
    return true;
}
