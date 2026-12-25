#ifndef CATCHCHALLENGER_CLI_CLISOCKETPOOL_H
#define CATCHCHALLENGER_CLI_CLISOCKETPOOL_H

#include <string>
#include <vector>
#include <poll.h>

#include "BotTransport.hpp"

namespace CatchChallenger {

class CliSocket;

/// \brief the TCP sockets of all the bots, one poll() for all: no FD_SETSIZE limit
class CliSocketPool : public BotTransportFactory
{
public:
    CliSocketPool();
    BotTransport *create() override;
    bool pump() override;
    void remove(const CliSocket * const socket);
    /// \brief how long pump() may sleep when nothing arrives, 0 to never sleep
    void setWaitMs(const int &waitMs);
    const std::string &getError() const;
private:
    std::vector<CliSocket *> sockets;
    std::vector<struct pollfd> pollList;
    std::vector<CliSocket *> polledSockets;
    int waitMs;
    std::string errorString;
};

}

#endif // CATCHCHALLENGER_CLI_CLISOCKETPOOL_H
