#ifndef DATAPACKCLIENTLOADER_H
#define DATAPACKCLIENTLOADER_H

#include <string>
#include <vector>
#include <utility>

#include "../../general/base/lib.h"
#include "../../general/base/cpp11addition.hpp"
#include "../../general/base/GeneralType.hpp"
#include "Map_client.hpp"
#include "ClientStructures.hpp"

namespace CatchChallenger {
class Api_protocol;
}

class DLL_PUBLIC DatapackClientLoader
{
public:
    explicit DatapackClientLoader();
    ~DatapackClientLoader();
    void resetAll();

    //static items
    class ItemExtra
    {
    public:
        std::string imagePath;
        std::string name;
        std::string description;
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << imagePath << name << description;
        }
        template <class B>
        void parse(B& buf) {
            buf >> imagePath >> name >> description;
        }
        #endif
    };
    class ReputationExtra
    {
    public:
        std::string name;
        std::vector<std::string> reputation_positive,reputation_negative;
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << name << reputation_positive << reputation_negative;
        }
        template <class B>
        void parse(B& buf) {
            buf >> name >> reputation_positive >> reputation_negative;
        }
        #endif
    };

    enum QuestCondition
    {
        QuestCondition_queststep,
        QuestCondition_haverequirements
    };
    struct QuestConditionExtra
    {
        QuestCondition type;
        uint8_t value;
    };
    struct QuestStepWithConditionExtra
    {
        std::string text;
        std::vector<QuestConditionExtra> conditions;
    };
    struct QuestTextExtra
    {
        std::vector<QuestStepWithConditionExtra> texts;
    };
    struct QuestExtra
    {
        std::string name;
        catchchallenger_datapack_map<uint32_t,QuestTextExtra> text;
        std::vector<std::string> steps;
        bool showRewards;
        bool autostep;
    };

    struct ZoneExtra
    {
        ZONE_TYPE id;
        std::string name;
        catchchallenger_datapack_map<std::string,std::string/*relative to main datapack or base datapack*/> audioAmbiance;
    };
    /*struct BotFightExtra
    {
        std::string start;
        std::string win;
    };*/
    class MonsterExtra
    {
    public:
        std::string name;
        std::string description;
        std::string kind;
        std::string habitat;
        std::string frontPath,backPath;
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << name << description << kind << habitat << frontPath << backPath;
        }
        template <class B>
        void parse(B& buf) {
            buf >> name >> description >> kind >> habitat >> frontPath >> backPath;
        }
        #endif
        class Buff
        {
        public:
            std::string name;
            std::string description;
            #ifdef CATCHCHALLENGER_CACHE_HPS
            template <class B>
            void serialize(B& buf) const {
                buf << name << description;
            }
            template <class B>
            void parse(B& buf) {
                buf >> name >> description;
            }
            #endif
        };
        class Skill
        {
        public:
            std::string name;
            std::string description;
            #ifdef CATCHCHALLENGER_CACHE_HPS
            template <class B>
            void serialize(B& buf) const {
                buf << name << description;
            }
            template <class B>
            void parse(B& buf) {
                buf >> name >> description;
            }
            #endif
        };
    };
    struct ProfileText
    {
        std::string name;
        std::string description;
    };
    class CCColor
    {
    public:
        int r,g,b,a;
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << r << g << b << a;
        }
        template <class B>
        void parse(B& buf) {
            buf >> r >> g >> b >> a;
        }
        #endif
    };
    class VisualCategory
    {
    public:
        CCColor defaultColor;
        class VisualCategoryCondition
        {
        public:
            uint8_t event;
            uint8_t eventValue;
            CCColor color;
            #ifdef CATCHCHALLENGER_CACHE_HPS
            template <class B>
            void serialize(B& buf) const {
                buf << event << eventValue << color;
            }
            template <class B>
            void parse(B& buf) {
                buf >> event >> eventValue >> color;
            }
            #endif
        };
        std::vector<VisualCategoryCondition> conditions;
        bool alwaysClear() const;//no filter, whatever the events
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << defaultColor << conditions;
        }
        template <class B>
        void parse(B& buf) {
            buf >> defaultColor >> conditions;
        }
        #endif
    };
    class TypeExtra
    {
    public:
        std::string name;
        CCColor color;
        #ifdef CATCHCHALLENGER_CACHE_HPS
        template <class B>
        void serialize(B& buf) const {
            buf << name << color;
        }
        template <class B>
        void parse(B& buf) {
            buf >> name >> color;
        }
        #endif
    };
    struct PlantIndexContent
    {
        std::string map;
        uint8_t x,y;
    };
public:
    //typeExtra
    size_t get_typeExtra_size() const;
    const TypeExtra &get_typeExtra(const uint8_t &key) const;
    bool has_typeExtra(const uint8_t &key) const;
    //monsterExtra
    size_t get_monsterExtra_size() const;
    const MonsterExtra &get_monsterExtra(const CATCHCHALLENGER_TYPE_MONSTER &key) const;
    bool has_monsterExtra(const CATCHCHALLENGER_TYPE_MONSTER &key) const;
    //monsterBuffsExtra
    size_t get_monsterBuffsExtra_size() const;
    const MonsterExtra::Buff &get_monsterBuffExtra(const CATCHCHALLENGER_TYPE_MONSTER &key) const;
    bool has_monsterBuffExtra(const CATCHCHALLENGER_TYPE_MONSTER &key) const;
    //monsterSkillsExtra
    size_t get_monsterSkillsExtra_size() const;
    const MonsterExtra::Skill &get_monsterSkillExtra(const CATCHCHALLENGER_TYPE_SKILL &key) const;
    bool has_monsterSkillExtra(const CATCHCHALLENGER_TYPE_SKILL &key) const;
    //itemsExtra
    size_t get_itemsExtra_size() const;
    const ItemExtra &get_itemExtra(const CATCHCHALLENGER_TYPE_ITEM &key) const;
    bool has_itemExtra(const CATCHCHALLENGER_TYPE_ITEM &key) const;
    //reputationExtra
    size_t get_reputationExtra_size() const;
    const ReputationExtra &get_reputationExtra(const std::string &key) const;
    bool has_reputationExtra(const std::string &key) const;
    //reputationNameToId
    size_t get_reputationNameToId_size() const;
    uint8_t get_reputationNameToId(const std::string &key) const;
    bool has_reputationNameToId(const std::string &key) const;
    //itemToPlants
    size_t get_itemToPlants_size() const;
    uint8_t get_itemToPlant(const CATCHCHALLENGER_TYPE_ITEM &key) const;
    bool has_itemToPlant(const CATCHCHALLENGER_TYPE_ITEM &key) const;
    //questsExtra
    size_t get_questsExtra_size() const;
    const QuestExtra &get_questExtra(const CATCHCHALLENGER_TYPE_QUEST &key) const;
    bool has_questExtra(const CATCHCHALLENGER_TYPE_QUEST &key) const;
    enum QuestTextResult : uint8_t
    {
        QuestText_NoQuestExtra,
        QuestText_NoEntryPoint,
        QuestText_NoText,//no text condition matches the player now
        QuestText_Found
    };
    #if ! defined (CATCHCHALLENGER_ONLYMAPRENDER)
    //text textId of the quest for the player now: first text whose conditions (step, next step requirements) all match
    QuestTextResult questText(const CATCHCHALLENGER_TYPE_QUEST &questId,const uint32_t &textId,const CatchChallenger::Api_protocol &client,std::string &text) const;
    #endif
    //questsPathToId
    size_t get_questsPathToId_size() const;
    CATCHCHALLENGER_TYPE_QUEST get_questPathToId(const std::string &key) const;
    bool has_questPathToId(const std::string &key) const;
    //zonesExtra
    size_t get_zonesExtra_size() const;
    const ZoneExtra &get_zoneExtra(const std::string &key) const;
    bool has_zoneExtra(const std::string &key) const;
    //audioAmbiance
    size_t get_audioAmbiance_size() const;
    const std::string &get_audioAmbiance(const std::string &key) const;
    bool has_audioAmbiance(const std::string &key) const;
    //sound to loop on a map: its own backgroundsound, else the zone's, else the general one for its type;
    //first existing file, main datapack before base. Empty when none exists.
    std::string ambianceFile(const std::string &mapSound,const std::string &zone,const std::string &mapType,
                             const std::string &datapackPathMain,const std::string &datapackPathBase) const;
    //profileTextList
    size_t get_profileTextList_size() const;
    const ProfileText &get_profileText(const uint32_t &key) const;
    bool has_profileText(const uint32_t &key) const;
    //one entry per profile, at the profile index (empty text if the datapack has none): a list index is a profile index
    std::vector<ProfileText> profileTexts(const size_t &profileCount) const;
    //visualCategories
    size_t get_visualCategories_size() const;
    const VisualCategory &get_visualCategory(const std::string &key) const;
    bool has_visualCategory(const std::string &key) const;
    //other non-map
    const std::string &get_language() const;
    const CatchChallenger::Bot* getBot(CATCHCHALLENGER_TYPE_MAPID mapIndex, uint8_t x, uint8_t y) const;
    const std::vector<std::string> &get_maps() const;
    const std::vector<std::string> &get_skins() const;
    //mapToId
    size_t get_mapToId_size() const;
    CATCHCHALLENGER_TYPE_MAPID get_mapToId(const std::string &key) const;
    bool has_mapToId(const std::string &key) const;
protected:
    std::vector<CatchChallenger::CommonMap> mapList;
    catchchallenger_datapack_map<uint8_t,TypeExtra> typeExtra;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_MONSTER,MonsterExtra> monsterExtra;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_MONSTER,MonsterExtra::Buff> monsterBuffsExtra;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_SKILL,MonsterExtra::Skill> monsterSkillsExtra;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_ITEM,ItemExtra> itemsExtra;
    catchchallenger_datapack_map<std::string,ReputationExtra> reputationExtra;
    catchchallenger_datapack_map<std::string,uint8_t> reputationNameToId;//Player_private_and_public_informations, catchchallenger_datapack_map<uint8_t,PlayerReputation> reputation;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_ITEM,uint8_t> itemToPlants;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_QUEST,QuestExtra> questsExtra;
    catchchallenger_datapack_map<std::string,CATCHCHALLENGER_TYPE_QUEST> questsPathToId;
    catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_MAPID,catchchallenger_datapack_map<std::pair<uint8_t,uint8_t>,CatchChallenger::Bot>> mapBots;
    //catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_MAPID,catchchallenger_datapack_map<CATCHCHALLENGER_TYPE_BOTID,BotFightExtra>> botFightsExtra;-> load ondemand with map
    catchchallenger_datapack_map<std::string,ZoneExtra> zonesExtra;
    catchchallenger_datapack_map<std::string,std::string/*relative to main datapack or base datapack*/> audioAmbiance;
    catchchallenger_datapack_map<uint32_t,ProfileText> profileTextList;
    catchchallenger_datapack_map<std::string,VisualCategory> visualCategories;
    std::string language;
    std::vector<std::string> skins;
    std::vector<std::string> mapIdToPath;
    catchchallenger_datapack_map<std::string,CATCHCHALLENGER_TYPE_MAPID> mapPathToId;//used into parseQuestsExtra()
    /*
    ///todo drop the full path and .tmx
    catchchallenger_datapack_map<std::string,CATCHCHALLENGER_TYPE_MAPID> fullMapPathToId;
    catchchallenger_datapack_map<std::string,catchchallenger_datapack_map<std::pair<uint8_t,uint8_t>,CATCHCHALLENGER_TYPE_ITEM> > itemOnMap;
    catchchallenger_datapack_map<std::string,catchchallenger_datapack_map<std::pair<uint8_t,uint8_t>,CATCHCHALLENGER_TYPE_ITEM> > plantOnMap;
    catchchallenger_datapack_map<uint16_t,PlantIndexContent> plantIndexOfOnMap;*/
public:
    bool isParsingDatapack() const;
    std::string getDatapackPath() const;
    std::string getMainDatapackPath() const;
    std::string getSubDatapackPath() const;
    /* cacheHash*: the last hash VERIFIED on disk (empty if none), to not hash again an untouched datapack.
     * Return false when the datapack on disk is not the one announced by the server (checksum error emitted):
     * then nothing is parsed and the caller must not store the hash */
    bool parseDatapack(const std::string &datapackPath, const std::string &cacheHash=std::string(), const std::string &language="en");
    bool parseDatapackMainSub(const std::string &mainDatapackCode, const std::string &subDatapackCode, const std::string &cacheHashMain=std::string(), const std::string &cacheHashSub=std::string());
    //Empty when this datapack can be loaded, otherwise the reason, phrased for the
    //player. The engine loaders abort() deep inside on a datapack that is absent or
    //half copied ("no item name loaded", "No file map to list"), which kills the
    //client with a core dump and tells the player nothing. Both front-ends call this
    //BEFORE handing a LOCAL datapack to the engine, and show the reason instead.
    static std::string datapackProblem(const std::string &datapackPath);
    static CCColor namedColorToCCColor(const std::string &str,bool *ok);
    static std::vector<std::string> listFolderNotRecursive(const std::string& folder,const std::string& suffix);
    const CatchChallenger::CommonMap &getMap(const CATCHCHALLENGER_TYPE_MAPID &mapIndex);
    const std::vector<CatchChallenger::CommonMap> &get_mapList() const;

    bool canGoTo(const CatchChallenger::Direction &direction,const CATCHCHALLENGER_TYPE_MAPID &mapIndex,const COORD_TYPE &x,const COORD_TYPE &y,const bool &checkCollision, const bool &allowTeleport=true);
    bool teleport(CATCHCHALLENGER_TYPE_MAPID &mapIndex, COORD_TYPE &x, COORD_TYPE &y);
    bool move(const CatchChallenger::Direction &direction, CATCHCHALLENGER_TYPE_MAPID &mapIndex, COORD_TYPE &x, COORD_TYPE &y, const bool &checkCollision, const bool &allowTeleport=true);
    bool moveWithoutTeleport(const CatchChallenger::Direction &direction, CATCHCHALLENGER_TYPE_MAPID &mapIndex, COORD_TYPE &x, COORD_TYPE &y, const bool &checkCollision, const bool &allowTeleport=true);
protected:
    bool inProgress;
    std::string datapackPath;
    std::string mainDatapackCode;
    std::string subDatapackCode;
    static std::string text_DATAPACK_BASE_PATH_MAPMAIN;
    static std::string text_DATAPACK_BASE_PATH_MAPSUB;

    //virtual void parsePlantsExtra();
    virtual void parseItemsExtra();
    //virtual void parseMonstersExtra();
    //virtual void parseBuffExtra();
private:
    virtual void emitdatapackParsed() = 0;
    virtual void emitdatapackParsedMainSub() = 0;
    virtual void emitdatapackChecksumError() = 0;
    virtual void parseTopLib() = 0;
    virtual std::string getLanguage() = 0;
private:
    void parseMaps();
    void parseVisualCategory();
    void parseTypesExtra();
    void parseSkillsExtra();
    void parseQuestsExtra();
    void parseQuestsText();
    void parseSkins();
    //void parseBotFightsExtra();-> load ondemand with map
    void parseAudioAmbiance();
    void parseZoneExtra();
    void parseReputationExtra();
    void parseProfileText();
};

#endif // DATAPACKCLIENTLOADER_H
