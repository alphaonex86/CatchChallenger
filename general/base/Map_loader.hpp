#ifndef CATCHCHALLENGER_MAP_LOADER_H
#define CATCHCHALLENGER_MAP_LOADER_H

#include <vector>
#include <string>

#include "GeneralStructures.hpp"
#include "CommonMap/CommonMap.hpp"
#include "lib.h"
#ifndef CATCHCHALLENGER_NOXML
#include "../tinyXML2/tinyxml2.hpp"
#endif

#ifdef CATCHCHALLENGER_CLASS_GATEWAY
#error This kind don't need reply on that's, not need load the map content
#endif
#ifdef CATCHCHALLENGER_CLASS_LOGIN
#error This kind don't need reply on that's, not need load the map content
#endif
#ifdef CATCHCHALLENGER_CLASS_MASTER
#error This kind don't need reply on that's, not need load the map content
#endif

namespace CatchChallenger {
struct Map_semi_border_content_top_bottom
{
    std::string fileName;
    int16_t x_offset;//can be negative, it's an offset!
};
struct Map_semi_border_content_left_right
{
    std::string fileName;
    int16_t y_offset;//can be negative, it's an offset!
};
struct Map_semi_border
{
    Map_semi_border_content_top_bottom top;
    Map_semi_border_content_top_bottom bottom;
    Map_semi_border_content_left_right left;
    Map_semi_border_content_left_right right;
};
struct Map_semi_teleport
{
    COORD_TYPE source_x,source_y;
    COORD_TYPE destination_x,destination_y;
    std::string map;
    MapCondition condition;
};

class DLL_PUBLIC Map_to_send : public BaseMap
{
public:
    Map_semi_border border;
    //std::stringList other_map;//border and not

    //all the variables after have to resolv map/zone
    std::string zoneName;
    std::string file;
    //std::vector<uint8_t> simplifiedMap; into CommonMap::flat_simplified_map and monstersCollisionMap?

    std::unordered_map<std::string,std::string> property;

    std::vector<Map_semi_teleport> teleport;

    //load just after the xml extra file
    struct Bot_Semi
    {
        std::pair<uint8_t,uint8_t> point;
        uint8_t id;
        catchchallenger_datapack_map<std::string,std::string> property_text;
        #ifndef CATCHCHALLENGER_NOXML
        std::unordered_map<uint8_t,const tinyxml2::XMLElement *> steps;
        #else
        std::unordered_map<uint8_t,const void *> steps;
        #endif
    };
    std::vector<Bot_Semi> bots;//to pass pos to xml file, used into colision too
    struct ItemOnMap_Semi
    {
        bool infinite;
        bool visible;
        CATCHCHALLENGER_TYPE_ITEM item;
        std::pair<uint8_t,uint8_t> point;
    };
    std::vector<ItemOnMap_Semi> items;//used into colision

    /* see flat_simplified_map
     * after resolution the index is position (x+y*width)
     * not optimal, but memory safe, simply 2 cache miss max
     */
    /* 0 walkable: index = 0 for monster is used into cave
     * 254 not walkable
     * 253 ParsedLayerLedges_LedgesBottom
     * 252 ParsedLayerLedges_LedgesTop
     * 251 ParsedLayerLedges_LedgesRight
     * 250 ParsedLayerLedges_LedgesLeft
     * 249 dirt
     * 200 - 248 reserved
     * 0 cave def
     * 1-199 monster def and condition */
    std::vector<uint8_t> flat_simplified_map;//can't be pointer, server can have unique pointer, but client need another pointer or pointer mulitple in case of multi-bots

    #ifndef CATCHCHALLENGER_NOXML
    const tinyxml2::XMLElement * xmlRoot;
    #else
    const void * xmlRoot;
    #endif
};

struct Map_semi
{
    //conversion x,y to position: x+y*width
    CATCHCHALLENGER_TYPE_MAPID mapIndex;
    std::string file;
    Map_semi_border border;
    Map_to_send old_map;
};

class DLL_PUBLIC Map_loader
{
public:
    explicit Map_loader();
    ~Map_loader();

    Map_to_send map_to_send;
    std::string errorString();
    #ifndef CATCHCHALLENGER_NOXML
    bool tryLoadMap(const std::string &file, CommonMap &mapFinal, const bool &botIsNotWalkable, MapLoadBuffers *buffers=nullptr);
    #else
    bool tryLoadMap(const std::string &file, CommonMap &mapFinal, const bool &botIsNotWalkable);
    #endif
    #ifndef CATCHCHALLENGER_NOXML
    bool loadExtraXml(CommonMap &mapFinal,const std::string &file, std::vector<Map_to_send::Bot_Semi> &botslist, std::vector<std::string> detectedMonsterCollisionMonsterType, const std::vector<std::string>& detectedMonsterCollisionLayer,std::string &zoneName, MapLoadBuffers *buffers=nullptr);
    #else
    bool loadExtraXml(CommonMap &mapFinal,const std::string &file, std::vector<Map_to_send::Bot_Semi> &botslist, std::vector<std::string> detectedMonsterCollisionMonsterType, std::vector<std::string> detectedMonsterCollisionLayer,std::string &zoneName);
    #endif
    static std::string resolvRelativeMap(const std::string &file, const std::string &link, const std::string &datapackPath=std::string());
    #ifndef CATCHCHALLENGER_NOXML
    static MapCondition xmlConditionToMapCondition(const std::string &conditionFile,const tinyxml2::XMLElement * const item);
    #endif
    std::vector<MapMonster> loadSpecificMonster(const std::string &fileName,const std::string &monsterType);
    static unsigned int indexOfMonsterType(const std::unordered_map<std::string,std::vector<MapMonster> > &monsterTypeList,const std::vector<std::string> &searchList);
    #ifndef CATCHCHALLENGER_NOXML
    static std::unordered_map<std::string/*file*/, std::unordered_map<uint16_t/*id*/,tinyxml2::XMLElement *> > teleportConditionsUnparsed;

    /// \brief zones, fights, shops, items... of the last tryLoadMap(), it leaves them into map_to_send
    void moveBaseMapData(CommonMap &mapFinal);
    static void loadAllMapsAndLink(std::vector<CommonMap> &flat_map_list,const std::string &datapack_mapPath,std::vector<Map_semi> &semi_loaded_map,catchchallenger_datapack_map<std::string, CATCHCHALLENGER_TYPE_MAPID> &mapPathToId,std::vector<tinyxml2::XMLDocument*> *xmlDocsToKeep=nullptr,std::vector<MapLoadBuffers> *mapLoadBuffers=nullptr);

    #ifdef CATCHCHALLENGER_SERVER
    std::vector<tinyxml2::XMLDocument*> xmlDocsToKeepInternal;
    #endif
    #endif

    //for tiled
    static int32_t decompressZlib(const char * const input, const uint32_t &intputSize, char * const output, const uint32_t &maxOutputSize);

private:
    std::string error;
    std::unordered_map<std::string,uint16_t> zoneNumber;//sub zone part into same map, NOT linked with zone/
};
}

#endif // MAP_LOADER_H
