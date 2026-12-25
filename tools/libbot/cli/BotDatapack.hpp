#ifndef CATCHCHALLENGER_CLI_BOTDATAPACK_H
#define CATCHCHALLENGER_CLI_BOTDATAPACK_H

#include <string>
#include <vector>

#include "../../../general/base/CommonMap/CommonMap.hpp"

namespace CatchChallenger {

/** \brief Where the bots take the datapack from: parsed for them, or already
 * loaded by the client hosting them. The load functions are idempotent. */
class BotDatapack
{
public:
    virtual ~BotDatapack() {}
    virtual bool loadBase(const std::string &datapackPath) = 0;
    virtual bool loadMainSub(const std::string &mainCode,const std::string &subCode) = 0;
    /// \brief indexed exactly like the server's map list, NULL until loaded
    virtual const std::vector<CommonMap> *mapList() const = 0;
    virtual const std::string &lastError() const = 0;
};

}

#endif // CATCHCHALLENGER_CLI_BOTDATAPACK_H
