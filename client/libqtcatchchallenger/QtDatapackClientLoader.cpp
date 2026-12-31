#include "QtDatapackClientLoader.hpp"
#include "../../general/base/CatchChallenger_Hash.hpp"
#include "../../general/base/GeneralVariable.hpp"
#include "../../general/base/CommonDatapack.hpp"
#include "../../general/base/CommonDatapackServerSpec.hpp"
#include "../../general/base/CommonSettingsCommon.hpp"
#include "../../general/base/CommonSettingsServer.hpp"
#include "../../general/base/FacilityLibGeneral.hpp"
#include "../../general/base/customtinyxml2.hpp"
#include <tileset.h>
#include <mapreader.h>
#include "Settings.hpp"
#include "Language.hpp"
#ifdef CATCHCHALLENGER_CACHE_HPS
#include "../../general/hps_quiet.hpp"
#include <fstream>
#include <QStandardPaths>
#endif
#include "QtDatapackClientLoaderThread.hpp"
#include <QDebug>
#include <QFile>
#include <QByteArray>
#include <QDir>
#include <QFileInfoList>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <iostream>
#include <vector>
#include <unistd.h>

#define DATAPACK_CACHE_VERSION 4//4: the colours over 0x7F were read negative

QtDatapackClientLoader *QtDatapackClientLoader::datapackLoader=nullptr;

QtDatapackClientLoader::QtDatapackClientLoader()
{
    mDefaultInventoryImage=NULL;
    #ifndef NOTHREADS
    start();
    moveToThread(this);
    #endif
    setObjectName("DatapackClientLoader");
}

QtDatapackClientLoader::~QtDatapackClientLoader()
{
    if(mDefaultInventoryImage!=NULL)
        delete mDefaultInventoryImage;
    #ifndef NOTHREADS
    quit();
    wait();
    #endif
}

void QtDatapackClientLoader::stopAllThreads()
{
    for(QtDatapackClientLoaderThread *t : threads)
    {
        t->stop();
        t->wait();
    }
    threads.clear();
}

QPixmap QtDatapackClientLoader::defaultInventoryImage()
{
    return *mDefaultInventoryImage;
}

#ifndef NOTHREADS
void QtDatapackClientLoader::run()
{
    exec();
}
#endif

void QtDatapackClientLoader::parseDatapack(const std::string &datapackPath)
{
    if(Settings::settings==nullptr)
    {
        qDebug() << QStringLiteral("Settings::settings==nullptr");
        abort();
    }
    qDebug() << QStringLiteral("QtDatapackClientLoader::parseDatapack()");
    if(inProgress)
    {
        qDebug() << QStringLiteral("already in progress");
        return;
    }
    std::chrono::high_resolution_clock::time_point start_time = std::chrono::high_resolution_clock::now();

    std::string hash;
    if(Settings::settings->contains("DatapackHashBase-"+QString::fromStdString(datapackPath)))
    {
        const QByteArray &data=QByteArray::fromHex(Settings::settings->value("DatapackHashBase-"+QString::fromStdString(datapackPath)).toString().toUtf8());
        hash=std::string(data.constData(),data.size());
    }
    if(hash.size()!=CATCHCHALLENGER_HASH_SIZE)
    {
        Settings::settings->remove("DatapackHashBase-"+QString::fromStdString(datapackPath));
        hash.clear();
    }
    #ifdef CATCHCHALLENGER_CACHE_HPS
    this->language=Language::language.getLanguage().toStdString();
    std::string cachepath;
    std::string cachepathdir;
    QStringList l=QStandardPaths::standardLocations(QStandardPaths::AppLocalDataLocation);
    if(!l.empty())
    {
        std::string b=datapackPath;
        if(stringEndsWith(b,"/"))
            b=b.substr(0,b.size()-1);
        b+="-cache/";
        cachepathdir=b;

        QDir().mkdir(QString::fromStdString(cachepathdir));
        cachepath=cachepathdir+"datapackbase-"+this->language+".cache";
    }

        this->datapackPath=datapackPath;
        DatapackClientLoader::text_DATAPACK_BASE_PATH_MAPMAIN=DATAPACK_BASE_PATH_MAPMAIN "na/";
        DatapackClientLoader::text_DATAPACK_BASE_PATH_MAPSUB=std::string(DATAPACK_BASE_PATH_MAPSUB1)+"na/"+std::string(DATAPACK_BASE_PATH_MAPSUB2)+"nabis/";

        //remove cache if the hash it was built for differs from current server hash
        if(!cachepath.empty() && !CommonSettingsCommon::commonSettingsCommon.datapackHashBase.empty())
        {
            const std::string serverHash(CommonSettingsCommon::commonSettingsCommon.datapackHashBase.begin(),
                                         CommonSettingsCommon::commonSettingsCommon.datapackHashBase.end());
            const QString cacheHashKey=QStringLiteral("DatapackCacheHashBase-")+QString::fromStdString(datapackPath);
            if(Settings::settings->contains(cacheHashKey))
            {
                const QByteArray &data=QByteArray::fromHex(Settings::settings->value(cacheHashKey).toString().toUtf8());
                const std::string cacheBuiltHash=std::string(data.constData(),data.size());
                if(cacheBuiltHash!=serverHash)
                {
                    std::cout << "datapack base cache removed, cache hash != server hash" << std::endl;
                    ::unlink(cachepath.c_str());
                }
            }
            //the datapack on disk is not verified yet: load it from the files, where it's verified
            if(hash!=serverHash)
            {
                std::cout << "datapack base cache removed, datapack not verified against the server hash" << std::endl;
                ::unlink(cachepath.c_str());
            }
        }

        bool loaded=false;
        if(!cachepath.empty())
        {
            std::ifstream in_file(cachepath, std::ifstream::binary);
            if(in_file.good() && in_file.is_open())
            {
                std::chrono::high_resolution_clock::time_point start_time = std::chrono::high_resolution_clock::now();
                hps::StreamInputBuffer serialBuffer(in_file);
                #ifdef __EXCEPTIONS
                try
                {
                    #endif
                    uint8_t cacheversion=0;
                    serialBuffer >> cacheversion;//to discard buggy cache later
                    if(cacheversion!=DATAPACK_CACHE_VERSION)
                    {
                        ::unlink(cachepath.c_str());
                    }
                    else
                    {
                    serialBuffer >> CatchChallenger::CommonDatapack::commonDatapack;
                    serialBuffer >> visualCategories;
                    serialBuffer >> typeExtra;
                    serialBuffer >> itemsExtra;
                    serialBuffer >> skins;
                    serialBuffer >> monsterSkillsExtra;
                    serialBuffer >> audioAmbiance;
                    serialBuffer >> reputationExtra;
                    serialBuffer >> monsterExtra;
                    serialBuffer >> monsterBuffsExtra;
                    serialBuffer >> reputationNameToId;//used by client->player_informations.reputation[reputationId]
                    std::chrono::high_resolution_clock::time_point end_time = std::chrono::high_resolution_clock::now();
                    std::chrono::high_resolution_clock::duration time = end_time - start_time;
                    std::cout << "CatchChallenger::CommonDatapack::commonDatapack.parseDatapack() took " << time/std::chrono::milliseconds(1) << "ms to parse " << datapackPath << std::endl;
                    loaded=true;
                    //save the cache hash key if not yet present (migration)
                    if(!CommonSettingsCommon::commonSettingsCommon.datapackHashBase.empty())
                    {
                        const QString cacheHashKey=QStringLiteral("DatapackCacheHashBase-")+QString::fromStdString(datapackPath);
                        if(!Settings::settings->contains(cacheHashKey))
                            Settings::settings->setValue(cacheHashKey,
                                QString(QByteArray(
                                    CommonSettingsCommon::commonSettingsCommon.datapackHashBase.data(),
                                    static_cast<int>(CommonSettingsCommon::commonSettingsCommon.datapackHashBase.size())
                                ).toHex()));
                    }
                    }//else cacheversion
                    #ifdef __EXCEPTIONS
                }
                catch (...) {
                    // Block of code to handle errors
                    std::cout << "Error to get catch from HPS" << std::endl;
                    ::unlink(cachepath.c_str());
                }
                #endif
            }
            else
                ::unlink(cachepath.c_str());
        }
        if(!loaded)
        {
        #endif

        if(!DatapackClientLoader::parseDatapack(datapackPath,hash,Language::language.getLanguage().toStdString()))
            return;//checksum error emitted: nothing parsed, no binary cache, no stored hash
        parseMonstersExtra();
        parseBuffExtra();

        #ifdef CATCHCHALLENGER_CACHE_HPS
            if(!cachepath.empty() && CatchChallenger::CommonDatapack::commonDatapack.get_monsters_size()>0)
            {
                std::ofstream out_file(cachepath+".tmp", std::ofstream::binary);
                if(out_file.good() && out_file.is_open())
                {
                    //3: shared level_to_xp curves, datapack maps unordered on every non-LOWRAM build
                    uint8_t cacheversion=DATAPACK_CACHE_VERSION;//to discard buggy cache later
                    hps::to_stream(cacheversion, out_file);
                    hps::to_stream(CatchChallenger::CommonDatapack::commonDatapack, out_file);
                    hps::to_stream(visualCategories, out_file);
                    hps::to_stream(typeExtra, out_file);
                    hps::to_stream(itemsExtra, out_file);
                    hps::to_stream(skins, out_file);
                    hps::to_stream(monsterSkillsExtra, out_file);
                    hps::to_stream(audioAmbiance, out_file);
                    hps::to_stream(reputationExtra, out_file);
                    hps::to_stream(monsterExtra, out_file);
                    hps::to_stream(monsterBuffsExtra, out_file);
                    hps::to_stream(reputationNameToId, out_file);//used by client->player_informations.reputation[reputationId]
                    hps::to_stream(CatchChallenger::CommonDatapack::commonDatapack.monstersCollisionTemp, out_file);
                    out_file.flush();
                    out_file.close();
                    if(::rename((cachepath+".tmp").c_str(),cachepath.c_str())!=0)
                        std::cerr << "unable to rename from: " << (cachepath+".tmp") << " to: " << cachepath << std::endl;
                    else if(!CommonSettingsCommon::commonSettingsCommon.datapackHashBase.empty())
                    {
                        //save the server hash the cache was built for
                        Settings::settings->setValue(QStringLiteral("DatapackCacheHashBase-")+QString::fromStdString(datapackPath),
                            QString(QByteArray(
                                CommonSettingsCommon::commonSettingsCommon.datapackHashBase.data(),
                                static_cast<int>(CommonSettingsCommon::commonSettingsCommon.datapackHashBase.size())
                            ).toHex()));
                    }
                }
            }
            std::chrono::high_resolution_clock::time_point end_time = std::chrono::high_resolution_clock::now();
            std::chrono::high_resolution_clock::duration time = end_time - start_time;
            std::cout << "CatchChallenger::CommonDatapack::commonDatapack.parseDatapack() took " << time/std::chrono::milliseconds(1) << "ms to parse " << datapackPath << std::endl;
        }

    #endif

    if(CatchChallenger::CommonDatapack::commonDatapack.get_monsters_size()>0)
        storeVerifiedHash(QStringLiteral("DatapackHashBase-")+QString::fromStdString(datapackPath),
                          CommonSettingsCommon::commonSettingsCommon.datapackHashBase);

    parsePlantsExtra();

    for( const std::pair<const CATCHCHALLENGER_TYPE_MONSTER,MonsterExtra::Buff>& n : QtDatapackClientLoader::datapackLoader->monsterBuffsExtra )
    {
        const uint8_t &id=n.first;
        QtBuffExtra QtmonsterBuffExtraEntry;
        const std::string basePath=datapackPath+DATAPACK_BASE_PATH_BUFFICON+std::to_string(id);
        const std::string pngFile=basePath+".png";
        const std::string gifFile=basePath+".gif";
        if(QFile(QString::fromStdString(pngFile)).exists())
            QtmonsterBuffExtraEntry.icon=QPixmap(QString::fromStdString(pngFile));
        else if(QFile(QString::fromStdString(gifFile)).exists())
            QtmonsterBuffExtraEntry.icon=QPixmap(QString::fromStdString(gifFile));
        if(QtmonsterBuffExtraEntry.icon.isNull())
            QtmonsterBuffExtraEntry.icon=QPixmap(QStringLiteral(":/CC/images/interface/buff.png"));
        QtDatapackClientLoader::datapackLoader->QtmonsterBuffsExtra[id]=QtmonsterBuffExtraEntry;
    }

    for( const std::pair<const CATCHCHALLENGER_TYPE_ITEM,ItemExtra>& n : itemsExtra )
        ImageitemsToLoad.push_back(n.first);
    for( const std::pair<const CATCHCHALLENGER_TYPE_MONSTER,MonsterExtra>& n : monsterExtra )
        ImagemonsterToLoad.push_back(n.first);
    std::chrono::high_resolution_clock::time_point end_time = std::chrono::high_resolution_clock::now();
    std::chrono::high_resolution_clock::duration time = end_time - start_time;
    std::cout << "CatchChallenger::CommonDatapack::commonDatapack.parseDatapack end took " << time/std::chrono::milliseconds(1) << "ms to parse " << datapackPath << std::endl;
    startThread();
    inProgress=false;
    emit datapackParsed();
}

void QtDatapackClientLoader::startThread()
{
    const int tc=QThread::idealThreadCount();
    threads.clear();
    std::vector<QtDatapackClientLoaderThread *> threads;
    int index=0;
    while(index<tc || index==0)//always create 1 thread
    {
        QtDatapackClientLoaderThread *t=new QtDatapackClientLoaderThread();
        connect(t,&QThread::finished,this,&QtDatapackClientLoader::threadFinished,Qt::QueuedConnection);
        connect(t,&QtDatapackClientLoaderThread::loadItemImage,this,&QtDatapackClientLoader::loadItemImage,Qt::QueuedConnection);
        connect(t,&QtDatapackClientLoaderThread::loadMonsterImage,this,&QtDatapackClientLoader::loadMonsterImage,Qt::QueuedConnection);
        this->threads.insert(t);
        threads.push_back(t);
        index++;
    }
    {
        unsigned int index=0;
        while(index<threads.size())
        {
            threads.at(index)->start(QThread::LowestPriority);
            index++;
        }
    }
}

void QtDatapackClientLoader::threadFinished()
{
    QtDatapackClientLoaderThread *thread = qobject_cast<QtDatapackClientLoaderThread *>(sender());
    if(thread==nullptr)
        abort();
    if(threads.find(thread)!=threads.cend())
        threads.erase(thread);
    else
    {
        std::cerr << "GameLoader::threadFinished() thread not found" << std::endl;
        abort();
        return;
    }
    disconnect(thread);
    thread->exit();
    thread->quit();
    //thread->terminate();
    if(threads.empty())
    {
        //loading image finished
    }
}

void QtDatapackClientLoader::loadItemImage(uint16_t id,void *v)
{
    ImageItemExtra *value=static_cast<ImageItemExtra *>(v);
    QtDatapackClientLoader::datapackLoader->ImageitemsExtra[id]=*value;
    delete value;
    emit newItemImage(id);
}

void QtDatapackClientLoader::loadMonsterImage(uint16_t id,void *v)
{
    ImageMonsterExtra *value=static_cast<ImageMonsterExtra *>(v);
    QtDatapackClientLoader::datapackLoader->ImagemonsterExtra[id]=*value;
    delete value;
    emit newMonsterImage(id);
}

void QtDatapackClientLoader::parseDatapackMainSub(const std::string &mainDatapackCode, const std::string &subDatapackCode)
{
    std::chrono::high_resolution_clock::time_point start_time = std::chrono::high_resolution_clock::now();
    std::string hashMain;

    std::string datapackPathMain=datapackPath+DATAPACK_BASE_PATH_MAPMAIN+mainDatapackCode;
    std::string datapackPathSub=datapackPath+std::string(DATAPACK_BASE_PATH_MAPSUB1)+mainDatapackCode+std::string(DATAPACK_BASE_PATH_MAPSUB2)+subDatapackCode;

    if(Settings::settings->contains("DatapackHashMain-"+QString::fromStdString(datapackPathMain)))
    {
        const QByteArray &data=QByteArray::fromHex(Settings::settings->value("DatapackHashMain-"+QString::fromStdString(datapackPathMain)).toString().toUtf8());
        hashMain=std::string(data.constData(),data.size());
    }
    if(hashMain.size()!=CATCHCHALLENGER_HASH_SIZE)
    {
        Settings::settings->remove("DatapackHashMain-"+QString::fromStdString(datapackPathMain));
        hashMain.clear();
    }
    std::string hashSub;
    if(Settings::settings->contains("DatapackHashSub-"+QString::fromStdString(datapackPathSub)))
    {
        const QByteArray &data=QByteArray::fromHex(Settings::settings->value("DatapackHashSub-"+QString::fromStdString(datapackPathSub)).toString().toUtf8());
        hashSub=std::string(data.constData(),data.size());
    }
    if(hashSub.size()!=CATCHCHALLENGER_HASH_SIZE)
    {
        Settings::settings->remove("DatapackHashSub-"+QString::fromStdString(datapackPathSub));
        hashSub.clear();
    }
    if(!DatapackClientLoader::parseDatapackMainSub(mainDatapackCode,subDatapackCode,hashMain,hashSub))
        return;//checksum error emitted: nothing parsed, no stored hash
    if(mDefaultInventoryImage==NULL)
        mDefaultInventoryImage=new QPixmap(QStringLiteral(":/CC/images/inventory/unknown-object.png"));
    CatchChallenger::CommonDatapackServerSpec::commonDatapackServerSpec.parseDatapackAfterZoneAndMap(
                datapackPath,mainDatapackCode,subDatapackCode,mapPathToId);

    //convert mapPathToId to mapIdToPath
    mapIdToPath.clear();
    mapIdToPath.resize(mapPathToId.size());
    for (const std::pair<const std::string, CATCHCHALLENGER_TYPE_MAPID>& n : mapPathToId)
    {
        const std::string path(n.first);
        const CATCHCHALLENGER_TYPE_MAPID &id=n.second;
        mapIdToPath[id]=path;
    }

    std::chrono::high_resolution_clock::time_point end_time = std::chrono::high_resolution_clock::now();
    std::chrono::high_resolution_clock::duration time = end_time - start_time;
    std::cout << "parseDatapackMainSub took " << time/std::chrono::milliseconds(1) << "ms to parse " << datapackPath <<
                 "(" << mainDatapackCode << "," << subDatapackCode << ")" << std::endl;
    parseTileset();

    storeVerifiedHash(QStringLiteral("DatapackHashMain-")+QString::fromStdString(datapackPathMain),
                      CommonSettingsServer::commonSettingsServer.datapackHashServerMain);
    if(!subDatapackCode.empty())
        storeVerifiedHash(QStringLiteral("DatapackHashSub-")+QString::fromStdString(datapackPathSub),
                          CommonSettingsServer::commonSettingsServer.datapackHashServerSub);

    inProgress=false;

    emit datapackParsedMainSub();
}

/* The ONLY writer of DatapackHash*: called once the datapack on disk is known to be the server one
 * (verified against the server hash, or received from the server itself when there is no mirror).
 * A stored hash equal to the server hash then means "nothing to download, nothing to verify again" */
void QtDatapackClientLoader::storeVerifiedHash(const QString &settingsKey,const std::vector<char> &serverHash)
{
    if(serverHash.size()==CATCHCHALLENGER_HASH_SIZE)
        Settings::settings->setValue(settingsKey,QString(QByteArray(serverHash.data(),static_cast<int>(serverHash.size())).toHex()));
}

void QtDatapackClientLoader::emitdatapackParsed()
{
    emit datapackParsed();
}

void QtDatapackClientLoader::emitdatapackParsedMainSub()
{
    emit datapackParsedMainSub();
}

void QtDatapackClientLoader::emitdatapackChecksumError()
{
    emit datapackChecksumError();
}

void QtDatapackClientLoader::parseTopLib()
{
    parseTileset();
}

void QtDatapackClientLoader::resetAll()
{
    for(QtDatapackClientLoaderThread *t:this->threads)
    {
        t->stop();
        #ifndef NOTHREADS
        t->wait();
        #endif
    }
    #ifndef NOTHREADS
    /* Stop the loader thread's event loop and wait for any in-flight
       parseDatapack()/parseSkillsExtra() to finish before we clear
       CommonDatapack — otherwise the loader thread crashes on
       use-after-free when accessing the cleared hash tables. */
    quit();
    wait();
    #endif
    CatchChallenger::CommonDatapack::commonDatapack.unload();
    if(mDefaultInventoryImage==NULL)
    {
        mDefaultInventoryImage=new QPixmap(QStringLiteral(":/CC/images/inventory/unknown-object.png"));
        if(mDefaultInventoryImage->isNull())
        {
            qDebug() << "default internal image bug for item";
            abort();
        }
    }
    /*for (const auto &n : QtplantExtra)
        delete n.second.tileset;*/
    QtplantExtra.clear();
    /*{
         QHashIterator<QString,Tiled::Tileset *> i(Tiled::Tileset::preloadedTileset);
         while (i.hasNext()) {
             i.next();
             delete i.value();
         }
         Tiled::Tileset::preloadedTileset.clear();
    }*/
    ImageitemsExtra.clear();
    ImagemonsterExtra.clear();
    QtitemsExtra.clear();
    QtmonsterExtra.clear();
    QtmonsterBuffsExtra.clear();
    QtplantExtra.clear();
    {
        //an image thread not in threads (startThread() cleared the set) may still read them
        #ifndef NOTHREADS
        QMutexLocker a(&mutex);
        #endif
        ImageitemsToLoad.clear();
        ImagemonsterToLoad.clear();
        DatapackClientLoader::resetAll();
    }
    #ifndef NOTHREADS
    /* Restart the thread so future parseDatapack() signals are processed
       (resetAll is also called on reconnect, not just shutdown). */
    start();
    #endif
}

void QtDatapackClientLoader::parseTileset()
{
    /*const std::vector<std::string> &fileList=
                CatchChallenger::FacilityLibGeneral::listFolder(datapackPath+DATAPACK_BASE_PATH_MAPBASE);
    unsigned int index=0;
    while(index<fileList.size())
    {
        const std::string &filePath=fileList.at(index);
        if(stringEndsWith(filePath,".tsx"))
        {
            const std::string &source=QFileInfo(QString::fromStdString(datapackPath+DATAPACK_BASE_PATH_MAPBASE+filePath))
                    .absoluteFilePath().toStdString();
            QFile file(QString::fromStdString(source));
            if(file.open(QIODevice::ReadOnly))
            {
                Tiled::MapReader mapReader;
                Tiled::Tileset *tileset = mapReader.readTileset(&file, QString::fromStdString(source));
                if (tileset)
                {
                    tileset->setFileName(QString::fromStdString(source));
                    Tiled::Tileset::preloadedTileset[QString::fromStdString(source)]=tileset;
                }
                file.close();
            }
            else
                qDebug() << QStringLiteral("Tileset: %1 can't be open: %2")
                            .arg(QString::fromStdString(source))
                            .arg(file.errorString());
        }
        index++;
    }

    qDebug() << QStringLiteral("%1 tileset(s) loaded").arg(Tiled::Tileset::preloadedTileset.size());*/
}

void QtDatapackClientLoader::parseItemsExtra()
{
    DatapackClientLoader::parseItemsExtra();
    for( const std::pair<const CATCHCHALLENGER_TYPE_ITEM,ItemExtra>& n : itemsExtra ) {
        QString path=QString::fromStdString(n.second.imagePath);
        QPixmap pix(path);
        if(pix.isNull())
            qDebug() << "bug: " << path;
        else
            QtitemsExtra[n.first].image=pix;
    }
}

std::string QtDatapackClientLoader::getLanguage()
{
    #ifndef CATCHCHALLENGER_BOT
    return Language::language.getLanguage().toStdString();
    #else
    return "en";
    #endif
}

std::string QtDatapackClientLoader::getSkinPath(const std::string &skinName,const std::string &type) const
{
    {
        QFileInfo pngFile(QString::fromStdString(getDatapackPath())+
                          DATAPACK_BASE_PATH_SKIN+QString::fromStdString(skinName)+
                          QStringLiteral("/%1.png").arg(QString::fromStdString(type)));
        if(pngFile.exists())
            return pngFile.absoluteFilePath().toStdString();
    }
    {
        QFileInfo gifFile(QString::fromStdString(getDatapackPath())+
                          DATAPACK_BASE_PATH_SKIN+QString::fromStdString(skinName)+
                          QStringLiteral("/%1.gif").arg(QString::fromStdString(type)));
        if(gifFile.exists())
            return gifFile.absoluteFilePath().toStdString();
    }
    QDir folderList(QString::fromStdString(getDatapackPath())+DATAPACK_BASE_PATH_SKINBASE);
    const QStringList &entryList=folderList.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
    int entryListIndex=0;
    while(entryListIndex<entryList.size())
    {
        {
            QFileInfo pngFile(QStringLiteral("%1/skin/%2/%3/%4.png")
                              .arg(QString::fromStdString(getDatapackPath()))
                              .arg(entryList.at(entryListIndex))
                              .arg(QString::fromStdString(skinName))
                              .arg(QString::fromStdString(type)));
            if(pngFile.exists())
                return pngFile.absoluteFilePath().toStdString();
        }
        {
            QFileInfo gifFile(QStringLiteral("%1/skin/%2/%3/%4.gif")
                              .arg(QString::fromStdString(getDatapackPath()))
                              .arg(entryList.at(entryListIndex))
                              .arg(QString::fromStdString(skinName))
                              .arg(QString::fromStdString(type)));
            if(gifFile.exists())
                return gifFile.absoluteFilePath().toStdString();
        }
        entryListIndex++;
    }
    return std::string(":/CC/images/player_default/"+type+".png");
}

std::string QtDatapackClientLoader::getFrontSkinPath(const uint32_t &skinId) const
{
    /// \todo merge it cache string + id
    const std::vector<std::string> &skinFolderList=QtDatapackClientLoader::datapackLoader->skins;
    //front image
    if(skinId<(uint32_t)skinFolderList.size())
        return getSkinPath(skinFolderList.at(skinId),"front");
    else
        qDebug() << "The skin id: "+QString::number(skinId)+", into a list of: "+QString::number(skinFolderList.size())+" item(s) into BaseWindow::updatePlayerImage()";
    return ":/CC/images/player_default/front.png";
}

void QtDatapackClientLoader::parseMonstersExtra()
{
    uint64_t imagens=0;
    std::chrono::high_resolution_clock::time_point start_time = std::chrono::high_resolution_clock::now();
    QDir dir(QString::fromStdString(datapackPath)+DATAPACK_BASE_PATH_MONSTERS);
    QFileInfoList fileList=dir.entryInfoList(QDir::Files|QDir::NoDotAndDotDot);
    int file_index=0;
    while(file_index<fileList.size())
    {
        if(!fileList.at(file_index).isFile())
        {
            file_index++;
            continue;
        }
        const std::string &file=fileList.at(file_index).absoluteFilePath().toStdString();
        if(!stringEndsWith(file,".xml"))
        {
            file_index++;
            continue;
        }
        tinyxml2::XMLDocument *domDocument=NULL;
        //open and quick check the file
        if(CatchChallenger::CommonDatapack::commonDatapack.has_xmlLoadedFile(file))
            domDocument=&CatchChallenger::CommonDatapack::commonDatapack.get_xmlLoadedFile_rw(file);
        else
        {
            domDocument=&CatchChallenger::CommonDatapack::commonDatapack.get_xmlLoadedFile_rw(file);
            const tinyxml2::XMLError loadOkay = domDocument->LoadFile(file.c_str());
            if(loadOkay!=0)
            {
                std::cerr << file << ", " << tinyxml2errordoc(domDocument) << std::endl;
                file_index++;
                continue;
            }
        }
        const tinyxml2::XMLElement *root = domDocument->RootElement();
        if(root==NULL || root->Name()==NULL || strcmp(root->Name(),"monsters")!=0)
        {
            //qDebug() << (QStringLiteral("Unable to open the xml file: %1, \"monsters\" root balise not found for the xml file").arg(QString::fromStdString(file)));
            file_index++;
            continue;
        }

        #ifndef CATCHCHALLENGER_BOT
        const std::string &language=Language::language.getLanguage().toStdString();
        #else
        const std::string language("en");
        #endif
        //load the content
        bool ok;
        const tinyxml2::XMLElement *item = root->FirstChildElement("monster");
        while(item!=NULL)
        {
            if(item->Attribute("id")!=NULL)
            {
                const uint32_t tempid=stringtouint32(item->Attribute("id"),&ok);
                if(!ok)
                    qDebug() << (QStringLiteral("Unable to open the xml file: %1, id not a number: child->Name(): %2")
                                 .arg(QString::fromStdString(file)).arg(item->Name()));
                else
                {
                    const uint16_t id=static_cast<uint16_t>(tempid);
                    if(!CatchChallenger::CommonDatapack::commonDatapack.has_monster(id))
                        qDebug() << (QStringLiteral("Unable to open the xml file: %1, id not into monster list into monster extra: child->Name(): %2")
                                     .arg(QString::fromStdString(file)).arg(item->Name()));
                    else
                    {
                        QtDatapackClientLoader::MonsterExtra monsterExtraEntry;
                        #ifdef DEBUG_MESSAGE_MONSTER_LOAD
                        qDebug() << (QStringLiteral("monster extra loading: %1").arg(id));
                        #endif
                        {
                            bool found=false;
                            const tinyxml2::XMLElement *name = item->FirstChildElement("name");
                            if(!language.empty() && language!="en")
                                while(name!=NULL)
                                {
                                    if(name->Attribute("lang")!=NULL && name->Attribute("lang")==language && name->GetText()!=NULL)
                                    {
                                        monsterExtraEntry.name=name->GetText();
                                        found=true;
                                        break;
                                    }
                                    name = name->NextSiblingElement("name");
                                }
                            if(!found)
                            {
                                name = item->FirstChildElement("name");
                                while(name!=NULL)
                                {
                                    if(name->Attribute("lang")==NULL || strcmp(name->Attribute("lang"),"en")==0)
                                        if(name->GetText()!=NULL)
                                        {
                                            monsterExtraEntry.name=name->GetText();
                                            break;
                                        }
                                    name = name->NextSiblingElement("name");
                                }
                            }
                        }
                        {
                            bool found=false;
                            const tinyxml2::XMLElement *description = item->FirstChildElement("description");
                            if(!language.empty() && language!="en")
                                while(description!=NULL)
                                {
                                    if(description->Attribute("lang")!=NULL && description->Attribute("lang")==language && description->GetText()!=NULL)
                                    {
                                            monsterExtraEntry.description=description->GetText();
                                            found=true;
                                            break;
                                    }
                                    description = description->NextSiblingElement("description");
                                }
                            if(!found)
                            {
                                description = item->FirstChildElement("description");
                                while(description!=NULL)
                                {
                                    if(description->Attribute("lang")==NULL || strcmp(description->Attribute("lang"),"en")==0)
                                        if(description->GetText()!=NULL)
                                        {
                                                monsterExtraEntry.description=description->GetText();
                                                break;
                                        }
                                    description = description->NextSiblingElement("description");
                                }
                            }
                        }
                        //load the kind
                        {
                            bool kind_found=false;
                            const tinyxml2::XMLElement *kind = item->FirstChildElement("kind");
                            if(!language.empty() && language!="en")
                                while(kind!=NULL)
                                {
                                    if(kind->Attribute("lang")!=NULL && kind->Attribute("lang")==language && kind->GetText()!=NULL)
                                    {
                                        monsterExtraEntry.kind=kind->GetText();
                                        kind_found=true;
                                        break;
                                    }
                                    kind = kind->NextSiblingElement("kind");
                                }
                            if(!kind_found)
                            {
                                kind = item->FirstChildElement("kind");
                                while(kind!=NULL)
                                {
                                    if(kind->Attribute("lang")==NULL || strcmp(kind->Attribute("lang"),"en")==0)
                                        if(kind->GetText()!=NULL)
                                        {
                                            monsterExtraEntry.kind=kind->GetText();
                                            kind_found=true;
                                            break;
                                        }
                                    kind = kind->NextSiblingElement("kind");
                                }
                            }
                        }

                        //load the habitat
                        {
                            bool habitat_found=false;
                            const tinyxml2::XMLElement *habitat = item->FirstChildElement("habitat");
                            if(!language.empty() && language!="en")
                                while(habitat!=NULL)
                                {
                                    if(habitat->Attribute("lang") && habitat->Attribute("lang")==language && habitat->GetText()!=NULL)
                                    {
                                        monsterExtraEntry.habitat=habitat->GetText();
                                        habitat_found=true;
                                        break;
                                    }
                                    habitat = habitat->NextSiblingElement("habitat");
                                }
                            if(!habitat_found)
                            {
                                habitat = item->FirstChildElement("habitat");
                                while(habitat!=NULL)
                                {
                                    if(habitat->Attribute("lang")==NULL || strcmp(habitat->Attribute("lang"),"en")==0)
                                        if(habitat->GetText()!=NULL)
                                        {
                                            monsterExtraEntry.habitat=habitat->GetText();
                                            habitat_found=true;
                                            break;
                                        }
                                    habitat = habitat->NextSiblingElement("habitat");
                                }
                            }
                        }
                        const std::string basepath=datapackPath+"/"+DATAPACK_BASE_PATH_MONSTERS+std::to_string(id);
                        if(monsterExtraEntry.name.empty())
                            monsterExtraEntry.name=tr("Unknown").toStdString();
                        if(monsterExtraEntry.description.empty())
                            monsterExtraEntry.description=tr("Unknown").toStdString();
                        std::chrono::high_resolution_clock::time_point start_time2 = std::chrono::high_resolution_clock::now();
                        monsterExtraEntry.frontPath=basepath+"/front.png";

                        QtDatapackClientLoader::datapackLoader->monsterExtra[id]=monsterExtraEntry;
                        std::chrono::high_resolution_clock::time_point end_time2 = std::chrono::high_resolution_clock::now();
                        std::chrono::high_resolution_clock::duration time2 = end_time2 - start_time2;
                        imagens+=time2/std::chrono::nanoseconds(1);
                    }
                }
            }
            else
                qDebug() << (QStringLiteral("Unable to open the xml file: %1, have not the monster id at monster extra: child->Name(): %2")
                             .arg(QString::fromStdString(file)).arg(item->Name()));
            item = item->NextSiblingElement("monster");
        }

        file_index++;
    }

    std::chrono::high_resolution_clock::time_point start_time2 = std::chrono::high_resolution_clock::now();
    for(CATCHCHALLENGER_TYPE_MONSTER monsterId=1;monsterId<=CatchChallenger::CommonDatapack::commonDatapack.get_monstersMaxId();monsterId++)
    {
        if(!CatchChallenger::CommonDatapack::commonDatapack.has_monster(monsterId))
            continue;
        if(QtDatapackClientLoader::datapackLoader->monsterExtra.find(monsterId)==
                QtDatapackClientLoader::datapackLoader->monsterExtra.cend())
        {
            qDebug() << (QStringLiteral("Strange, have entry into monster list, but not into monster extra for id: %1").arg(monsterId));
            QtDatapackClientLoader::MonsterExtra monsterExtraEntry;
            monsterExtraEntry.name=tr("Unknown").toStdString();
            monsterExtraEntry.description=tr("Unknown").toStdString();
            QtDatapackClientLoader::datapackLoader->monsterExtra[monsterId]=monsterExtraEntry;
        }
    }
    std::chrono::high_resolution_clock::time_point end_time2 = std::chrono::high_resolution_clock::now();
    std::chrono::high_resolution_clock::duration time2 = end_time2 - start_time2;
    imagens+=time2/std::chrono::nanoseconds(1);
    std::chrono::high_resolution_clock::time_point end_time = std::chrono::high_resolution_clock::now();
    std::chrono::high_resolution_clock::duration time = end_time - start_time;

    qDebug() << QStringLiteral("%1 monster(s) extra loaded").arg(QtDatapackClientLoader::datapackLoader->monsterExtra.size()) << "into" << time/std::chrono::milliseconds(1)-imagens/1000000
             << "ms/" << imagens/1000000 << "ms";
}


void QtDatapackClientLoader::parseBuffExtra()
{
    QDir dir(QString::fromStdString(datapackPath)+DATAPACK_BASE_PATH_BUFF);
    QFileInfoList fileList=dir.entryInfoList(QDir::Files|QDir::NoDotAndDotDot);
    int file_index=0;
    while(file_index<fileList.size())
    {
        if(!fileList.at(file_index).isFile())
        {
            file_index++;
            continue;
        }
        const std::string &file=fileList.at(file_index).absoluteFilePath().toStdString();
        if(!stringEndsWith(file,".xml"))
        {
            file_index++;
            continue;
        }
        const std::string dotpng(".png");
        const std::string dotgif(".gif");
        tinyxml2::XMLDocument *domDocument;
        //open and quick check the file
        if(CatchChallenger::CommonDatapack::commonDatapack.has_xmlLoadedFile(file))
            domDocument=&CatchChallenger::CommonDatapack::commonDatapack.get_xmlLoadedFile_rw(file);
        else
        {
            domDocument=&CatchChallenger::CommonDatapack::commonDatapack.get_xmlLoadedFile_rw(file);
            const tinyxml2::XMLError loadOkay = domDocument->LoadFile(file.c_str());
            if(loadOkay!=0)
            {
                std::cerr << file << ", " << tinyxml2errordoc(domDocument) << std::endl;
                file_index++;
                continue;
            }
        }
        const tinyxml2::XMLElement *root = domDocument->RootElement();
        if(root==NULL || root->Name()==NULL || strcmp(root->Name(),"buffs")!=0)
        {
            qDebug() << (QStringLiteral("Unable to open the xml file: %1, \"buffs\" root balise not found for the xml file")
                         .arg(QString::fromStdString(file)));
            file_index++;
            continue;
        }

        #ifndef CATCHCHALLENGER_BOT
        const std::string &language=Language::language.getLanguage().toStdString();
        #else
        const std::string language("en");
        #endif
        //load the content
        bool ok;
        const tinyxml2::XMLElement *item = root->FirstChildElement("buff");
        while(item!=NULL)
        {
            if(item->Attribute("id")!=NULL)
            {
                const uint32_t tempid=stringtouint8(item->Attribute("id"),&ok);
                if(!ok || tempid>255)
                    qDebug() << (QStringLiteral("Unable to open the xml file: %1, id not a number: child->Name(): %2")
                                 .arg(QString::fromStdString(file)).arg(item->Name()));
                else
                {
                    const uint8_t &id=static_cast<uint8_t>(tempid);
                    if(!CatchChallenger::CommonDatapack::commonDatapack.has_monsterBuff(id))
                        qDebug() << (QStringLiteral("Unable to open the xml file: %1, id not into monster buff list into buff extra: child->Name(): %2")
                                     .arg(QString::fromStdString(file)).arg(item->Name()));
                    else
                    {
                        QtDatapackClientLoader::MonsterExtra::Buff monsterBuffExtraEntry;
                        #ifdef DEBUG_MESSAGE_MONSTER_LOAD
                        qDebug() << (QStringLiteral("monster extra loading: %1").arg(id));
                        #endif
                        bool found=false;
                        const tinyxml2::XMLElement *name = item->FirstChildElement("name");
                        if(!language.empty() && language!="en")
                            while(name!=NULL)
                            {
                                if(name->Attribute("lang")!=NULL && name->Attribute("lang")==language && name->GetText()!=NULL)
                                {
                                    monsterBuffExtraEntry.name=name->GetText();
                                    found=true;
                                    break;
                                }
                                name = name->NextSiblingElement("name");
                            }
                        if(!found)
                        {
                            name = item->FirstChildElement("name");
                            while(name!=NULL)
                            {
                                if(name->Attribute("lang")==NULL || strcmp(name->Attribute("lang"),"en")==0)
                                    if(name->GetText()!=NULL)
                                    {
                                        monsterBuffExtraEntry.name=name->GetText();
                                        break;
                                    }
                                name = name->NextSiblingElement("name");
                            }
                        }
                        found=false;
                        const tinyxml2::XMLElement *description = item->FirstChildElement("description");
                        if(!language.empty() && language!="en")
                            while(description!=NULL)
                            {
                                if(description->Attribute("lang") && description->Attribute("lang")==language && description->GetText()!=NULL)
                                {
                                    monsterBuffExtraEntry.description=description->GetText();
                                    found=true;
                                    break;
                                }
                                description = description->NextSiblingElement("description");
                            }
                        if(!found)
                        {
                            description = item->FirstChildElement("description");
                            while(description!=NULL)
                            {
                                if(description->Attribute("lang")==NULL || strcmp(description->Attribute("lang"),"en")==0)
                                    if(description->GetText()!=NULL)
                                    {
                                        monsterBuffExtraEntry.description=description->GetText();
                                        break;
                                    }
                                description = description->NextSiblingElement("description");
                            }
                        }
                        if(monsterBuffExtraEntry.name.empty())
                            monsterBuffExtraEntry.name=tr("Unknown").toStdString();
                        if(monsterBuffExtraEntry.description.empty())
                            monsterBuffExtraEntry.description=tr("Unknown").toStdString();
                        QtDatapackClientLoader::datapackLoader->monsterBuffsExtra[id]=monsterBuffExtraEntry;
                    }
                }
            }
            else
                qDebug() << (QStringLiteral("Unable to open the xml file: %1, have not the buff id: child->Name(): %2")
                             .arg(QString::fromStdString(file)).arg(item->Name()));
            item = item->NextSiblingElement("buff");
        }

        file_index++;
    }

    {
        CATCHCHALLENGER_TYPE_BUFF buffId=1;
        do
        {
            if(CatchChallenger::CommonDatapack::commonDatapack.has_monsterBuff(buffId))
            {
                if(QtDatapackClientLoader::datapackLoader->monsterBuffsExtra.find(buffId)==
                        QtDatapackClientLoader::datapackLoader->monsterBuffsExtra.cend())
                {
                    qDebug() << (QStringLiteral("Strange, have entry into monster list, but not into monster buffer extra for id: %1").arg(buffId));
                    QtDatapackClientLoader::MonsterExtra::Buff monsterBuffExtraEntry;
                    QtDatapackClientLoader::QtBuffExtra QtmonsterBuffExtraEntry;
                    monsterBuffExtraEntry.name=tr("Unknown").toStdString();
                    monsterBuffExtraEntry.description=tr("Unknown").toStdString();
                    QtmonsterBuffExtraEntry.icon=QPixmap(":/CC/images/interface/buff.png");
                    QtDatapackClientLoader::datapackLoader->monsterBuffsExtra[buffId]=monsterBuffExtraEntry;
                    QtDatapackClientLoader::datapackLoader->QtmonsterBuffsExtra[buffId]=QtmonsterBuffExtraEntry;
                }
            }
        } while(buffId++<255);
    }

    qDebug() << QStringLiteral("%1 buff(s) extra loaded").arg(QtDatapackClientLoader::datapackLoader->monsterBuffsExtra.size());
}

void QtDatapackClientLoader::parsePlantsExtra()
{
    const std::string &text_plant="plant";
    const std::string &text_dotpng=".png";
    const std::string &text_dotgif=".gif";
    const std::string &basePath=datapackPath+DATAPACK_BASE_PATH_PLANTS;
    {
        CATCHCHALLENGER_TYPE_PLANT plantId=1;
        do
        {
            if(CatchChallenger::CommonDatapack::commonDatapack.has_plant(plantId))
            {
                //todo load in parallel into QImage on only after pass to tileset into the main tile
                //try load the tileset
                QtDatapackClientLoader::QtPlantExtra plant;
                plant.tileset=Tiled::Tileset::create(QString::fromStdString(text_plant),16,32);
                const std::string &path=basePath+std::to_string(plantId)+text_dotpng;
                if(!plant.tileset->loadFromImage(QImage(QString::fromStdString(path)),QString::fromStdString(path)))
                {
                    const std::string &path2=basePath+std::to_string(plantId)+text_dotgif;
                    if(!plant.tileset->loadFromImage(QImage(QString::fromStdString(path2)),QString::fromStdString(path2)))
                        if(!plant.tileset->loadFromImage(QImage(QStringLiteral(":/CC/images/plant/unknow_plant.png")),QStringLiteral(":/CC/images/plant/unknow_plant.png")))
                            qDebug() << "Unable the load the default plant tileset";
                }
                QtDatapackClientLoader::datapackLoader->QtplantExtra[plantId]=plant;
                itemToPlants[CatchChallenger::CommonDatapack::commonDatapack.get_plant(plantId).itemUsed]=plantId;
            }
        } while(plantId++<255);
    }

    qDebug() << QStringLiteral("%1 plant(s) extra loaded").arg(QtDatapackClientLoader::datapackLoader->QtplantExtra.size());
}

const QtDatapackClientLoader::QtMonsterExtra &QtDatapackClientLoader::getMonsterExtra(const uint16_t &id)
{
    if(QtmonsterExtra.find(id)!=QtmonsterExtra.cend())
        return QtmonsterExtra.at(id);
    else
    {
        if(ImagemonsterExtra.find(id)!=ImagemonsterExtra.cend())
        {
            const ImageMonsterExtra &i=ImagemonsterExtra.at(id);
            QtMonsterExtra n;
            n.front=QPixmap::fromImage(i.front);
            n.back=QPixmap::fromImage(i.back);
            n.thumb=QPixmap::fromImage(i.thumb);
            QtmonsterExtra[id]=n;
            ImagemonsterExtra.erase(id);
            return QtmonsterExtra.at(id);
        }
    }
    //not loaded, force load as blocking call
    QtMonsterExtra n;

    const std::string basepath=QtDatapackClientLoader::datapackLoader->getDatapackPath()+"/monsters/";
    n.front=QPixmap(QString::fromStdString(basepath+std::to_string(id)+"/front.png"));
    if(n.front.isNull())
    {
        n.front=QPixmap(QString::fromStdString(basepath+std::to_string(id)+"/front.gif"));
        if(n.front.isNull())
            n.front=QPixmap(":/CC/images/monsters/default/front.png");
    }
    n.back=QPixmap(QString::fromStdString(basepath+std::to_string(id)+"/back.png"));
    if(n.back.isNull())
    {
        n.back=QPixmap(QString::fromStdString(basepath+std::to_string(id)+"/back.gif"));
        if(n.back.isNull())
            n.back=QPixmap(":/CC/images/monsters/default/back.png");
    }
    n.thumb=QPixmap(QString::fromStdString(basepath+std::to_string(id)+"/small.png"));
    if(n.thumb.isNull())
    {
        n.thumb=QPixmap(QString::fromStdString(basepath+std::to_string(id)+"/small.gif"));
        if(n.thumb.isNull())
            n.thumb=QPixmap(":/CC/images/monsters/default/small.png");
    }
    //n.thumb=n.thumb.scaled(64,64);

    QtmonsterExtra[id]=n;
    ImagemonsterExtra.erase(id);
    return QtmonsterExtra.at(id);
}

const QtDatapackClientLoader::QtItemExtra &QtDatapackClientLoader::getItemExtra(const uint16_t &id)
{
    if(QtitemsExtra.find(id)!=QtitemsExtra.cend())
        return QtitemsExtra.at(id);
    else
    {
        if(ImageitemsExtra.find(id)!=ImageitemsExtra.cend())
        {
            const ImageItemExtra &i=ImageitemsExtra.at(id);
            QtItemExtra n;
            n.image=QPixmap::fromImage(i.image);
            QtitemsExtra[id]=n;
            ImageitemsExtra.erase(id);
            return QtitemsExtra.at(id);
        }
    }
    //not loaded, force load as blocking call
    QtItemExtra n;

    const DatapackClientLoader::ItemExtra &extra=QtDatapackClientLoader::datapackLoader->itemsExtra.at(id);

    n.image=QPixmap(QString::fromStdString(extra.imagePath));
    QtitemsExtra[id]=n;
    ImageitemsExtra.erase(id);
    return QtitemsExtra.at(id);
}


const QtDatapackClientLoader::QtBuffExtra &QtDatapackClientLoader::getMonsterBuffExtra(const uint8_t &id)
{
    if(QtmonsterBuffsExtra.find(id)!=QtmonsterBuffsExtra.cend())
        return QtmonsterBuffsExtra.at(id);
    else
    {
        if(monsterBuffsExtra.find(id)!=monsterBuffsExtra.cend())
        {
            //const MonsterExtra::Buff &i=monsterBuffsExtra.at(id);
            QtBuffExtra n;
            n.icon=QPixmap(QString::fromStdString(getDatapackPath())+"/monsters/buff/"+QString::number(id)+".png");
            QtmonsterBuffsExtra[id]=n;
            return QtmonsterBuffsExtra.at(id);
        }
    }
    //not loaded, force load as blocking call
    QtBuffExtra n;

    n.icon=QPixmap(QString::fromStdString(getDatapackPath())+"/monsters/buff/"+QString::number(id)+".png");
    QtmonsterBuffsExtra[id]=n;
    return QtmonsterBuffsExtra.at(id);
}

const QtDatapackClientLoader::QtPlantExtra &QtDatapackClientLoader::getPlantExtra(const uint8_t &id)
{
    if(QtplantExtra.find(id)!=QtplantExtra.cend())
        return QtplantExtra.at(id);
    else
    {
    }
    //not loaded, force load as blocking call
    QtPlantExtra n;

    n.tileset=Tiled::Tileset::create(QString::number(id),16,32);
    n.tileset->loadFromImage(QImage(QStringLiteral(":/CC/images/plant/unknow_plant.png")),QStringLiteral(":/CC/images/plant/unknow_plant.png"));
    QtplantExtra[id]=n;
    return QtplantExtra.at(id);
}
