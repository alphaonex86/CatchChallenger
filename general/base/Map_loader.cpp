#include "Map_loader.hpp"
#include "../base/customtinyxml2.hpp"
#include "CommonDatapack.hpp"
#include "GeneralVariable.hpp"
#include "CommonDatapackServerSpec.hpp"
#include "cpp11addition.hpp"
#include "MoveOnTheMap.hpp"
#include "FacilityLibGeneral.hpp"
#include <algorithm>
#include <chrono>
#include <sys/stat.h>

    #ifndef __EMSCRIPTEN__
        #include <zlib.h>
    #else
        #include <QtZlib/zlib.h>
    #endif
#include <iostream>

using namespace CatchChallenger;

std::unordered_map<std::string/*file*/, std::unordered_map<uint16_t/*id*/,tinyxml2::XMLElement *> > Map_loader::teleportConditionsUnparsed;
//std::regex e("[^A-Za-z0-9+/=]+",std::regex::ECMAScript|std::regex::optimize);->very slow, 1000x more slow than dropPrefixAndSuffixLowerThen33(

/// \todo put at walkable the tp on push

#ifndef CATCHCHALLENGER_BOT_TESTCONNECT
#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
extern "C" {
const char* __asan_default_options() { return "alloc_dealloc_mismatch=0:detect_container_overflow=0"; }
}  // extern "C"
#  endif
#endif
#endif

Map_loader::Map_loader()
{
    /// \warning more init at try Load
    map_to_send.border.bottom.x_offset=0;
    map_to_send.border.top.x_offset=0;
    map_to_send.border.left.y_offset=0;
    map_to_send.border.right.y_offset=0;
    map_to_send.xmlRoot=NULL;
    map_to_send.width=0;
    map_to_send.height=0;
}

Map_loader::~Map_loader()
{
    #ifdef CATCHCHALLENGER_SERVER
    for(tinyxml2::XMLDocument  const*doc : xmlDocsToKeepInternal)
        delete doc;
    xmlDocsToKeepInternal.clear();
    #endif
}

static void logZlibError(int error)
{
    switch (error)
    {
    case Z_MEM_ERROR:
        std::cerr << "Out of memory while (de)compressing data!" << std::endl;
        break;
    case Z_VERSION_ERROR:
        std::cerr << "Incompatible zlib version!" << std::endl;
        break;
    case Z_NEED_DICT:
    case Z_DATA_ERROR:
        std::cerr << "Incorrect zlib compressed data!" << std::endl;
        break;
    default:
    {
        std::cerr << "Unknown error while (de)compressing data!" << std::endl;
        #ifdef CATCHCHALLENGER_HARDENED
        abort();
        #endif
    }
    }
}

int32_t Map_loader::decompressZlib(const char * const input, const uint32_t &intputSize, char * const output, const uint32_t &maxOutputSize)
{
    z_stream strm;

    strm.zalloc = Z_NULL;
    strm.zfree = Z_NULL;
    strm.opaque = Z_NULL;
    strm.next_in = (Bytef *) input;
    strm.avail_in = intputSize;
    strm.next_out = (Bytef *) output;
    strm.avail_out = maxOutputSize;

    int ret = inflateInit2(&strm, 15 + 32);

    if (ret != Z_OK) {
    logZlibError(ret);
    return -1;
    }

    do {
        ret=inflate(&strm, Z_SYNC_FLUSH);

        switch(ret)
        {
            case Z_NEED_DICT:
            case Z_STREAM_ERROR:
            ret = Z_DATA_ERROR;
            inflateEnd(&strm);
            logZlibError(ret);
            return -1;
            case Z_DATA_ERROR:
            case Z_MEM_ERROR:
            inflateEnd(&strm);
            logZlibError(ret);
            return -1;
            default:
            break;
        }

        if (ret != Z_OK && ret != Z_STREAM_END)
        {
            const unsigned char * const val=reinterpret_cast<unsigned char *>(output);
            if(val>strm.next_out)
            {
                logZlibError(Z_STREAM_ERROR);
                return -1;
            }
            if(static_cast<uint32_t>(strm.next_out-val)>static_cast<uint32_t>(maxOutputSize))
            {
                logZlibError(Z_STREAM_ERROR);
                return -1;
            }
            logZlibError(ret);
            return -1;
        }
    }
    while(ret!=Z_STREAM_END);

    if(strm.avail_in!=0)
    {
        logZlibError(Z_DATA_ERROR);
        return -1;
    }
    inflateEnd(&strm);

    return maxOutputSize-strm.avail_out;
}

//botsFightTrigger holds ONE fight per cell, so when two trainers cross their line of
//sight only the first one triggers on the shared cell. Name both bots and the cell:
//the datapack is what has to be fixed, and "for bot id N" alone said nothing about it.
static void claimBotFightTrigger(catchchallenger_datapack_map<std::pair<uint8_t,uint8_t>,uint8_t> &botsFightTrigger,
                                 const std::string &file,const uint8_t &x,const uint8_t &y,const uint8_t &searchID)
{
    const std::pair<uint8_t,uint8_t> point(x,y);
    if(botsFightTrigger.find(point)!=botsFightTrigger.cend())
        std::cerr << file << " bot id " << std::to_string(searchID)
                  << " crosses the line of sight of bot id " << std::to_string(botsFightTrigger.at(point))
                  << " at " << std::to_string(x) << "," << std::to_string(y)
                  << ": only the first one triggers there" << std::endl;
    else
        botsFightTrigger[point]=searchID;
}

//The whole <step type="..."> vocabulary. loadExtraXml() itself only consumes the two
//types that need map-side data (shop, fight); every other one is consumed later, either
//by the server (MapServer::parseUnknownBotStep) or only by the client UI (BaseWindowBot /
//OverMapLogicBot). So an unconsumed step here is NOT a broken datapack as long as the
//type is part of that vocabulary -- only a type nobody knows deserves a warning.
static bool isKnownBotStepType(const char * const type)
{
    return strcmp(type,"shop")==0 ||
           strcmp(type,"fight")==0 ||
           strcmp(type,"text")==0 ||
           strcmp(type,"sell")==0 ||
           strcmp(type,"heal")==0 ||
           strcmp(type,"quests")==0 ||
           strcmp(type,"clan")==0 ||
           strcmp(type,"warehouse")==0 ||
           strcmp(type,"industry")==0 ||
           strcmp(type,"zonecapture")==0 ||
           //emitted on purpose by the ROM converter (tools/gba2catchchallenger,
           //CCWriter.cpp): a static one-off wild monster, distinct from a trainer
           //"fight". Nothing implements it yet -- the server says so once per map --
           //but it is a known name, not a typo, so it does not belong here.
           strcmp(type,"wild")==0;
}

bool Map_loader::loadExtraXml(CommonMap &mapFinal,const std::string &file, std::vector<Map_to_send::Bot_Semi> &botslist,std::vector<std::string> detectedMonsterCollisionMonsterType, const std::vector<std::string>& detectedMonsterCollisionLayer,std::string &zoneName, MapLoadBuffers *buffers)
{
    /* in same map when:
     * x,y validated if around have at least 1 walkable tile and have not same type at tile
     * x,y+1 validated if is colision and +2 (same direction) is walkable tile and have not same type at tile
    std::unordered_map<std::pair<uint8_t,uint8_t>,uint8_t npc id,pairhash> shops;
    std::unordered_map<std::pair<uint8_t,uint8_t>,uint8_t npc id,pairhash> botsFight;//force 1 fight by x,y
    std::unordered_set<std::pair<uint8_t,uint8_t>,pairhash> heal;
    std::unordered_map<std::pair<uint8_t,uint8_t>,ZONE_TYPE,pairhash> zoneCapture;//x,y bot to Map_loader::zoneNumber */

    tinyxml2::XMLDocument *domDocument=NULL;

    //open and quick check the file
    #ifndef CATCHCHALLENGER_SERVER
    if(CommonDatapack::commonDatapack.has_xmlLoadedFile(file))
        domDocument=&CommonDatapack::commonDatapack.get_xmlLoadedFile_rw(file);
    else
    {
        domDocument=&CommonDatapack::commonDatapack.get_xmlLoadedFile_rw(file);
        #else
        domDocument=new tinyxml2::XMLDocument();
        #endif
        const tinyxml2::XMLError loadOkay = domDocument->LoadFile(file.c_str());
        if(loadOkay!=0)
        {
            std::cerr << file << ", " << tinyxml2errordoc(domDocument) << std::endl;
            return false;
        }
        #ifndef CATCHCHALLENGER_SERVER
    }
    #endif
    this->map_to_send.xmlRoot = domDocument->RootElement();
    if(map_to_send.xmlRoot==NULL)
    {
        std::cerr << file+", loadMonsterMap(): no root balise found for the xml file" << std::endl;
        return false;
    }
    if(this->map_to_send.xmlRoot->Name()==NULL)
    {
        std::cerr << file+", loadMonsterMap(): \"map\" root balise not found 2 for the xml file" << std::endl;
        return false;
    }
    if(strcmp(this->map_to_send.xmlRoot->Name(),"map")!=0)
    {
        std::cerr << file+", loadMonsterMap(): \"map\" root balise not found for the xml file" << std::endl;
        return false;
    }
    if(this->map_to_send.xmlRoot->Attribute("zone")!=NULL)
        zoneName=this->map_to_send.xmlRoot->Attribute("zone");
    //std::cerr << file+", loadMonsterMap(): this->map_to_send.xmlRoot->Name()" << this->map_to_send.xmlRoot->Name() << std::endl;

    //found the cave name
    std::vector<std::string> caveName;
    {
        unsigned int index=0;
        while(index<CommonDatapack::commonDatapack.get_monstersCollision().size())
        {
            if(CommonDatapack::commonDatapack.get_monstersCollisionTemp().at(index).layer.empty())
            {
                caveName=CommonDatapack::commonDatapack.get_monstersCollisionTemp().at(index).monsterTypeList;
                break;
            }
            index++;
        }
        if(caveName.empty())
            caveName.push_back("cave");
    }
    {
        unsigned int index=0;
        while(index<caveName.size())
        {
            const std::string &entryName=caveName.at(index);
            if(!vectorcontainsAtLeastOne(detectedMonsterCollisionMonsterType,entryName))
                detectedMonsterCollisionMonsterType.push_back(entryName);
            index++;
        }
    }

    //load the found monster type
    std::unordered_map<std::string/*monsterType*/,std::vector<MapMonster> > monsterTypeList;
    {
        if(detectedMonsterCollisionMonsterType.empty())
        {
            std::cerr << "detectedMonsterCollisionMonsterType.empty() at " << __FILE__ << ":" << __LINE__ << ", internal error, abort()" << std::endl;
            abort();
        }
        unsigned int index=0;
        while(index<detectedMonsterCollisionMonsterType.size())
        {
            if(!detectedMonsterCollisionMonsterType.at(index).empty())
                if(monsterTypeList.find(detectedMonsterCollisionMonsterType.at(index))==monsterTypeList.cend())
                    monsterTypeList[detectedMonsterCollisionMonsterType.at(index)]=loadSpecificMonster(file,detectedMonsterCollisionMonsterType.at(index));
            index++;
        }
    }

    this->map_to_send.zones.clear();
    this->map_to_send.zones.push_back(MonstersCollisionValue());//cave
    //found the zone number
    zoneNumber.clear();
    uint8_t zoneNumberIndex=1;
    {
        unsigned int index=0;
        while(index<CommonDatapack::commonDatapack.get_monstersCollision().size())
        {
            //const MonstersCollision &monstersCollision=CommonDatapack::commonDatapack.monstersCollision.at(index);
            const MonstersCollisionTemp &monstersCollisionTemp=CommonDatapack::commonDatapack.get_monstersCollisionTemp().at(index);
            const std::vector<std::string> &searchList=monstersCollisionTemp.defautMonsterTypeList;
            const unsigned int index_search=indexOfMonsterType(monsterTypeList,searchList);
            if(index_search<searchList.size())
            {
                uint8_t tempZoneNumberIndex=0;
                //cave
                if(monstersCollisionTemp.layer.empty())
                {}
                //not cave
                else if(vectorcontainsAtLeastOne(detectedMonsterCollisionLayer,monstersCollisionTemp.layer))
                {
                    if(zoneNumber.find(monstersCollisionTemp.layer)==zoneNumber.cend())
                    {
                        zoneNumber[monstersCollisionTemp.layer]=zoneNumberIndex;
                        this->map_to_send.zones.push_back(MonstersCollisionValue());//create
                        tempZoneNumberIndex=zoneNumberIndex;
                        zoneNumberIndex++;
                    }
                    else
                        tempZoneNumberIndex=zoneNumber.at(monstersCollisionTemp.layer);
                }
                {
                    MonstersCollisionValue *monstersCollisionValue=&this->map_to_send.zones[tempZoneNumberIndex];
                    if(CommonDatapack::commonDatapack.get_monstersCollision().at(index).type==MonstersCollisionType_ActionOn)
                    {
                        monstersCollisionValue->actionOn.push_back(index);
                        monstersCollisionValue->actionOnMonsters.push_back(monsterTypeList.at(searchList.at(index_search)));
                    }
                    else
                    {
                        monstersCollisionValue->walkOn.push_back(index);
                        MonstersCollisionValue::MonstersCollisionContent monstersCollisionContent;
                        monstersCollisionContent.defaultMonsters=monsterTypeList.at(searchList.at(index_search));
                        unsigned int event_index=0;
                        while(event_index<monstersCollisionTemp.events.size())
                        {
                            const MonstersCollisionTemp::MonstersCollisionEvent &monstersCollisionEvent=monstersCollisionTemp.events.at(event_index);
                            const std::vector<std::string> &searchList=monstersCollisionEvent.monsterTypeList;
                            const unsigned int index_search=indexOfMonsterType(monsterTypeList,searchList);
                            if(index_search<searchList.size())
                            {
                                MonstersCollisionValue::MonstersCollisionValueOnCondition monstersCollisionValueOnCondition;
                                monstersCollisionValueOnCondition.event=monstersCollisionEvent.event;
                                monstersCollisionValueOnCondition.event_value=monstersCollisionEvent.event_value;
                                monstersCollisionValueOnCondition.monsters=monsterTypeList.at(searchList.at(index_search));
                                monstersCollisionContent.conditions.push_back(monstersCollisionValueOnCondition);
                            }
                            event_index++;
                        }
                        monstersCollisionValue->walkOnMonsters.push_back(monstersCollisionContent);
                    }
                }
            }
            index++;
        }
    }

    const tinyxml2::XMLElement *bot = map_to_send.xmlRoot->FirstChildElement("bot");
    while(bot!=NULL)
    {
        if(bot->Attribute("id")==NULL)
            std::cerr << file << " bot id attribute is not found" << std::endl;
        else
        {
            const uint8_t searchID=stringtouint8(bot->Attribute("id"));
            //then locate the bot into botslist
            uint8_t indexBot=0;
            while(indexBot<botslist.size())
            {
               const Map_to_send::Bot_Semi &botOnMap=botslist.at(indexBot);
               if(botOnMap.id==searchID)
                   break;
               indexBot++;
            }
            if(indexBot<botslist.size())
            {
               //found then process, now have x,y
               const Map_to_send::Bot_Semi &botOnMap=botslist.at(indexBot);
               const tinyxml2::XMLElement *step = bot->FirstChildElement("step");
               while(step!=NULL)
               {
                   if(step->Attribute("type")==NULL)
                       std::cerr << file << " bot step type attribute is not found" << std::endl;
                   else
                   {
                       uint8_t stepId=1;
                       if(step->Attribute("id")==NULL)
                       {}//std::cerr << file << " bot step id attribute is not found" << std::endl;
                       else
                            stepId=stringtouint8(step->Attribute("id"));
                       botslist[indexBot].steps[stepId]=step;
                       if(strcmp(step->Attribute("type"),"shop")==0)
                       {
                           Shop s;
                           const tinyxml2::XMLElement *product = step->FirstChildElement("product");
                           while(product!=NULL)
                           {
                               if(product->Attribute("item")==NULL)
                                   std::cerr << file << " item attribute not found for shop product" << std::endl;
                               else
                               {
                                   bool found=false;
                                   CATCHCHALLENGER_TYPE_ITEM itemId=0;
                                   std::string item(product->Attribute("item"));
                                   item=str_tolower(item);
                                   if(CommonDatapack::commonDatapack.has_tempNameToItemId(item))
                                   {
                                       itemId=CommonDatapack::commonDatapack.get_tempNameToItemId(item);
                                       found=true;
                                   }
                                   else
                                   {
                                       bool ok=false;
                                       const uint16_t temp=stringtouint16(product->Attribute("item"),&ok);
                                       if(ok && CommonDatapack::commonDatapack.has_item(temp))
                                       {
                                           itemId=temp;
                                           found=true;
                                       }
                                   }
                                   if(found)
                                   {
                                       const Item &i=CommonDatapack::commonDatapack.get_item(itemId);
                                       uint32_t price=i.price;
                                       if(product->Attribute("overridePrice")!=NULL)
                                       {
                                           bool ok=false;
                                           const uint32_t tprice=stringtouint32(product->Attribute("overridePrice"),&ok);
                                           price=tprice;
                                       }
                                       s.items[itemId]=price;
                                   }
                               }
                               product = product->NextSiblingElement("product");
                           }
                           if(!s.items.empty() && map_to_send.shops.find(botOnMap.point)==map_to_send.shops.cend())
                                map_to_send.shops[botOnMap.point]=s;
                        }
                        else if(strcmp(step->Attribute("type"),"fight")==0)
                        {
                           BotFight t;
                           t.cash=0;

                           const tinyxml2::XMLElement *gain = step->FirstChildElement("gain");
                           while(gain!=NULL)
                           {
                               if(gain->Attribute("cash")!=NULL)
                               {
                                   bool ok=false;
                                   const uint32_t cash=stringtouint32(gain->Attribute("cash"),&ok);
                                   t.cash=cash;
                               }
                               if(gain->Attribute("item")!=NULL)
                               {
                                   BotFight::Item i;
                                   i.id=0;
                                   i.quantity=1;
                                   bool ok=false;
                                   const std::string itemIdStr=str_tolower(gain->Attribute("item"));
                                   if(CommonDatapack::commonDatapack.has_tempNameToItemId(itemIdStr))
                                   {
                                       i.id=CommonDatapack::commonDatapack.get_tempNameToItemId(itemIdStr);
                                       i.quantity=1;
                                       t.items.push_back(i);
                                   }
                                   else
                                   {
                                       const CATCHCHALLENGER_TYPE_ITEM itemId=stringtouint16(gain->Attribute("item"),&ok);
                                       if(ok && CommonDatapack::commonDatapack.has_item(itemId))
                                       {
                                           i.id=itemId;
                                           i.quantity=1;
                                           t.items.push_back(i);
                                       }
                                       else
                                       {
                                           std::cerr << "item not found: " << gain->Attribute("item") << " at " << __FILE__ << ":" << __LINE__ << std::endl;
                                           ok=false;
                                           i.id=0;
                                       }
                                   }
                               }
                               gain = gain->NextSiblingElement("gain");
                           }

                           const tinyxml2::XMLElement *monster = step->FirstChildElement("monster");
                           while(monster!=NULL)
                           {
                               if(monster->Attribute("id")!=NULL)
                               {
                                   BotFight::BotFightMonster i;
                                   i.id=0;//monster id
                                   i.level=1;
                                   bool ok=false;
                                   const std::string monsterIdStr=str_tolower(monster->Attribute("id"));
                                   if(CommonDatapack::commonDatapack.has_tempNameToMonsterId(monsterIdStr))
                                       i.id=CommonDatapack::commonDatapack.get_tempNameToMonsterId(monsterIdStr);
                                   else
                                   {
                                       i.id=stringtouint16(monster->Attribute("id"),&ok);
                                       if(ok && CommonDatapack::commonDatapack.has_monster(i.id))
                                       {}
                                       else
                                       {
                                           std::cerr << "monster not found: " << monster->Attribute("id") << " at " << __FILE__ << ":" << __LINE__ << std::endl;
                                           ok=false;
                                           i.id=0;
                                       }
                                   }
                                   if(i.id!=0 && monster->Attribute("level")!=NULL)
                                   {
                                       bool ok=false;
                                       i.level=stringtouint8(monster->Attribute("level"),&ok);
                                       if(ok)
                                           t.monsters.push_back(i);
                                   }
                               }
                               monster = monster->NextSiblingElement("monster");
                           }

                           map_to_send.botFights[searchID]=t;

                           //lookAt is a per-PLACEMENT property of the .tmx object
                           //(stored in botOnMap.property_text), NOT the shared .xml
                           //<bot> definition. Reading bot->Attribute("lookAt") here
                           //always found nothing, so o stayed Orientation_none and
                           //NO line-of-sight fight-trigger tiles were ever generated
                           //(walk-into-sight fights silently never armed).
                           Orientation o=Orientation_none;
                           {
                               const catchchallenger_datapack_map<std::string,std::string>::const_iterator lookAtIt=botOnMap.property_text.find("lookAt");
                               if(lookAtIt!=botOnMap.property_text.cend())
                               {
                                   const std::string &lookAt=lookAtIt->second;
                                   if(lookAt=="bottom")
                                       o=Orientation_bottom;
                                   else if(lookAt=="top")
                                       o=Orientation_top;
                                   else if(lookAt=="left")
                                       o=Orientation_left;
                                   else if(lookAt=="right")
                                       o=Orientation_right;
                               }
                           }
                           uint32_t fightRange=5;
                           if(step->Attribute("fightRange")!=NULL)
                           {
                               bool ok=false;
                               fightRange=stringtouint32(step->Attribute("fightRange"),&ok);
                               if(!ok)
                               {
                                   std::cerr << "fightRange is not a number" << std::endl;
                                   fightRange=5;
                               }
                               else
                               {
                                   if(fightRange<2 || fightRange>10)
                                   {
                                       std::cerr << "fightRange is not between 2 and 10" << std::endl;
                                       fightRange=5;
                                   }
                               }
                           }

                           if(!map_to_send.flat_simplified_map.empty())
                           {
                               uint8_t x=botOnMap.point.first;
                               uint8_t y=botOnMap.point.second;
                               uint8_t parsedRange=0;
                               switch(o)
                               {
                                   default:
                                   case Orientation_none:
                                       break;
                                   case Orientation_bottom:
                                       while(parsedRange<fightRange)
                                       {
                                           if(y>=map_to_send.height-1)
                                               break;
                                           y++;
                                           if(map_to_send.flat_simplified_map.at(x+y*map_to_send.width)>=200)//not walkable (wall/ledge): line-of-sight blocked
                                               break;
                                           //the TRIGGER tile is the swept cell (x,y) the player walks onto -- NOT
                                           //the bot's own (unstandable) cell botOnMap.point.
                                           claimBotFightTrigger(map_to_send.botsFightTrigger,file,x,y,searchID);
                                           parsedRange++;
                                       }
                                   break;
                                   case Orientation_top:
                                       while(parsedRange<fightRange)
                                       {
                                           if(y==0)
                                               break;
                                           y--;
                                           if(map_to_send.flat_simplified_map.at(x+y*map_to_send.width)>=200)//not walkable (wall/ledge): line-of-sight blocked
                                               break;
                                           //the TRIGGER tile is the swept cell (x,y) the player walks onto -- NOT
                                           //the bot's own (unstandable) cell botOnMap.point.
                                           claimBotFightTrigger(map_to_send.botsFightTrigger,file,x,y,searchID);
                                           parsedRange++;
                                       }
                                   break;
                                   case Orientation_right:
                                       while(parsedRange<fightRange)
                                       {
                                           if(x>=map_to_send.width-1)
                                               break;
                                           x++;
                                           if(map_to_send.flat_simplified_map.at(x+y*map_to_send.width)>=200)//not walkable (wall/ledge): line-of-sight blocked
                                               break;
                                           //the TRIGGER tile is the swept cell (x,y) the player walks onto -- NOT
                                           //the bot's own (unstandable) cell botOnMap.point.
                                           claimBotFightTrigger(map_to_send.botsFightTrigger,file,x,y,searchID);
                                           parsedRange++;
                                       }
                                   break;
                                   case Orientation_left:
                                       while(parsedRange<fightRange)
                                       {
                                           if(x==0)
                                               break;
                                           x--;
                                           if(map_to_send.flat_simplified_map.at(x+y*map_to_send.width)>=200)//not walkable (wall/ledge): line-of-sight blocked
                                               break;
                                           //the TRIGGER tile is the swept cell (x,y) the player walks onto -- NOT
                                           //the bot's own (unstandable) cell botOnMap.point.
                                           claimBotFightTrigger(map_to_send.botsFightTrigger,file,x,y,searchID);
                                           parsedRange++;
                                       }
                                   break;
                               }
                           }
                           else
                               std::cerr << file << " bot id " << std::to_string(searchID) << " map layer not loaded" << std::endl;//the map is loaded before the bot?
                        }
                       else
                       {
                           if(buffers!=nullptr)
                               buffers->unknownBotStepBuffer.push_back({botOnMap.point.first,botOnMap.point.second,step});
                           else if(!isKnownBotStepType(step->Attribute("type")))
                               std::cerr << file << " bot id " << std::to_string(searchID) << " bot step type is unknown: " << step->Attribute("type") << std::endl;
                       }
                    }
                    step = step->NextSiblingElement("step");
                }
            }
            else
                std::cerr << file << " bot id " << std::to_string(searchID) << " is not found" << std::endl;
        }
        bot = bot->NextSiblingElement("bot");
    }
    #ifdef CATCHCHALLENGER_SERVER
    xmlDocsToKeepInternal.push_back(domDocument);
    #endif
    return true;
}

//the types absent of the map are into monsterTypeList too, empty: the first one with monsters is used,
//else the first known, else searchList.size()
unsigned int Map_loader::indexOfMonsterType(const std::unordered_map<std::string,std::vector<MapMonster> > &monsterTypeList,const std::vector<std::string> &searchList)
{
    unsigned int firstKnown=static_cast<unsigned int>(searchList.size());
    unsigned int index=0;
    while(index<searchList.size())
    {
        const std::unordered_map<std::string,std::vector<MapMonster> >::const_iterator type=monsterTypeList.find(searchList.at(index));
        if(type!=monsterTypeList.cend())
        {
            if(!type->second.empty())
                return index;
            if(firstKnown==searchList.size())
                firstKnown=index;
        }
        index++;
    }
    return firstKnown;
}

std::vector<MapMonster> Map_loader::loadSpecificMonster(const std::string &fileName,const std::string &monsterType)
{
    #ifdef CATCHCHALLENGER_ONLYMAPRENDER
    return std::vector<MapMonster>();
    #endif
    std::vector<MapMonster> monsterTypeList;
    bool ok;
    uint32_t tempLuckTotal=0;
    const tinyxml2::XMLElement *layer = map_to_send.xmlRoot->FirstChildElement(monsterType.c_str());
    if(layer!=NULL)
    {
        const tinyxml2::XMLElement *monsters=layer->FirstChildElement("monster");
        while(monsters!=NULL)
        {
            if(monsters->Attribute("id")!=NULL && ((monsters->Attribute("minLevel")!=NULL &&
               monsters->Attribute("maxLevel")!=NULL) || monsters->Attribute("level")!=NULL) && monsters->Attribute("luck")!=NULL)
            {
                MapMonster mapMonster;
                {
                    const std::string monsterIdStr=str_tolower(monsters->Attribute("id"));
                    if(CommonDatapack::commonDatapack.has_tempNameToMonsterId(monsterIdStr))
                    {
                        mapMonster.id=CommonDatapack::commonDatapack.get_tempNameToMonsterId(monsterIdStr);
                        ok=true;
                    }
                    else
                    {
                        mapMonster.id=stringtouint16(monsterIdStr,&ok);
                        if(!ok)
                            std::cerr << "id is not a number or known monster name: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                    }
                }
                if(ok)
                    if(!CommonDatapack::commonDatapack.has_monster(mapMonster.id))
                    {
                        std::cerr << "monster " << mapMonster.id << " not found into the monster list: " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(monsters->Attribute("minLevel")!=NULL && monsters->Attribute("maxLevel")!=NULL)
                {
                    if(ok)
                    {
                        mapMonster.minLevel=stringtouint8(monsters->Attribute("minLevel"),&ok);
                        if(!ok)
                            std::cerr << "minLevel is not a number: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                    }
                    if(ok)
                    {
                        mapMonster.maxLevel=stringtouint8(monsters->Attribute("maxLevel"),&ok);
                        if(!ok)
                            std::cerr << "maxLevel is not a number: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                    }
                }
                else
                {
                    if(ok)
                    {
                        mapMonster.maxLevel=stringtouint8(monsters->Attribute("level"),&ok);
                        mapMonster.minLevel=mapMonster.maxLevel;
                        if(!ok)
                            std::cerr << "level is not a number: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                    }
                }
                if(ok)
                {
                    std::string textLuck=std::string(monsters->Attribute("luck"));
                    stringreplaceAll(textLuck,"percent","");
                    mapMonster.luck=stringtouint8(textLuck,&ok);
                    if(!ok)
                        std::cerr << "luck is not a number: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                }
                if(ok)
                    if(mapMonster.minLevel>mapMonster.maxLevel)
                    {
                        std::cerr << "min > max for the level: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                    if(mapMonster.luck<=0)
                    {
                        std::cerr << "luck is too low: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                    if(mapMonster.minLevel<=0)
                    {
                        std::cerr << "min level is too low: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                    if(mapMonster.maxLevel<=0)
                    {
                        std::cerr << "max level is too low: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                    if(mapMonster.luck>100)
                    {
                        std::cerr << "luck is greater than 100: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                    if(mapMonster.minLevel>CATCHCHALLENGER_MONSTER_LEVEL_MAX)
                    {
                        std::cerr << "min level is greater than " << CATCHCHALLENGER_MONSTER_LEVEL_MAX << ": child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                    if(mapMonster.maxLevel>CATCHCHALLENGER_MONSTER_LEVEL_MAX)
                    {
                        std::cerr << "max level is greater than " << CATCHCHALLENGER_MONSTER_LEVEL_MAX << ": child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
                        ok=false;
                    }
                if(ok)
                {
                    tempLuckTotal+=mapMonster.luck;
                    monsterTypeList.push_back(mapMonster);
                }
            }
            else
                std::cerr << "Missing attribute: child->Name(): " << monsters->Name() << ", file: " << fileName << std::endl;
            monsters = monsters->NextSiblingElement("monster");
        }
        if(monsterTypeList.empty())
            std::cerr << "map have empty monster layer:" << fileName << "type:" << monsterType;
        if(tempLuckTotal!=100)
        {
            std::cerr << "total luck is not egal to 100 (" << tempLuckTotal << ") for grass, monsters dropped: child->Name(): " << layer->Name()
                      << ", file: " << fileName << std::endl;
            monsterTypeList.clear();
        }
        else
            return monsterTypeList;
    }
    /*else//do ignore for cave
    qDebug() << std::stringLiteral("A layer on map is found, but no matching monster list into the meta (%3), monsters dropped: child->Name(): %1 (at line: %2)").arg(layer->Name()).arg(CATCHCHALLENGER_XMLELENTATLINE(layer)).arg(fileName);*/
    return monsterTypeList;
}

//sort key = path with the ".tmx" suffix stripped: the map ids come from the
//stripped-name sort of map_name_to_do_id below, and since '-'(0x2D) < '.'(0x2E),
//"house-2.tmx" sorts before "house.tmx" while "house" < "house-2" — a plain
//path sort would load flat_map_list in an order that diverges from the id
//order, and every teleport/border link past the flip would land on the wrong map
static bool compareMapPathStripTmx(const std::string &a,const std::string &b)
{
    std::string sa=a;
    std::string sb=b;
    if(stringEndsWith(sa,".tmx"))
        sa.resize(sa.size()-4);
    if(stringEndsWith(sb,".tmx"))
        sb.resize(sb.size()-4);
    return sa<sb;
}

void Map_loader::moveBaseMapData(CommonMap &mapFinal)
{
    mapFinal.zones=std::move(map_to_send.zones);
    mapFinal.industries=std::move(map_to_send.industries);
    mapFinal.botFights=std::move(map_to_send.botFights);
    mapFinal.industries_pos=std::move(map_to_send.industries_pos);
    mapFinal.shops=std::move(map_to_send.shops);
    mapFinal.botsFightTrigger=std::move(map_to_send.botsFightTrigger);
    mapFinal.monsterDrops=std::move(map_to_send.monsterDrops);
    // convert Map_to_send::items (ItemOnMap_Semi) to BaseMap::items (ItemOnMap)
    {
        unsigned int item_index=0;
        while(item_index<map_to_send.items.size())
        {
            const Map_to_send::ItemOnMap_Semi &item_semi=map_to_send.items.at(item_index);
            ItemOnMap itemOnMap;
            itemOnMap.item=item_semi.item;
            itemOnMap.infinite=item_semi.infinite;
            mapFinal.items[item_semi.point]=itemOnMap;
            item_index++;
        }
    }
}

void Map_loader::loadAllMapsAndLink(std::vector<CommonMap> &flat_map_list,const std::string &datapack_mapPath,std::vector<Map_semi> &semi_loaded_map,catchchallenger_datapack_map<std::string, CATCHCHALLENGER_TYPE_MAPID> &mapPathToId,std::vector<tinyxml2::XMLDocument*> *xmlDocsToKeep,std::vector<MapLoadBuffers> *mapLoadBuffers)
{
    Map_loader map_temp;
    std::vector<std::string> map_name;
    std::vector<std::string> map_name_to_do_id;
    struct stat buffer;
    memset(&buffer,0,sizeof(buffer));
    if(::stat(datapack_mapPath.c_str(),&buffer)!=0)
        return;
    std::vector<std::string> returnList;
    switch(buffer.st_mode & S_IFMT)
    {
        case S_IFREG:
            returnList.push_back(datapack_mapPath);
        break;
        case S_IFDIR:
            returnList=FacilityLibGeneral::listFolder(datapack_mapPath);
            std::sort(returnList.begin(), returnList.end(), compareMapPathStripTmx);
        break;
        default:
            std::cerr << datapack_mapPath << " exists but is not file or folder, is: " << std::to_string(buffer.st_mode) << std::endl;
            abort();
        break;
    }
    std::chrono::steady_clock::time_point const start = std::chrono::steady_clock::now();

    if(returnList.empty())
    {
        std::cerr << "No file map to list" << std::endl;
        abort();
    }
    if(!semi_loaded_map.empty() || !flat_map_list.empty())
    {
        std::cerr << "preload_the_map() already call" << std::endl;
        abort();
    }
    //load the map
    unsigned int index=0;
    unsigned int sub_index;
    std::string const tmxRemove(".tmx");

    index=0;
    while(index<returnList.size())
    {
        std::string fileName=returnList.at(index);
        stringreplaceAll(fileName,"\\","/");
        //must match FacilityLibGeneral::getSuffixAndValidatePathFromFS so server and
        //client agree on which .tmx files are part of the datapack: the hash/sync
        //path uses that validator and rejects names with spaces or other chars.
        //Including such files here makes the server's flat_map_list grow past the
        //client's (server has e.g. 184 maps, client 182), so a player saved on the
        //last server-only map ends up with an out-of-range mapId on the client
        //(mapId=183 >= maps.size()=182 -> ABORT initial player load, black map).
        if(stringEndsWith(fileName,tmxRemove)
                && fileName.find('"')==std::string::npos
                && fileName.find('\'')==std::string::npos
                && FacilityLibGeneral::getSuffixAndValidatePathFromFS(fileName)=="tmx")
        {
            #ifdef DEBUG_MESSAGE_MAP_LOAD
            std::cout << "load the map: " << fileName << std::endl;
            #endif
            std::string fileNameWihtoutTmx=fileName;
            stringreplaceOne(fileNameWihtoutTmx,tmxRemove,"");
            map_name_to_do_id.push_back(fileNameWihtoutTmx);
            map_name.push_back(fileNameWihtoutTmx);
            //mapPathToId[sortFileName]=map_name_to_do_id.size(); need be sorted before
            flat_map_list.push_back(CommonMap());
            CommonMap &mapFinal=flat_map_list.back();
            MapLoadBuffers *currentBuffer=nullptr;
            if(mapLoadBuffers!=nullptr)
            {
                mapLoadBuffers->push_back(MapLoadBuffers());
                currentBuffer=&mapLoadBuffers->back();
            }
            if(map_temp.tryLoadMap(datapack_mapPath+fileName,mapFinal,true,currentBuffer))
            {
                //GlobalServerData::serverPrivateVariables.map_list[fileNameWihtoutTmx]=mapServer;

                bool const tryLoadNearMap=returnList.size()==1 && index==0;

                mapFinal.border.top.mapIndex=65535;
                mapFinal.border.top.x_offset=0;
                mapFinal.border.bottom.mapIndex=65535;
                mapFinal.border.bottom.x_offset=0;
                mapFinal.border.right.mapIndex=65535;
                mapFinal.border.right.y_offset=0;
                mapFinal.border.left.mapIndex=65535;
                mapFinal.border.left.y_offset=0;

                mapFinal.width			= static_cast<uint8_t>(map_temp.map_to_send.width);
                mapFinal.height			= static_cast<uint8_t>(map_temp.map_to_send.height);

                Map_semi map_semi;
                map_semi.old_map				= map_temp.map_to_send;
                map_semi.file=fileName;

                if(!map_temp.map_to_send.border.top.fileName.empty())
                {
                    map_semi.border.top.fileName		= Map_loader::resolvRelativeMap(datapack_mapPath+fileName,map_temp.map_to_send.border.top.fileName,datapack_mapPath);
                    stringreplaceOne(map_semi.border.top.fileName,".tmx","");
                    map_semi.border.top.x_offset		= map_temp.map_to_send.border.top.x_offset;
                    if(tryLoadNearMap)
                        returnList.push_back(map_semi.border.top.fileName);
                }
                if(!map_temp.map_to_send.border.bottom.fileName.empty())
                {
                    map_semi.border.bottom.fileName		= Map_loader::resolvRelativeMap(datapack_mapPath+fileName,map_temp.map_to_send.border.bottom.fileName,datapack_mapPath);
                    stringreplaceOne(map_semi.border.bottom.fileName,".tmx","");
                    map_semi.border.bottom.x_offset		= map_temp.map_to_send.border.bottom.x_offset;
                    if(tryLoadNearMap)
                        returnList.push_back(map_semi.border.bottom.fileName);
                }
                if(!map_temp.map_to_send.border.left.fileName.empty())
                {
                    map_semi.border.left.fileName		= Map_loader::resolvRelativeMap(datapack_mapPath+fileName,map_temp.map_to_send.border.left.fileName,datapack_mapPath);
                    stringreplaceOne(map_semi.border.left.fileName,".tmx","");
                    map_semi.border.left.y_offset		= map_temp.map_to_send.border.left.y_offset;
                    if(tryLoadNearMap)
                        returnList.push_back(map_semi.border.left.fileName);
                }
                if(!map_temp.map_to_send.border.right.fileName.empty())
                {
                    map_semi.border.right.fileName		= Map_loader::resolvRelativeMap(datapack_mapPath+fileName,map_temp.map_to_send.border.right.fileName,datapack_mapPath);
                    stringreplaceOne(map_semi.border.right.fileName,".tmx","");
                    map_semi.border.right.y_offset		= map_temp.map_to_send.border.right.y_offset;
                    if(tryLoadNearMap)
                        returnList.push_back(map_semi.border.right.fileName);
                }

                sub_index=0;
                while(sub_index<map_temp.map_to_send.teleport.size())
                {
                    map_temp.map_to_send.teleport[sub_index].map=Map_loader::resolvRelativeMap(datapack_mapPath+fileName,map_temp.map_to_send.teleport.at(sub_index).map,datapack_mapPath);
                    stringreplaceOne(map_temp.map_to_send.teleport[sub_index].map,".tmx","");
                    if(tryLoadNearMap)
                        returnList.push_back(map_temp.map_to_send.teleport[sub_index].map);
                    sub_index++;
                }

                map_semi.old_map=map_temp.map_to_send;
                mapFinal.flat_simplified_map=map_temp.map_to_send.flat_simplified_map;

                map_temp.moveBaseMapData(mapFinal);

                semi_loaded_map.push_back(map_semi);
            }
            else
            {
                std::cout << "error at loading: " << datapack_mapPath << fileName << ", error: " << map_temp.errorString()
                          << "parsed due: " << "regex_search(" << fileName << ",\\.tmx$) && !regex_search("
                          << fileName << ",[\"'])"
                          << std::endl;

                /* to always have id matching path id event if map not load
                 * ON CLIENT SIDE the map is loaded on demand, then unable to know what can't be loaded */
                mapFinal.border.top.mapIndex=65535;
                mapFinal.border.top.x_offset=0;
                mapFinal.border.bottom.mapIndex=65535;
                mapFinal.border.bottom.x_offset=0;
                mapFinal.border.right.mapIndex=65535;
                mapFinal.border.right.y_offset=0;
                mapFinal.border.left.mapIndex=65535;
                mapFinal.border.left.y_offset=0;

                mapFinal.width			= 0;
                mapFinal.height			= 0;

                Map_semi map_semi;
                map_semi.file=fileName;
                semi_loaded_map.push_back(map_semi);
            }
        }
        index++;
    }

    if(flat_map_list.size()!=semi_loaded_map.size())
    {
        std::cerr << "flat_map_list_temp.size()!=semi_loaded_map.size() (abort)" << std::endl;
        abort();
    }

    std::sort(map_name_to_do_id.begin(),map_name_to_do_id.end());
    {
        unsigned int index=0;
        while(index<map_name_to_do_id.size())
        {
            mapPathToId[map_name_to_do_id.at(index)]=index;
            index++;
        }
    }

    index=0;
    while(index<semi_loaded_map.size())
    {
        Map_semi &map_semi=semi_loaded_map.at(index);
        CommonMap &mapFinal=flat_map_list.at(index);
        if(mapFinal.width==0 || mapFinal.height==0)
        {
            index++;
            continue;
        }
        unsigned int sub_index=0;

        //resolv the border map name into their pointer + resolv the offset to change of map
        if(!map_semi.border.bottom.fileName.empty() && mapPathToId.find(map_semi.border.bottom.fileName)!=mapPathToId.end() && flat_map_list.at(mapPathToId.at(map_semi.border.bottom.fileName)).width!=0)
        {
            mapFinal.border.bottom.mapIndex=mapPathToId.at(map_semi.border.bottom.fileName);
            mapFinal.border.bottom.x_offset=map_semi.border.bottom.x_offset;
        }
        else
        {
            mapFinal.border.bottom.mapIndex=65535;
            mapFinal.border.bottom.x_offset=0;
        }

        if(!map_semi.border.top.fileName.empty() && mapPathToId.find(map_semi.border.top.fileName)!=mapPathToId.end() && flat_map_list.at(mapPathToId.at(map_semi.border.top.fileName)).width!=0)
        {
            mapFinal.border.top.mapIndex=mapPathToId.at(map_semi.border.top.fileName);
            mapFinal.border.top.x_offset=map_semi.border.top.x_offset;
        }
        else
        {
            mapFinal.border.top.mapIndex=65535;
            mapFinal.border.top.x_offset=0;
        }

        if(!map_semi.border.left.fileName.empty() && mapPathToId.find(map_semi.border.left.fileName)!=mapPathToId.end() && flat_map_list.at(mapPathToId.at(map_semi.border.left.fileName)).width!=0)
        {
            mapFinal.border.left.mapIndex=mapPathToId.at(map_semi.border.left.fileName);
            mapFinal.border.left.y_offset=map_semi.border.left.y_offset;
        }
        else
        {
            mapFinal.border.left.mapIndex=65535;
            mapFinal.border.left.y_offset=0;
        }

        if(!map_semi.border.right.fileName.empty() && mapPathToId.find(map_semi.border.right.fileName)!=mapPathToId.end() && flat_map_list.at(mapPathToId.at(map_semi.border.right.fileName)).width!=0)
        {
            mapFinal.border.right.mapIndex=mapPathToId.at(map_semi.border.right.fileName);
            mapFinal.border.right.y_offset=map_semi.border.right.y_offset;
        }
        else
        {
            mapFinal.border.right.mapIndex=65535;
            mapFinal.border.right.y_offset=0;
        }

        /*The datapack dev should fix it and then drop duplicate teleporter, if well done then the final size is map_semi.old_map.teleport.size()*/
        while(sub_index<map_semi.old_map.teleport.size() && sub_index<127)//code not ready for more than 127
        {
            const Map_semi_teleport &teleporter_semi=map_semi.old_map.teleport.at(sub_index);
            std::string teleportString=teleporter_semi.map;
            stringreplaceOne(teleportString,".tmx","");
            if(mapPathToId.find(teleportString)!=mapPathToId.end() && flat_map_list.at(mapPathToId.at(teleportString)).width>0)
            {
                //bounds-check the destination against the DESTINATION map, not
                //the source map. teleporter_semi.destination_x/y is a coordinate
                //on the map named by teleporter_semi.map, so the valid range is
                //flat_map_list[destIndex].{width,height}. Using map_semi.old_map
                //(the source) silently drops any teleporter whose target tile
                //is outside the source map (e.g. cave 10x20 -> city(24,10)).
                const CommonMap &destMap=flat_map_list.at(mapPathToId.at(teleportString));
                if(teleporter_semi.destination_x<destMap.width
                        && teleporter_semi.destination_y<destMap.height)
                {
                    //remove duplicate
                    uint16_t index_search=0;
                    while(index_search<mapFinal.teleporters.size())
                    {
                        const Teleporter &teleporter=mapFinal.teleporters.at(index_search);
                        if(teleporter.source_x==teleporter_semi.source_x && teleporter.source_y==teleporter_semi.source_y)
                            break;
                        index_search++;
                    }
                    //no duplicate then add
                    if(index_search==mapFinal.teleporters.size())
                    {
                        #ifdef DEBUG_MESSAGE_MAP_LOAD
                        std::cout << "teleporter on the map: "
                             << map_name.at(index)
                             << "("
                             << std::to_string(teleport.source_x)
                             << ","
                             << std::to_string(teleport.source_y)
                             << "), to "
                             << teleportString
                             << "("
                             << std::to_string(semi_loaded_map.at(index).old_map.teleport.at(sub_index).destination_x)
                             << ","
                             << std::to_string(teleport.destination_y)
                             << ")"
                             << std::endl;
                        #endif
                        Teleporter teleporter;
                        teleporter.mapIndex=mapPathToId.at(teleportString);
                        teleporter.source_x=teleporter_semi.source_x;
                        teleporter.source_y=teleporter_semi.source_y;
                        teleporter.destination_x=teleporter_semi.destination_x;
                        teleporter.destination_y=teleporter_semi.destination_y;
                        teleporter.condition=teleporter_semi.condition;
                        mapFinal.teleporters.push_back(teleporter);
                    }
                    else
                        std::cerr << "already found teleporter on the map: "
                             << map_name.at(index)
                             << "("
                             << std::to_string(teleporter_semi.source_x)
                             << ","
                             << std::to_string(teleporter_semi.source_y)
                             << "), to "
                             << teleportString
                             << "("
                             << std::to_string(teleporter_semi.destination_x)
                             << ","
                             << std::to_string(teleporter_semi.destination_y)
                             << ")"
                             << std::endl;
                }
                else
                    std::cerr << "wrong teleporter on the map: "
                         << map_name.at(index)
                         << "("
                         << std::to_string(teleporter_semi.source_x)
                         << ","
                         << std::to_string(teleporter_semi.source_y)
                         << "), to "
                         << teleportString
                         << "("
                         << std::to_string(teleporter_semi.destination_x)
                         << ","
                         << std::to_string(teleporter_semi.destination_y)
                         << ") because the tp is out of range"
                         << std::endl;
            }
            else
                std::cerr << "wrong teleporter on the map: "
                     << map_name.at(index)
                     << "("
                     << std::to_string(teleporter_semi.source_x)
                     << ","
                     << std::to_string(teleporter_semi.source_y)
                     << "), to "
                     << teleportString
                     << "("
                     << std::to_string(teleporter_semi.destination_x)
                     << ","
                     << std::to_string(teleporter_semi.destination_y)
                     << ") because the map is not found"
                     << std::endl;

            sub_index++;
        }
        index++;
    }

    //clean border balise without another oposite border
    index=0;
    while(index<semi_loaded_map.size())
    {
        const std::string &tempName=map_name.at(index);
        const uint16_t indexMap=mapPathToId.at(tempName);
        CommonMap &currentTempMap=flat_map_list[indexMap];
        if(currentTempMap.border.bottom.mapIndex!=65535)
        {
            CommonMap &bottomTempMap=flat_map_list[currentTempMap.border.bottom.mapIndex];
            if(bottomTempMap.border.top.mapIndex!=indexMap)
            {
                if(bottomTempMap.border.top.mapIndex==65535)
                    std::cerr << "the map "
                              << tempName
                              << "have bottom map: "
                              << map_name.at(currentTempMap.border.bottom.mapIndex)
                              << ", but the bottom map have not a top map"
                              << std::endl;
                else
                    std::cerr << "the map "
                              << tempName
                              << "have bottom map: "
                              << map_name.at(currentTempMap.border.bottom.mapIndex)
                              << ", but the bottom map have different top map: "
                              << map_name.at(bottomTempMap.border.top.mapIndex)
                              << std::endl;
                currentTempMap.border.bottom.mapIndex=65535;
                bottomTempMap.border.top.mapIndex=65535;
            }
        }
        if(currentTempMap.border.top.mapIndex!=65535)
        {
            CommonMap &topTempMap=flat_map_list[currentTempMap.border.top.mapIndex];
            if(topTempMap.border.bottom.mapIndex!=indexMap)
            {
                if(topTempMap.border.bottom.mapIndex==65535)
                    std::cerr << "the map "
                              << tempName
                              << "have top map: "
                              << map_name.at(currentTempMap.border.top.mapIndex)
                              << ", but the bottom map have not a bottom map"
                              << std::endl;
                else
                    std::cerr << "the map "
                              << tempName
                              << "have top map: "
                              << map_name.at(currentTempMap.border.top.mapIndex)
                              << ", but the bottom map have different bottom map: "
                              << map_name.at(topTempMap.border.bottom.mapIndex)
                              << std::endl;
                currentTempMap.border.top.mapIndex=65535;
                topTempMap.border.bottom.mapIndex=65535;
            }
        }
        if(currentTempMap.border.left.mapIndex!=65535)
        {
            CommonMap &leftTempMap=flat_map_list[currentTempMap.border.left.mapIndex];
            if(leftTempMap.border.right.mapIndex!=indexMap)
            {
                if(leftTempMap.border.right.mapIndex==65535)
                    std::cerr << "the map "
                              << tempName
                              << "have left map: "
                              << map_name.at(currentTempMap.border.left.mapIndex)
                              << ", but the right map have not a right map"
                              << std::endl;
                else
                    std::cerr << "the map "
                              << tempName
                              << "have left map: "
                              << map_name.at(currentTempMap.border.left.mapIndex)
                              << ", but the right map have different right map: "
                              << map_name.at(leftTempMap.border.right.mapIndex)
                              << std::endl;
                currentTempMap.border.left.mapIndex=65535;
                leftTempMap.border.right.mapIndex=65535;
            }
        }
        if(currentTempMap.border.right.mapIndex!=65535)
        {
            CommonMap &rightTempMap=flat_map_list[currentTempMap.border.right.mapIndex];
            if(rightTempMap.border.left.mapIndex!=indexMap)
            {
                if(rightTempMap.border.left.mapIndex==65535)
                    std::cerr << "the map "
                              << tempName
                              << "have right map: "
                              << map_name.at(currentTempMap.border.right.mapIndex)
                              << ", but the left map have not a left map"
                              << std::endl;
                else
                    std::cerr << "the map "
                              << tempName
                              << "have right map: "
                              << map_name.at(currentTempMap.border.right.mapIndex)
                              << ", but the left map have different left map: "
                              << map_name.at(rightTempMap.border.left.mapIndex)
                              << std::endl;
                currentTempMap.border.right.mapIndex=65535;
                rightTempMap.border.left.mapIndex=65535;
            }
        }
        index++;
    }

    //resolv the offset to change of map
    index=0;
    while(index<semi_loaded_map.size())
    {
        const std::string &tempName=map_name.at(index);
        const uint16_t indexMap=mapPathToId.at(tempName);
        CommonMap &currentTempMap=flat_map_list[indexMap];
        if(currentTempMap.border.bottom.mapIndex!=65535)
        {
            currentTempMap.border.bottom.x_offset=
                    semi_loaded_map.at(vectorindexOf(map_name,semi_loaded_map.at(index).border.bottom.fileName)).border.top.x_offset-
                    semi_loaded_map.at(index).border.bottom.x_offset;
        }
        else
            currentTempMap.border.bottom.x_offset=0;
        if(currentTempMap.border.top.mapIndex!=65535)
        {
            currentTempMap.border.top.x_offset=
                    semi_loaded_map.at(vectorindexOf(map_name,semi_loaded_map.at(index).border.top.fileName)).border.bottom.x_offset-
                    semi_loaded_map.at(index).border.top.x_offset;
        }
        else
            currentTempMap.border.top.x_offset=0;
        if(currentTempMap.border.left.mapIndex!=65535)
        {
            currentTempMap.border.left.y_offset=
                    semi_loaded_map.at(vectorindexOf(map_name,semi_loaded_map.at(index).border.left.fileName)).border.right.y_offset-
                    semi_loaded_map.at(index).border.left.y_offset;
        }
        else
            currentTempMap.border.left.y_offset=0;
        if(currentTempMap.border.right.mapIndex!=65535)
        {
            currentTempMap.border.right.y_offset=
                    semi_loaded_map.at(vectorindexOf(map_name,semi_loaded_map.at(index).border.right.fileName)).border.left.y_offset-
                    semi_loaded_map.at(index).border.right.y_offset;
        }
        else
            currentTempMap.border.right.y_offset=0;
        index++;
    }

    std::chrono::steady_clock::time_point const end = std::chrono::steady_clock::now();
    std::cout << semi_loaded_map.size() << " map(s) loaded into " << std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count() << "ms" << std::endl;

    #ifdef CATCHCHALLENGER_SERVER
    if(xmlDocsToKeep!=nullptr)
        *xmlDocsToKeep=std::move(map_temp.xmlDocsToKeepInternal);
    //else: map_temp destructor will delete them
    #else
    (void)xmlDocsToKeep;
    #endif
}

std::string Map_loader::errorString()
{
    return error;
}

std::string Map_loader::resolvRelativeMap(const std::string &file,const std::string &link,const std::string &datapackPath)
{
    if(link.empty())
        return link;
    std::string newPath=FSabsoluteFilePath(FSabsolutePath(file)+'/'+link);
    if(datapackPath.empty() || stringStartWith(newPath,datapackPath))
    {
        newPath.erase(0,datapackPath.size());
        return newPath;
    }
    std::cerr << "map link not resolved: " << link
              << ", file: " << file << ", link: " << link
              << ", newPath: " << newPath
              << ", datapackPath: " << datapackPath << std::endl;
    return link;
}
