#include "QtServer.hpp"
#include <iostream>
#include <limits>
#include "QFakeServer.hpp"
#include "QFakeSocket.hpp"
#include "timer/QtPlayerUpdater.hpp"
#include "timer/QtTimeRangeEventScanBase.hpp"
#include "db/QtDatabaseSQLite.hpp"
#include "QtClientWithMap.hpp"
#include "QtClientList.hpp"
#include "../base/GlobalServerData.hpp"
#include "../base/BroadCastWithoutSender.hpp"
#include "../base/ClientEvents/LocalClientHandlerWithoutSender.hpp"
#include "../base/ClientNetworkReadWithoutSender.hpp"
#include "../base/MapManagement/MapVisibilityAlgorithm_WithoutSender.hpp"
#ifdef CATCHCHALLENGER_SOLO
#include "QFakeServer.hpp"
#endif
#include <QCoreApplication>
#include <QSqlDatabase>
#include <QDebug>
#if ! defined(CATCHCHALLENGER_SERVER) && ! defined (CATCHCHALLENGER_ONLYMAPRENDER) && defined(CATCHCHALLENGER_SOLO)
#include <QDataStream>
#include <QTcpSocket>
#endif

QtServerPrivateVariables *QtServer::qtServerPrivateVariables=nullptr;//point to defer allocation after, else connect() of Qt not work

QtServer::QtServer()
{
    if(CatchChallenger::ClientList::list==nullptr)
        CatchChallenger::ClientList::list=new CatchChallenger::QtClientList();
    
    if(QtServer::qtServerPrivateVariables==nullptr)
        QtServer::qtServerPrivateVariables=new QtServerPrivateVariables();
    CatchChallenger::GlobalServerData::serverPrivateVariables.player_updater=&QtServer::qtServerPrivateVariables->player_updater;
    qRegisterMetaType<std::string>("std::string");
    qRegisterMetaType<QSqlDatabase>("QSqlDatabase");
    qRegisterMetaType<QSqlQuery>("QSqlQuery");
    if(CatchChallenger::GlobalServerData::serverSettings.secondToPositionSync>0)
        if(!connect(&QtServer::qtServerPrivateVariables->positionSync,&QTimer::timeout,this,&QtServer::positionSync,Qt::QueuedConnection))
        {
            std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
            abort();
        }
    if(!connect(&QtServer::qtServerPrivateVariables->ddosTimer,&QTimer::timeout,this,&QtServer::ddosTimer,Qt::QueuedConnection))
    {
        std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
        abort();
    }
    #ifdef CATCHCHALLENGER_SOLO
    if(!connect(&QFakeServer::server,&QFakeServer::newConnection,this,&QtServer::newConnection,Qt::QueuedConnection))
    {
        std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
        abort();
    }
    #if defined(CATCHCHALLENGER_SOLO) && ! defined(CATCHCHALLENGER_NO_TCPSOCKET) && defined(CATCHCHALLENGER_SOLO) && defined(CATCHCHALLENGER_MULTI)
    if(!connect(&server,&QTcpServer::newConnection,this,&QtServer::newConnection,Qt::QueuedConnection))
    {
        std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
        abort();
    }
    #endif
    #endif
    if(!connect(this,&QtServer::try_stop_server,this,&QtServer::stop_internal_server))
    {
        std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
        abort();
    }
    CatchChallenger::QtDatabaseSQLite *Qtdb_login=new CatchChallenger::QtDatabaseSQLite();
    Qtdb_login->setObjectName("db_login");
    Qtdb_login->dbThread.setObjectName("db_login");
    CatchChallenger::GlobalServerData::serverPrivateVariables.db_login=Qtdb_login;

    CatchChallenger::QtDatabaseSQLite *Qtdb_base=new CatchChallenger::QtDatabaseSQLite();
    Qtdb_base->setObjectName("db_base");
    Qtdb_base->dbThread.setObjectName("db_base");
    CatchChallenger::GlobalServerData::serverPrivateVariables.db_base=Qtdb_base;

    CatchChallenger::QtDatabaseSQLite *Qtdb_common=new CatchChallenger::QtDatabaseSQLite();
    Qtdb_common->setObjectName("db_common");
    Qtdb_common->dbThread.setObjectName("db_common");
    CatchChallenger::GlobalServerData::serverPrivateVariables.db_common=Qtdb_common;

    CatchChallenger::QtDatabaseSQLite *Qtdb_server=new CatchChallenger::QtDatabaseSQLite();
    Qtdb_server->setObjectName("db_server");
    Qtdb_server->dbThread.setObjectName("db_server");
    CatchChallenger::GlobalServerData::serverPrivateVariables.db_server=Qtdb_server;

    /*
    do via direct connection
    if(!connect(&QtServer::qtServerPrivateVariables->player_updater,&CatchChallenger::QtPlayerUpdater::newConnectedPlayer,
                &CatchChallenger::BroadCastWithoutSender::broadCastWithoutSender,&CatchChallenger::BroadCastWithoutSender::receive_instant_player_number,
                Qt::QueuedConnection))
    {
        std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
        abort();
    }
    if(!connect(&QtServer::qtServerPrivateVariables->timeRangeEventScan,&CatchChallenger::QtTimeRangeEventScan::timeRangeEventTrigger,
                &CatchChallenger::BroadCastWithoutSender::broadCastWithoutSender,&CatchChallenger::BroadCastWithoutSender::timeRangeEventTrigger,
                Qt::QueuedConnection))
    {
        std::cerr << "aborted at " << std::string(__FILE__) << ":" << std::to_string(__LINE__) << std::endl;
        abort();
    }*/
    if(!connect(this,&QtServer::stop_internal_server_signal,this,&QtServer::stop_internal_server_slot,Qt::QueuedConnection))
        abort();

    if(QtServer::qtServerPrivateVariables->timer_to_send_insert_move_remove==nullptr)
        QtServer::qtServerPrivateVariables->timer_to_send_insert_move_remove=new QTimer();
    if(QtServer::qtServerPrivateVariables->timer_city_capture==nullptr)
        QtServer::qtServerPrivateVariables->timer_city_capture=new QTimer();
    if(!connect(QtServer::qtServerPrivateVariables->timer_to_send_insert_move_remove,	&QTimer::timeout,this,&QtServer::send_insert_move_remove,Qt::QueuedConnection))
        abort();
    if(!QtServer::qtServerPrivateVariables->timer_city_capture->isActive())
        QtServer::qtServerPrivateVariables->timer_city_capture->start(24*3600*1000);
    if(!QtServer::qtServerPrivateVariables->timer_to_send_insert_move_remove->isActive())
        QtServer::qtServerPrivateVariables->timer_to_send_insert_move_remove->start(20);

    if(CatchChallenger::GlobalServerData::serverSettings.secondToPositionSync>0 && !QtServer::qtServerPrivateVariables->positionSync.isActive())
        QtServer::qtServerPrivateVariables->positionSync.start(CatchChallenger::GlobalServerData::serverSettings.secondToPositionSync*1000);
    if(!QtServer::qtServerPrivateVariables->ddosTimer.isActive())
        QtServer::qtServerPrivateVariables->ddosTimer.start(CatchChallenger::GlobalServerData::serverSettings.ddos.computeAverageValueTimeInterval*1000);
    if(!QtServer::qtServerPrivateVariables->player_updater.isActive())
        QtServer::qtServerPrivateVariables->player_updater.start();
    if(!QtServer::qtServerPrivateVariables->timeRangeEventScan.isActive())
        QtServer::qtServerPrivateVariables->timeRangeEventScan.start(1000);
}

QtServer::~QtServer()
{
    std::unordered_set<CatchChallenger::Client *>::const_iterator i=client_list.begin();
    while(i!=client_list.cend())
    {
        CatchChallenger::Client *client=(*i);
        client->disconnectClient();
        delete client;
        ++i;
    }
    client_list.clear();
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_server!=NULL)
    {
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->syncDisconnect();
        delete CatchChallenger::GlobalServerData::serverPrivateVariables.db_server;
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_server=NULL;
    }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_common!=NULL)
    {
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->syncDisconnect();
        delete CatchChallenger::GlobalServerData::serverPrivateVariables.db_common;
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_common=NULL;
    }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_base!=NULL)
    {
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->syncDisconnect();
        delete CatchChallenger::GlobalServerData::serverPrivateVariables.db_base;
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_base=NULL;
    }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_login!=NULL)
    {
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->syncDisconnect();
        delete CatchChallenger::GlobalServerData::serverPrivateVariables.db_login;
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_login=NULL;
    }
}

void QtServer::preload_the_city_capture()
{
    if(!connect(QtServer::qtServerPrivateVariables->timer_city_capture,&QTimer::timeout,this,&QtServer::load_next_city_capture,Qt::QueuedConnection))
        abort();
    if(!connect(QtServer::qtServerPrivateVariables->timer_city_capture,&QTimer::timeout,&CatchChallenger::Client::startTheCityCapture))
        abort();
    BaseServer::preload_the_city_capture();
}

void QtServer::preload_finish()
{
    BaseServer::preload_finish();

    moveToThread(QCoreApplication::instance()->thread());
    emit is_started(true);
}

void QtServer::start()
{
    need_be_started();
}

bool QtServer::isListen()
{
    return (stat==Up);
}

bool QtServer::isStopped()
{
    return (stat==Down);
}

void QtServer::stop()
{
    std::cerr << "QtServer::stop()" << std::endl;
    try_stop_server();
}

void QtServer::send_insert_move_remove()
{
    CatchChallenger::MapVisibilityAlgorithm_WithoutSender::mapVisibilityAlgorithm_WithoutSender.generalPurgeBuffer();
}

void QtServer::positionSync()
{
    CatchChallenger::LocalClientHandlerWithoutSender::localClientHandlerWithoutSender.doAllAction();
}

void QtServer::ddosTimer()
{
    //same as server/cli/timer/TimerDdos.cpp
    CatchChallenger::LocalClientHandlerWithoutSender::localClientHandlerWithoutSender.doDDOSChat();
    CatchChallenger::BroadCastWithoutSender::broadCastWithoutSender.doDDOSChat();
    CatchChallenger::ClientNetworkReadWithoutSender::clientNetworkReadWithoutSender.doDDOSAction();
}

/////////////////////////////////////////////////// Object removing /////////////////////////////////////

void QtServer::removeOneClient()
{
    QIODevice *socket=qobject_cast<QIODevice *>(QObject::sender());
    if(socket==NULL)
    {
        qDebug() << ("removeOneClient(): NULL CatchChallenger::QtClient at disconnection");
        return;
    }
    for(CatchChallenger::Client * client : client_list)
    {
        QtClientWithMap *c=static_cast<QtClientWithMap *>(client);
        if(c->socket==socket)
        {
            std::cerr << "[QtServer::removeOneClient] disconnectClient() for client " << client << std::endl;
            removeClient(c);
            return;
        }
    }
}

/////////////////////////////////////// player related //////////////////////////////////////

QtClientWithMap *QtServer::insertClient(QIODevice *socket)
{
    CatchChallenger::QtClientList *qtClientList=static_cast<CatchChallenger::QtClientList *>(CatchChallenger::ClientList::list);
    const PLAYER_INDEX_FOR_CONNECTED index=qtClientList->insert(nullptr);
    QtClientWithMap *client=new QtClientWithMap(socket,index);
    CatchChallenger::QtClientList::clients[index]=client;
    client_list.insert(client);
    return client;
}

void QtServer::removeClient(QtClientWithMap *client)
{
    //persist savegame state (savePosition etc.) before the client is deleted
    static_cast<CatchChallenger::Client *>(client)->disconnectClient();
    CatchChallenger::ClientList::list->remove(*client);
    client_list.erase(client);
    delete client;
}

void QtServer::newConnection()
{
    #if ! defined(CATCHCHALLENGER_SERVER) && ! defined (CATCHCHALLENGER_ONLYMAPRENDER) && defined(CATCHCHALLENGER_SOLO)
    while(QFakeServer::server.hasPendingConnections())
    {
        QFakeSocket *socket = QFakeServer::server.nextPendingConnection();
        if(socket!=NULL)
        {
            qDebug() << ("newConnection(): new CatchChallenger::QtClient connected by fake socket");
            connect_the_last_client(insertClient(socket),socket);
            // SSL preamble byte removed; client no longer expects a cleartext sentinel.
        }
        else
            qDebug() << ("NULL CatchChallenger::QtClient at BaseServer::newConnection()");
    }
    #if defined(CATCHCHALLENGER_SOLO) && ! defined(CATCHCHALLENGER_NO_TCPSOCKET) && defined(CATCHCHALLENGER_SOLO) && defined(CATCHCHALLENGER_MULTI)
    while(server.hasPendingConnections())
    {
        QTcpSocket *socket = server.nextPendingConnection();
        if(socket!=NULL)
        {
            qDebug() << ("newConnection(): new CatchChallenger::QtClient connected by TCP socket");
            connect_the_last_client(insertClient(socket),socket);
            //Queued: the server can close the socket while it parses this very client
            if(!connect(socket,&QTcpSocket::disconnected,this,&QtServer::lanClientDisconnected,Qt::QueuedConnection))
                abort();
            // SSL preamble byte removed; client no longer expects a cleartext sentinel.
        }
        else
            qDebug() << ("NULL CatchChallenger::QtClient at BaseServer::newConnection() TCP socket");
    }
    #endif
    #endif
}

void QtServer::connect_the_last_client(CatchChallenger::Client *client, QIODevice *socket)
{
    QtClientWithMap *c=static_cast<QtClientWithMap *>(client);
    if(!connect(socket,&QIODevice::readyRead,c,&QtClientWithMap::parseIncommingData,Qt::QueuedConnection))
        abort();
    if(!connect(socket,&QObject::destroyed,this,&QtServer::removeOneClient,Qt::DirectConnection))
        abort();
    // QFakeSocket pairing happens synchronously inside the client's
    // connectToHost(), and the client may have already written its
    // protocol header by the time newConnection() runs and we wire up
    // readyRead here. readyRead is edge-triggered — it won't fire for
    // bytes already buffered. Schedule a parseIncommingData() pass so
    // we drain whatever the client sent before we got here.
    if(socket->bytesAvailable()>0)
        QMetaObject::invokeMethod(c,[c](){c->parseIncommingData();},Qt::QueuedConnection);
}

void QtServer::load_next_city_capture()
{
    BaseServer::load_next_city_capture();
}

bool QtServer::check_if_now_stopped()
{
    std::cerr << "QtServer::check_if_now_stopped()" << std::endl;
    if(client_list.size()!=0)
        return false;
    if(stat!=InDown)
        return false;

    #ifdef CATCHCHALLENGER_HARDENED
    #ifdef CATCHCHALLENGER_SOLO
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_server!=NULL && CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->isConnected())
        if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->databaseType()!=CatchChallenger::DatabaseBase::DatabaseType::SQLite)
        {
            std::cerr << "Disconnected to incorrect database type for solo: " << CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->databaseType()) << std::endl;
            abort();
        }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_common!=NULL && CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->isConnected())
        if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->databaseType()!=CatchChallenger::DatabaseBase::DatabaseType::SQLite)
        {
            std::cerr << "Disconnected to incorrect database type for solo: " << CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->databaseType()) << std::endl;
            abort();
        }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_login!=NULL && CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->isConnected())
        if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->databaseType()!=CatchChallenger::DatabaseBase::DatabaseType::SQLite)
        {
            std::cerr << "Disconnected to incorrect database type for solo: " << CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->databaseType()) << std::endl;
            abort();
        }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_base!=NULL && CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->isConnected())
        if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->databaseType()!=CatchChallenger::DatabaseBase::DatabaseType::SQLite)
        {
            std::cerr << "Disconnected to incorrect database type for solo: " << CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->databaseType()) << std::endl;
            abort();
        }
    #endif
    #endif
    qDebug() << ("Fully stopped");
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->isConnected())
    {
        qDebug() << (QStringLiteral("Disconnected to %1 at %2")
                                 .arg(QString::fromStdString(CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->databaseType())))
                                 .arg(QString::fromStdString(CatchChallenger::GlobalServerData::serverSettings.database_login.host)));
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_login->syncDisconnect();
    }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->isConnected())
    {
        qDebug() << (QStringLiteral("Disconnected to %1 at %2")
                                 .arg(QString::fromStdString(CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->databaseType())))
                                 .arg(QString::fromStdString(CatchChallenger::GlobalServerData::serverSettings.database_base.host)));
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_base->syncDisconnect();
    }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->isConnected())
    {
        qDebug() << (QStringLiteral("Disconnected to %1 at %2")
                                 .arg(QString::fromStdString(CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->databaseType())))
                                 .arg(QString::fromStdString(CatchChallenger::GlobalServerData::serverSettings.database_common.host)));
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_common->syncDisconnect();
    }
    if(CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->isConnected())
    {
        qDebug() << (QStringLiteral("Disconnected to %1 at %2")
                                 .arg(QString::fromStdString(CatchChallenger::DatabaseBase::databaseTypeToString(CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->databaseType())))
                                 .arg(QString::fromStdString(CatchChallenger::GlobalServerData::serverSettings.database_server.host)));
        CatchChallenger::GlobalServerData::serverPrivateVariables.db_server->syncDisconnect();
    }
    stat=Down;
    is_started(false);

    unload_the_data();
    return true;
}

//call by normal stop
void QtServer::stop_internal_server()
{
    std::cerr << "QtServer::stop_internal_server()" << std::endl;
    moveToThread(QThread::currentThread());
    std::cerr << "QtServer::stop_internal_server() moveToThread(QThread::currentThread())" << std::endl;
    if(stat!=Up && stat!=InDown)
    {
        std::cerr << "QtServer::stop_internal_server() stat!=Up && stat!=InDown: " << stat << std::endl;
        if(stat!=Down)
            qDebug() << ("Is in wrong stat for stopping: "+QString::number((int)stat));
        if(stat!=InDown)
        {
            std::cerr << "QtServer::stop_internal_server() emit stop_internal_server_signal(): " << isRunning() << std::endl;
            if(isRunning())
                emit stop_internal_server_signal();
            else if(stat==Down)
            {
                stop_internal_server_slot();
                is_started(false);
            }
            else
                stop_internal_server_slot();
        }
        return;
    }
    qDebug() << ("Try stop");
    stat=InDown;
    std::cerr << "QtServer::stop_internal_server() emit stop_internal_server_signal()" << std::endl;
    emit stop_internal_server_signal();
}

void QtServer::stop_internal_server_slot()
{
    std::cerr << "QtServer::stop_internal_server_slot() client_list.size()=" << client_list.size() << std::endl;
    std::unordered_set<CatchChallenger::Client *>::const_iterator i=client_list.begin();
    while(i!=client_list.cend())
    {
        QtClientWithMap *c=static_cast<QtClientWithMap *>(*i);
        std::cerr << "[stop_internal_server_slot] disconnectClient() for client " << c << std::endl;
        static_cast<CatchChallenger::Client *>(c)->disconnectClient();
        CatchChallenger::ClientList::list->remove(*c);
        delete c;
        ++i;
    }
    client_list.clear();
    #ifdef CATCHCHALLENGER_SOLO
    QFakeServer::server.disconnectedSocket();
    QFakeServer::server.close();
    #endif

    check_if_now_stopped();
}

void QtServer::quitForCriticalDatabaseQueryFailed()
{
    emit haveQuitForCriticalDatabaseQueryFailed();
    stop_internal_server();
}

void QtServer::cc_datapack_fail(const std::string &msg)
{
    // Log to stderr so the message lands in the running console even
    // when no GUI listener is attached, then emit the error() signal
    // for MainWindow's QMessageBox slot. Caller is still responsible
    // for `return`-ing from its own function — this only signals.
    std::cerr << msg << std::endl;
    emit error(msg);
}

#ifdef CATCHCHALLENGER_CLASS_QT
size_t QtServer::currentClientCount() const
{
    // The set itself is mutated only on the QtServer thread (insert on
    // newConnection, erase on disconnect). The GUI poll runs on the
    // same thread (single-threaded admin GUI), so a plain size() is
    // safe — no atomic snapshot dance needed.
    return client_list.size();
}

void QtServer::clientPingStats(uint32_t &minOut, uint32_t &avgOut, uint32_t &maxOut) const
{
    // The CC protocol does not currently round-trip-time stamp pings
    // (Client::sendPing is fire-and-forget) so per-client latency
    // isn't tracked by the server. Return zeros — the GUI's "Player
    // Ping" chart will show flat 0ms while the server is local-only,
    // which is honest. When per-client RTT lands, this is the spot to
    // expose it (iterate client_list and aggregate the min/avg/max).
    minOut = 0;
    avgOut = 0;
    maxOut = 0;
    if(client_list.empty())
        return;
}
#endif

void QtServer::loadAndFixSettings()
{
    if(CatchChallenger::GlobalServerData::serverSettings.secondToPositionSync==0)
    {
        QtServer::qtServerPrivateVariables->positionSync.stop();
    }
    BaseServer::loadAndFixSettings();
}

void QtServer::setEventTimer(const uint8_t &event,const uint8_t &value,const unsigned int &time,const unsigned int &start)
{
    if(time>static_cast<unsigned int>(std::numeric_limits<int>::max()))
    {
        std::cerr << "event cycle too long for QTimer, ignored: " << time << "ms" << std::endl;
        return;
    }
    qtServerPrivateVariables->timerEvents.push_back(new QtTimerEvents(static_cast<int>(time),static_cast<int>(start),event,value));
}

void QtServer::addDayNightEvents(CatchChallenger::GameServerSettings &settings)
{
    CatchChallenger::GameServerSettings::ProgrammedEvent event;
    event.cycle=60;
    event.offset=0;
    event.value="day";
    settings.programmedEventList["day"]["day"]=event;
    event.offset=30;
    event.value="night";
    settings.programmedEventList["day"]["night"]=event;
}

void QtServer::preload_the_visibility_algorithm()
{
}

void QtServer::unload_the_visibility_algorithm()
{
}

void QtServer::unload_the_events()
{
    CatchChallenger::GlobalServerData::serverPrivateVariables.events.clear();
    unsigned int index=0;
    while(index<qtServerPrivateVariables->timerEvents.size())
    {
        delete qtServerPrivateVariables->timerEvents.at(index);
        index++;
    }
    qtServerPrivateVariables->timerEvents.clear();
}

#if defined(CATCHCHALLENGER_SOLO) && ! defined(CATCHCHALLENGER_NO_TCPSOCKET) && defined(CATCHCHALLENGER_SOLO) && defined(CATCHCHALLENGER_MULTI)
void QtServer::lanClientDisconnected()
{
    QTcpSocket *socket=qobject_cast<QTcpSocket *>(QObject::sender());
    if(socket==NULL)
    {
        std::cerr << "QtServer::lanClientDisconnected() without socket" << std::endl;
        return;
    }
    std::unordered_set<CatchChallenger::Client *>::const_iterator i=client_list.cbegin();
    while(i!=client_list.cend())
    {
        QtClientWithMap *client=static_cast<QtClientWithMap *>(*i);
        if(client->socket==socket)
        {
            socket->disconnect(this);
            removeClient(client);
            socket->deleteLater();
            return;
        }
        ++i;
    }
}

void QtServer::openToLan(QString name, bool allowInternet)
{
    server.listen();
    //broadcastLan.bind(QHostAddress::Any, 42489);
    if(!connect(&broadcastLanTimer,&QTimer::timeout,this,&QtServer::sendBroadcastServer))
        abort();
    QDataStream stream(&dataToSend,QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_4_4);
    stream << name;
    stream << server.serverPort();
    if(dataToSend.isEmpty())
        abort();
    emit emitLanPort(server.serverPort());
    broadcastLanTimer.start(500);

    CatchChallenger::GameServerSettings formatedServerSettings=getSettings();
    //> 1 to allow open to lan; never lower: the packet size of the connected clients depends on it
    if(formatedServerSettings.max_players<99)
        formatedServerSettings.max_players=99;
    //formatedServerSettings.sendPlayerNumber = true;//> not work because connected_players is blocked to 1
    formatedServerSettings.everyBodyIsRoot                                      = false;
    setSettings(formatedServerSettings);
}

bool QtServer::openIsOpenToLan()
{
    return server.isListening();
}

void QtServer::sendBroadcastServer()
{
    broadcastLan.writeDatagram(dataToSend,QHostAddress::Broadcast,42490);
}
#endif
