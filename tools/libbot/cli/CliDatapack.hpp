#ifndef CATCHCHALLENGER_CLI_CLIDATAPACK_H
#define CATCHCHALLENGER_CLI_CLIDATAPACK_H

#include <string>
#include <vector>

#include "../../../client/libcatchchallenger/DatapackClientLoader.hpp"
#include "../../../general/base/GeneralType.hpp"
#include "BotDatapack.hpp"

/** \brief Qt-free DatapackClientLoader.
 *
 * DatapackClientLoader is abstract only through five hooks the GUI client uses
 * to emit Qt signals / build tilesets. A CLI client has nothing to notify and
 * no images to load, so they collapse to a flag and no-ops.
 */
class CliDatapackClientLoader : public DatapackClientLoader
{
public:
    CliDatapackClientLoader();
    ~CliDatapackClientLoader();
    bool checksumError() const;
private:
    void emitdatapackParsed() override;
    void emitdatapackParsedMainSub() override;
    void emitdatapackChecksumError() override;
    void parseTopLib() override;
    std::string getLanguage() override;
    bool mChecksumError;
};

/** \brief the datapack parsed for the bots.
 *
 * CommonDatapack / CommonDatapackServerSpec are singletons, so ONE object per
 * process, shared by all the bots: the datapack is parsed only once.
 */
class CliDatapack : public CatchChallenger::BotDatapack
{
public:
    CliDatapack();
    ~CliDatapack();
    /// \brief parse the base datapack (also fills CommonDatapack)
    bool loadBase(const std::string &datapackPath) override;
    /// \brief parse map/main/<mainCode>/ (+ sub) and CommonDatapackServerSpec
    bool loadMainSub(const std::string &mainCode,const std::string &subCode) override;
    /// \brief the parsed maps, indexed exactly like the server's map list.
    /// NULL until loadMainSub() succeeded. A moving bot needs it to know which
    /// neighbour tile is walkable BEFORE asking the server to walk there: the
    /// server kicks a client that requests an impossible move.
    const std::vector<CatchChallenger::CommonMap> *mapList() const override;
    const std::string &lastError() const override;
private:
    CliDatapackClientLoader *loader;
    bool baseLoaded;
    bool mainSubLoaded;
    std::string errorString;
};

#endif // CATCHCHALLENGER_CLI_CLIDATAPACK_H
