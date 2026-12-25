#ifndef CATCHCHALLENGER_CLI_CLIFLEETRUNNER_H
#define CATCHCHALLENGER_CLI_CLIFLEETRUNNER_H

#include <cstdint>

#include "BotFleet.hpp"

namespace CatchChallenger {

/// \brief N bots over TCP in the calling thread, without Qt
class CliFleetRunner
{
public:
    /// \brief blocks for the given seconds, prints a FLEET line every 5s and a PLAY line at the end
    /// \return false when a bot got an error or never reached the map
    static bool run(const BotFleetSettings &settings,const uint32_t &bots,const uint32_t &seconds);
    /// \brief milliseconds since an arbitrary origin, immune to clock changes
    static uint64_t monotonicMs();
private:
    static bool raiseSocketLimit(const uint32_t &bots);
    static void printStats(const char * const name,const BotFleetStats &stats);
};

}

#endif // CATCHCHALLENGER_CLI_CLIFLEETRUNNER_H
