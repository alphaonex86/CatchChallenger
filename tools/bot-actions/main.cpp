#include "MainWindow.h"
#include "../libbot/BotSeed.h"
#include "DatabaseBot.h"
#include "../libbot/cli/CliFleetRunner.hpp"
#include "../../general/base/ProtocolParsing.hpp"
#include <cstring>
#include <QApplication>
#include <QCommandLineParser>
#include "../../client/libqtcatchchallenger/LocalListener.hpp"
#ifdef CATCHCHALLENGER_BENCHMARK
#include "LatencyRecorder.h"
#include <csignal>
static void latency_sigint_handler(int)
{
    //async-signal-safe: only set a flag. The dump runs later from the event
    //loop (a QTimer in MainWindow polls g_latencySigint).
    g_latencySigint=1;
}
#endif

static bool hasArgument(int argc, char *argv[], const char * const name)
{
    int index=1;
    while(index<argc)
    {
        if(strcmp(argv[index],name)==0)
            return true;
        index++;
    }
    return false;
}

//thousands of bots: no window, no Qt event, no timer by bot
static int playWithoutQt(const QString &host, const QString &port, const QString &bots, const QString &login, const QString &pass, const QString &datapack, const QString &seconds)
{
    bool portOk=false;
    bool botsOk=false;
    bool secondsOk=false;
    const uint16_t portNumber=port.toUShort(&portOk);
    const uint32_t botsNumber=bots.toUInt(&botsOk);
    const uint32_t secondsNumber=seconds.toUInt(&secondsOk);
    if(host.isEmpty() || !portOk || !botsOk || !secondsOk || botsNumber==0 || secondsNumber==0)
    {
        qCritical("--play needs --host, --port, --bots and --seconds with valid values");
        return 2;
    }
    CatchChallenger::ProtocolParsing::initialiseTheVariable();
    CatchChallenger::ProtocolParsing::setMaxPlayers(65535);
    CatchChallenger::BotFleetSettings settings;
    settings.host=host.toStdString();
    settings.port=portNumber;
    //the fleet appends the number of the bot to the login
    settings.login=QString(login).remove("%NUMBER%").toStdString();
    settings.pass=QString(pass).remove("%NUMBER%").toStdString();
    settings.datapackPath=datapack.toStdString();
    settings.minSessionSeconds=120;
    settings.maxSessionSeconds=360;
    settings.seed=botSeed();
    if(settings.seed==0)
        settings.seed=static_cast<uint32_t>(CatchChallenger::CliFleetRunner::monotonicMs());
    if(!CatchChallenger::CliFleetRunner::run(settings,botsNumber,secondsNumber))
        return 1;
    return 0;
}

int main(int argc, char *argv[])
{
    const bool play=hasArgument(argc,argv,"--play");
    QScopedPointer<QCoreApplication> a(play ? new QCoreApplication(argc, argv) : new QApplication(argc, argv));

    QCommandLineParser parser;
    parser.setApplicationDescription("CatchChallenger Bot Actions");
    parser.addHelpOption();

    QCommandLineOption hostOption("host", "Server host address", "address");
    QCommandLineOption portOption("port", "Server port", "port");
    QCommandLineOption botsOption("bots", "Number of bots to connect", "count", "1");
    QCommandLineOption loginOption("login", "Login pattern (use %NUMBER% for bot index)", "login");
    QCommandLineOption passOption("pass", "Password pattern (use %NUMBER% for bot index)", "password");
    QCommandLineOption latencyOption("latency", "Client-side latency benchmark mode (dump BENCH lines on SIGINT)");
    QCommandLineOption latencySecondsOption("latency-seconds", "Fixed measurement window in seconds (excludes startup); dump+exit after it", "seconds", "15");
    //Hard onboarding window: how long to wait for ALL bots to reach the map
    //before giving up. Default 60s suits fast servers; a slow constrained
    //target (e.g. the ESP32 all-in-one, single-threaded over WiFi) onboards N
    //clients much slower, so the harness raises this for that node.
    QCommandLineOption mapTimeoutOption("map-timeout-seconds", "Seconds to wait for all bots to reach the map before aborting (default 60)", "seconds", "60");
    //randomText/globalChatRandomReply already exist in ActionsBotInterface but
    //default to false and were only reachable from the GUI, so a headless load
    //run never produced a single chat packet. Expose them: chat is part of a
    //realistic server load, not test scaffolding.
    //Deterministic run: same seed -> same decision sequence, so two builds can
    //be A/B compared. Without it the bot seeds from the wall clock and hardware
    //entropy and two runs of the SAME build already differ by ~40 %.
    QCommandLineOption seedOption("seed", "Seed every bot RNG (deterministic run; benchmark A/B)", "n");
    QCommandLineOption actionIntervalOption("action-interval-ms",
        "Milliseconds between AI actions per bot (default 1000). Lower = more load; "
        "raise the server DDOS/kickLimitMove to match or bots get kicked as flooders.", "ms");
    QCommandLineOption chatOption("chat", "Enable the bot random chat and chat replies (chat traffic in a load run)");

    QCommandLineOption playOption("play", "Thousands of bots without window nor Qt event: they walk, fight, chat and reconnect alone");
    QCommandLineOption secondsOption("seconds", "Duration of --play", "seconds", "300");
    QCommandLineOption datapackOption("datapack", "Datapack folder for --play (default: datapack/ beside the binary)", "path",
                                      QCoreApplication::applicationDirPath()+"/datapack/");

    parser.addOption(playOption);
    parser.addOption(secondsOption);
    parser.addOption(datapackOption);
    parser.addOption(hostOption);
    parser.addOption(portOption);
    parser.addOption(botsOption);
    parser.addOption(loginOption);
    parser.addOption(passOption);
    parser.addOption(latencyOption);
    parser.addOption(latencySecondsOption);
    parser.addOption(mapTimeoutOption);
    parser.addOption(seedOption);
    parser.addOption(actionIntervalOption);
    parser.addOption(chatOption);

    parser.process(*a);

    if(parser.isSet(latencyOption))
    {
#ifdef CATCHCHALLENGER_BENCHMARK
        g_latencyMode=true;
        if(parser.isSet(latencySecondsOption))
        {
            bool ok=false;
            const int s=parser.value(latencySecondsOption).toInt(&ok);
            if(ok && s>0)
                g_latencySeconds=s;
        }
        signal(SIGINT,latency_sigint_handler);
#else
        qCritical("--latency requires a CATCHCHALLENGER_BENCHMARK build");
        return 2;
#endif
    }

    if(parser.isSet(seedOption))
    {
        bool ok=false;
        const unsigned int seed=parser.value(seedOption).toUInt(&ok);
        if(ok && seed!=0)
            setBotSeed(seed);
        else
            qCritical("--seed needs a non-zero unsigned integer");
    }

    if(parser.isSet(actionIntervalOption))
    {
        bool ok=false;
        const unsigned int ms=parser.value(actionIntervalOption).toUInt(&ok);
        if(ok && ms>0)
            setBotActionIntervalMs(ms);
        else
            qCritical("--action-interval-ms needs a non-zero unsigned integer");
    }

    if(play)
        return playWithoutQt(parser.value(hostOption), parser.value(portOption), parser.value(botsOption),
                             parser.isSet(loginOption) ? parser.value(loginOption) : QStringLiteral("bot"),
                             parser.isSet(passOption) ? parser.value(passOption) : QStringLiteral("bot"),
                             parser.value(datapackOption), parser.value(secondsOption));

    DatabaseBot::databaseBot.init();
    a->setOrganizationDomain("CatchChallenger");
    a->setOrganizationName("bot-action");
    MainWindow w;
    if(parser.isSet(chatOption))
    {
        MainWindow::multipleBotConnexion.botInterface->setValue("randomText",true);
        MainWindow::multipleBotConnexion.botInterface->setValue("globalChatRandomReply",true);
    }
    //QLocalServer automation channel (same one the clients expose). Its own
    //socket family so a running client never takes our slot, and vice versa.
    LocalListener localListener(NULL,QStringLiteral("CatchChallenger-BotActions-"));
    if(localListener.tryListen())
        w.wireRemoteControl(&localListener);
    w.show();

    if(parser.isSet(hostOption) && parser.isSet(portOption))
    {
        QString host = parser.value(hostOption);
        quint16 port = parser.value(portOption).toUShort();
        int bots = parser.value(botsOption).toInt();
        QString login = parser.isSet(loginOption) ? parser.value(loginOption) : QString();
        QString pass = parser.isSet(passOption) ? parser.value(passOption) : QString();
        int mapTimeoutSeconds = 60;
        if(parser.isSet(mapTimeoutOption))
        {
            bool ok=false;
            const int s=parser.value(mapTimeoutOption).toInt(&ok);
            if(ok && s>0)
                mapTimeoutSeconds=s;
        }
        w.autoConnect(host, port, bots, login, pass, mapTimeoutSeconds);
    }

    return a->exec();
}
