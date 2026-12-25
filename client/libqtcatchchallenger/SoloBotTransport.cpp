#include "SoloBotTransport.hpp"
#include "../../server/qt/QtServer.hpp"

#include <cstring>

using namespace CatchChallenger;

static size_t takeFront(std::string &buffer,char * const data,const size_t &size)
{
    const size_t taken=(buffer.size()<size)?buffer.size():size;
    memcpy(data,buffer.data(),taken);
    buffer.erase(0,taken);
    return taken;
}

SoloBotDevice::SoloBotDevice() :
    QIODevice(),
    toServer(),
    toBot()
{
    open(QIODevice::ReadWrite|QIODevice::Unbuffered);
}

bool SoloBotDevice::isSequential() const
{
    return true;
}

qint64 SoloBotDevice::bytesAvailable() const
{
    return static_cast<qint64>(toServer.size());
}

qint64 SoloBotDevice::readData(char *data,qint64 maxSize)
{
    return static_cast<qint64>(takeFront(toServer,data,static_cast<size_t>(maxSize)));
}

qint64 SoloBotDevice::writeData(const char *data,qint64 size)
{
    toBot.append(data,static_cast<size_t>(size));
    return size;
}

SoloBotTransport::SoloBotTransport(SoloBotTransportFactory * const factory) :
    factory(factory),
    device(NULL),
    client(NULL),
    connecting(false),
    errorString()
{
}

SoloBotTransport::~SoloBotTransport()
{
    closeSocket();
    factory->remove(this);
}

bool SoloBotTransport::startConnect(const std::string &host,const uint16_t &port)
{
    (void)host;
    (void)port;
    closeSocket();
    device=new SoloBotDevice();
    client=factory->getServer().insertClient(device);
    connecting=true;
    return true;
}

bool SoloBotTransport::finishConnect()
{
    connecting=false;
    return isValid();
}

bool SoloBotTransport::isConnecting() const
{
    return connecting;
}

bool SoloBotTransport::isValid() const
{
    return device!=NULL;
}

int SoloBotTransport::fd() const
{
    return -1;
}

bool SoloBotTransport::canRead() const
{
    return device!=NULL && (!device->toBot.empty() || !device->isOpen());
}

bool SoloBotTransport::canWrite() const
{
    return device!=NULL;
}

ssize_t SoloBotTransport::readData(char *data,const size_t &size)
{
    if(device==NULL)
        return -1;
    if(!device->toBot.empty())
        return static_cast<ssize_t>(takeFront(device->toBot,data,size));
    if(device->isOpen())
        return 0;
    errorString="closed by the internal server";
    return -1;
}

ssize_t SoloBotTransport::writeSome(const char * const data,const size_t &size)
{
    if(device==NULL || !device->isOpen())
    {
        errorString="closed by the internal server";
        return -1;
    }
    device->toServer.append(data,size);
    return static_cast<ssize_t>(size);
}

void SoloBotTransport::closeSocket()
{
    connecting=false;
    if(device!=NULL)
    {
        factory->getServer().removeClient(client);
        client=NULL;
        delete device;
        device=NULL;
    }
}

const std::string &SoloBotTransport::lastError() const
{
    return errorString;
}

void SoloBotTransport::pump()
{
    if(device!=NULL && device->isOpen() && !device->toServer.empty())
        client->parseIncommingData();
}

SoloBotTransportFactory::SoloBotTransportFactory(QtServer * const server) :
    server(server),
    transports()
{
}

BotTransport *SoloBotTransportFactory::create()
{
    SoloBotTransport * const transport=new SoloBotTransport(this);
    transports.push_back(transport);
    return transport;
}

bool SoloBotTransportFactory::pump()
{
    size_t index=0;
    while(index<transports.size())
    {
        transports.at(index)->pump();
        index++;
    }
    return true;
}

void SoloBotTransportFactory::remove(const SoloBotTransport * const transport)
{
    size_t index=0;
    while(index<transports.size())
    {
        if(transports.at(index)==transport)
        {
            transports[index]=transports.back();
            transports.pop_back();
            return;
        }
        index++;
    }
}

QtServer &SoloBotTransportFactory::getServer()
{
    return *server;
}
