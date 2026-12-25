#ifndef CATCHCHALLENGER_CLI_BOTCHAT_H
#define CATCHCHALLENGER_CLI_BOTCHAT_H

#include <string>
#include <stdint.h>

namespace CatchChallenger {

/// \brief what a bot says, chosen by code at runtime: no LLM, no network
class BotChat
{
public:
    /// \param variant any number, picks one of the equivalent answers
    static std::string reply(const std::string &text,const std::string &pseudo,const uint32_t &variant);
    static std::string idleTalk(const uint32_t &variant);
    static bool contains(const std::string &text,const std::string &lowerCaseWord);
};

}

#endif // CATCHCHALLENGER_CLI_BOTCHAT_H
