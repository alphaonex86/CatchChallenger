#ifndef CATCHCHALLENGER_SOLOBOTTRANSPORT_H
#define CATCHCHALLENGER_SOLOBOTTRANSPORT_H

#include <QIODevice>
#include <string>
#include <vector>

#include "../../tools/libbot/cli/BotTransport.hpp"

class QtServer;
class QtClientWithMap;

namespace CatchChallenger {

/// \brief server side of one bot: two buffers, no signal, no Qt event
class SoloBotDevice : public QIODevice
{
public:
    SoloBotDevice();
    bool isSequential() const override;
    qint64 bytesAvailable() const override;
    std::string toServer;
    std::string toBot;
protected:
    qint64 readData(char *data,qint64 maxSize) override;
    qint64 writeData(const char *data,qint64 size) override;
};

class SoloBotTransportFactory;

/// \brief bot side
class SoloBotTransport : public BotTransport
{
public:
    explicit SoloBotTransport(SoloBotTransportFactory * const factory);
    ~SoloBotTransport();
    bool startConnect(const std::string &host,const uint16_t &port) override;
    bool finishConnect() override;
    bool isConnecting() const override;
    bool isValid() const override;
    int fd() const override;
    bool canRead() const override;
    bool canWrite() const override;
    ssize_t readData(char *data,const size_t &size) override;
    ssize_t writeSome(const char * const data,const size_t &size) override;
    void closeSocket() override;
    const std::string &lastError() const override;
    /// \brief the server parses what the bot sent
    void pump();
private:
    SoloBotTransportFactory * const factory;
    SoloBotDevice *device;//NULL when not connected
    QtClientWithMap *client;
    bool connecting;
    std::string errorString;
};

class SoloBotTransportFactory : public BotTransportFactory
{
public:
    explicit SoloBotTransportFactory(QtServer * const server);
    BotTransport *create() override;
    bool pump() override;
    void remove(const SoloBotTransport * const transport);
    QtServer &getServer();
private:
    QtServer * const server;
    std::vector<SoloBotTransport *> transports;
};

}

#endif // CATCHCHALLENGER_SOLOBOTTRANSPORT_H
