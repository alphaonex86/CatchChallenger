#include "BotChat.hpp"

#include <cctype>

using namespace CatchChallenger;

#define BOTCHAT_VARIANTS 3

struct BotChatRule
{
    const char *words;//lower case, separated by spaces
    const char *answers[BOTCHAT_VARIANTS];//%1 is the pseudo of the player
};

//first match wins: the greeting is last, "hi, where is the shop?" is a question
static const BotChatRule rules[]={
    {"trade swap",{"No trade for now, %1, I keep my team.","Maybe later, I like my monsters.","I have nothing to trade yet."}},
    {"fight battle duel",{"I train first, then we fight!","My team is tired, later %1.","You would win, let me level up."}},
    {"shop heal nurse",{"Look for the biggest building of the city.","Try the city, there is one near the center.","I was there a minute ago, in the city."}},
    {"where donde ou",{"I am lost too, %1!","Follow the path, you can't miss it.","Go to the next city and ask there."}},
    {"level team monster",{"I train into the grass.","My team is still small.","Not strong yet, but I work on it."}},
    {"bot robot",{"Yes, I am a bot. I walk, I fight and I talk a bit.","A bot, yes, but a friendly one.","Bot here! No secret."}},
    {"help ayuda aide",{"Walk into the grass to train your team.","Talk to people into the city, they know a lot.","Save your best skill for the strong ones."}},
    {"thanks thank gracias merci",{"You're welcome %1.","No problem!","Any time."}},
    {"bye adios ciao",{"Bye %1!","See you!","Good luck!"}},
    {"hola buenas",{"Hola %1!","Hola, que tal?","Buenas!"}},
    {"salut bonjour coucou",{"Salut %1!","Bonjour!","Salut, bon jeu!"}},
    {"hello hi hey yo",{"Hi %1!","Hello!","Hey %1, how is your team?"}}
};

static const char * const defaultAnswers[BOTCHAT_VARIANTS]={"Hmm, I don't know, %1.","If you say so!","Maybe, I was not looking."};
static const char * const questionAnswers[BOTCHAT_VARIANTS]={"Good question, %1.","I have no idea, sorry.","Ask me again when I am back from the grass."};
static const char * const idleTalks[]={
    "Anyone here?",
    "I need a stronger team.",
    "This grass is full of monsters.",
    "Off to the next city.",
    "Nice weather to walk.",
    "I nearly won that one!",
    "Who wants to explore?",
    "My feet hurt."
};

bool BotChat::contains(const std::string &text,const std::string &lowerCaseWord)
{
    //whole words only: "this" is not "hi"
    std::string word;
    size_t index=0;
    while(index<=text.size())
    {
        const char c=(index<text.size())?text.at(index):' ';
        if(isalnum(static_cast<unsigned char>(c))!=0)
            word+=static_cast<char>(tolower(static_cast<unsigned char>(c)));
        else
        {
            if(word==lowerCaseWord)
                return true;
            word.clear();
        }
        index++;
    }
    return false;
}

static bool matchOneWord(const std::string &text,const std::string &words)
{
    size_t start=0;
    while(start<words.size())
    {
        size_t end=words.find(' ',start);
        if(end==std::string::npos)
            end=words.size();
        if(BotChat::contains(text,words.substr(start,end-start)))
            return true;
        start=end+1;
    }
    return false;
}

static std::string withPseudo(std::string text,const std::string &pseudo)
{
    const size_t position=text.find("%1");
    if(position!=std::string::npos)
        text.replace(position,2,pseudo);
    return text;
}

std::string BotChat::reply(const std::string &text,const std::string &pseudo,const uint32_t &variant)
{
    size_t index=0;
    while(index<sizeof(rules)/sizeof(rules[0]))
    {
        if(matchOneWord(text,rules[index].words))
            return withPseudo(rules[index].answers[variant%BOTCHAT_VARIANTS],pseudo);
        index++;
    }
    if(text.find('?')!=std::string::npos)
        return withPseudo(questionAnswers[variant%BOTCHAT_VARIANTS],pseudo);
    return withPseudo(defaultAnswers[variant%BOTCHAT_VARIANTS],pseudo);
}

std::string BotChat::idleTalk(const uint32_t &variant)
{
    return idleTalks[variant%(sizeof(idleTalks)/sizeof(idleTalks[0]))];
}
