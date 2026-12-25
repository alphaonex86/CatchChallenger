#include "BaseServer.hpp"
#include <iostream>
#include "../GlobalServerData.hpp"
#include "../DictionaryServer.hpp"
#include "../Client.hpp"
#include "../MapManagement/MapVisibilityAlgorithm.hpp"
#include "../../general/base/CommonSettingsCommon.hpp"
#include "../../general/base/CommonSettingsServer.hpp"
#include "../../general/base/CommonDatapack.hpp"
#include "../../general/base/CommonDatapackServerSpec.hpp"
#include "../../general/base/Version.hpp"
#include "../../general/hps_quiet.hpp"
#include <fstream>
#ifdef CATCHCHALLENGER_BENCHMARK
#include "../../../benchmark/BenchProbe.hpp"
#endif

using namespace CatchChallenger;

void BaseServer::preload_1_the_data()
{
    std::cout << "Preload data for server version " << CatchChallenger::Version::str << std::endl;
    #ifdef CATCHCHALLENGER_BENCHMARK
    //benchmarkserversave: the datapack load (XML or cache/flash) in us
    const uint64_t benchLoadStartUs=CatchChallenger::benchProbeWallUs();
    uint64_t benchLoadedUs=0;
    bool benchFromXml=false;
    #endif

    if(dataLoaded)
        return;
    dataLoaded=true;
    preload_industries_call=false;
    GlobalServerData::serverPrivateVariables.stopIt=false;
    preload_2_sync_the_randomData();

    std::cout << "Datapack, base: " << GlobalServerData::serverSettings.datapack_basePath
              << std::endl;
    preload_3_sync_the_ddos();
    preload_4_sync_randomBlock();

    //load from cache here
    #ifdef CATCHCHALLENGER_CACHE_HPS
    #ifdef CATCHCHALLENGER_NOXML
    if(in_file==nullptr && !loadFromMemory)
    {
        std::cerr << "CATCHCHALLENGER_NOXML defined but no binary cache (datapack-cache.bin) available (abort)" << std::endl;
        abort();
    }
    #endif
    if(in_file!=nullptr || loadFromMemory)
    {
        size_t lastSize=serialBuffer->tellg();
        {
            const uint64_t &now = msFrom1970();
            *serialBuffer >> CommonDatapack::commonDatapack;
            if(CommonDatapack::commonDatapack.get_monstersCollision().empty())
            {
                std::cerr << "CommonDatapack::commonDatapack.monstersCollision.empty() (abort)" << std::endl;
                abort();
            }
            std::cout << "commonDatapack size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
            *serialBuffer >> CommonDatapackServerSpec::commonDatapackServerSpec;
            std::cout << "commonDatapackServerSpec size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
            const uint64_t &after = msFrom1970();
            std::cout << "Loaded the common datapack into " << (after-now) << "ms" << std::endl;
        }
        timeDatapack = msFrom1970();
        const uint64_t &now = msFrom1970();

        *serialBuffer >> GlobalServerData::serverPrivateVariables.randomData;
        //a cache written by a build with another ring size (the ESP32 flash data comes from
        //the host stage1): the ring code indexes up to this build's size, regenerate it
        if(GlobalServerData::serverPrivateVariables.randomData.size()!=CATCHCHALLENGER_SERVER_RANDOM_INTERNAL_SIZE)
            preload_4_sync_randomBlock();
        std::cout << "randomData size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        *serialBuffer >> GlobalServerData::serverPrivateVariables.events;
        std::cout << "events size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        *serialBuffer >> CommonSettingsCommon::commonSettingsCommon.datapackHashBase;
        *serialBuffer >> CommonSettingsServer::commonSettingsServer.datapackHashServerMain;
        *serialBuffer >> CommonSettingsServer::commonSettingsServer.datapackHashServerSub;
        std::cout << "hash size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        // The 3 per-file datapack hash caches are present in the stream only when
        // the writer was NOT ONLYBYMIRROR. The on-disk datapack-cache.bin is
        // written by stage1 (no ONLYBYMIRROR) so it DOES carry them. The
        // datapack-cpp blob in flash (CATCHCHALLENGER_DATAPACK_CPP) is emitted to
        // match the firmware reader, which is ALWAYS ONLYBYMIRROR, so it does NOT
        // carry them — skip them here for the cpp-data path regardless of this
        // build's own ONLYBYMIRROR setting, else every later field (including
        // flat_map_list) shifts by 3 and the map list reads back empty.
        #if !defined(CATCHCHALLENGER_SERVER_DATAPACK_ONLYBYMIRROR) && !defined(CATCHCHALLENGER_DATAPACK_CPP)
        *serialBuffer >> BaseServerMasterSendDatapack::datapack_file_hash_cache_base;
        std::cout << "datapack_file_hash_cache_base size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        *serialBuffer >> Client::datapack_file_hash_cache_main;
        std::cout << "datapack_file_hash_cache_main size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        *serialBuffer >> Client::datapack_file_hash_cache_sub;
        std::cout << "datapack_file_hash_cache_sub size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        #endif
        *serialBuffer >> GlobalServerData::serverPrivateVariables.skinList;
        std::cout << "skinList size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();
        *serialBuffer >> GlobalServerData::serverPrivateVariables.monsterDrops;
        std::cout << "monsterDrops size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();

        *serialBuffer >> MapVisibilityAlgorithm::flat_map_list;

        std::cout << "map size: " << ((int32_t)serialBuffer->tellg()-(int32_t)lastSize) << "B" << std::endl;lastSize=serialBuffer->tellg();

        const uint64_t &after = msFrom1970();
        std::cout << "Loaded map and other " << (after-now) << "ms" << std::endl;
        #ifdef CATCHCHALLENGER_BENCHMARK
        benchLoadedUs=CatchChallenger::benchProbeWallUs();
        #endif

        //baseServerMasterSendDatapack.load(GlobalServerData::serverSettings.datapack_basePath);
        BaseServerMasterSendDatapack::skinList=GlobalServerData::serverPrivateVariables.skinList;

        // Set runtime datapack folder paths (normally done in preload_6_sync_the_datapack
        // which is skipped in cache load mode). These depend only on settings, not parsed datapack.
        GlobalServerData::serverPrivateVariables.mainDatapackFolder=
                GlobalServerData::serverSettings.datapack_basePath+
                "map/main/"+
                CommonSettingsServer::commonSettingsServer.mainDatapackCode+
                "/";
        if(CommonSettingsServer::commonSettingsServer.subDatapackCode.size()>0)
        {
            GlobalServerData::serverPrivateVariables.subDatapackFolder=
                    GlobalServerData::serverSettings.datapack_basePath+
                    "map/main/"+
                    CommonSettingsServer::commonSettingsServer.mainDatapackCode+
                    "/sub/"+
                    CommonSettingsServer::commonSettingsServer.subDatapackCode+
                    "/";
        }

        in_file=nullptr;
    }
    else
    #endif
    {
        #ifndef CATCHCHALLENGER_NOXML
        {
            const uint64_t &now = msFrom1970();
            CommonDatapack::commonDatapack.parseDatapack(GlobalServerData::serverSettings.datapack_basePath);
            const uint64_t &after = msFrom1970();
            std::cout << "Loaded the common datapack into " << (after-now) << "ms" << std::endl;
        }
        timeDatapack = msFrom1970();
        const uint64_t &now = msFrom1970();
        preload_6_sync_the_datapack();
        preload_7_sync_the_skin();
        preload_8_sync_monsters_drops();
        preload_zone();
        preload_9_sync_the_map();
        //mapPathToId is cleared later at step 15 (preload_15_async_map_semi_after_db_id), after step 12 uses it
        const uint64_t &after = msFrom1970();
        std::cout << "Loaded map and other " << (after-now) << "ms" << std::endl;
        #ifdef CATCHCHALLENGER_BENCHMARK
        benchLoadedUs=CatchChallenger::benchProbeWallUs();
        benchFromXml=true;
        #endif
        baseServerMasterSendDatapack.load(GlobalServerData::serverSettings.datapack_basePath);//skinList
        #else
        std::cerr << "CATCHCHALLENGER_NOXML defined but no binary cache available in non-cache path (abort)" << std::endl;
        abort();
        #endif
        #ifdef CATCHCHALLENGER_CACHE_HPS
        #ifndef CATCHCHALLENGER_NOXML
        if(out_file!=nullptr)
        {
            size_t lastSize=0;
            hps::to_stream(CommonDatapack::commonDatapack, *out_file);
            std::cout << "commonDatapack size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(CommonDatapackServerSpec::commonDatapackServerSpec, *out_file);
            std::cout << "commonDatapackServerSpec size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(GlobalServerData::serverPrivateVariables.randomData, *out_file);
            std::cout << "randomData size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(GlobalServerData::serverPrivateVariables.events, *out_file);
            std::cout << "events size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(CommonSettingsCommon::commonSettingsCommon.datapackHashBase, *out_file);
            hps::to_stream(CommonSettingsServer::commonSettingsServer.datapackHashServerMain, *out_file);
            hps::to_stream(CommonSettingsServer::commonSettingsServer.datapackHashServerSub, *out_file);
            std::cout << "hash size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            #ifndef CATCHCHALLENGER_SERVER_DATAPACK_ONLYBYMIRROR
            hps::to_stream(BaseServerMasterSendDatapack::datapack_file_hash_cache_base, *out_file);
            std::cout << "datapack_file_hash_cache_base size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(Client::datapack_file_hash_cache_main, *out_file);
            std::cout << "datapack_file_hash_cache_main size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(Client::datapack_file_hash_cache_sub, *out_file);
            std::cout << "datapack_file_hash_cache_sub size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            #endif
            hps::to_stream(GlobalServerData::serverPrivateVariables.skinList, *out_file);
            std::cout << "other data size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
            hps::to_stream(GlobalServerData::serverPrivateVariables.monsterDrops, *out_file);
            std::cout << "monsterDrops size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();

            hps::to_stream(MapVisibilityAlgorithm::flat_map_list, *out_file);
            std::cout << "map size: " << ((uint32_t)out_file->tellp()-(uint32_t)lastSize) << "B" << std::endl;lastSize=out_file->tellp();
        }
        #endif // CATCHCHALLENGER_NOXML
        #endif // CATCHCHALLENGER_CACHE_HPS
    }

    //after the 2 load ways: it start the timers and depend of the clock, not of the cache
    preload_5_sync_the_events();

    #ifdef CATCHCHALLENGER_BENCHMARK
    {
        //benchmarkserversave: serialise the same data as the HPS cache into
        //memory -- CatchChallenger's own work, no disk -- the same code on
        //every platform (fileless ESP32 included)
        std::string cache;
        const uint64_t serialiseStartUs=CatchChallenger::benchProbeWallUs();
        {
            hps::StringOutputBuffer out(cache);
            out << CommonDatapack::commonDatapack;
            out << CommonDatapackServerSpec::commonDatapackServerSpec;
            out << GlobalServerData::serverPrivateVariables.randomData;
            out << GlobalServerData::serverPrivateVariables.events;
            out << CommonSettingsCommon::commonSettingsCommon.datapackHashBase;
            out << CommonSettingsServer::commonSettingsServer.datapackHashServerMain;
            out << CommonSettingsServer::commonSettingsServer.datapackHashServerSub;
            out << GlobalServerData::serverPrivateVariables.skinList;
            out << GlobalServerData::serverPrivateVariables.monsterDrops;
            out << MapVisibilityAlgorithm::flat_map_list;
            out.flush();
        }
        const uint64_t serialisedUs=CatchChallenger::benchProbeWallUs();
        if(benchFromXml)
        {
            std::cout << "BENCH load_xml_us=" << (benchLoadedUs-benchLoadStartUs) << std::endl;
            //what a warm boot does with the cache, from memory: parse it back
            //(the big structures into scratch copies; the small ones are read
            //over the live ones, with the very values they already hold)
            CommonDatapack scratchDatapack;
            CommonDatapackServerSpec scratchServerSpec;
            std::vector<MapVisibilityAlgorithm> scratchMaps;
            const uint64_t parseStartUs=CatchChallenger::benchProbeWallUs();
            {
                hps::StringInputBuffer in(cache);
                in >> scratchDatapack;
                in >> scratchServerSpec;
                in >> GlobalServerData::serverPrivateVariables.randomData;
                in >> GlobalServerData::serverPrivateVariables.events;
                in >> CommonSettingsCommon::commonSettingsCommon.datapackHashBase;
                in >> CommonSettingsServer::commonSettingsServer.datapackHashServerMain;
                in >> CommonSettingsServer::commonSettingsServer.datapackHashServerSub;
                in >> GlobalServerData::serverPrivateVariables.skinList;
                in >> GlobalServerData::serverPrivateVariables.monsterDrops;
                in >> scratchMaps;
            }
            std::cout << "BENCH cache_load_us=" << (CatchChallenger::benchProbeWallUs()-parseStartUs) << std::endl;
        }
        else
            std::cout << "BENCH cache_load_us=" << (benchLoadedUs-benchLoadStartUs) << std::endl;
        std::cout << "BENCH cache_serialize_us=" << (serialisedUs-serialiseStartUs) << std::endl;
        std::cout << "BENCH cache_serialize_bytes=" << cache.size() << std::endl;
    }
    #endif

    /* Both load paths (binary cache and datapack parsing) converge here with
     * the map list, its border offsets and the datapack final: precompute the
     * border maps each map can see into, and the view rectangle from the
     * datapack zoom. Neither is serialised into the cache: 6 bytes by
     * neighbour, and rebuilding is a walk of the map list.
     * ONLY for "network": these two are read by min_network() and by
     * otherPlayerIsInRange() in that mode alone, so the two map wide
     * algorithms must not pay the walk of the map list nor the vector of
     * neighbours it allocates by map. */
    if(GlobalServerData::serverSettings.mapVisibility.minimize==
       GameServerSettings::MapVisibility::Minimize_Network)
    {
        MapVisibilityAlgorithm::resolveNeighbours();
        MapVisibilityAlgorithm::resolveViewRange(CommonDatapack::commonDatapack.get_layersOptions().zoom);
        std::cout << "Visibility: view range " << std::to_string(MapVisibilityAlgorithm::view_x) << "x"
                  << std::to_string(MapVisibilityAlgorithm::view_y) << " tiles around the player (datapack zoom "
                  << std::to_string(CommonDatapack::commonDatapack.get_layersOptions().zoom) << ")" << std::endl;
    }

    preload_10_sync_the_gift();
    preload_11_sync_the_players();
    preload_12_async_dictionary_map();

    /*
     * Load order:
    preload_pointOnMap_sql();
    preload_map_semi_after_db_id();
    preload_zone_sql();

    if(GlobalServerData::serverSettings.automatic_account_creation)
        load_account_max_id();
    else if(CommonSettingsCommon::commonSettingsCommon.max_character)
        load_character_max_id();
    else
        BaseServerMasterLoadDictionary::load(&GlobalServerData::serverPrivateVariables.db);

    load_sql_monsters_max_id();
    load_clan_max_id();
    preload_industries();
    */
}
