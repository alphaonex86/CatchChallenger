#include "DictionaryLogin.hpp"
#include <iostream>

using namespace CatchChallenger;

std::vector<uint8_t> DictionaryLogin::dictionary_reputation_database_to_internal;//255 == not found
std::vector<uint8_t> DictionaryLogin::dictionary_skin_database_to_internal;//255 == not found
std::vector<uint8_t> DictionaryLogin::dictionary_starter_database_to_internal;//255 == not found
#ifndef CATCHCHALLENGER_CLASS_ONLYGAMESERVER
std::vector<uint8_t> DictionaryLogin::dictionary_skin_internal_to_database;
std::vector<uint8_t> DictionaryLogin::dictionary_starter_internal_to_database;
#endif

uint8_t DictionaryLogin::skinIdOrFirst(const uint32_t &databaseId)
{
    if(databaseId>=dictionary_skin_database_to_internal.size() || dictionary_skin_database_to_internal.at(databaseId)==255)
    {
        std::cerr << "skin " << databaseId << " of the database is not into the datapack, replaced by the first one" << std::endl;
        return 0;
    }
    return dictionary_skin_database_to_internal.at(databaseId);
}
