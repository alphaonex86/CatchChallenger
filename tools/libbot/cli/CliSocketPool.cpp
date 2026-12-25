#include "CliSocketPool.hpp"
#include "CliSocket.hpp"

#include <cerrno>
#include <cstring>

using namespace CatchChallenger;

CliSocketPool::CliSocketPool() :
    sockets(),
    pollList(),
    polledSockets(),
    waitMs(0),
    errorString()
{
}

BotTransport *CliSocketPool::create()
{
    CliSocket * const socket=new CliSocket(this);
    sockets.push_back(socket);
    return socket;
}

void CliSocketPool::remove(const CliSocket * const socket)
{
    size_t index=0;
    while(index<sockets.size())
    {
        if(sockets.at(index)==socket)
        {
            sockets[index]=sockets.back();
            sockets.pop_back();
            return;
        }
        index++;
    }
}

void CliSocketPool::setWaitMs(const int &waitMs)
{
    this->waitMs=waitMs;
}

const std::string &CliSocketPool::getError() const
{
    return errorString;
}

bool CliSocketPool::pump()
{
    pollList.clear();
    polledSockets.clear();
    size_t index=0;
    while(index<sockets.size())
    {
        CliSocket * const socket=sockets.at(index);
        if(socket->isValid())
        {
            struct pollfd entry;
            entry.fd=socket->fd();
            entry.events=POLLIN;
            entry.revents=0;
            if(socket->isConnecting())
                entry.events=POLLOUT;
            else
            {
                if(socket->isWriteBlocked())
                    entry.events=POLLIN|POLLOUT;
            }
            pollList.push_back(entry);
            polledSockets.push_back(socket);
        }
        index++;
    }
    const int readyCount=::poll(pollList.data(),pollList.size(),waitMs);
    if(readyCount<0 && errno!=EINTR)
    {
        errorString=std::string("poll() failed: ")+strerror(errno);
        return false;
    }
    index=0;
    while(index<polledSockets.size())
    {
        const short events=(readyCount>0)?pollList.at(index).revents:0;
        //an error or a hang up is reported by the read or by finishConnect()
        const bool broken=(events&(POLLERR|POLLHUP|POLLNVAL))!=0;
        polledSockets.at(index)->setReady((events&POLLIN)!=0 || broken,(events&POLLOUT)!=0 || broken);
        index++;
    }
    return true;
}
