#ifndef CATCHCHALLENGER_SOLOBOTS_H
#define CATCHCHALLENGER_SOLOBOTS_H

#include <QObject>
#include <QTimer>
#include <string>

namespace CatchChallenger {

class Api_protocol_Qt;
class BotFleet;
class GameServerSettings;
class InternalServer;
class SoloBotDatapack;
class SoloBotTransportFactory;

/** \brief Bots playing into the internal server of the solo game, open to LAN or not.
 *
 * Same Qt-free fleet as tools/bot-bench (tools/libbot/cli/BotFleet): the only Qt
 * event is ONE timer tick for all the bots, never one by bot nor by packet.
 * Compiled only with CATCHCHALLENGER_BOTS. Child of the internal server. */
class SoloBots : public QObject
{
    Q_OBJECT
public:
    explicit SoloBots(InternalServer * const server);
    ~SoloBots();
    /// \brief to call before the server starts: the room for the bots is fixed by then
    static void prepareServer(GameServerSettings &settings);
    /// \brief "/addbots 255" adds bots, "/addbots" gives their status
    /// \return true if the text was this command: then nothing to send to the server
    static bool chatCommand(const std::string &text,Api_protocol_Qt * const client);
private:
    static std::string runCommand(const std::string &argument);
    std::string addBots(const uint32_t &count);
    std::string status() const;
    void tick();
    void stop();

    static SoloBots *soloBots;
    InternalServer * const server;
    SoloBotDatapack *datapack;
    SoloBotTransportFactory *transportFactory;
    BotFleet *fleet;//destroyed before the two above
    QTimer timer;
};

}

#endif // CATCHCHALLENGER_SOLOBOTS_H
