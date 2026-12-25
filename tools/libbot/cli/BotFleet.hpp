#ifndef CATCHCHALLENGER_CLI_BOTFLEET_H
#define CATCHCHALLENGER_CLI_BOTFLEET_H

#include <string>
#include <vector>

#include "BotPlayer.hpp"

namespace CatchChallenger {

struct BotFleetSettings
{
    std::string host;
    uint16_t port;
    std::string login;//the number of the bot is appended
    std::string pass;
    std::string datapackPath;
    //each bot leaves after a random time in this range then comes back, 0 to stay
    uint32_t minSessionSeconds;
    uint32_t maxSessionSeconds;
    uint32_t seed;
};

/// \brief since the start of the fleet, onMap excepted
struct BotFleetStats
{
    uint32_t onMap;
    uint32_t logins;
    uint32_t reconnects;
    uint32_t errors;
    uint64_t steps;
    uint64_t fights;
    uint64_t chats;
    uint64_t eventChanges;//day/night
};

/** \brief N bots driven by one tick() call: no thread, no timer, no Qt event.
 * Does not own the transport factory and the datapack. */
class BotFleet
{
public:
    BotFleet(BotTransportFactory * const transportFactory,BotDatapack * const datapack,const BotFleetSettings &settings);
    ~BotFleet();
    /// \brief they log in little by little during the next tick()
    void addBots(const uint32_t &count);
    uint32_t size() const;
    /// \param nowMs monotonic clock
    /// \return false when the transport is broken, see the output
    bool tick(const uint64_t &nowMs);
    BotFleetStats getStats() const;
    const std::string &getLastError() const;
    static std::string pseudoOf(const uint32_t &number);
private:
    struct Slot
    {
        BotPlayer *bot;
        uint64_t connectMs;
        uint64_t deadlineMs;//of the login, then of the session, 0 for none
        bool onMap;
        bool connectedOnce;
    };
    BotFleet(const BotFleet &);
    BotFleet &operator=(const BotFleet &);
    void connectBot(const uint32_t &number,const uint64_t &nowMs);
    void driveBot(const uint32_t &number,const uint64_t &nowMs);
    void removeBot(const uint32_t &number,const uint64_t &nowMs);

    BotTransportFactory * const transportFactory;
    BotDatapack * const datapack;
    const BotFleetSettings settings;
    std::vector<Slot> botSlots;
    uint32_t pendingLogins;
    uint32_t randomCounter;
    BotNeighbourhood neighbourhood;
    BotFleetStats stats;//without the running bots for steps, fights, chats
    std::string lastError;
};

}

#endif // CATCHCHALLENGER_CLI_BOTFLEET_H
