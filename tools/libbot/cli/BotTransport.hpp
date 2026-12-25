#ifndef CATCHCHALLENGER_CLI_BOTTRANSPORT_H
#define CATCHCHALLENGER_CLI_BOTTRANSPORT_H

#include <string>
#include <stdint.h>
#include <sys/types.h>

namespace CatchChallenger {

/** \brief What links one bot to a server: a TCP socket or memory (solo).
 * Never blocks: every call returns at once. */
class BotTransport
{
public:
    virtual ~BotTransport() {}

    virtual bool startConnect(const std::string &host,const uint16_t &port) = 0;
    /// \brief to call when canWrite() while isConnecting(), false if the connect failed
    virtual bool finishConnect() = 0;
    virtual bool isConnecting() const = 0;
    virtual bool isValid() const = 0;
    /// \brief to wait on it from an event loop, -1 when there is none (memory)
    virtual int fd() const = 0;
    virtual bool canRead() const = 0;
    virtual bool canWrite() const = 0;
    /// \return >0 bytes read, 0 nothing pending, -1 peer closed or error
    virtual ssize_t readData(char *data,const size_t &size) = 0;
    /// \return bytes accepted (0 when full), -1 on error
    virtual ssize_t writeSome(const char * const data,const size_t &size) = 0;
    virtual void closeSocket() = 0;
    virtual const std::string &lastError() const = 0;
};

/// \brief creates the transports and moves their data, one pump() for all the bots
class BotTransportFactory
{
public:
    virtual ~BotTransportFactory() {}
    virtual BotTransport *create() = 0;
    virtual bool pump() = 0;
};

}

#endif // CATCHCHALLENGER_CLI_BOTTRANSPORT_H
