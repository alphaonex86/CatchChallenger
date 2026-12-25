#include "CliFleetRunner.hpp"
#include "CliDatapack.hpp"
#include "CliSocketPool.hpp"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <iostream>

#include <sys/resource.h>

using namespace CatchChallenger;

uint64_t CliFleetRunner::monotonicMs()
{
    struct timespec now;
    if(::clock_gettime(CLOCK_MONOTONIC,&now)<0)
    {
        std::cerr << "clock_gettime(CLOCK_MONOTONIC) failed: " << strerror(errno) << std::endl;
        return 0;
    }
    return static_cast<uint64_t>(now.tv_sec)*1000ULL+
           static_cast<uint64_t>(now.tv_nsec)/1000000ULL;
}


void CliFleetRunner::printStats(const char * const name,const BotFleetStats &stats)
{
    std::cout << name << " on_map=" << stats.onMap << " logins=" << stats.logins
              << " reconnects=" << stats.reconnects << " errors=" << stats.errors
              << " steps=" << stats.steps << " fights=" << stats.fights
              << " chats=" << stats.chats << " events=" << stats.eventChanges << std::endl;
}

/// \brief one socket by bot: the soft limit (1024 usually) is too low for thousands
bool CliFleetRunner::raiseSocketLimit(const uint32_t &bots)
{
    struct rlimit limit;
    if(::getrlimit(RLIMIT_NOFILE,&limit)!=0)
    {
        std::cerr << "getrlimit(RLIMIT_NOFILE) failed: " << strerror(errno) << std::endl;
        return false;
    }
    const rlim_t needed=static_cast<rlim_t>(bots)+64;
    if(limit.rlim_cur>=needed)
        return true;
    if(limit.rlim_max<needed)
    {
        std::cerr << bots << " bots need " << needed << " files, the hard limit is " << limit.rlim_max << std::endl;
        return false;
    }
    limit.rlim_cur=needed;
    if(::setrlimit(RLIMIT_NOFILE,&limit)!=0)
    {
        std::cerr << "setrlimit(RLIMIT_NOFILE) failed: " << strerror(errno) << std::endl;
        return false;
    }
    return true;
}

bool CliFleetRunner::run(const BotFleetSettings &settings,const uint32_t &bots,const uint32_t &seconds)
{
    if(!raiseSocketLimit(bots))
        return false;
    CliDatapack datapack;
    CliSocketPool pool;
    pool.setWaitMs(10);
    BotFleet fleet(&pool,&datapack,settings);
    fleet.addBots(bots);
    const uint64_t startMs=monotonicMs();
    uint64_t nextPrintMs=startMs+5000;
    uint64_t nowMs=startMs;
    bool allSeen=false;
    while(nowMs<startMs+static_cast<uint64_t>(seconds)*1000)
    {
        if(!fleet.tick(nowMs))
        {
            std::cerr << "bot fleet stopped: " << pool.getError() << std::endl;
            return false;
        }
        nowMs=monotonicMs();
        if(!allSeen || nowMs>=nextPrintMs)
        {
            const BotFleetStats stats=fleet.getStats();
            if(!allSeen && stats.logins>=bots)
            {
                allSeen=true;
                std::cout << "ALL_ON_MAP_MS " << (nowMs-startMs) << std::endl;
            }
            if(nowMs>=nextPrintMs)
            {
                printStats("FLEET",stats);
                nextPrintMs=nowMs+5000;
            }
        }
    }
    const BotFleetStats stats=fleet.getStats();
    printStats("PLAY",stats);
    if(!allSeen || stats.errors>0)
        return false;
    return true;
}
