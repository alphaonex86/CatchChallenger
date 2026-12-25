#include "SocialChat.h"
#include "ui_SocialChat.h"
#include "../../client/libqtcatchchallenger/QtDatapackClientLoader.hpp"
#include "../../client/libqtcatchchallenger/Api_client_real.hpp"
#include "../../client/libqtcatchchallenger/ChatParsing.hpp"
#include "DatabaseBot.h"

#include <QListWidget>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QSqlError>
#include <QScrollBar>
#include <QSettings>
#include <QNetworkRequest>
#include <iostream>
#include "../libbot/BotAbort.h"

SocialChat * SocialChat::socialChat=NULL;

SocialChat::SocialChat() :
    ui(new Ui::SocialChat)
{
    ui->setupUi(this);

    stopFlood.setSingleShot(false);
    stopFlood.start(1500);
    numberForFlood=0;
    completer=NULL;
    lastText.push_back(std::unordered_set<std::string>());
    if(!connect(ui->globalChatText,&QLineEdit::textChanged,this,&SocialChat::globalChatText_updateCompleter,Qt::QueuedConnection))
        BOT_ABORT();
    if(!connect(ui->globalChatText,&QLineEdit::cursorPositionChanged,this,&SocialChat::globalChatText_updateCompleter,Qt::QueuedConnection))
        BOT_ABORT();

    {
        QSqlQuery query;
        if(!query.prepare("SELECT * FROM globalchat"))
            BOT_ABORT();
        if(!query.exec())
        {
            qDebug() << "note load error: " << query.lastError();
            BOT_ABORT();
        }
        else while(query.next())
        {
            ChatEntry newEntry;
            newEntry.player_type=(CatchChallenger::Player_type)query.value("player_type").toUInt();
            const QString &pseudo=query.value("pseudo").toString();
            newEntry.player_pseudo=pseudo.toStdString();
            if(!pseudo.isEmpty())
                knownGlobalChatPlayers << pseudo;
            newEntry.chat_type=(CatchChallenger::Chat_type)query.value("chat_type").toUInt();
            newEntry.text=query.value("text").toString().toStdString();
            chat_list << newEntry;
        }

        while(chat_list.size()>64)
            chat_list.removeFirst();
        update_chat();
    }

    //ollama
    ollamaNetworkManager=new QNetworkAccessManager(this);
    if(!connect(ollamaNetworkManager,&QNetworkAccessManager::finished,this,&SocialChat::ollamaReplyFinished))
        BOT_ABORT();
    {
        QSettings settings;
        ui->checkBoxOllama->setChecked(settings.value("ollamaEnabled",false).toBool());
        ui->lineEditOllamaUrl->setText(settings.value("ollamaUrl","http://localhost:11434").toString());
        ui->lineEditOllamaModel->setText(settings.value("ollamaModel","qwen3.5:35b").toString());
        const bool ollamaOn=ui->checkBoxOllama->isChecked();
        ui->lineEditOllamaUrl->setEnabled(ollamaOn);
        ui->lineEditOllamaModel->setEnabled(ollamaOn);
    }
}

void SocialChat::showEvent(QShowEvent * event)
{
    bool first=true;
    for (const std::pair<CatchChallenger::Api_protocol_Qt * const, ActionsBotInterface::Player> &n:ActionsBotInterface::clientList) {
        CatchChallenger::Api_protocol_Qt * const api=n.first;
        ActionsBotInterface::Player &client=const_cast<ActionsBotInterface::Player &>(n.second);
        if(client.api->getCaracterSelected())
        {
            if(first==true)
            {
                if(!connect(client.api,&CatchChallenger::Api_protocol_Qt::Qtnew_system_text,this,&SocialChat::new_system_text))
                    BOT_ABORT();
                if(!connect(client.api,&CatchChallenger::Api_protocol_Qt::Qtnew_chat_text,this,&SocialChat::new_chat_text))
                    BOT_ABORT();
                first=false;
            }
            const CatchChallenger::Player_private_and_public_informations &player_private_and_public_informations=client.api->get_player_informations();
            const QString &qtpseudo=QString::fromStdString(player_private_and_public_informations.public_informations.pseudo);
            ui->bots->addItem(qtpseudo);
            pseudoToBot[qtpseudo]=api;
            client.regexMatchPseudo=QRegularExpression("^(.*[ @])?"+QRegularExpression::escape(qtpseudo)+"([ @].*)?$");
            if(!client.regexMatchPseudo.isValid())
            {
                qDebug() << client.regexMatchPseudo.errorString();
                BOT_ABORT();
            }

            if(!connect(api,&CatchChallenger::Api_protocol_Qt::Qtinsert_player,            this,&SocialChat::insert_player))
                BOT_ABORT();
            if(!connect(api,&CatchChallenger::Api_protocol_Qt::QtdropAllPlayerOnTheMap,    this,&SocialChat::dropAllPlayerOnTheMap))
                BOT_ABORT();
            if(!connect(api,&CatchChallenger::Api_protocol_Qt::Qtremove_player,            this,&SocialChat::remove_player))
                BOT_ABORT();
        }
    }

    if(!event->spontaneous())
    {
        if(ui->bots->count()==1)
        {
            QListWidgetItem * item=ui->bots->itemAt(0,0);
            if(!item->isSelected())
            {
                item->setSelected(true);
                on_bots_itemSelectionChanged();
            }
            ui->groupBoxBot->setVisible(false);
        }
        std::cout << "QShowEvent: QEvent::Type: " << std::to_string(event->type()) << std::endl;
    }
    QWidget::showEvent(event);
}

void SocialChat::focusInEvent(QFocusEvent * event)
{
    (void)event;
    if(windowTitle().endsWith("*"))
    {
        QString title=windowTitle();
        title.remove("*");
        setWindowTitle(title);
    }
}

SocialChat::~SocialChat()
{
    delete ui;
    if(completer!=NULL)
    {
        delete completer;
        completer=NULL;
    }
}

void SocialChat::on_bots_itemSelectionChanged()
{
    ui->groupBoxVisiblePlayers->setEnabled(true);
    ui->groupBoxChat->setEnabled(true);
    ui->groupBoxInformations->setEnabled(true);

    loadPlayerInformation();
}

void SocialChat::loadPlayerInformation()
{
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    CatchChallenger::Api_protocol_Qt * api=pseudoToBot.value(pseudo);
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;

    selectedItems.at(0)->setBackground(Qt::NoBrush);
    if(windowTitle().endsWith("*"))
    {
        QString title=windowTitle();
        title.remove("*");
        setWindowTitle(title);
    }

    const CatchChallenger::Player_private_and_public_informations &playerInformations=api->get_player_informations();
    ui->labelPseudo->setText(pseudo);
    ui->chatSpecText->setPlaceholderText(tr("Your text as %1").arg(pseudo));
    ui->globalChatText->setPlaceholderText(tr("Your text as %1").arg(pseudo));

    switch(playerInformations.public_informations.type)
    {
        default:
    case CatchChallenger::Player_type_normal:
            ui->player_informations_type->setText(tr("Normal player"));
        break;
        case CatchChallenger::Player_type_premium:
            ui->player_informations_type->setPixmap(QPixmap(":/images/chat/premium.png"));
        break;
        case CatchChallenger::Player_type_dev:
            ui->player_informations_type->setPixmap(QPixmap(":/images/chat/developer.png"));
        break;
        case CatchChallenger::Player_type_gm:
            ui->player_informations_type->setPixmap(QPixmap(":/images/chat/admin.png"));
        break;
    }

    //front image
    if(playerInformations.public_informations.skinId<QtDatapackClientLoader::datapackLoader->get_skins().size())
        ui->labelImageAvatar->setPixmap(getFrontSkin(playerInformations.public_informations.skinId));

    {
        QSqlQuery query;
        if(!query.prepare("SELECT * FROM note WHERE player = (:player)"))
            BOT_ABORT();
        query.bindValue(":player",pseudo);
        if(!query.exec())
        {
            qDebug() << "note load error: " << query.lastError();
            BOT_ABORT();
        }
        else if(query.next())
            ui->note->setPlainText(query.value("text").toString());
        updatePlayerKnownList(api);
        updateVisiblePlayers(api);
        update_chat();
    }

    {
        ui->listWidgetChatType->clear();
        ui->listWidgetChatType->addItem("local");
        ui->listWidgetChatType->addItem("clan");

        QSqlQuery query;
        if(!query.prepare("SELECT theotherplayer FROM privatechat WHERE player = (:player) GROUP BY theotherplayer;"))
            BOT_ABORT();
        query.bindValue(":player",pseudo);
        if(!query.exec())
        {
            qDebug() << "note load error: " << query.lastError();
            BOT_ABORT();
        }
        else
        {
            while(query.next())
                ui->listWidgetChatType->addItem("* "+query.value("theotherplayer").toString());
        }
    }
}

QPixmap SocialChat::getFrontSkin(const QString &skinName)
{
    if(frontSkinCacheString.contains(skinName))
        return frontSkinCacheString.value(skinName);
    const QPixmap skin(getFrontSkinPath(skinName));
    if(!skin.isNull())
        frontSkinCacheString[skinName]=skin;
    else
        frontSkinCacheString[skinName]=QPixmap(":/images/player_default/front.png");
    return frontSkinCacheString.value(skinName);
}

QPixmap SocialChat::getFrontSkin(const uint32_t &skinId)
{
    if(skinId<(uint32_t)QtDatapackClientLoader::datapackLoader->get_skins().size())
        return getFrontSkin(QString::fromStdString(QtDatapackClientLoader::datapackLoader->get_skins().at(skinId)));
    else
        return getFrontSkin(QString());
}

QString SocialChat::getFrontSkinPath(const QString &skin)
{
    return getSkinPath(skin,"front");
}

QPixmap SocialChat::getBackSkin(const QString &skinName)
{
    if(backSkinCacheString.contains(skinName))
        return backSkinCacheString.value(skinName);
    const QPixmap skin(getBackSkinPath(skinName));
    if(!skin.isNull())
        backSkinCacheString[skinName]=skin;
    else
        backSkinCacheString[skinName]=QPixmap(":/images/player_default/back.png");
    return backSkinCacheString.value(skinName);
}

QPixmap SocialChat::getBackSkin(const uint32_t &skinId)
{
    if(skinId<(uint32_t)QtDatapackClientLoader::datapackLoader->get_skins().size())
        return getFrontSkin(QString::fromStdString(QtDatapackClientLoader::datapackLoader->get_skins().at(skinId)));
    else
        return getFrontSkin(QString());
}

QString SocialChat::getBackSkinPath(const QString &skin)
{
    return getSkinPath(skin,"back");
}

QPixmap SocialChat::getTrainerSkin(const QString &skinName)
{
    if(trainerSkinCacheString.contains(skinName))
        return trainerSkinCacheString.value(skinName);
    const QPixmap skin(getTrainerSkinPath(skinName));
    if(!skin.isNull())
        trainerSkinCacheString[skinName]=skin;
    else
        trainerSkinCacheString[skinName]=QPixmap(":/images/player_default/trainer.png");
    return trainerSkinCacheString.value(skinName);
}

QPixmap SocialChat::getTrainerSkin(const uint32_t &skinId)
{
    if(skinId<(uint32_t)QtDatapackClientLoader::datapackLoader->get_skins().size())
        return getTrainerSkin(QString::fromStdString(QtDatapackClientLoader::datapackLoader->get_skins().at(skinId)));
    else
        return getTrainerSkin(QString());
}

QString SocialChat::getTrainerSkinPath(const QString &skin)
{
    return getSkinPath(skin,"trainer");
}

QString SocialChat::getSkinPath(const QString &skinName,const QString &type)
{
    {
        QFileInfo pngFile(QString::fromStdString(QtDatapackClientLoader::datapackLoader->getDatapackPath())+DATAPACK_BASE_PATH_SKIN+skinName+QStringLiteral("/%1.png").arg(type));
        if(pngFile.exists())
            return pngFile.absoluteFilePath();
    }
    {
        QFileInfo gifFile(QString::fromStdString(QtDatapackClientLoader::datapackLoader->getDatapackPath())+DATAPACK_BASE_PATH_SKIN+skinName+QStringLiteral("/%1.gif").arg(type));
        if(gifFile.exists())
            return gifFile.absoluteFilePath();
    }
    QDir folderList(QString::fromStdString(QtDatapackClientLoader::datapackLoader->getDatapackPath())+DATAPACK_BASE_PATH_SKINBASE);
    const QStringList &entryList=folderList.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
    int entryListIndex=0;
    while(entryListIndex<entryList.size())
    {
        {
            QFileInfo pngFile(QStringLiteral("%1/skin/%2/%3/%4.png").arg(QString::fromStdString(QtDatapackClientLoader::datapackLoader->getDatapackPath())).arg(entryList.at(entryListIndex)).arg(skinName).arg(type));
            if(pngFile.exists())
                return pngFile.absoluteFilePath();
        }
        {
            QFileInfo gifFile(QStringLiteral("%1/skin/%2/%3/%4.gif").arg(QString::fromStdString(QtDatapackClientLoader::datapackLoader->getDatapackPath())).arg(entryList.at(entryListIndex)).arg(skinName).arg(type));
            if(gifFile.exists())
                return gifFile.absoluteFilePath();
        }
        entryListIndex++;
    }
    return QString();
}

void SocialChat::on_note_textChanged()
{
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    {
        QSqlQuery query;
        if(!query.prepare("DELETE FROM note WHERE player = (:player)"))
            BOT_ABORT();
        query.bindValue(":player", pseudo);
        if(!query.exec())
        {
            qDebug() << "on_note_textChanged del error:  " << query.lastError();
            BOT_ABORT();
        }
    }
    {
        QSqlQuery query;
        if(!query.prepare("INSERT INTO note (player,text) VALUES (:player,:text)"))
            BOT_ABORT();
        query.bindValue(":player", pseudo);
        query.bindValue(":text", ui->note->toPlainText());
        if(!query.exec())
        {
            qDebug() << "on_note_textChanged add error:  " << query.lastError();
            BOT_ABORT();
        }
    }
}

void SocialChat::new_chat_text(const CatchChallenger::Chat_type &chat_type,const std::string &text,
                               const std::string &theotherpseudo,const CatchChallenger::Player_type &player_type)
{
    CatchChallenger::Api_client_real *api = qobject_cast<CatchChallenger::Api_client_real *>(QObject::sender());
    if(api==NULL)
        return;
    const QString pseudo=QString::fromStdString(api->getPseudo());

    if(chat_type==CatchChallenger::Chat_type::Chat_type_all)
        if(pseudoToBot.contains(pseudo))
            return;

    new_chat_text_internal(chat_type,QString::fromStdString(text),pseudo,QString::fromStdString(theotherpseudo),player_type);
}

void SocialChat::new_chat_text_internal(const CatchChallenger::Chat_type &chat_type,const QString &text,
                                        const QString &pseudo,//what bot receive this text
                                        const QString &theotherpseudo,//what is the player sending this text (can be the bot him self)
                                        const CatchChallenger::Player_type &player_type)
{
    if(chat_type==CatchChallenger::Chat_type::Chat_type_all)
        knownGlobalChatPlayers << pseudo;

    ChatEntry newEntry;
    newEntry.player_type=player_type;
    newEntry.player_pseudo=theotherpseudo.toStdString();
    newEntry.chat_type=chat_type;
    newEntry.text=text.toStdString();

    for (const std::pair<CatchChallenger::Api_protocol_Qt * const, ActionsBotInterface::Player> &n:ActionsBotInterface::clientList) {
        const ActionsBotInterface::Player &client=n.second;
        bool found=false;
        if(chat_type!=CatchChallenger::Chat_type::Chat_type_pm)
            found=text.contains(client.regexMatchPseudo);
        else
        {
            unsigned int index=2;
            while(index<(unsigned int)ui->listWidgetChatType->count())
            {
                QListWidgetItem * item=ui->listWidgetChatType->item(index);
                QString text=item->text();
                if(!text.startsWith("* "))
                    BOT_ABORT();
                text.remove(0,2);
                if(text==pseudo)
                {
                    item->setBackground(QBrush(QColor("#DDDDFF"),Qt::SolidPattern));
                    break;
                }
                index++;
            }
            //new entry
            if(index>=(unsigned int)ui->listWidgetChatType->count())
            {
                ui->listWidgetChatType->addItem("* "+pseudo);
                QListWidgetItem * item=ui->listWidgetChatType->item(ui->listWidgetChatType->count()-1);
                item->setBackground(QBrush(QColor("#DDDDFF"),Qt::SolidPattern));
            }
            found=false;
        }
        if(found)
        {
            //mark the local or clan as unread
/*            if(item->text()==client.api->getPseudo())
            {
                client.viewedPlayers << pseudo;
                if(item->isElect() && ui->listWidgetChatType->count()>1)
                {
                    if(chat_type==CatchChallenger::Chat_type::Chat_type_local)
                        ui->listWidgetChatType->item(0)->setBackground(QBrush(QColor("#DDDDFF"),Qt::SolidPattern));
                    if(chat_type==CatchChallenger::Chat_type::Chat_type_clan)
                        ui->listWidgetChatType->item(1)->setBackground(QBrush(QColor("#DDDDFF"),Qt::SolidPattern));
                }
            }*/
            if(!hasFocus())
            {
                if(!windowTitle().endsWith("*"))
                    setWindowTitle(windowTitle()+"*");
            }
            else
            {
                const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
                if(selectedItems.size()!=1)
                    return;
                const QString &pseudo=selectedItems.at(0)->text();
                if(!pseudoToBot.contains(pseudo))
                    return;

                if(pseudo!=QString::fromStdString(client.api->getPseudo()))
                {
                    if(!windowTitle().endsWith("*"))
                        setWindowTitle(windowTitle()+"*");
                }
            }
            unsigned int index=0;
            while(index<(uint32_t)ui->bots->count())
            {
                QListWidgetItem * const item=ui->bots->item(index);
                if(item->text()==QString::fromStdString(client.api->getPseudo()) && (!hasFocus() || !item->isSelected()))
                    item->setBackground(QBrush(QColor("#DDDDFF"),Qt::SolidPattern));
                index++;
            }
        }
    }

    //drop duplicate message
    if(chat_type==CatchChallenger::Chat_type::Chat_type_all)
    {
        const std::string tempContent=newEntry.player_pseudo+newEntry.text;
        {
            unsigned int index=0;
            while(index<lastText.size())
            {
                const std::unordered_set<std::string> &searchBlock=lastText.at(index);
                if(searchBlock.find(tempContent)!=searchBlock.cend())
                    return;
                index++;
            }
        }
        lastText.back().insert(tempContent);
    }

    {
        QSqlQuery query;
        switch(chat_type)
        {
            case CatchChallenger::Chat_type::Chat_type_all:
            if(!query.prepare("INSERT INTO globalchat (chat_type,text,pseudo,player_type) VALUES (:chat_type,:text,:pseudo,:player_type)"))
                BOT_ABORT();
            query.bindValue(":chat_type", (uint8_t)newEntry.chat_type);
            query.bindValue(":text", QString::fromStdString(newEntry.text));
            query.bindValue(":pseudo", QString::fromStdString(newEntry.player_pseudo));
            query.bindValue(":player_type", (uint8_t)newEntry.player_type);
            if(!query.exec())
            {
                qDebug() << "on_note_textChanged add error:  " << query.lastError();
                BOT_ABORT();
            }
            chat_list << newEntry;
            while(chat_list.size()>64)
                chat_list.removeFirst();
            update_chat();
            break;
            case CatchChallenger::Chat_type::Chat_type_local:
            case CatchChallenger::Chat_type::Chat_type_clan:
            {
                if(!query.prepare("INSERT INTO otherchat (chat_type,text,player_type,player,theotherplayer) VALUES (:chat_type,:text,:player_type,:player,:theotherplayer)"))
                    BOT_ABORT();
                query.bindValue(":chat_type", (uint8_t)newEntry.chat_type);
                query.bindValue(":text", QString::fromStdString(newEntry.text));
                query.bindValue(":player", pseudo);
                query.bindValue(":theotherplayer", QString::fromStdString(newEntry.player_pseudo));
                query.bindValue(":player_type", (uint8_t)newEntry.player_type);
                if(!query.exec())
                {
                    qDebug() << "on_note_textChanged add error:  " << query.lastError();
                    BOT_ABORT();
                }
                switch(chat_type)
                {
                    case CatchChallenger::Chat_type::Chat_type_local:
                        if(ui->listWidgetChatType->item(0)->isSelected())
                            on_listWidgetChatType_itemSelectionChanged();
                    break;
                    case CatchChallenger::Chat_type::Chat_type_clan:
                        if(ui->listWidgetChatType->item(1)->isSelected())
                            on_listWidgetChatType_itemSelectionChanged();
                    break;
                    default:
                    break;
                }
            }
            break;
            case CatchChallenger::Chat_type::Chat_type_pm:
            {
                if(!query.prepare("INSERT INTO privatechat (text,player_type,player,theotherplayer,fromplayer) VALUES (:text,:player_type,:player,:theotherplayer,:fromplayer)"))
                    BOT_ABORT();
                query.bindValue(":text", QString::fromStdString(newEntry.text));
                query.bindValue(":player", pseudo);
                query.bindValue(":theotherplayer", QString::fromStdString(newEntry.player_pseudo));
                query.bindValue(":player_type", (uint8_t)newEntry.player_type);
                query.bindValue(":fromplayer",0);
                if(!query.exec())
                {
                    qDebug() << "on_note_textChanged add error:  " << query.lastError();
                    BOT_ABORT();
                }
                const QList<QListWidgetItem*> &selectedItemsType=ui->listWidgetChatType->selectedItems();
                if(selectedItemsType.size()!=1)
                    return;
                if(selectedItemsType.at(0)->text()==QString::fromStdString("* "+newEntry.player_pseudo))
                    on_listWidgetChatType_itemSelectionChanged();
            }
            break;
            default:
            break;
        }
    }
    /*{
        QSqlQuery query;
        if(!query.prepare("DELETE FROM globalchat WHERE player = (:player)"))
        abort();
        query.bindValue(":player", pseudo);
        if(!query.exec())
            qDebug() << "on_note_textChanged del error:  " << query.lastError();
    }*/

    //ollama: trigger on external messages
    if(ui->checkBoxOllama->isChecked() && !theotherpseudo.isEmpty())
    {
        //skip if sender is one of our bots (avoid self-reply loops)
        if(!pseudoToBot.contains(theotherpseudo))
        {
            if(chat_type==CatchChallenger::Chat_type::Chat_type_all)
            {
                //global chat: pick first bot to respond (avoid multiple bots replying)
                if(!pseudoToBot.isEmpty())
                    requestOllamaResponse(pseudoToBot.begin().key(),theotherpseudo,text,chat_type);
            }
            else if(chat_type==CatchChallenger::Chat_type::Chat_type_pm)
            {
                //PM: pseudo is the bot that received it
                if(pseudoToBot.contains(pseudo))
                    requestOllamaResponse(pseudo,theotherpseudo,text,chat_type);
            }
            else
            {
                //local/clan: pseudo is the bot that received it
                if(pseudoToBot.contains(pseudo))
                    requestOllamaResponse(pseudo,theotherpseudo,text,chat_type);
            }
        }
    }
}

void SocialChat::new_system_text(const CatchChallenger::Chat_type &chat_type,const std::string &text)
{
    ChatEntry newEntry;
    newEntry.player_type=CatchChallenger::Player_type_normal;
    //newEntry.player_pseudo=QString();
    newEntry.chat_type=chat_type;
    newEntry.text=text;

    const std::string tempContent=newEntry.text;
    {
        unsigned int index=0;
        while(index<lastText.size())
        {
            const std::unordered_set<std::string> &searchBlock=lastText.at(index);
            if(searchBlock.find(tempContent)!=searchBlock.cend())
                return;
            index++;
        }
    }
    lastText.back().insert(tempContent);

    chat_list << newEntry;
    while(chat_list.size()>64)
        chat_list.removeFirst();
    //update_chat();
}

void SocialChat::update_chat()
{
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    CatchChallenger::Api_protocol_Qt * api=pseudoToBot.value(pseudo);
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;
    const ActionsBotInterface::Player &client=ActionsBotInterface::clientList.at(api);

    QString nameHtml;
    int index=0;
    while(index<chat_list.size())
    {
        const ChatEntry &entry=chat_list.at(index);
        bool addPlayerInfo=true;
        if(entry.chat_type==CatchChallenger::Chat_type_system || entry.chat_type==CatchChallenger::Chat_type_system_important)
            addPlayerInfo=false;
        if(!addPlayerInfo)
            nameHtml+=QString::fromStdString(CatchChallenger::ChatParsing::new_chat_message(std::string(),CatchChallenger::Player_type_normal,entry.chat_type,entry.text));
        else
        {
            const QString &QtText=QString::fromStdString(entry.text);
            bool found=QtText.contains(client.regexMatchPseudo);
            if(found)
                nameHtml+="<div style=\"background-color:#DDDDFF;\">";
            nameHtml+=QString::fromStdString(CatchChallenger::ChatParsing::new_chat_message(entry.player_pseudo,entry.player_type,entry.chat_type,entry.text,true));
            if(found)
                nameHtml+="</div>";
        }
        index++;
    }
    ui->globalChat->setHtml(nameHtml);
    ui->globalChat->verticalScrollBar()->setValue(ui->globalChat->verticalScrollBar()->maximum());
}

void SocialChat::removeNumberForFlood()
{
    if(numberForFlood<=0)
        return;
    numberForFlood--;

    lastText.push_back(std::unordered_set<std::string>());
    if(lastText.size()>6)//6*1.5s=9s
        lastText.erase(lastText.cbegin()+lastText.size()-1);
}

void SocialChat::on_globalChatText_returnPressed()
{
    QString text=ui->globalChatText->text();
    text.remove("\n");
    text.remove("\r");
    text.remove("\t");
    if(windowTitle().endsWith("*"))
    {
        QString title=windowTitle();
        title.remove("*");
        setWindowTitle(title);
    }
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    CatchChallenger::Api_protocol_Qt * api=pseudoToBot.value(pseudo);
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;

    selectedItems.at(0)->setBackground(Qt::NoBrush);
    if(text.isEmpty())
        return;
    if(text.contains(QRegularExpression("^ +$")))
    {
        ui->globalChatText->clear();
        new_system_text(CatchChallenger::Chat_type_system,"Space text not allowed");
        return;
    }
    if(text.size()>256)
    {
        ui->globalChatText->clear();
        new_system_text(CatchChallenger::Chat_type_system,"Message too long");
        return;
    }
    if(!text.startsWith('/'))
    {
        if(text==lastMessageSend)
        {
            ui->globalChatText->clear();
            new_system_text(CatchChallenger::Chat_type_system,"Send message like as previous");
            return;
        }
        if(numberForFlood>2)
        {
            ui->globalChatText->clear();
            new_system_text(CatchChallenger::Chat_type_system,"Stop flood");
            return;
        }
    }
    numberForFlood++;
    lastMessageSend=text;

    if(!text.startsWith("/pm "))
    {
        ui->globalChat->setText(QString());
        if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
            return;
        const CatchChallenger::Player_private_and_public_informations &player_informations=api->get_player_informations();

        api->sendChatText(CatchChallenger::Chat_type_all,text.toStdString());
        if(!text.startsWith('/'))
            new_chat_text_internal(CatchChallenger::Chat_type_all,text,pseudo,pseudo,player_informations.public_informations.type);
        ui->globalChatText->clear();
    }
    else if(text.contains(QRegularExpression("^/pm [^ ]+ .+$")))
    {
        QString pseudo=text;
        QString message=text;
        pseudo.replace(QRegularExpression("^/pm ([^ ]+) .+$"), "\\1");
        message.replace(QRegularExpression("^/pm [^ ]+ (.+)$"), "\\1");
        ui->globalChatText->clear();
        unsigned int index=0;
        while(index<(unsigned int)ui->listWidgetChatType->count())
        {
            ui->listWidgetChatType->item(index)->setSelected(false);
            index++;
        }
        index=2;
        while(index<(unsigned int)ui->listWidgetChatType->count())
        {
            QListWidgetItem * item=ui->listWidgetChatType->item(index);
            QString text=item->text();
            if(text.startsWith("* "))
            {
                text.remove(0,2);
                if(text==pseudo)
                {
                    ui->listWidgetChatType->item(index)->setSelected(true);
                    on_listWidgetChatType_itemSelectionChanged();
                    ui->chatSpecText->setText(message);
                    on_chatSpecText_returnPressed();
                    return;
                }
            }
            index++;
        }
        //if(index>=ui->listWidgetChatType->count())//implicit
        {
            ui->listWidgetChatType->addItem("* "+pseudo);
            ui->listWidgetChatType->item(ui->listWidgetChatType->count()-1)->setSelected(true);
            on_listWidgetChatType_itemSelectionChanged();
            ui->chatSpecText->setText(message);
            on_chatSpecText_returnPressed();
            return;
        }
        return;
    }
}

void SocialChat::insert_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &simplifiedIndex,const CatchChallenger::Player_public_informations &player,const SIMPLIFIED_PLAYER_ID_FOR_MAP &mapId,const uint8_t &x,const uint8_t &y,const CatchChallenger::Direction &direction)
{
    (void)simplifiedIndex;
    (void)player;
    (void)mapId;
    (void)x;
    (void)y;
    (void)direction;
    //before sender(): slow with thousands of connections, and all the bots come here
    if(ui->bots->selectedItems().size()!=1)
        return;
    CatchChallenger::Api_client_real *api = qobject_cast<CatchChallenger::Api_client_real *>(QObject::sender());
    if(api==NULL)
        return;
    updatePlayerKnownList(api);
    updateVisiblePlayers(api);
}

void SocialChat::remove_player(const SIMPLIFIED_PLAYER_ID_FOR_MAP &id)
{
    (void)id;
    if(ui->bots->selectedItems().size()!=1)
        return;
    CatchChallenger::Api_client_real *api = qobject_cast<CatchChallenger::Api_client_real *>(QObject::sender());
    if(api==NULL)
        return;
    updateVisiblePlayers(api);
}

void SocialChat::dropAllPlayerOnTheMap()
{
    if(ui->bots->selectedItems().size()!=1)
        return;
    CatchChallenger::Api_client_real *api = qobject_cast<CatchChallenger::Api_client_real *>(QObject::sender());
    if(api==NULL)
        return;
    updateVisiblePlayers(api);
}

void SocialChat::updatePlayerKnownList(CatchChallenger::Api_protocol_Qt *api)
{
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    if(api->getPseudo()==pseudo.toStdString())
        globalChatText_updateCompleter();
}

void SocialChat::updateVisiblePlayers(CatchChallenger::Api_protocol_Qt *api)
{
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    if(api->getPseudo()==pseudo.toStdString())
    {
        QString newHtml;
        for (const std::pair<const uint16_t, CatchChallenger::Player_public_informations> &n:ActionsBotInterface::clientList[api].visiblePlayers) {
            const CatchChallenger::Player_public_informations &playerInformations=n.second;
            if(!newHtml.isEmpty())
                newHtml+=", ";

            newHtml+="<div style=\"";
            switch(playerInformations.type)
            {
                case CatchChallenger::Player_type_normal://normal player
                break;
                case CatchChallenger::Player_type_premium://premium player
                break;
                case CatchChallenger::Player_type_gm://gm
                    newHtml+="font-weight:bold;";
                break;
                case CatchChallenger::Player_type_dev://dev
                    newHtml+="font-weight:bold;";
                break;
                default:
                break;
            }
            newHtml+="\">";
            switch(playerInformations.type)
            {
                case CatchChallenger::Player_type_normal://normal player
                break;
                case CatchChallenger::Player_type_premium://premium player
                    newHtml+="<img src=\":/images/chat/premium.png\" alt\"\" />";
                break;
                case CatchChallenger::Player_type_gm://gm
                    newHtml+="<img src=\":/images/chat/admin.png\" alt\"\" />";
                break;
                case CatchChallenger::Player_type_dev://dev
                    newHtml+="<img src=\":/images/chat/developer.png\" alt\"\" />";
                break;
                default:
                break;
            }

            newHtml+=QString::fromStdString(playerInformations.pseudo);

            newHtml+="</div>";
        }
        ui->labelVisiblePlayer->setText(newHtml);
    }
}

void SocialChat::on_globalChat_anchorClicked(const QUrl &arg1)
{
    ui->globalChatText->insert(" @"+arg1.toString()+" ");//ui->globalChatText->cursorPosition(),
    ui->globalChatText->setFocus();
}

void SocialChat::globalChatText_updateCompleter()
{
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    CatchChallenger::Api_protocol_Qt * const api=pseudoToBot.value(pseudo);

    //the bot library keeps the seen pseudos as std::string; widen to QString
    //here, at the widget boundary
    QSet<QString> viewedPlayers;
    for(const std::string &n:ActionsBotInterface::clientList[api].viewedPlayers)
        viewedPlayers.insert(QString::fromStdString(n));
    QList<QString> wordList=QSet<QString>(knownGlobalChatPlayers+viewedPlayers).values();
    if(completer!=NULL)
    {
        delete completer;
        completer=NULL;
    }
    const int cursorPosition=ui->globalChatText->cursorPosition();
    if(cursorPosition<0)
        completer = new QCompleter(wordList);
    else
    {
        const QString &fullText=ui->globalChatText->text();
        const QString &beforeTheCursor=fullText.mid(0,cursorPosition);
        const int &spliterPos=beforeTheCursor.lastIndexOf("@");
        if(spliterPos<0)
            completer = new QCompleter(wordList);
        else
        {
            QList<QString> finalWordList;
            const QString &pos1=beforeTheCursor.mid(0,spliterPos+1);
            const QString &pos2=beforeTheCursor.mid(spliterPos+1);
            const QString &pos3=fullText.mid(cursorPosition);
            if(!pos2.isEmpty())
            {
                unsigned int index=0;
                while(index<(uint32_t)wordList.size())
                {
                    const QString &pseudo=wordList.at(index);
                    if(pseudo.startsWith(pos2,Qt::CaseInsensitive))
                        finalWordList << pos1+pseudo+pos3;
                    index++;
                }
            }
            else
            {
                unsigned int index=0;
                while(index<(uint32_t)wordList.size())
                {
                    finalWordList << pos1+wordList.at(index)+pos3;
                    index++;
                }
            }
            completer = new QCompleter(wordList);
            completer->setCaseSensitivity(Qt::CaseInsensitive);
            completer->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
            qDebug() << "finalWordList: " << finalWordList.join("\n") << completer->completionPrefix() << " end";
        }
    }


    //completer->setCaseSensitivity(Qt::CaseInsensitive);
    //completer->setCompletionMode(QCompleter::InlineCompletion);
    ui->globalChatText->setCompleter(completer);
}

void SocialChat::on_chatSpecText_returnPressed()
{
    QString text=ui->chatSpecText->text();
    text.remove("\n");
    text.remove("\r");
    text.remove("\t");
    if(windowTitle().endsWith("*"))
    {
        QString title=windowTitle();
        title.remove("*");
        setWindowTitle(title);
    }
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    CatchChallenger::Api_protocol_Qt * api=pseudoToBot.value(pseudo);
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;

    selectedItems.at(0)->setBackground(Qt::NoBrush);

    const QList<QListWidgetItem*> &selectedItemsType=ui->listWidgetChatType->selectedItems();
    if(selectedItemsType.size()!=1)
        return;
    selectedItemsType.at(0)->setBackground(Qt::NoBrush);

    if(text.isEmpty())
        return;
    if(text.contains(QRegularExpression("^ +$")))
    {
        ui->chatSpecText->clear();
        new_system_text(CatchChallenger::Chat_type_system,"Space text not allowed");
        std::cerr << pseudo.toStdString() << ": Space text not allowed" << std::endl;
        return;
    }
    if(text.size()>256)
    {
        ui->chatSpecText->clear();
        new_system_text(CatchChallenger::Chat_type_system,"Message too long");
        std::cerr << pseudo.toStdString() << ": Message too long" << std::endl;
        return;
    }
    if(!text.startsWith('/'))
    {
        if(text==lastMessageSend)
        {
            ui->chatSpecText->clear();
            new_system_text(CatchChallenger::Chat_type_system,"Send message like as previous");
            std::cerr << pseudo.toStdString() << ": Send message like as previous" << std::endl;
            return;
        }
        if(numberForFlood>2)
        {
            ui->chatSpecText->clear();
            new_system_text(CatchChallenger::Chat_type_system,"Stop flood");
            std::cerr << pseudo.toStdString() << ": Stop flood (" << std::to_string(numberForFlood) << ")" << std::endl;
            return;
        }
    }
    numberForFlood++;
    lastMessageSend=text;

    if(!text.startsWith("/pm "))
    {
        ui->chatSpec->setText(QString());
        if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
            return;
        const CatchChallenger::Player_private_and_public_informations &player_informations=api->get_player_informations();

        QString textSelectionChatType=selectedItemsType.at(0)->text();
        CatchChallenger::Chat_type chatType=CatchChallenger::Chat_type_pm;
        if(textSelectionChatType=="local")
            chatType=CatchChallenger::Chat_type_local;
        else if(textSelectionChatType=="clan")
            chatType=CatchChallenger::Chat_type_clan;
        switch(chatType)
        {
            case CatchChallenger::Chat_type_local:
            case CatchChallenger::Chat_type_clan:
                api->sendChatText(chatType,text.toStdString());
                if(!text.startsWith('/'))
                    new_chat_text_internal(chatType,text,pseudo,pseudo,player_informations.public_informations.type);
                ui->chatSpecText->clear();
            break;
            default:
            {
                if(!textSelectionChatType.startsWith("* "))
                    BOT_ABORT();
                textSelectionChatType.remove(0,2);
                api->sendPM(text.toStdString(),textSelectionChatType.toStdString());
                if(!text.startsWith('/'))
                {
                    QSqlQuery query;
                    if(!query.prepare("INSERT INTO privatechat (text,player_type,player,theotherplayer,fromplayer) VALUES (:text,:player_type,:player,:theotherplayer,:fromplayer)"))
                        BOT_ABORT();
                    query.bindValue(":text", text);
                    query.bindValue(":player", QString::fromStdString(api->getPseudo()));
                    query.bindValue(":theotherplayer", textSelectionChatType);
                    query.bindValue(":player_type", (uint8_t) api->get_player_informations().public_informations.type);
                    query.bindValue(":fromplayer",1);
                    if(!query.exec())
                    {
                        qDebug() << "note load error: " << query.lastError();
                        BOT_ABORT();
                    }
                    on_listWidgetChatType_itemSelectionChanged();
                }
                ui->chatSpecText->clear();
            }
            break;
        }
    }
    else if(text.contains(QRegularExpression("^/pm [^ ]+ .+$")))
    {
        QString pseudo=text;
        QString message=text;
        pseudo.replace(QRegularExpression("^/pm ([^ ]+) .+$"), "\\1");
        message.replace(QRegularExpression("^/pm [^ ]+ (.+)$"), "\\1");
        ui->chatSpecText->clear();
        unsigned int index=0;
        while(index<(unsigned int)ui->listWidgetChatType->count())
        {
            ui->listWidgetChatType->item(index)->setSelected(false);
            index++;
        }
        index=0;
        while(index<(unsigned int)ui->listWidgetChatType->count())
        {
            QListWidgetItem * item=ui->listWidgetChatType->item(index);
            QString text=item->text();
            if(text.startsWith("* "))
            {
                text.remove(0,2);
                if(text==pseudo)
                {
                    ui->listWidgetChatType->item(index)->setSelected(true);
                    on_listWidgetChatType_itemSelectionChanged();
                    ui->chatSpecText->setText(message);
                    on_chatSpecText_returnPressed();
                    return;
                }
            }
            index++;
        }
        //if(index>=ui->listWidgetChatType->count())//implicit
        {
            ui->listWidgetChatType->addItem("* "+pseudo);
            ui->listWidgetChatType->item(ui->listWidgetChatType->count()-1)->setSelected(true);
            on_listWidgetChatType_itemSelectionChanged();
            ui->chatSpecText->setText(message);
            on_chatSpecText_returnPressed();
            return;
        }
        return;
    }
}

void SocialChat::on_listWidgetChatType_itemSelectionChanged()
{
    const QList<QListWidgetItem*> &selectedItems=ui->bots->selectedItems();
    if(selectedItems.size()!=1)
        return;
    const QString &pseudo=selectedItems.at(0)->text();
    if(!pseudoToBot.contains(pseudo))
        return;
    CatchChallenger::Api_protocol_Qt * api=pseudoToBot.value(pseudo);
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;
    const ActionsBotInterface::Player &client=ActionsBotInterface::clientList.at(api);

    if(ui->listWidgetChatType->count()<=1)
        return;
    if(ui->listWidgetChatType->item(0)->isSelected())
    {
        ui->listWidgetChatType->item(1)->setBackground(Qt::NoBrush);
        QSqlQuery query;
        if(!query.prepare("SELECT * FROM otherchat WHERE player = (:player) AND chat_type = (:chat_type)"))
            BOT_ABORT();
        query.bindValue(":player",pseudo);
        query.bindValue(":chat_type",CatchChallenger::Chat_type_local);
        if(!query.exec())
        {
            qDebug() << "note load error: " << query.lastError();
            BOT_ABORT();
        }
        else
        {
            QString nameHtml;
            while(query.next())
            {
                const QString &QtText=query.value("text").toString();
                bool found=QtText.contains(client.regexMatchPseudo);
                if(found)
                    nameHtml+="<div style=\"background-color:#DDDDFF;\">";
                nameHtml+=QString::fromStdString(CatchChallenger::ChatParsing::new_chat_message(
                                                     query.value("theotherplayer").toString().toStdString(),
                                                     (CatchChallenger::Player_type)query.value("player_type").toUInt(),
                                                     CatchChallenger::Chat_type_local,
                                                     QtText.toStdString(),
                                                     true));
                if(found)
                    nameHtml+="</div>";
            }
            ui->chatSpec->setHtml(nameHtml);
            ui->chatSpec->verticalScrollBar()->setValue(ui->chatSpec->verticalScrollBar()->maximum());
        }
    }
    else if(ui->listWidgetChatType->item(1)->isSelected())
    {
        ui->listWidgetChatType->item(1)->setBackground(Qt::NoBrush);
        QSqlQuery query;
        if(!query.prepare("SELECT * FROM otherchat WHERE player = (:player) AND chat_type = (:chat_type)"))
            BOT_ABORT();
        query.bindValue(":player",pseudo);
        query.bindValue(":chat_type",CatchChallenger::Chat_type_clan);
        if(!query.exec())
        {
            qDebug() << "note load error: " << query.lastError();
            BOT_ABORT();
        }
        else
        {
            QString nameHtml;
            while(query.next())
            {
                const QString &QtText=query.value("text").toString();
                bool found=QtText.contains(client.regexMatchPseudo);
                if(found)
                    nameHtml+="<div style=\"background-color:#DDDDFF;\">";
                nameHtml+=QString::fromStdString(CatchChallenger::ChatParsing::new_chat_message(
                                                     query.value("theotherplayer").toString().toStdString(),
                                                     (CatchChallenger::Player_type)query.value("player_type").toUInt(),
                                                     CatchChallenger::Chat_type_clan,
                                                     QtText.toStdString(),
                                                     true));
                if(found)
                    nameHtml+="</div>";
            }
            ui->chatSpec->setHtml(nameHtml);
            ui->chatSpec->verticalScrollBar()->setValue(ui->chatSpec->verticalScrollBar()->maximum());
        }
    }
    else
    {
        unsigned int index=2;
        while(index<(unsigned int)ui->listWidgetChatType->count())
        {
            QListWidgetItem * item=ui->listWidgetChatType->item(index);
            if(item->isSelected())
            {
                QString text=item->text();
                if(!text.startsWith("* "))
                    BOT_ABORT();
                text.remove(0,2);

                const CatchChallenger::Player_private_and_public_informations &playerInformations=api->get_player_informations();
                QSqlQuery query;
                if(!query.prepare("SELECT * FROM privatechat WHERE player = (:player) AND theotherplayer = (:theotherplayer)"))
                    BOT_ABORT();
                query.bindValue(":player",pseudo);
                query.bindValue(":theotherplayer",text);
                if(!query.exec())
                {
                    qDebug() << "note load error: " << query.lastError();
                    BOT_ABORT();
                }
                else
                {
                    QString nameHtml;
                    while(query.next())
                    {
                        QString QtText=query.value("text").toString();
                        if(query.value("fromplayer").toUInt()==0)
                            nameHtml+=QString::fromStdString(CatchChallenger::ChatParsing::new_chat_message(
                                                                 query.value("theotherplayer").toString().toStdString(),
                                                                 (CatchChallenger::Player_type)query.value("player_type").toUInt(),
                                                                 CatchChallenger::Chat_type_pm,
                                                                 QtText.toStdString(),
                                                                 true));
                        else
                            nameHtml+=QString::fromStdString(CatchChallenger::ChatParsing::new_chat_message(
                                                                 playerInformations.public_informations.pseudo,
                                                                 playerInformations.public_informations.type,
                                                                 CatchChallenger::Chat_type_pm,
                                                                 QtText.toStdString(),
                                                                 true));

                    }
                    ui->chatSpec->setHtml(nameHtml);
                    ui->chatSpec->verticalScrollBar()->setValue(ui->chatSpec->verticalScrollBar()->maximum());
                }
                item->setBackground(Qt::NoBrush);
                break;
            }
            index++;
        }
    }
}

//ollama

void SocialChat::on_checkBoxOllama_toggled(bool checked)
{
    ui->lineEditOllamaUrl->setEnabled(checked);
    ui->lineEditOllamaModel->setEnabled(checked);
    QSettings settings;
    settings.setValue("ollamaEnabled",checked);
}

void SocialChat::on_lineEditOllamaUrl_textChanged(const QString &text)
{
    QSettings settings;
    settings.setValue("ollamaUrl",text);
}

void SocialChat::on_lineEditOllamaModel_textChanged(const QString &text)
{
    QSettings settings;
    settings.setValue("ollamaModel",text);
}

void SocialChat::requestOllamaResponse(const QString &botPseudo, const QString &senderPseudo, const QString &message, const CatchChallenger::Chat_type &chatType)
{
    QString ollamaUrl=ui->lineEditOllamaUrl->text().trimmed();
    if(ollamaUrl.isEmpty())
        ollamaUrl="http://localhost:11434";
    QString ollamaModel=ui->lineEditOllamaModel->text().trimmed();
    if(ollamaModel.isEmpty())
        ollamaModel="qwen3.5:35b";

    //build bot info for system prompt
    QString botInfo="You are "+botPseudo;
    if(pseudoToBot.contains(botPseudo))
    {
        CatchChallenger::Api_protocol_Qt *api=pseudoToBot.value(botPseudo);
        if(ActionsBotInterface::clientList.find(api)!=ActionsBotInterface::clientList.cend())
        {
            const ActionsBotInterface::Player &client=ActionsBotInterface::clientList.at(api);
            const CatchChallenger::Player_private_and_public_informations &info=api->get_player_informations();
            switch(info.public_informations.type)
            {
                case CatchChallenger::Player_type_normal: botInfo+=", a normal player"; break;
                case CatchChallenger::Player_type_premium: botInfo+=", a premium player"; break;
                case CatchChallenger::Player_type_dev: botInfo+=", a developer"; break;
                case CatchChallenger::Player_type_gm: botInfo+=", a game master"; break;
                default: break;
            }
            //visible players
            if(!client.visiblePlayers.empty())
            {
                botInfo+=". Nearby players: ";
                bool first=true;
                for (const std::pair<const uint16_t, CatchChallenger::Player_public_informations> &p:client.visiblePlayers) {
                    if(!first) botInfo+=", ";
                    botInfo+=QString::fromStdString(p.second.pseudo);
                    first=false;
                }
            }
        }
    }
    botInfo+=". You are in a multiplayer game chat (CatchChallenger).";

    //decision instructions based on chat type
    QString decisionInstructions;
    switch(chatType)
    {
        case CatchChallenger::Chat_type::Chat_type_all:
            decisionInstructions=" This is the GLOBAL chat. Not all messages are directed at you. "
                "Only respond if the message is relevant to you, mentions you, or you have something meaningful to contribute. "
                "If the message is not for you or you have nothing to say, respond with exactly: [SKIP]";
        break;
        case CatchChallenger::Chat_type::Chat_type_pm:
            decisionInstructions=" This is a PRIVATE MESSAGE directed at you from "+senderPseudo+". "
                "You should generally respond. But if the message is repetitive spam or makes no sense, respond with exactly: [SKIP]";
        break;
        case CatchChallenger::Chat_type::Chat_type_local:
            decisionInstructions=" This is LOCAL chat (nearby players only). "
                "Not all messages are directed at you. Only respond if relevant. "
                "If the message is not for you, respond with exactly: [SKIP]";
        break;
        case CatchChallenger::Chat_type::Chat_type_clan:
            decisionInstructions=" This is CLAN chat. "
                "Not all messages are directed at you. Only respond if relevant. "
                "If the message is not for you, respond with exactly: [SKIP]";
        break;
        default:
            decisionInstructions=" If the message is not for you, respond with exactly: [SKIP]";
        break;
    }

    const QString systemPrompt=botInfo+decisionInstructions
        +" Keep replies short and natural, like a real player in a game chat. Do not use markdown formatting.";

    //build messages array with chat history
    QJsonArray messages;
    messages.append(QJsonObject{{"role","system"},{"content",systemPrompt}});

    //add recent chat history as context
    const int historyStart=qMax(0,chat_list.size()-20);
    for(int i=historyStart;i<chat_list.size();i++)
    {
        const ChatEntry &entry=chat_list.at(i);
        if(entry.chat_type==CatchChallenger::Chat_type_system || entry.chat_type==CatchChallenger::Chat_type_system_important)
            continue;
        const QString entryPseudo=QString::fromStdString(entry.player_pseudo);
        const QString entryText=QString::fromStdString(entry.text);
        if(pseudoToBot.contains(entryPseudo))
            messages.append(QJsonObject{{"role","assistant"},{"content",entryText}});
        else
            messages.append(QJsonObject{{"role","user"},{"content",entryPseudo+": "+entryText}});
    }

    //add the new incoming message
    messages.append(QJsonObject{{"role","user"},{"content",senderPseudo+": "+message}});

    QJsonObject payload;
    payload["model"]=ollamaModel;
    payload["messages"]=messages;
    payload["stream"]=false;

    QNetworkRequest request(QUrl(ollamaUrl+"/api/chat"));
    request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");

    QNetworkReply *reply=ollamaNetworkManager->post(request,QJsonDocument(payload).toJson());
    OllamaPendingReply pending;
    pending.botPseudo=botPseudo;
    pending.chatType=chatType;
    pending.targetPseudo=senderPseudo;
    pending.requestTimestamp=QDateTime::currentMSecsSinceEpoch();
    ollamaPendingReplies[reply]=pending;
}

void SocialChat::ollamaReplyFinished(QNetworkReply *reply)
{
    if(!ollamaPendingReplies.contains(reply))
    {
        reply->deleteLater();
        return;
    }
    const OllamaPendingReply pending=ollamaPendingReplies.take(reply);

    if(reply->error()!=QNetworkReply::NoError)
    {
        std::cerr << "Ollama error: " << reply->errorString().toStdString() << std::endl;
        reply->deleteLater();
        return;
    }

    const QByteArray data=reply->readAll();
    reply->deleteLater();

    const QJsonDocument doc=QJsonDocument::fromJson(data);
    if(!doc.isObject())
    {
        std::cerr << "Ollama: invalid JSON response" << std::endl;
        return;
    }
    const QJsonObject obj=doc.object();
    QString replyText;
    if(obj.contains("message") && obj["message"].isObject())
        replyText=obj["message"].toObject()["content"].toString().trimmed();
    else
    {
        std::cerr << "Ollama: no message in response" << std::endl;
        return;
    }

    //if ollama decided not to respond
    if(replyText.contains("[SKIP]") || replyText.trimmed()=="[SKIP]")
    {
        std::cout << "Ollama: skipping reply for " << pending.botPseudo.toStdString() << std::endl;
        return;
    }

    //typing delay: 50ms per character, min 1000ms, max 10000ms
    //subtract time already spent waiting for ollama response
    const int typingDelayMs=qBound(1000, replyText.length()*50, 10000);
    const qint64 elapsedMs=QDateTime::currentMSecsSinceEpoch()-pending.requestTimestamp;
    const int remainingMs=typingDelayMs-(int)elapsedMs;

    const QString botPseudo=pending.botPseudo;
    const CatchChallenger::Chat_type chatType=pending.chatType;
    const QString targetPseudo=pending.targetPseudo;
    if(remainingMs<=0)
    {
        //ollama was slower than typing time, send immediately
        sendOllamaReply(replyText,botPseudo,chatType,targetPseudo);
    }
    else
    {
        QTimer::singleShot(remainingMs,this,[this,replyText,botPseudo,chatType,targetPseudo](){
            sendOllamaReply(replyText,botPseudo,chatType,targetPseudo);
        });
    }
}

void SocialChat::sendOllamaReply(const QString &replyText, const QString &botPseudo, const CatchChallenger::Chat_type &chatType, const QString &targetPseudo)
{
    if(!pseudoToBot.contains(botPseudo))
        return;
    CatchChallenger::Api_protocol_Qt *api=pseudoToBot.value(botPseudo);
    if(ActionsBotInterface::clientList.find(api)==ActionsBotInterface::clientList.cend())
        return;
    const CatchChallenger::Player_private_and_public_informations &player_informations=api->get_player_informations();

    switch(chatType)
    {
        case CatchChallenger::Chat_type::Chat_type_all:
            api->sendChatText(CatchChallenger::Chat_type_all,replyText.toStdString());
            new_chat_text_internal(CatchChallenger::Chat_type_all,replyText,botPseudo,botPseudo,player_informations.public_informations.type);
        break;
        case CatchChallenger::Chat_type::Chat_type_pm:
            api->sendPM(replyText.toStdString(),targetPseudo.toStdString());
            {
                QSqlQuery query;
                if(!query.prepare("INSERT INTO privatechat (text,player_type,player,theotherplayer,fromplayer) VALUES (:text,:player_type,:player,:theotherplayer,:fromplayer)"))
                    BOT_ABORT();
                query.bindValue(":text", replyText);
                query.bindValue(":player", botPseudo);
                query.bindValue(":theotherplayer", targetPseudo);
                query.bindValue(":player_type", (uint8_t)player_informations.public_informations.type);
                query.bindValue(":fromplayer",1);
                if(!query.exec())
                {
                    qDebug() << "Ollama PM send db error: " << query.lastError();
                    BOT_ABORT();
                }
            }
        break;
        case CatchChallenger::Chat_type::Chat_type_local:
        case CatchChallenger::Chat_type::Chat_type_clan:
            api->sendChatText(chatType,replyText.toStdString());
            new_chat_text_internal(chatType,replyText,botPseudo,botPseudo,player_informations.public_informations.type);
        break;
        default:
        break;
    }
    std::cout << "Ollama reply sent as " << botPseudo.toStdString() << ": " << replyText.toStdString() << std::endl;
}
