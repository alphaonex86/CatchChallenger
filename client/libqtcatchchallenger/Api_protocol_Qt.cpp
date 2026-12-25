#include "Api_protocol_Qt.hpp"
#include "Language.hpp"
#ifdef CATCHCHALLENGER_BOTS
#include "SoloBots.hpp"
#endif
#include "../libcatchchallenger/MonsterEvolution.hpp"
#include "../../general/base/CommonDatapack.hpp"
#ifndef CATCHCHALLENGER_NO_TCPSOCKET
//#include "SslCert.h"
#include <QSslKey>
#endif
#include <iostream>
#include <cstring>
#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QCryptographicHash>

using namespace CatchChallenger;

Api_protocol_Qt::Api_protocol_Qt(ConnectedSocket *socket)
{
    //register meta type
    #ifndef CATCHCHALLENGER_SERVER
        qRegisterMetaType<CatchChallenger::PlayerMonster >("CatchChallenger::PlayerMonster");//for Api_protocol_Qt::tradeAddTradeMonster()
        qRegisterMetaType<PublicPlayerMonster >("PublicPlayerMonster");//for battleAcceptedByOther(stat,publicPlayerMonster);
        qRegisterMetaType<std::vector<uint8_t> >("std::vector<uint8_t>");//for battleAcceptedByOther(stat,publicPlayerMonster);
        qRegisterMetaType<std::vector<Skill::AttackReturn> >("std::vector<Skill::AttackReturn>");//for battleAcceptedByOther(stat,publicPlayerMonster);
        qRegisterMetaType<std::vector<CharacterEntry> >("std::vector<CharacterEntry>");
        qRegisterMetaType<std::vector<uint8_t> >("std::vector<uint8_t>");//for battleAcceptedByOther(stat,publicPlayerMonster);
        qRegisterMetaType<std::vector<Skill::AttackReturn> >("std::vector<Skill::AttackReturn>");//for battleAcceptedByOther(stat,publicPlayerMonster);
        qRegisterMetaType<std::vector<CharacterEntry> >("std::vector<CharacterEntry>");
        #ifndef __EMSCRIPTEN__
            #if ! defined (CATCHCHALLENGER_ONLYMAPRENDER)
                qRegisterMetaType<QSslSocket::SslMode>("QSslSocket::SslMode");
            #endif
        #endif
    #endif

    mLastGivenXP=0;
    fightInProgress.botId=255;
    fightInProgress.mapId=65535;

    this->socket=socket;
    if(!QObject::connect(socket,&ConnectedSocket::destroyed,this,&Api_protocol_Qt::QtsocketDestroyed))
        abort();
    #ifndef CATCHCHALLENGER_NO_TCPSOCKET
    if(socket->sslSocket!=NULL)
    {
        if(!QObject::connect(socket,&ConnectedSocket::readyRead,this,&Api_protocol_Qt::readForFirstHeader))
            abort();
        if(socket->bytesAvailable())
            readForFirstHeader();
    }
    else
    #endif
    #ifndef CATCHCHALLENGER_NO_WEBSOCKET
    if(socket->webSocket!=NULL)
    {
        if(!QObject::connect(socket,&ConnectedSocket::readyRead,this,&Api_protocol_Qt::readForFirstHeader))
            abort();
        if(socket->bytesAvailable())
            readForFirstHeader();
    }
    else
    #endif
    {
        #ifndef CATCHCHALLENGER_NO_TCPSOCKET
        #if defined(CATCHCHALLENGER_SOLO) && defined(CATCHCHALLENGER_SOLO)
        if(socket->fakeSocket!=NULL)
        {
            if(!QObject::connect(socket,&ConnectedSocket::readyRead,this,&Api_protocol_Qt::readForFirstHeader))
                abort();
            if(socket->bytesAvailable())
                readForFirstHeader();
        }
        else
        #endif
        #endif
        {
        if(!QObject::connect(socket,&ConnectedSocket::readyRead,this,&Api_protocol_Qt::parseIncommingData,Qt::QueuedConnection))//put queued to don't have circular loop Client -> Server -> Client
            abort();
        if(socket->bytesAvailable())
            parseIncommingData();
        }
    }
    if(!connect(socket,&ConnectedSocket::stateChanged,    this,&Api_protocol_Qt::stateChanged,Qt::QueuedConnection))//Qt::QueuedConnection mandatory, Qt::DirectConnection do wrong order call problem (disconnect before set stage 2 + new token to go on game server)
        abort();

/*    if(!connect(fightEngine,&Api_protocol_Qt::newError,  this,&Api_protocol_Qt::newError))
        abort();
    if(!connect(fightEngine,&Api_protocol_Qt::error,     this,&Api_protocol_Qt::errorFromFightEngine))
        abort();
    if(!connect(fightEngine,&Api_protocol_Qt::message,     this,&Api_protocol_Qt::message))
        abort();*/
    /*if(!connect(fightEngine,&Api_protocol_Qt::errorFightEngine,     this,&BaseWindow::stderror))
        abort();*/
    if(!connect(this,&Api_protocol_Qt::Qtrandom_seeds,this,&Api_protocol_Qt::newRandomNumber))
           abort();
    socketDisconnectedForReconnectFirstTry=false;
    resetAll();//->needed for     mLastGivenXP=0; and other stuff
}

Api_protocol_Qt::~Api_protocol_Qt()
{
}

void Api_protocol_Qt::stateChanged(QAbstractSocket::SocketState socketState)
{
    QAbstractSocket * socket = qobject_cast<QAbstractSocket *>(sender());
    if(socket!=nullptr)
        std::cout << "Api_protocol_Qt::stateChanged(" << std::to_string((int)socketState) << ") for " << socket->peerAddress().toString().toStdString() << ":" << std::to_string(socket->peerPort()) << std::endl;
    else
        std::cout << "Api_protocol_Qt::stateChanged(" << std::to_string((int)socketState) << ")" << std::endl;
    if(socketState==QAbstractSocket::ConnectedState)
    {
        // The SSL preamble byte that the server used to write at accept-
        // time was removed; nothing arrives on readyRead until our own
        // protocol header has been answered. So the *client* must take
        // the first step the moment the socket reaches ConnectedState.
        // readForFirstHeader is idempotent (haveFirstHeader gate), so
        // duplicate calls from a per-frontend stateChanged handler
        // (MainWindow / ConnexionManager) are harmless.
        if(!haveFirstHeader)
            readForFirstHeader();
    }
    if(socketState==QAbstractSocket::UnconnectedState)
    {
        if(socket!=nullptr)
            std::cout << "Api_protocol_Qt::stateChanged(" << std::to_string((int)socketState) << ") client!=NULL, client->stage(): " << stage() << " for " << socket->peerAddress().toString().toStdString() << ":" << std::to_string(socket->peerPort()) << std::endl;
        else
            std::cout << "Api_protocol_Qt::stateChanged(" << std::to_string((int)socketState) << ") client!=NULL, client->stage(): " << stage() << std::endl;
        if(stage()==StageConnexion::Stage2 || stage()==StageConnexion::Stage3)
        {
            if(socket!=nullptr)
                std::cout << "Api_protocol_Qt::stateChanged(" << std::to_string((int)socketState) << ") call socketDisconnectedForReconnect for " << socket->peerAddress().toString().toStdString() << ":" << std::to_string(socket->peerPort()) << std::endl;
            else
                std::cout << "Api_protocol_Qt::stateChanged(" << std::to_string((int)socketState) << ") call socketDisconnectedForReconnect" << std::endl;
            socketDisconnectedForReconnect();//need by call after closeSocket() because it call the reconnection
            return;
        }
    }
}

bool Api_protocol_Qt::haveBeatBot(const uint16_t &mapId, const uint8_t &botFightId) const
{
    //not CommonFightEngine::haveBeatBot(): that one is a stub that always says yes
    return Api_protocol::haveBeatBot(mapId,botFightId);
}

void Api_protocol_Qt::errorFromFightEngine(const std::string &error)
{
    emit QtnewError(error,error);
}

void Api_protocol_Qt::parseIncommingData()
{
    Api_protocol::parseIncommingData();
}

bool Api_protocol_Qt::disconnectClient()
{
    if(socket!=NULL)
        socket->disconnect();
    return Api_protocol::disconnectClient();
}

Player_private_and_public_informations &Api_protocol_Qt::get_public_and_private_informations()
{
    return get_player_informations();
}

const Player_private_and_public_informations &Api_protocol_Qt::get_public_and_private_informations_ro() const
{
    return get_player_informations_ro();
}

void Api_protocol_Qt::tryDisconnect()
{
    if(socket!=NULL)
        socket->disconnectFromHost();
}

void Api_protocol_Qt::disconnectFromHost()
{
    if(socket!=NULL)
        socket->disconnectFromHost();
}

void Api_protocol_Qt::QtsocketDestroyed()
{
    socketDestroyed();
}

void Api_protocol_Qt::socketDestroyed()
{
    socket=NULL;
    Api_protocol::socketDestroyed();
}

void Api_protocol_Qt::connectTheExternalSocketInternal()
{
    #ifndef CATCHCHALLENGER_NO_TCPSOCKET
    if(socket->sslSocket!=NULL)
    {
        if(socket->peerName().isEmpty() || socket->sslSocket->state()!=QSslSocket::SocketState::ConnectedState)
        {
            newError(std::string("Internal problem"),std::string("Api_protocol_Qt::connectTheExternalSocket() socket->sslSocket->peerAddress()==QHostAddress::Null: ")+
                     socket->peerName().toStdString()+"-"+std::to_string(socket->peerPort())+
                     ", state: "+std::to_string(socket->sslSocket->state())
                     );
            return;
        }
        //check the certificat
        {
            QDir datapackCert(QString("%1/cert/").arg(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)));
            datapackCert.mkpath(datapackCert.absolutePath());
            QFile certFile;
            if(stageConnexion==StageConnexion::Stage1)
                certFile.setFileName(datapackCert.absolutePath()+"/"+socket->peerName()+"-"+QString::number(socket->peerPort()));
            else if(stageConnexion==StageConnexion::Stage3 || stageConnexion==StageConnexion::Stage4)
            {
                if(selectedServerIndex==-1)
                {
                    parseError("Internal error, file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),std::string("Api_protocol_Qt::connectTheExternalSocket() selectedServerIndex==-1"));
                    return;
                }
                const ServerFromPoolForDisplay &serverFromPoolForDisplay=serverOrdenedList.at(selectedServerIndex);
                certFile.setFileName(
                            datapackCert.absolutePath()+QString("/")+
                                     QString::fromStdString(serverFromPoolForDisplay.host)+QString("-")+
                            QString::number(serverFromPoolForDisplay.port)
                            );
            }
            else
            {
                parseError("Internal error, file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),std::string("Api_protocol_Qt::connectTheExternalSocket() stageConnexion!=StageConnexion::Stage1/3"));
                return;
            }
            if(certFile.exists())
            {
                if(socket->sslSocket->mode()==QSslSocket::UnencryptedMode)
                {
                    #if (!defined(CATCHCHALLENGER_VERSION_SOLO) || defined(CATCHCHALLENGER_MULTI)) && ! defined(CATCHCHALLENGER_BOT_TESTCONNECT)
                    /*SslCert sslCert(NULL);
                    sslCert.exec();
                    if(sslCert.validated())
                        saveCert(certFile.fileName().toStdString());
                    else
                    {
                        socket->sslSocket->disconnectFromHost();
                        return;
                    }*/
                    #endif
                }
                else if(certFile.open(QIODevice::ReadOnly))
                {
                    if(socket->sslSocket->peerCertificate().publicKey().toPem()!=certFile.readAll())
                    {
                        #if (!defined(CATCHCHALLENGER_VERSION_SOLO) || defined(CATCHCHALLENGER_MULTI)) && ! defined(CATCHCHALLENGER_BOT_TESTCONNECT)
                        /*SslCert sslCert(NULL);
                        sslCert.exec();
                        if(sslCert.validated())
                            saveCert(certFile.fileName().toStdString());
                        else
                        {
                            socket->sslSocket->disconnectFromHost();
                            return;
                        }*/
                        #endif
                    }
                    certFile.close();
                }
            }
            else
            {
                if(socket->sslSocket->mode()!=QSslSocket::UnencryptedMode)
                    saveCert(certFile.fileName().toStdString());

            }
        }
    }
    /*else
    {
        newError(std::string("Internal problem"),std::string("Api_protocol_Qt::connectTheExternalSocket() socket->sslSocket==NULL"));
        return;
    }*/
    #endif
    //continue the normal procedure
    Api_protocol::connectTheExternalSocketInternal();

    if(stageConnexion==StageConnexion::Stage1)
        if(!QObject::connect(socket,&ConnectedSocket::readyRead,this,&Api_protocol_Qt::parseIncommingData,Qt::QueuedConnection))//put queued to don't have circular loop Client -> Server -> Client
            abort();
    if(socket->bytesAvailable())
        parseIncommingData();
}

#ifndef CATCHCHALLENGER_NO_TCPSOCKET
void Api_protocol_Qt::saveCert(const std::string &file)
{
    if(socket->sslSocket==NULL)
        return;
    QFile certFile(QString::fromStdString(file));
    if(socket->sslSocket->mode()==QSslSocket::UnencryptedMode)
        certFile.remove();
    else
    {
        if(certFile.open(QIODevice::WriteOnly))
        {
            qDebug() << "Register the certificate into" << certFile.fileName();
            /*qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::Organization);
            qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::CommonName);
            qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::LocalityName);
            qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::OrganizationalUnitName);
            qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::CountryName);
            qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::StateOrProvinceName);
            qDebug() << socket->sslSocket->peerCertificate().issuerInfo(QSslCertificate::EmailAddress);*/
            certFile.write(socket->sslSocket->peerCertificate().publicKey().toPem());
            certFile.close();
        }
    }
}
#endif

void Api_protocol_Qt::useSeed(const CATCHCHALLENGER_TYPE_PLANT &plant_id)
{
    Api_protocol::useSeed(plant_id);
}

void Api_protocol_Qt::collectMaturePlant()
{
    Api_protocol::collectMaturePlant();
}

void Api_protocol_Qt::destroyObject(const uint16_t &object,const uint32_t &quantity)
{
    Api_protocol::destroyObject(object,quantity);
}

void Api_protocol_Qt::readForFirstHeader()
{
    if(haveFirstHeader)
        return;
    if(stageConnexion==StageConnexion::Stage2)
    {
        message("stageConnexion=CatchChallenger::Api_protocol_Qt::StageConnexion::Stage3 set at "+std::string(__FILE__)+":"+std::to_string(__LINE__));
        stageConnexion=StageConnexion::Stage3;
    }
    // SSL preamble byte was removed; trigger straight into the post-handshake
    // path that previously fired after reading buffer[0]==0x00.
    haveFirstHeader=true;
    connectTheExternalSocketInternal();
}

void Api_protocol_Qt::sslHandcheckIsFinished()
{
     Api_protocol::sslHandcheckIsFinished();
}

void Api_protocol_Qt::resetAll()
{
    messageParsingLayer("Api_protocol::resetAll(): stageConnexion=CatchChallenger::Api_protocol::StageConnexion::Stage1 set at "+std::string(__FILE__)+":"+std::to_string(__LINE__));
    // Same guard as Api_protocol::resetAll(): only seed the default
    // app-local datapack path when nothing has been set yet. Otherwise
    // a transient resetAll() during the WS connect flow clobbers the
    // per-server cache path (set by ConnexionManager via
    // client->setDatapackPath()) — every later read returns
    // "<app_dir>/datapack/" and the subsequent character-load path
    // looks for skin/fighter/ relative to that empty dir, aborting.
    if(mDatapackBase.empty())
    {
        mDatapackBase=QCoreApplication::applicationDirPath().toStdString()+"/datapack/";
        #ifdef Q_OS_ANDROID
        mDatapackBase=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdString()+"/datapack/";
        #endif
        mDatapackMain=mDatapackBase+"map/main/[main]/";
        mDatapackSub=mDatapackMain+"sub/[sub]/";
    }
    Api_protocol::resetAll();

    mLastGivenXP=0;
    fightInProgress.botId=255;
    fightInProgress.mapId=65535;

    randomSeeds.clear();
    fightEffectList.clear();
    pendingEvolutions.clear();

    battleCurrentMonster.clear();
    battleStat.clear();

    CommonFightEngine::resetAll();
}

bool Api_protocol_Qt::tryLogin(const std::string &login, const std::string &pass)
{
    socketDisconnectedForReconnectFirstTry=false;
    std::string peerName=socket->peerName().toStdString();
    if(peerName.size()>255)
    {
        newError(QObject::tr("Hostname too big").toStdString(),std::string("Hostname too big"));
        return false;
    }
    return Api_protocol::tryLogin(login,pass);
}

std::string Api_protocol_Qt::socketDisconnectedForReconnect()
{
    if(socketDisconnectedForReconnectFirstTry)
        return std::string();
    socketDisconnectedForReconnectFirstTry=true;
    std::string returnVar=Api_protocol::socketDisconnectedForReconnect();
    const ServerFromPoolForDisplay &serverFromPoolForDisplay=serverOrdenedList.at(selectedServerIndex);
    std::cout << "try reconnect on game server: " << serverFromPoolForDisplay.host << ":" << std::to_string(serverFromPoolForDisplay.port) << std::endl;
    if(socket==NULL)
    {
        parseError("Internal error, file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),std::string("socket==NULL with Api_protocol_Qt::socketDisconnectedForReconnect()"));
        return serverFromPoolForDisplay.host+":"+std::to_string(serverFromPoolForDisplay.port);
    }
    socket->connectToHost(QString::fromStdString(serverFromPoolForDisplay.host),serverFromPoolForDisplay.port);
    return returnVar;
}

void Api_protocol_Qt::send_player_direction(const CatchChallenger::Direction &the_direction)
{
    Api_protocol::send_player_direction(the_direction);
}

void Api_protocol_Qt::newError(const std::string &error,const std::string &detailedError)
{
    emit QtnewError(error,detailedError);
}
void Api_protocol_Qt::message(const std::string &message)
{
    emit Qtmessage(message);
}
void Api_protocol_Qt::lastReplyTime(const uint32_t &time)
{
    emit QtlastReplyTime(time);
}

//protocol/connection info
void Api_protocol_Qt::disconnected(const std::string &reason)
{
    emit Qtdisconnected(reason);
}
void Api_protocol_Qt::notLogged(const std::string &reason)
{
    emit QtnotLogged(reason);
}
void Api_protocol_Qt::logged(const std::vector<std::vector<CharacterEntry> > &characterEntryList)
{
    emit Qtlogged(characterEntryList);
}
void Api_protocol_Qt::protocol_is_good()
{
    emit Qtprotocol_is_good();
}
void Api_protocol_Qt::connectedOnLoginServer()
{
    emit QtconnectedOnLoginServer();
}
void Api_protocol_Qt::connectingOnGameServer()
{
    emit QtconnectingOnGameServer();
}
void Api_protocol_Qt::connectedOnGameServer()
{
    emit QtconnectedOnGameServer();
}
void Api_protocol_Qt::haveDatapackMainSubCode()
{
    emit QthaveDatapackMainSubCode();
}
void Api_protocol_Qt::gatewayCacheUpdate(const uint8_t gateway,const uint8_t progression)
{
    emit QtgatewayCacheUpdate(gateway,progression);
}

//general info
void Api_protocol_Qt::number_of_player(const PLAYER_INDEX_FOR_CONNECTED &number,const PLAYER_INDEX_FOR_CONNECTED &max_players)
{
    emit Qtnumber_of_player(number,max_players);
}
void Api_protocol_Qt::random_seeds(const std::string &data)
{
    emit Qtrandom_seeds(data);
}

//character
void Api_protocol_Qt::newCharacterId(const uint8_t &returnCode,const uint32_t &characterId)
{
    emit QtnewCharacterId(returnCode,characterId);
}
void Api_protocol_Qt::haveCharacter(const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const Direction &last_direction)
{
    have_current_player_info(player_informations);
    emit QthaveCharacter(mapIndex,x,y,last_direction);
}
//events
void Api_protocol_Qt::setEvents(const std::vector<std::pair<uint8_t,uint8_t> > &events)
{
    emit QtsetEvents(events);
}
void Api_protocol_Qt::newEvent(const uint8_t &event,const uint8_t &event_value)
{
    emit QtnewEvent(event,event_value);
}

//map move
void Api_protocol_Qt::insert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CatchChallenger::Player_public_informations &player,const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const CatchChallenger::Direction &direction)
{
    emit Qtinsert_player(simplifiedIndex,player,mapId,x,y,direction);
}
void Api_protocol_Qt::move_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &id,const std::vector<std::pair<uint8_t,CatchChallenger::Direction> > &movement)
{
    emit Qtmove_player(id,movement);
}
void Api_protocol_Qt::remove_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &id)
{
    emit Qtremove_player(id);
}
void Api_protocol_Qt::reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &id,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction)
{
    emit Qtreinsert_player(id,x,y,direction);
}
void Api_protocol_Qt::full_reinsert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &id,const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE y,const CatchChallenger::Direction &direction)
{
    emit Qtfull_reinsert_player(id,mapId,x,y,direction);
}
void Api_protocol_Qt::dropAllPlayerOnTheMap()
{
    emit QtdropAllPlayerOnTheMap();
}
void Api_protocol_Qt::teleportTo(const CATCHCHALLENGER_TYPE_MAPID &mapId,const COORD_TYPE &x,const COORD_TYPE &y,const CatchChallenger::Direction &direction)
{
    emit QtteleportTo(mapId,x,y,direction);
}

//crafting
void Api_protocol_Qt::recipeUsed(const RecipeUsage &recipeUsage)
{
    emit QtrecipeUsed(recipeUsage);
}
//inventory
void Api_protocol_Qt::objectUsed(const ObjectUsage &objectUsage)
{
    emit QtobjectUsed(objectUsage);
}
void Api_protocol_Qt::monsterCatch(const bool &success)
{
    emit QtmonsterCatch(success);
}

//chat
void Api_protocol_Qt::new_chat_text(const CatchChallenger::Chat_type &chat_type,const std::string &text,const std::string &pseudo,const CatchChallenger::Player_type &player_type)
{
    emit Qtnew_chat_text(chat_type,text,pseudo,player_type);
}
void Api_protocol_Qt::new_system_text(const CatchChallenger::Chat_type &chat_type,const std::string &text)
{
    emit Qtnew_system_text(chat_type,text);
}

//player info
void Api_protocol_Qt::have_current_player_info(const CatchChallenger::Player_private_and_public_informations &informations)
{
    std::cerr << "Api_protocol_Qt::have_current_player_info()" << std::endl;
    emit Qthave_current_player_info(informations);
    updateCanDoFight();
}
void Api_protocol_Qt::have_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items)
{
    emit Qthave_inventory(items);
}
void Api_protocol_Qt::add_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items)
{
    emit Qtadd_to_inventory(items);
}
void Api_protocol_Qt::remove_to_inventory(const std::unordered_map<CATCHCHALLENGER_TYPE_ITEM,uint32_t> &items)
{
    emit Qtremove_to_inventory(items);
}

//datapack
void Api_protocol_Qt::haveTheDatapack()
{
    std::cerr << "Api_protocol_Qt::haveTheDatapack()" << std::endl;
    emit QthaveTheDatapack();
}
void Api_protocol_Qt::haveTheDatapackMainSub()
{
    emit QthaveTheDatapackMainSub();
}
//base
void Api_protocol_Qt::newFileBase(const std::string &fileName,const std::string &data)
{
    emit QtnewFileBase(fileName,data);
}
void Api_protocol_Qt::newHttpFileBase(const std::string &url,const std::string &fileName)
{
    emit QtnewHttpFileBase(url,fileName);
}
void Api_protocol_Qt::removeFileBase(const std::string &fileName)
{
    emit QtremoveFileBase(fileName);
}
void Api_protocol_Qt::datapackSizeBase(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize)
{
    emit QtdatapackSizeBase(datapckFileNumber,datapckFileSize);
}
//main
void Api_protocol_Qt::newFileMain(const std::string &fileName,const std::string &data)
{
    emit QtnewFileMain(fileName,data);
}
void Api_protocol_Qt::newHttpFileMain(const std::string &url,const std::string &fileName)
{
    emit QtnewHttpFileMain(url,fileName);
}
void Api_protocol_Qt::removeFileMain(const std::string &fileName)
{
    emit QtremoveFileMain(fileName);
}
void Api_protocol_Qt::datapackSizeMain(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize)
{
    emit QtdatapackSizeMain(datapckFileNumber,datapckFileSize);
}
//sub
void Api_protocol_Qt::newFileSub(const std::string &fileName,const std::string &data)
{
    emit QtnewFileSub(fileName,data);
}
void Api_protocol_Qt::newHttpFileSub(const std::string &url,const std::string &fileName)
{
    emit QtnewHttpFileSub(url,fileName);
}
void Api_protocol_Qt::removeFileSub(const std::string &fileName)
{
    emit QtremoveFileSub(fileName);
}
void Api_protocol_Qt::datapackSizeSub(const DATAPACK_FILE_NUMBER &datapckFileNumber,const uint32_t &datapckFileSize)
{
    emit QtdatapackSizeSub(datapckFileNumber,datapckFileSize);
}

//shop
void Api_protocol_Qt::haveShopList(const std::vector<ItemToSellOrBuy> &items)
{
    emit QthaveShopList(items);
}
void Api_protocol_Qt::haveBuyObject(const BuyStat &stat,const uint32_t &newPrice)
{
    emit QthaveBuyObject(stat,newPrice);
}
void Api_protocol_Qt::haveSellObject(const SoldStat &stat,const uint32_t &newPrice)
{
    emit QthaveSellObject(stat,newPrice);
}

//factory
void Api_protocol_Qt::haveFactoryList(const uint32_t &remainingProductionTime,const std::vector<ItemToSellOrBuy> &resources,const std::vector<ItemToSellOrBuy> &products)
{
    emit QthaveFactoryList(remainingProductionTime,resources,products);
}
void Api_protocol_Qt::haveBuyFactoryObject(const BuyStat &stat,const uint32_t &newPrice)
{
    emit QthaveBuyFactoryObject(stat,newPrice);
}
void Api_protocol_Qt::haveSellFactoryObject(const SoldStat &stat,const uint32_t &newPrice)
{
    emit QthaveSellFactoryObject(stat,newPrice);
}

//trade
void Api_protocol_Qt::tradeRequested(const std::string &pseudo,const uint8_t &skinInt)
{
    emit QttradeRequested(pseudo,skinInt);
}
void Api_protocol_Qt::tradeAcceptedByOther(const std::string &pseudo,const uint8_t &skinInt)
{
    emit QttradeAcceptedByOther(pseudo,skinInt);
}
void Api_protocol_Qt::tradeCanceledByOther()
{
    emit QttradeCanceledByOther();
}
void Api_protocol_Qt::tradeFinishedByOther()
{
    emit QttradeFinishedByOther();
}
void Api_protocol_Qt::tradeValidatedByTheServer()
{
    emit QttradeValidatedByTheServer();
}
void Api_protocol_Qt::tradeAddTradeCash(const uint64_t &cash)
{
    emit QttradeAddTradeCash(cash);
}
void Api_protocol_Qt::tradeAddTradeObject(const CATCHCHALLENGER_TYPE_ITEM &item,const uint32_t &quantity)
{
    emit QttradeAddTradeObject(item,quantity);
}
void Api_protocol_Qt::tradeAddTradeMonster(const CatchChallenger::PlayerMonster &monster)
{
    emit QttradeAddTradeMonster(monster);
}

//battle
void Api_protocol_Qt::battleRequested(const std::string &pseudo,const uint8_t &skinInt)
{
    emit QtbattleRequested(pseudo,skinInt);
}
void Api_protocol_Qt::battleAcceptedByOther(const std::string &pseudo,const uint8_t &skinId,const std::vector<uint8_t> &stat,const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster)
{
    emit QtbattleAcceptedByOther(pseudo,skinId,stat,monsterPlace,publicPlayerMonster);
}
void Api_protocol_Qt::battleCanceledByOther()
{
    emit QtbattleCanceledByOther();
}
void Api_protocol_Qt::sendBattleReturn(const std::vector<Skill::AttackReturn> &attackReturn)
{
    emit QtsendBattleReturn(attackReturn);
}

//clan
void Api_protocol_Qt::clanActionSuccess(const uint32_t &clanId)
{
    emit QtclanActionSuccess(clanId);
}
void Api_protocol_Qt::clanActionFailed()
{
    emit QtclanActionFailed();
}
void Api_protocol_Qt::clanDissolved()
{
    emit QtclanDissolved();
}
void Api_protocol_Qt::clanInformations(const std::string &name)
{
    emit QtclanInformations(name);
}
void Api_protocol_Qt::clanInvite(const uint32_t &clanId,const std::string &name)
{
    emit QtclanInvite(clanId,name);
}
void Api_protocol_Qt::cityCapture(const uint32_t &remainingTime,const uint8_t &type)
{
    emit QtcityCapture(remainingTime,type);
}

//city
void Api_protocol_Qt::captureCityYourAreNotLeader()
{
    emit QtcaptureCityYourAreNotLeader();
}
void Api_protocol_Qt::captureCityYourLeaderHaveStartInOtherCity(const std::string &zone)
{
    emit QtcaptureCityYourLeaderHaveStartInOtherCity(zone);
}
void Api_protocol_Qt::captureCityPreviousNotFinished()
{
    emit QtcaptureCityPreviousNotFinished();
}
void Api_protocol_Qt::captureCityStartBattle(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count)
{
    emit QtcaptureCityStartBattle(player_count,clan_count);
}
void Api_protocol_Qt::captureCityStartBotFight(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count,const uint32_t &fightId)
{
    emit QtcaptureCityStartBotFight(player_count,clan_count,fightId);
}
void Api_protocol_Qt::captureCityDelayedStart(const PLAYER_INDEX_FOR_CONNECTED &player_count,const uint16_t &clan_count)
{
    emit QtcaptureCityDelayedStart(player_count,clan_count);
}
void Api_protocol_Qt::captureCityWin()
{
    emit QtcaptureCityWin();
}

std::string Api_protocol_Qt::getLanguage() const
{
    #ifndef CATCHCHALLENGER_BOT
        #ifndef CATCHCHALLENGER_BOT_TESTCONNECT
        return Language::language.getLanguage().toStdString();
        #else
        return "en";
        #endif
    #else
    return "en";
    #endif
}

void Api_protocol_Qt::closeSocket()
{
    if(socket!=nullptr)
        socket->close();
}

ssize_t Api_protocol_Qt::readFromSocket(char * data, const size_t &size)
{
    if(socket!=nullptr)
        return socket->read(data,size);
    //No socket (e.g. disconnected mid-fight, then a stray packet is processed):
    //fail gracefully instead of abort()ing — the protocol layer treats a count
    //!= size as a failed I/O and disconnects cleanly. A stray read/write must
    //NEVER crash the client (e.g. a skill sent right as a lost fight tears down).
    std::cerr << "Api_protocol_Qt::readFromSocket() with no socket, dropping read" << std::endl;
    return -1;
}

ssize_t Api_protocol_Qt::writeToSocket(const char * const data, const size_t &size)
{
    if(socket!=nullptr)
        return socket->write(data,size);
    std::cerr << "Api_protocol_Qt::writeToSocket() with no socket, dropping write" << std::endl;
    return -1;
}

void Api_protocol_Qt::error(const std::string &error)
{
    emit QtnewError(error,error);
}

void Api_protocol_Qt::setBattleMonster(const std::vector<uint8_t> &stat,const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster)
{
    if(!battleCurrentMonster.empty() || !battleStat.empty() || !botFightMonsters.empty())
    {
        error("have already monster to set battle monster");
        return;
    }
    if(stat.empty())
    {
        error("monster list size can't be empty");
        return;
    }
    if(monsterPlace<=0 || monsterPlace>stat.size())
    {
        error("monsterPlace greater than monster list");
        return;
    }
    startTheFight();
    battleCurrentMonster.push_back(publicPlayerMonster);
    battleStat=stat;
    battleMonsterPlace.push_back(monsterPlace);
    mLastGivenXP=0;
}

void Api_protocol_Qt::setBotMonster(const std::vector<PlayerMonster> &botFightMonsters,const FightInProgressType &fightInProgress)
{
    if(!battleCurrentMonster.empty() || !battleStat.empty() || !this->botFightMonsters.empty())
    {
        error("have already monster to set bot monster");
        return;
    }
    if(botFightMonsters.empty())
    {
        error("monster list size can't be empty");
        return;
    }
    if(this->fightInProgress.mapId!=65535)
    {
        error("Api_protocol_Qt::setBotMonster() fightId!=0");
        return;
    }
    startTheFight();
    this->fightInProgress=fightInProgress;
    this->botFightMonsters=botFightMonsters;
    unsigned int index=0;
    while(index<botFightMonsters.size())
    {
        botMonstersStat.push_back(0x01);
        index++;
    }
    mLastGivenXP=0;
}

bool Api_protocol_Qt::dropKOCurrentMonster()
{
    const bool wasInBotFight=!botFightMonsters.empty();
    const bool &v=CommonFightEngine::dropKOCurrentMonster();
    if(!haveAnotherMonsterOnThePlayerToFight() || !isInFight())
    {
        finishTheTurn(wasInBotFight);
//        this->fightId=0;
    }
    return v;
}

bool Api_protocol_Qt::addBattleMonster(const uint8_t &monsterPlace,const PublicPlayerMonster &publicPlayerMonster)
{
    if(battleStat.empty())
    {
        error("not monster stat list loaded");
        return false;
    }
    /*if(monsterPlace<=0 || monsterPlace>battleStat.size())
    {
        error("monsterPlace greater than monster list: "+std::to_string(monsterPlace));
        return false;
    }*/
    battleCurrentMonster.push_back(publicPlayerMonster);
    battleMonsterPlace.push_back(monsterPlace);
    return true;
}

bool Api_protocol_Qt::haveWin()
{
    if(!wildMonsters.empty())
    {
        if(wildMonsters.size()==1)
        {
            if(wildMonsters.front().hp==0)
            {
                emit message("remain one KO wild monsters");
                return true;
            }
            else
            {
                emit message("remain one wild monsters");
                return false;
            }
        }
        else
        {
            emit message(QStringLiteral("remain %1 wild monsters").arg(wildMonsters.size()).toStdString());
            return false;
        }
    }
    if(!botFightMonsters.empty())
    {
        if(botFightMonsters.size()==1)
        {
            if(botFightMonsters.front().hp==0)
            {
                emit message("remain one KO botMonsters monsters");
                return true;
            }
            else
            {
                emit message("remain one botMonsters monsters");
                return false;
            }
        }
        else
        {
            emit message(QStringLiteral("remain %1 bot monsters").arg(botFightMonsters.size()).toStdString());
            return false;
        }
    }
    if(!battleCurrentMonster.empty())
    {
        if(battleCurrentMonster.size()==1)
        {
            if(battleCurrentMonster.front().hp==0)
            {
                emit message("remain one KO battleCurrentMonster monsters");
                return true;
            }
            else
            {
                emit message("remain one battleCurrentMonster monsters");
                return false;
            }
        }
        else
        {
            emit message(QStringLiteral("remain %1 battle monsters").arg(battleCurrentMonster.size()).toStdString());
            return false;
        }
    }
    emit message("no remaining monsters");
    return true;
}

bool Api_protocol_Qt::dropKOOtherMonster()
{
    bool commonReturn=CommonFightEngine::dropKOOtherMonster();

    bool battleReturn=false;
    if(!battleCurrentMonster.empty())
    {
        if(!battleStat.empty() && battleMonsterPlace.front()<battleStat.size())
        {
            battleCurrentMonster.erase(battleCurrentMonster.cbegin());
            battleStat[battleMonsterPlace.front()]=0x02;//not able to battle
            battleMonsterPlace.erase(battleMonsterPlace.cbegin());
        }
        battleReturn=true;
    }
    bool haveValidMonster=false;
    unsigned int index=0;
    while(index<battleStat.size())
    {
        if(battleStat.at(index)==0x01)
        {
            haveValidMonster=true;
            break;
        }
        index++;
    }
    if(!haveValidMonster)
        battleStat.clear();

    return commonReturn || battleReturn;
}

void Api_protocol_Qt::fightFinished()
{
    battleCurrentMonster.clear();
    battleStat.clear();
    battleMonsterPlace.clear();
    doTurnIfChangeOfMonster=true;
    fightInProgress.botId=255;
    fightInProgress.mapId=65535;
    CommonFightEngine::fightFinished();
}

bool Api_protocol_Qt::isInFight() const
{
    if(CommonFightEngine::isInFight())
        return true;
    else if(!battleStat.empty())
        return true;
    else
        return false;
}

std::vector<uint8_t> Api_protocol_Qt::addPlayerMonster(const PlayerMonster &playerMonster)
{
    /*if(client==nullptr)
    {
        emit error("client==nullptr Api_protocol_Qt::addPlayerMonster() single");
        return std::vector<uint8_t>();
    }*/

    std::vector<PlayerMonster> monsterList;
    monsterList.push_back(playerMonster);

    return addPlayerMonster(monsterList);
}

std::vector<uint8_t> Api_protocol_Qt::addPlayerMonster(const std::vector<PlayerMonster> &playerMonster)
{
    /*if(client==nullptr)
    {
        emit error("client==nullptr Api_protocol_Qt::addPlayerMonster() multiple");
        return std::vector<uint8_t>();
    }*/
    std::vector<uint8_t> positionList;
    const uint8_t basePosition=static_cast<uint8_t>(player_informations.monsters.size());
    Player_private_and_public_informations &informations=get_player_informations();
    unsigned int index=0;
    while(index<playerMonster.size())
    {
        const PlayerMonster &m=playerMonster.at(index);
        const CATCHCHALLENGER_TYPE_MONSTER &monsterId=m.monster;
        if(informations.encyclopedia_monster!=NULL)
            informations.encyclopedia_monster[monsterId/8]|=(1<<(7-monsterId%8));
        else
            std::cerr << "Api_protocol_Qt::addPlayerMonster(std::vector): encyclopedia_monster is null, unable to set" << std::endl;
        positionList.push_back(basePosition+static_cast<uint8_t>(index));
        index++;
    }
    CommonFightEngine::addPlayerMonster(playerMonster);
    return positionList;
}

bool Api_protocol_Qt::internalTryEscape()
{
    emit message("BaseWindow::on_toolButtonFightQuit_clicked(): emit tryEscape()");
    Api_protocol::sendTryEscape();
    return CommonFightEngine::internalTryEscape();
}

bool Api_protocol_Qt::tryCatchClient(const uint16_t &item)
{
    if(!playerMonster_catchInProgress.empty())
    {
        error("Añready try catch in progress");
        return false;
    }
    if(wildMonsters.empty())
    {
        error("Try catch when not with wild");
        return false;
    }
    emit message("Api_protocol_Qt::tryCapture(): emit tryCapture()");
    Api_protocol::useObject(item);
    PlayerMonster newMonster;
    newMonster.character_origin=0;
    newMonster.buffs=wildMonsters.front().buffs;
    newMonster.catched_with=item;
    newMonster.egg_step=0;
    newMonster.gender=wildMonsters.front().gender;
    newMonster.hp=wildMonsters.front().hp;
    #ifndef CATCHCHALLENGER_VERSION_SINGLESERVER
    newMonster.id=0;//unknown at this time
    #endif
    newMonster.level=wildMonsters.front().level;
    newMonster.monster=wildMonsters.front().monster;
    newMonster.remaining_xp=0;
    newMonster.skills=wildMonsters.front().skills;
    playerMonster_catchInProgress.push_back(newMonster);
    //need wait the server reply, monsterCatch(const bool &success)
    return true;
}

bool Api_protocol_Qt::catchInProgress() const
{
    return !playerMonster_catchInProgress.empty();
}

uint32_t Api_protocol_Qt::catchAWild(const bool &toStorage, const PlayerMonster &newMonster)
{
    Q_UNUSED(toStorage);
    Q_UNUSED(newMonster);
    return 0;
}

Skill::AttackReturn Api_protocol_Qt::doTheCurrentMonsterAttack(const uint16_t &skill,const uint8_t &skillLevel)
{
    fightEffectList.push_back(CommonFightEngine::doTheCurrentMonsterAttack(skill,skillLevel));
    return fightEffectList.back();
}

bool Api_protocol_Qt::applyCurrentLifeEffectReturn(const Skill::LifeEffectReturn &effectReturn)
{
    PlayerMonster * playerMonster=getCurrentMonster();
    if(playerMonster==NULL)
    {
        emit message("No current monster at apply current life effect");
        return false;
    }
    #ifdef DEBUG_CLIENT_BATTLE
    emit message("applyCurrentLifeEffectReturn on: "+QString::number(effectReturn.on));
    #endif
    int32_t quantity;
    Monster::Stat stat=getStat(CatchChallenger::CommonDatapack::commonDatapack.get_monster(playerMonster->monster),playerMonster->level);
    switch(effectReturn.on)
    {
        case ApplyOn_AloneEnemy:
        case ApplyOn_AllEnemy:
        {

            PublicPlayerMonster *publicPlayerMonster;
            if(!wildMonsters.empty())
                publicPlayerMonster=&wildMonsters.front();
            else if(!botFightMonsters.empty())
                publicPlayerMonster=&botFightMonsters.front();
            else if(!battleCurrentMonster.empty())
                publicPlayerMonster=&battleCurrentMonster.front();
            else
            {
                emit newError(tr("Internal error").toStdString()+", file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),"unknown other monster type");
                return false;
            }
            quantity=effectReturn.quantity;
            qDebug() << "applyCurrentLifeEffect() add hp on the ennemy " << quantity;
            if(quantity<0 && (-quantity)>(int32_t)publicPlayerMonster->hp)
            {
                qDebug() << "applyCurrentLifeEffect() ennemy is KO";
                publicPlayerMonster->hp=0;
                ableToFight=false;
            }
            else if(quantity>0 && quantity>(int32_t)(stat.hp-publicPlayerMonster->hp))
            {
                qDebug() << "applyCurrentLifeEffect() ennemy is fully healled";
                publicPlayerMonster->hp=stat.hp;
            }
            else
                publicPlayerMonster->hp+=quantity;
        }
        break;
        case ApplyOn_Themself:
        case ApplyOn_AllAlly:
            quantity=effectReturn.quantity;
            qDebug() << "applyCurrentLifeEffect() add hp " << quantity;
            if(quantity<0 && (-quantity)>(int32_t)playerMonster->hp)
            {
                qDebug() << "applyCurrentLifeEffect() current monster is KO";
                playerMonster->hp=0;
            }
            else if(quantity>0 && quantity>(int32_t)(stat.hp-playerMonster->hp))
            {
                qDebug() << "applyCurrentLifeEffect() you are fully healled";
                playerMonster->hp=stat.hp;
            }
            else
                playerMonster->hp+=quantity;
        break;
        default:
            qDebug() << "Not apply match, can't apply the buff";
        break;
    }
    return true;
}

void Api_protocol_Qt::addAndApplyAttackReturnList(const std::vector<Skill::AttackReturn> &attackReturnList)
{
    qDebug() << "addAndApplyAttackReturnList()";
    unsigned int index=0;
    unsigned int sub_index=0;
    while(index<attackReturnList.size())
    {
        const Skill::AttackReturn &attackReturn=attackReturnList.at(index);
        if(attackReturn.success)
        {
            sub_index=0;
            while(sub_index<attackReturn.addBuffEffectMonster.size())
            {
                Skill::BuffEffect buff=attackReturn.addBuffEffectMonster.at(sub_index);
                if(!attackReturn.doByTheCurrentMonster)
                    buff.on=invertApplyOn(buff.on);
                qDebug() << "addAndApplyAttackReturnList() buff on " << +buff.on << ", buff:" << +buff.buff << ", buff level:" << +buff.level;
                addCurrentBuffEffect(buff);
                sub_index++;
            }
            sub_index=0;
            while(sub_index<attackReturn.removeBuffEffectMonster.size())
            {
                Skill::BuffEffect buff=attackReturn.removeBuffEffectMonster.at(sub_index);
                if(!attackReturn.doByTheCurrentMonster)
                    buff.on=invertApplyOn(buff.on);
                qDebug() << "addAndApplyAttackReturnList() buff on " << +buff.on << ", buff:" << +buff.buff << ", buff level:" << +buff.level;
                removeBuffEffectFull(buff);
                sub_index++;
            }
            sub_index=0;
            while(sub_index<attackReturn.lifeEffectMonster.size())
            {
                Skill::LifeEffectReturn lifeEffect=attackReturn.lifeEffectMonster.at(sub_index);
                if(!attackReturn.doByTheCurrentMonster)
                    lifeEffect.on=invertApplyOn(lifeEffect.on);
                qDebug() << "addAndApplyAttackReturnList() life effect on " << +lifeEffect.on << ", quantity:" << lifeEffect.quantity;
                if(!applyCurrentLifeEffectReturn(lifeEffect))
                {
                    emit newError(tr("Internal error").toStdString()+", file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),
                                  "Error applying the life effect");
                    return;
                }
                sub_index++;
            }
            sub_index=0;
            while(sub_index<attackReturn.buffLifeEffectMonster.size())
            {
                Skill::LifeEffectReturn buffEffect=attackReturn.buffLifeEffectMonster.at(sub_index);
                if(!attackReturn.doByTheCurrentMonster)
                    buffEffect.on=invertApplyOn(buffEffect.on);
                qDebug() << "addAndApplyAttackReturnList() life effect on " << +buffEffect.on << ", quantity:" << buffEffect.quantity;
                if(!applyCurrentLifeEffectReturn(buffEffect))
                {
                    emit newError(tr("Internal error").toStdString()+", file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),
                                  "Error applying the life effect");
                    return;
                }
                sub_index++;
            }
        }
        index++;
    }
    this->fightEffectList.insert(this->fightEffectList.cend(),attackReturnList.cbegin(),attackReturnList.cend());
}

PublicPlayerMonster * Api_protocol_Qt::getOtherMonster()
{
    if(!battleCurrentMonster.empty())
        return (PublicPlayerMonster *)&battleCurrentMonster.front();
    return CommonFightEngine::getOtherMonster();
}

uint8_t Api_protocol_Qt::getOtherSelectedMonsterNumber() const
{
    return 0;
}

std::vector<Skill::AttackReturn> Api_protocol_Qt::getAttackReturnList() const
{
    return fightEffectList;
}

Skill::AttackReturn Api_protocol_Qt::getFirstAttackReturn() const
{
    return fightEffectList.front();
}

Skill::AttackReturn Api_protocol_Qt::generateOtherAttack()
{
    fightEffectList.push_back(CommonFightEngine::generateOtherAttack());
    return fightEffectList.back();
}

void Api_protocol_Qt::removeTheFirstLifeEffectAttackReturn()
{
    if(fightEffectList.empty())
        return;
    if(!fightEffectList.front().lifeEffectMonster.empty())
        fightEffectList.front().lifeEffectMonster.erase(fightEffectList.front().lifeEffectMonster.begin());
}

void Api_protocol_Qt::removeTheFirstBuffEffectAttackReturn()
{
    if(fightEffectList.empty())
        return;
    if(!fightEffectList.front().buffLifeEffectMonster.empty())
        fightEffectList.front().buffLifeEffectMonster.erase(fightEffectList.front().buffLifeEffectMonster.begin());
}

void Api_protocol_Qt::removeTheFirstAddBuffEffectAttackReturn()
{
    if(fightEffectList.empty())
        return;
    if(!fightEffectList.front().addBuffEffectMonster.empty())
        fightEffectList.front().addBuffEffectMonster.erase(fightEffectList.front().addBuffEffectMonster.begin());
}

void Api_protocol_Qt::removeTheFirstRemoveBuffEffectAttackReturn()
{
    if(fightEffectList.empty())
        return;
    if(!fightEffectList.front().removeBuffEffectMonster.empty())
        fightEffectList.front().removeBuffEffectMonster.erase(fightEffectList.front().removeBuffEffectMonster.begin());
}

void Api_protocol_Qt::removeTheFirstAttackReturn()
{
    if(!fightEffectList.empty())
        fightEffectList.erase(fightEffectList.cbegin());
}

bool Api_protocol_Qt::firstAttackReturnHaveMoreEffect()
{
    if(fightEffectList.empty())
        return false;
    if(!fightEffectList.front().lifeEffectMonster.empty())
        return true;
    if(!fightEffectList.front().addBuffEffectMonster.empty())
        return true;
    if(!fightEffectList.front().removeBuffEffectMonster.empty())
        return true;
    if(!fightEffectList.front().buffLifeEffectMonster.empty())
        return true;
    return false;
}

bool Api_protocol_Qt::firstLifeEffectQuantityChange(int32_t quantity)
{
    if(fightEffectList.empty())
    {
        emit newError(tr("Internal error").toStdString()+", file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),"try add quantity to non-existent life effect");
        return false;
    }
    if(fightEffectList.front().lifeEffectMonster.empty())
    {
        emit newError(tr("Internal error").toStdString()+", file: "+std::string(__FILE__)+":"+std::to_string(__LINE__),"try add quantity to life effect list empty");
        return false;
    }
    fightEffectList.front().lifeEffectMonster.front().quantity+=quantity;
    return true;
}

bool Api_protocol_Qt::isInBattle() const
{
    return !battleStat.empty();
}

bool Api_protocol_Qt::haveBattleOtherMonster() const
{
    return !battleCurrentMonster.empty();
}

bool Api_protocol_Qt::useSkill(const uint16_t &skill)
{
    const bool wasInBotFight=!botFightMonsters.empty();
    mLastGivenXP=0;
    Api_protocol::useSkill(skill);
    if(!isInBattle())
    {
        if(!CommonFightEngine::useSkill(skill))
            return false;
        return finishTheTurn(wasInBotFight);
    }
    else
        return true;
    ////> drop model server bool Client::useSkill(const uint16_t &skill)
}

bool Api_protocol_Qt::finishTheTurn(const bool &isBot)
{
    const bool &win=!currentMonsterIsKO() && otherMonsterIsKO();
    //TOTAL LOSS: mirror the server-side checkLoose() — END the fight on the client
    //too. Otherwise the client's current monster is KO but the wild/bot monster is
    //still present, so isInFight() stays true: the client hangs in a dead fight and
    //then errors ("selectedMonster is out of range") -> disconnect. The server is
    //authoritative for the rescue teleport (it pushes it); we just need the client
    //to stop fighting. fightFinished() clears wild/bot monsters -> isInFight()==false.
    if(currentMonsterIsKO() && !haveAnotherMonsterOnThePlayerToFight())
        fightFinished();
    if(!isInFight())
    {
        if(win)
        {
            if(isBot)
            {
                ///todo check if map exist and bot before add
                Player_private_and_public_informations_Map &mapData=player_informations.mapData[fightInProgress.mapId];
                mapData.bots_beaten.insert(fightInProgress.botId);
                std::cout << player_informations.public_informations.pseudo <<
                             ": Register the win against the bot fight: "+std::to_string(fightInProgress.botId) << " on map " << std::to_string(fightInProgress.mapId) << std::endl;
            }
        }
        fightInProgress.botId=255;
        fightInProgress.mapId=65535;
    }
    return win;
}

void Api_protocol_Qt::catchIsDone()
{
    wildMonsters.erase(wildMonsters.begin());
}

bool Api_protocol_Qt::doTheOtherMonsterTurn()
{
    if(!isInBattle())
        return CommonFightEngine::doTheOtherMonsterTurn();
    return true;
}

void Api_protocol_Qt::levelUp(const uint8_t &level, const uint8_t &monsterIndex)//call after done the level
{
    CommonFightEngine::levelUp(level,monsterIndex);
    queueEvolution(monsterIndex,false);
}

void Api_protocol_Qt::queueEvolution(const uint8_t &monsterPosition,const bool &traded)
{
    unsigned int index=0;
    while(index<pendingEvolutions.size())
    {
        if(pendingEvolutions.at(index).monsterPosition==monsterPosition)
        {
            if(traded)
                pendingEvolutions[index].traded=true;
            return;
        }
        index++;
    }
    PendingEvolution evolution;
    evolution.monsterPosition=monsterPosition;
    evolution.from=0;
    evolution.to=0;
    evolution.traded=traded;
    pendingEvolutions.push_back(evolution);
}

void Api_protocol_Qt::addTradeEvolutions(const std::vector<uint8_t> &monsterPositions)
{
    unsigned int index=0;
    while(index<monsterPositions.size())
    {
        queueEvolution(monsterPositions.at(index),true);
        index++;
    }
}

bool Api_protocol_Qt::nextEvolution(PendingEvolution &evolution)
{
    while(!pendingEvolutions.empty())
    {
        evolution=pendingEvolutions.front();
        pendingEvolutions.erase(pendingEvolutions.cbegin());
        //revalidate: the team or the monster may have changed since queued
        if(evolution.monsterPosition<player_informations.monsters.size())
        {
            const PlayerMonster &monster=player_informations.monsters.at(evolution.monsterPosition);
            if(CommonDatapack::commonDatapack.has_monster(monster.monster))
            {
                evolution.from=monster.monster;
                if(MonsterEvolution::evolveTo(CommonDatapack::commonDatapack.get_monster(monster.monster),monster.level,evolution.traded,evolution.to))
                {
                    if(CommonDatapack::commonDatapack.has_monster(evolution.to))
                        return true;
                    std::cerr << "Api_protocol_Qt::nextEvolution(): evolution to unknown monster " << evolution.to << std::endl;
                }
            }
        }
    }
    return false;
}

void Api_protocol_Qt::confirmEvolution(const PendingEvolution &evolution)
{
    if(evolution.monsterPosition>=player_informations.monsters.size() ||
            player_informations.monsters.at(evolution.monsterPosition).monster!=evolution.from)
    {
        std::cerr << "Api_protocol_Qt::confirmEvolution(): the monster at " << std::to_string(evolution.monsterPosition) << " changed, evolution dropped" << std::endl;
        return;
    }
    Api_protocol::confirmEvolutionByPosition(evolution.monsterPosition);
    confirmEvolutionTo(&player_informations.monsters[evolution.monsterPosition],evolution.to);
}

void Api_protocol_Qt::confirmEvolutionTo(PlayerMonster * playerMonster,const uint16_t &monster)
{
    CommonFightEngine::confirmEvolutionTo(playerMonster,monster);
    addToEncyclopedia(monster);
}

void Api_protocol_Qt::addToEncyclopedia(const uint16_t &monster)
{
    Player_private_and_public_informations &informations=Api_protocol::get_player_informations();
    if(informations.encyclopedia_monster!=NULL)
        informations.encyclopedia_monster[monster/8]|=(1<<(7-monster%8));
    else
        std::cerr << "Api_protocol_Qt::addPlayerMonster(PlayerMonster): encyclopedia_monster is null, unable to set" << std::endl;
}

uint32_t Api_protocol_Qt::lastGivenXP()
{
    uint32_t tempLastGivenXP=mLastGivenXP;
    mLastGivenXP=0;
    return tempLastGivenXP;
}

void Api_protocol_Qt::errorFightEngine(const std::string &errorMessage)
{
    std::cerr << errorMessage << std::endl;
    error(errorMessage);
}

void Api_protocol_Qt::messageFightEngine(const std::string &message) const
{
    std::cout << message << std::endl;
}

uint32_t Api_protocol_Qt::randomSeedsSize() const
{
    return randomSeeds.size();
}

uint8_t Api_protocol_Qt::getOneSeed(const uint8_t &max)
{
    #ifdef CATCHCHALLENGER_DEBUG_FIGHT
    std::cout << "Random seed remaining: " << randomSeeds.size() << std::endl;
    #endif
    const uint8_t &number=randomSeeds.at(0);
    randomSeeds.erase(randomSeeds.begin());
    return number%(max+1);
}

void Api_protocol_Qt::newRandomNumber(const std::string &data)
{
    randomSeeds.append(data);
}

//apply locally then tell the server: call it once per use
bool Api_protocol_Qt::useObjectOnMonsterByPosition(const uint16_t &object, const uint8_t &monsterPosition)
{
    if(!applyObjectOnMonsterByPosition(object,monsterPosition))
        return false;
    return Api_protocol::useObjectOnMonsterByPosition(object,monsterPosition);
}

//duplicate to have a return
bool Api_protocol_Qt::applyObjectOnMonsterByPosition(const uint16_t &object, const uint8_t &monsterPosition)
{
    PlayerMonster * playerMonster=monsterByPosition(monsterPosition);
    if(playerMonster==NULL)
    {
        std::cerr << "Unable to locate the monster to use the item: " << std::to_string(monsterPosition) << std::endl;
        return false;
    }
    if(CatchChallenger::CommonDatapack::commonDatapack.has_evolutionItem(object))
    {
    }
    //duplicate to have a return
    else if(CommonDatapack::commonDatapack.has_monsterItemEffect(object)
            ||
            CommonDatapack::commonDatapack.has_monsterItemEffectOutOfFight(object))
    {
        if(CommonDatapack::commonDatapack.has_monsterItemEffect(object))
        {
            //duplicate to have a return
            Skill::AttackReturn attackReturn;
            attackReturn.doByTheCurrentMonster=true;
            attackReturn.attackReturnCase=Skill::AttackReturnCase::AttackReturnCase_ItemUsage;
            //normal attack
            attackReturn.success=true;
            attackReturn.attack=0;
            //change monster if monsterPlace !=0
            attackReturn.monsterPlace=0;
            //use objet on monster if item!=0
            attackReturn.on_current_monster=true;
            attackReturn.item=object;

            const Monster::Stat &playerMonsterStat=getStat(CatchChallenger::CommonDatapack::commonDatapack.get_monster(playerMonster->monster),playerMonster->level);
            const std::vector<MonsterItemEffect> &monsterItemEffect = CommonDatapack::commonDatapack.get_monsterItemEffect(object);
            unsigned int index=0;
            //duplicate to have a return
            while(index<monsterItemEffect.size())
            {
                const MonsterItemEffect &effect=monsterItemEffect.at(index);
                switch(effect.type)
                {
                    //duplicate to have a return
                    case MonsterItemEffectType_AddHp:
                        if(effect.data.hp>0 && (playerMonsterStat.hp-playerMonster->hp)>(uint32_t)effect.data.hp)
                        {
                            hpChange(playerMonster,playerMonster->hp+effect.data.hp);
                            Skill::LifeEffectReturn lifeEffectReturn;
                            lifeEffectReturn.quantity=effect.data.hp;
                            lifeEffectReturn.on=ApplyOn_Themself;
                            lifeEffectReturn.critical=false;
                            lifeEffectReturn.effective=1;
                            attackReturn.lifeEffectMonster.push_back(lifeEffectReturn);
                        }
                        //duplicate to have a return
                        else if(playerMonsterStat.hp!=playerMonster->hp)
                        {
                            Skill::LifeEffectReturn lifeEffectReturn;
                            lifeEffectReturn.quantity=playerMonsterStat.hp-playerMonster->hp;
                            hpChange(playerMonster,playerMonsterStat.hp);
                            lifeEffectReturn.on=ApplyOn_Themself;
                            lifeEffectReturn.critical=false;
                            lifeEffectReturn.effective=1;
                            attackReturn.lifeEffectMonster.push_back(lifeEffectReturn);
                        }
                        else if(monsterItemEffect.size()==1)
                            return false;
                    break;
                    //duplicate to have a return
                    case MonsterItemEffectType_RemoveBuff:
                        if(effect.data.buff>0)
                        {
                            if(removeBuffOnMonster(playerMonster,effect.data.buff))
                            {
                                Skill::BuffEffect buffEffect;
                                buffEffect.buff=effect.data.buff;
                                buffEffect.on=ApplyOn_Themself;
                                buffEffect.level=1;
                                attackReturn.removeBuffEffectMonster.push_back(buffEffect);
                            }
                        }
                        else
                        {
                            if(!playerMonster->buffs.empty())
                            {
                                unsigned int index=0;
                                while(index<playerMonster->buffs.size())
                                {
                                    const PlayerBuff &playerBuff=playerMonster->buffs.at(index);
                                    Skill::BuffEffect buffEffect;
                                    buffEffect.buff=playerBuff.buff;
                                    buffEffect.on=ApplyOn_Themself;
                                    buffEffect.level=playerBuff.level;
                                    attackReturn.removeBuffEffectMonster.push_back(buffEffect);
                                    index++;
                                }
                            }
                            removeAllBuffOnMonster(playerMonster);
                        }
                    break;
                    default:
                        messageFightEngine(QStringLiteral("Item %1 have unknown effect").arg(object).toStdString());
                    break;
                }
                index++;
            }
            //duplicate to have a return
            if(isInFight())
            {
                doTheOtherMonsterTurn();
                this->fightEffectList.push_back(attackReturn);
            }
            return true;
        }
        else if(CommonDatapack::commonDatapack.has_monsterItemEffectOutOfFight(object))
        {
        }
    }
    else if(CommonDatapack::commonDatapack.has_itemToLearn(object))
    {
    }
    else
        return false;

    return CommonFightEngine::useObjectOnMonsterByPosition(object,monsterPosition);
}

#ifdef CATCHCHALLENGER_BOTS
void Api_protocol_Qt::sendChatText(const Chat_type &chatType,const std::string &text)
{
    if(!SoloBots::chatCommand(text,this))
        Api_protocol::sendChatText(chatType,text);
}
#endif
