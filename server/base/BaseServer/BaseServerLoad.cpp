#include "BaseServer.hpp"
#include <algorithm>
#include <iostream>
#include "../Client.hpp"
#include "../GlobalServerData.hpp"
#ifndef CATCHCHALLENGER_NOXML
#include "../../general/tinyXML2/tinyxml2.hpp"
#include "../../general/base/customtinyxml2.hpp"
#endif
#include "../../general/base/CommonDatapack.hpp"
#include "../../general/base/CommonDatapackServerSpec.hpp"

using namespace CatchChallenger;

void BaseServer::preload_4_sync_randomBlock()
{
    //don't use BaseServerLogin::fpRandomFile to prevent lost entropy
    //a fresh vector: exact capacity, also when it replaces a bigger one from the cache
    std::vector<char> randomData(CATCHCHALLENGER_SERVER_RANDOM_INTERNAL_SIZE);
    int index=0;
    while(index<CATCHCHALLENGER_SERVER_RANDOM_INTERNAL_SIZE)
    {
        randomData[index]=uint8_t(rand()%256);
        index++;
    }
    GlobalServerData::serverPrivateVariables.randomData.swap(randomData);
}

void BaseServer::preload_5_sync_the_events()
{
    GlobalServerData::serverPrivateVariables.events.clear();
    unsigned int index=0;
    while(index<CommonDatapack::commonDatapack.get_events().size())
    {
        GlobalServerData::serverPrivateVariables.events.push_back(0);
        index++;
    }
    const uint64_t &now=sFrom1970();
    std::unordered_map<std::string,std::unordered_map<std::string,GameServerSettings::ProgrammedEvent> >::const_iterator i=
            GlobalServerData::serverSettings.programmedEventList.cbegin();
    while(i!=GlobalServerData::serverSettings.programmedEventList.cend())
    {
        index=0;
        while(index<CommonDatapack::commonDatapack.get_events().size() && CommonDatapack::commonDatapack.get_events().at(index).name!=i->first)
            index++;
        if(index<CommonDatapack::commonDatapack.get_events().size())
            programEvent(static_cast<uint8_t>(index),i->second,now);
        else
            std::cerr << "programmed event not found into the datapack: " << i->first << std::endl;
        ++i;
    }
}

//each value start at offset, then at each cycle; the value started last is the current one
void BaseServer::programEvent(const uint8_t &eventIndex,const std::unordered_map<std::string,GameServerSettings::ProgrammedEvent> &groups,const uint64_t &now)
{
    const std::vector<std::string> &values=CommonDatapack::commonDatapack.get_events().at(eventIndex).values;
    uint32_t lastStart=0xFFFFFFFF;//in second ago
    std::unordered_map<std::string,GameServerSettings::ProgrammedEvent>::const_iterator i=groups.cbegin();
    while(i!=groups.cend())
    {
        const GameServerSettings::ProgrammedEvent &programmedEvent=i->second;
        const size_t value=std::distance(values.cbegin(),std::find(values.cbegin(),values.cend(),programmedEvent.value));
        if(value>=values.size() || programmedEvent.cycle==0)
            std::cerr << "programmed event ignored, wrong value or cycle: " << i->first << std::endl;
        else
        {
            const uint32_t cycle=programmedEvent.cycle*60;
            const uint32_t startedSince=static_cast<uint32_t>((now+cycle-(programmedEvent.offset*60)%cycle)%cycle);
            setEventTimer(eventIndex,static_cast<uint8_t>(value),cycle*1000,(cycle-startedSince)*1000);
            if(startedSince<lastStart)
            {
                lastStart=startedSince;
                GlobalServerData::serverPrivateVariables.events[eventIndex]=static_cast<uint8_t>(value);
            }
        }
        ++i;
    }
}

void BaseServer::preload_3_sync_the_ddos()
{
    unload_the_ddos();
    Client::generalChatDrop.reset();
    Client::clanChatDrop.reset();
    Client::privateChatDrop.reset();
}

bool BaseServer::preload_zone_init()
{
    #ifndef CATCHCHALLENGER_NOXML
    uint16_t indexZone=0;
    unsigned int index=0;
    while(index<entryListZone.size())
    {
        if(!stringEndsWith(entryListZone.at(index).name,".xml"))
        {
            std::cerr << entryListZone.at(index).name << " the zone file name not match" << std::endl;
            index++;
            continue;
        }
        std::string zoneCodeName=entryListZone.at(index).name;
        stringreplaceOne(zoneCodeName,".xml","");

        //populate zoneToId/idToZone
        if(!CommonDatapackServerSpec::commonDatapackServerSpec.has_zoneToId(zoneCodeName))
        {
            CommonDatapackServerSpec::commonDatapackServerSpec.set_zoneToId(zoneCodeName, indexZone);
            std::vector<std::string> &idToZone=CommonDatapackServerSpec::commonDatapackServerSpec.get_idToZone_rw();
            while(idToZone.size()<=indexZone)
                idToZone.push_back(std::string());
            idToZone[indexZone]=zoneCodeName;
            if(indexZone>60000)
            {
                std::cerr << "Error, zone count can't be > 60000" << std::endl;
                abort();
            }
            indexZone++;
        }

        const std::string &file=entryListZone.at(index).absoluteFilePath;
        tinyxml2::XMLDocument *domDocument;
        domDocument=new tinyxml2::XMLDocument();
        const tinyxml2::XMLError loadOkay = domDocument->LoadFile(file.c_str());
        if(loadOkay!=0)
        {
            std::cerr << file+", "+tinyxml2errordoc(domDocument) << std::endl;
            return false;
        }
        const tinyxml2::XMLElement *root = domDocument->RootElement();
        if(root==NULL)
        {
            index++;
            continue;
        }
        if(strcmp(root->Name(),"zone")!=0)
        {
            std::cerr << "Unable to open the file: " << file.c_str() << ", \"zone\" root balise not found for the xml file" << std::endl;
            index++;
            continue;
        }

        //load capture
        std::vector<uint16_t> fightIdList;
        const tinyxml2::XMLElement * capture=root->FirstChildElement("capture");
        if(capture!=NULL)
        {
            if(capture->Attribute("fightId")!=NULL)
            {
                /// TODO remake this part
                /*bool ok;
                const std::vector<std::string> &fightIdStringList=stringsplit(capture->Attribute("fightId"),';');
                unsigned int sub_index=0;
                while(sub_index<fightIdStringList.size())
                {
                    const uint16_t &fightId=stringtouint16(fightIdStringList.at(sub_index),&ok);
                    if(ok)
                    {
                        if(CommonDatapackServerSpec::commonDatapackServerSpec.get_botFights().find(fightId)==
                                CommonDatapackServerSpec::commonDatapackServerSpec.get_botFights().end())
                            std::cerr << "bot fightId " << fightId << " not found for capture zone " << zoneCodeName << std::endl;
                        else
                            fightIdList.push_back(fightId);
                    }
                    sub_index++;
                }
                if(sub_index==fightIdStringList.size() && !fightIdList.empty())
                {
                    const ZONE_TYPE &zoneId=CommonDatapackServerSpec::commonDatapackServerSpec.get_zoneToId(zoneCodeName);
                    while(GlobalServerData::serverPrivateVariables.captureFightIdListByZoneToCaptureCity.size()<zoneId)
                    {
                        std::vector<uint16_t> t;
                        GlobalServerData::serverPrivateVariables.captureFightIdListByZoneToCaptureCity.push_back(t);
                    }
                    GlobalServerData::serverPrivateVariables.captureFightIdListByZoneToCaptureCity[zoneId]=fightIdList;
                }*/
                break;
            }
            else
                std::cerr << "Unable to open the file: " << file << ", is not found" << std::endl;
        }
        #ifdef CATCHCHALLENGER_SERVER
        delete domDocument;
        #endif
        index++;
    }

    std::cout << GlobalServerData::serverPrivateVariables.zoneIdToMapList.size() << " zone(s) loaded" << std::endl;
    #else
    (void)entryListZone;
    #endif
    return true;
}

bool BaseServer::preload_the_city_capture()
{
    return load_next_city_capture();
}

#ifndef CATCHCHALLENGER_NOXML
void BaseServer::preload_7_sync_the_skin()
{
    std::vector<std::string> skinFolderList=FacilityLibGeneral::skinIdList(GlobalServerData::serverSettings.datapack_basePath+DATAPACK_BASE_PATH_SKIN);
    unsigned int index=0;
    while(index<skinFolderList.size() && index<255)
    {
        GlobalServerData::serverPrivateVariables.skinList[skinFolderList.at(index)]=static_cast<uint8_t>(index);
        index++;
    }

    std::cout << skinFolderList.size() << " skin(s) loaded" << std::endl;
}
#endif

void BaseServer::preload_11_sync_the_players()
{
}

void BaseServer::preload_the_visibility_algorithm()
{
    std::cout << "Visibility: MapVisibilityAlgorithmSelection_Simple: " << std::to_string(GlobalServerData::serverSettings.mapVisibility.enable) << " " << std::to_string(GlobalServerData::serverSettings.mapVisibility.simple.reshow) << "/" << std::to_string(GlobalServerData::serverSettings.mapVisibility.simple.max) << std::endl;
}
