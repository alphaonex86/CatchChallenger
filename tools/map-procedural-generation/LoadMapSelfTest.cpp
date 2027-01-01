#include "LoadMapSelfTest.h"

#ifdef MAPGEN_SELFTEST

#include "LoadMapAll.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QLockFile>
#include <QPixmap>
#include <QThread>
#include <iostream>
#include <vector>

static bool expect(const bool condition,const char * const what)
{
    if(!condition)
        std::cerr << "[FAIL] selftest: " << what << std::endl;
    return condition;
}

//two maps of 8x8 side by side, a town in the left one
static void tinyWorld(SettingsAll::SettingsExtra &setting,uint8_t * const links,const bool linked)
{
    setting.mapWidth=8;
    setting.mapHeight=8;
    setting.mapXCount=2;
    setting.mapYCount=1;
    links[0]=linked?(uint8_t)LoadMapAll::Orientation_right:0;
    links[1]=linked?(uint8_t)LoadMapAll::Orientation_left:0;
    LoadMapAll::mapPathDirection=links;
    LoadMapAll::City city;
    city.x=0;
    city.y=0;
    LoadMapAll::cities.assign(1,city);
}

bool mapGeneratorSelfTest()
{
    const std::vector<LoadMapAll::City> savedCities=LoadMapAll::cities;
    uint8_t * const savedLinks=LoadMapAll::mapPathDirection;
    SettingsAll::SettingsExtra setting;
    uint8_t links[2];
    const std::vector<unsigned char> none(16*8,0);
    std::vector<unsigned char> reached;
    bool ok=true;

    tinyWorld(setting,links,true);
    ok&=expect(LoadMapAll::closedSideDistance(setting,7,4)==3,"a linked side does not count as closed");
    ok&=expect(LoadMapAll::closedSideDistance(setting,0,4)==0,"the left side of the first map is closed");
    ok&=expect(LoadMapAll::closedSideDistance(setting,15,4)==0,"the right side of the last map is closed");
    LoadMapAll::playerReachableCells(setting,none,none,none,reached);
    ok&=expect(reached.at(15+7*16)==1,"open ground is walked through a linked side");

    std::vector<unsigned char> wall(none);
    unsigned int y=0;
    while(y<8)
    {
        wall[10+y*16]=1;
        y++;
    }
    LoadMapAll::playerReachableCells(setting,none,wall,none,reached);
    ok&=expect(reached.at(9)==1 && reached.at(10)==0 && reached.at(11)==0,"a wall from side to side stops the player");
    LoadMapAll::playerReachableCells(setting,wall,none,none,reached);
    ok&=expect(reached.at(9)==1 && reached.at(10)==0,"water nobody opened is not swum");
    LoadMapAll::playerReachableCells(setting,wall,none,wall,reached);
    ok&=expect(reached.at(11)==1,"water opened on purpose is swum");

    tinyWorld(setting,links,false);
    LoadMapAll::playerReachableCells(setting,none,none,none,reached);
    ok&=expect(reached.at(7)==1 && reached.at(8)==0,"a side with no link is not crossed");

    ok&=expect(LoadMapAll::borderTileIndex(0)==-1,"no open neighbour, no cliff");
    unsigned int side=1;
    while(side<256)
    {
        ok&=expect(LoadMapAll::borderTileIndex(side)>=0,"any open neighbour gives a piece of cliff");
        side++;
    }

    //a rock of 3x3 stays, the finger of 1 cell on it and the ring of 2 cells go
    std::vector<unsigned char> rock(12*12,0);
    unsigned int cell=0;
    while(cell<9)
    {
        rock[3+cell%3+(3+cell/3)*12]=1;
        cell++;
    }
    rock[6+4*12]=1;
    rock[8+8*12]=1;
    rock[9+8*12]=1;
    LoadMapAll::keepThickBlocks(rock,12,12,3);
    ok&=expect(rock.at(3+3*12)==1 && rock.at(5+5*12)==1,"a thick rock stays");
    ok&=expect(rock.at(6+4*12)==0 && rock.at(8+8*12)==0,"a rock too thin to be a mountain goes");
    rock.assign(12*12,0);
    rock[0]=1;
    LoadMapAll::keepThickBlocks(rock,12,12,3);
    ok&=expect(rock.at(0)==1,"the rock goes on outside of the map");

    //five houses, three facades: a town shows the three before one comes back
    LoadMapAll::BuildingGroup houses;
    const char * const facades[5]={"a","a","a","b","c"};
    houses.variants.resize(5);
    unsigned int house=0;
    while(house<5)
    {
        houses.variants[house].facade=facades[house];
        house++;
    }
    std::map<std::string,unsigned int> facadeUse;
    house=0;
    while(house<6)
    {
        LoadMapAll::leastSeenHouse(houses,facadeUse,"selftest-house");
        house++;
        if(house==3)
            ok&=expect(facadeUse["a"]==1 && facadeUse["b"]==1 && facadeUse["c"]==1,"three houses, three facades");
    }
    ok&=expect(facadeUse["a"]==2 && facadeUse["b"]==2 && facadeUse["c"]==2,"the facades come back in turn");

    //a street of 2 cells on the rows 4 and 5, over the columns 4 to 11
    unsigned int streets[8*4]={0};
    unsigned int streetCell=2;
    while(streetCell<6)
    {
        streets[streetCell+2*8]=CITY_AVENUE_CODE;
        streetCell++;
    }
    ok&=expect(LoadMapAll::standsAboveStreet(streets,16,8,4,3,2),"a bench just above the street faces it");
    ok&=expect(!LoadMapAll::standsAboveStreet(streets,16,8,3,3,2),"a bench with one foot beside the street does not");
    ok&=expect(!LoadMapAll::standsAboveStreet(streets,16,8,4,2,2),"a bench away from the street does not");
    ok&=expect(!LoadMapAll::standsAboveStreet(streets,16,8,4,4,2),"a bench is never on the street");
    ok&=expect(!LoadMapAll::standsAboveStreet(streets,16,8,4,7,2),"nothing below the map");

    Tiled::SharedTileset facade=Tiled::Tileset::create("facade",16,16);
    QPixmap sheet(48,16);
    sheet.fill(Qt::blue);
    ok&=expect(facade->loadFromImage(sheet.toImage(),"facade.png") && facade->tileCount()==3,"a sheet of 3 tiles");
    ok&=expect(LoadMapAll::litTile(facade->tileAt(0))==NULL,"a wall is no window");
    facade->tileAt(0)->setProperty("lighton","2");
    ok&=expect(LoadMapAll::litTile(facade->tileAt(0))==facade->tileAt(2),"a window gives its lit tile");
    facade->tileAt(1)->setProperty("lighton","3");
    ok&=expect(LoadMapAll::litTile(facade->tileAt(1))==NULL,"a lit tile out of the sheet is refused");

    LoadMapAll::cities=savedCities;
    LoadMapAll::mapPathDirection=savedLinks;
    if(ok)
        std::cout << "[PASS] selftest" << std::endl;
    return ok;
}

static bool prepareFuzzSlot(const QString &slotPath)
{
    static const char * const sharedFolders[]={"template","skin","tileset","settings","text","minimap"};
    const QString source=QCoreApplication::applicationDirPath();
    if(!QDir().mkpath(slotPath))
        return false;
    const QString binary=slotPath+"/generator";
    if(QFile::exists(binary) && !QFile::remove(binary))
        return false;
    if(!QFile::copy(QCoreApplication::applicationFilePath(),binary))
        return false;
    if(!QFile::exists(slotPath+"/miniMapColor.png")
            && !QFile::copy(source+"/miniMapColor.png",slotPath+"/miniMapColor.png"))
        return false;
    unsigned int folderIndex=0;
    while(folderIndex<sizeof(sharedFolders)/sizeof(sharedFolders[0]))
    {
        const QString link=slotPath+"/"+sharedFolders[folderIndex];
        if(!QFileInfo::exists(link)
                && !QFile::link(QFileInfo(source+"/"+sharedFolders[folderIndex]).canonicalFilePath(),link))
            return false;
        folderIndex++;
    }
    return true;
}

//the settings come from the seed alone, so a failed one is replayed by its number
static QByteArray fuzzSettings(const unsigned int seed)
{
    static const unsigned int sizes[]={16,24,32,48};
    static const unsigned int sizeCount=sizeof(sizes)/sizeof(sizes[0]);
    const unsigned int mixed=seed*2654435761u;
    QByteArray text("[General]\nseed=");
    text+=QByteArray::number(seed);
    text+="\nmapXCount="+QByteArray::number(sizes[(mixed>>8)%sizeCount]);
    text+="\nmapYCount="+QByteArray::number(sizes[(mixed>>12)%sizeCount]);
    text+="\n[water]\nboatPercent="+QByteArray::number((mixed>>16)%101);
    text+="\n[road]\ngrassCrossingPercent="+QByteArray::number((mixed>>20)%101);
    text+="\ncave\\percent="+QByteArray::number((mixed>>24)%60);
    text+="\n";
    return text;
}

bool mapGeneratorFuzz(const unsigned int count,const unsigned int firstSeed)
{
    //one generation is one core and up to 1 GB
    unsigned int slotCount=(unsigned int)QThread::idealThreadCount()/2;
    if(slotCount>8)
        slotCount=8;
    if(slotCount>count)
        slotCount=count;
    if(slotCount==0)
        slotCount=1;
    const QString fuzzPath=QCoreApplication::applicationDirPath()+"/fuzz";
    QLockFile lock(fuzzPath+"/lock");
    if(!QDir().mkpath(fuzzPath) || !lock.tryLock())
    {
        std::cerr << "fuzz: another run is using " << fuzzPath.toStdString() << std::endl;
        return false;
    }
    unsigned int failed=0;
    unsigned int started=0;
    while(started<count)
    {
        std::vector<QProcess *> running;
        std::vector<unsigned int> seeds;
        while(running.size()<slotCount && started<count)
        {
            const unsigned int seed=firstSeed+started;
            const QString slotPath=QCoreApplication::applicationDirPath()+"/fuzz/"+QString::number(running.size());
            if(!prepareFuzzSlot(slotPath))
            {
                std::cerr << "[FAIL] fuzz: unable to prepare " << slotPath.toStdString() << std::endl;
                failed++;
            }
            else
            {
                QFile override(slotPath+"/fuzz.ini");
                const QByteArray text=fuzzSettings(seed);
                if(!override.open(QFile::WriteOnly) || override.write(text)!=text.size())
                {
                    std::cerr << "[FAIL] fuzz: unable to write " << override.fileName().toStdString() << std::endl;
                    failed++;
                }
                else
                {
                    override.close();
                    QProcess * const process=new QProcess();
                    process->setProcessChannelMode(QProcess::MergedChannels);
                    process->setStandardOutputFile(slotPath+"/fuzz.log");
                    process->start(slotPath+"/generator",QStringList() << "--override" << override.fileName());
                    running.push_back(process);
                    seeds.push_back(seed);
                }
            }
            started++;
        }
        unsigned int index=0;
        while(index<running.size())
        {
            QProcess * const process=running.at(index);
            const bool ended=process->waitForFinished(600*1000);
            if(!ended)
            {
                process->kill();
                process->waitForFinished();
            }
            if(!ended || process->exitStatus()!=QProcess::NormalExit || process->exitCode()!=0)
            {
                failed++;
                const QString slotPath=QCoreApplication::applicationDirPath()+"/fuzz/"+QString::number(index);
                const QString kept=QCoreApplication::applicationDirPath()+"/fuzz/failed-"+QString::number(seeds.at(index));
                if(QFile::exists(kept+".log"))
                    QFile::remove(kept+".log");
                if(QFile::exists(kept+".ini"))
                    QFile::remove(kept+".ini");
                if(!QFile::copy(slotPath+"/fuzz.log",kept+".log") || !QFile::copy(slotPath+"/fuzz.ini",kept+".ini"))
                    std::cerr << "unable to keep " << kept.toStdString() << std::endl;
                std::cerr << "[FAIL] fuzz seed " << seeds.at(index) << ", replay: --override "
                          << kept.toStdString() << ".ini" << std::endl;
            }
            delete process;
            index++;
        }
        std::cout << "fuzz: " << started << "/" << count << ", " << failed << " failed" << std::endl;
    }
    return failed==0;
}

#endif
