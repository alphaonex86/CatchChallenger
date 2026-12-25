/** \file LocalListener.cpp
\brief The have local server, to have unique instance, and send arguments to the current running instance
\author alpha_one_x86
\version 0.3
\date 2010
\licence GPL3, see the file COPYING */

#include "LocalListener.hpp"
#include "ExtraSocket.hpp"

#include <QLocalSocket>
#include <QCoreApplication>
#include <iostream>

LocalListener::LocalListener(QObject *parent, const QString &socketPrefix) :
    QObject(parent)
{
    this->socketPrefix=socketPrefix;
    controlSocket=nullptr;
    count=16;
}

LocalListener::~LocalListener()
{
    //destroying a socket emits disconnected(): deconnectClient() would use members already destroyed
    const QList<QLocalSocket *> sockets=localServer.findChildren<QLocalSocket *>();
    int index=0;
    while(index<sockets.size())
    {
        disconnect(sockets.at(index),nullptr,this,nullptr);
        index++;
    }
    if(localServer.isListening())
    {
        localServer.close();
        QLocalServer::removeServer(QString::fromStdString(ExtraSocket::pathSocket(socketPrefix.toStdString()+std::to_string(count))));
    }
}

bool LocalListener::tryListen()
{
    count=0;
    while(count<16)
    {
        QLocalSocket localSocket;
        localSocket.connectToServer(
                    QString::fromStdString(ExtraSocket::pathSocket(socketPrefix.toStdString()+std::to_string(count))),QIODevice::WriteOnly);
        if(localSocket.waitForConnected(1000) && localSocket.isValid())
        {}
        else
            return listenServer(count);
        count++;
    }
    std::cerr << "Too many instance open" << std::endl;
    QCoreApplication::quit();
    return false;
}

bool LocalListener::listenServer(const uint8_t &count)
{
    const QString name=QString::fromStdString(
                ExtraSocket::pathSocket(socketPrefix.toStdString()+std::to_string(count)));
    QLocalServer::removeServer(name);
    #ifndef Q_OS_MAC
    localServer.setSocketOptions(QLocalServer::UserAccessOption);
    #endif
    /* A failed listen() used to be dropped on the floor: the caller was told
     * the channel was up, nothing listened, and whoever drives this instance
     * just saw "no reply" with no reason anywhere. Say why. */
    if(!localServer.listen(name))
    {
        std::cerr << "LocalListener: can not listen on the automation channel \""
                  << name.toStdString() << "\": "
                  << localServer.errorString().toStdString() << std::endl;
        return false;
    }
    if(!connect(&localServer, &QLocalServer::newConnection, this, &LocalListener::newConnexion))
        abort();
    return true;
}

void LocalListener::dataIncomming()
{
    QLocalSocket *socket = qobject_cast<QLocalSocket *>(sender());
    if(socket==nullptr)
        socket=controlSocket;
    if(socket==nullptr)
        return;
    //remember this socket so replies/events (STATE/INVENTORY/chat) go back to
    //the controller that is driving us
    controlSocket=socket;
    controlBuffer.append(socket->readAll());
    //legacy single-instance signal: a 0x00 byte means "another instance asked
    //me to quit" (see quitAllRunningInstance()).
    if(controlBuffer.contains('\0'))
    {
        QCoreApplication::quit();
        return;
    }
    //otherwise consume complete newline-terminated text commands
    int newlineIndex=controlBuffer.indexOf('\n');
    while(newlineIndex>=0)
    {
        const QString line=QString::fromUtf8(controlBuffer.left(newlineIndex)).trimmed();
        controlBuffer.remove(0,newlineIndex+1);
        if(!line.isEmpty())
        {
            if(line.compare(QStringLiteral("quit"),Qt::CaseInsensitive)==0)
            {
                QCoreApplication::quit();
                return;
            }
            emit actionReceived(line);
        }
        newlineIndex=controlBuffer.indexOf('\n');
    }
}

void LocalListener::sendReply(const QString &line)
{
    if(controlSocket!=nullptr && controlSocket->state()==QLocalSocket::ConnectedState)
    {
        controlSocket->write(line.toUtf8()+'\n');
        controlSocket->flush();
    }
}

void LocalListener::quitAllRunningInstance()
{
    QByteArray data;
    data[0]=0x00;
    int count=0;
    while(count<16)
    {
        QLocalSocket localSocket;
        localSocket.connectToServer(QString::fromStdString(ExtraSocket::pathSocket(
                           socketPrefix.toStdString()+std::to_string(count))),QIODevice::WriteOnly);
        if(localSocket.waitForConnected(1000) && localSocket.isValid())
        {
            localSocket.write(data);
            localSocket.waitForBytesWritten(1000);
        }
        count++;
    }
}

void LocalListener::deconnectClient()
{
    QLocalSocket *socket = qobject_cast<QLocalSocket *>(sender());
    if (socket == 0)
        return;
    if(controlSocket==socket)
    {
        controlSocket=nullptr;
        controlBuffer.clear();
    }
    socket->deleteLater();
}

void LocalListener::newConnexion()
{
    QLocalSocket *socket = localServer.nextPendingConnection();
    if(socket==nullptr)
        return;
    //Route every connection through dataIncomming(): it handles the legacy
    //single-instance quit (0x00 / "quit") AND the new text command channel, so
    //a controller can both quit us and drive us with KEY/CLICK/GET commands.
    controlSocket=socket;
    if(!connect(socket, &QLocalSocket::readyRead, this, &LocalListener::dataIncomming))
        abort();
    if(!connect(socket, &QLocalSocket::disconnected, this, &LocalListener::deconnectClient))
        abort();
    if(socket->bytesAvailable()>0)
        dataIncomming();
}
