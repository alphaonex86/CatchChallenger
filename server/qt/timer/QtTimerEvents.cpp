#include "QtTimerEvents.hpp"
#include "../../base/Client.hpp"

QtTimerEvents::QtTimerEvents(const int &cycle, const int &firstStart, const uint8_t &event, const uint8_t &value) :
    cycle(cycle),
    event(event),
    value(value)
{
    if(!connect(&timer,&QTimer::timeout,this,&QtTimerEvents::timerFinish))
        abort();
    timer.setTimerType(Qt::PreciseTimer);//the default type drift of up to 5%
    timer.start(firstStart);
}

void QtTimerEvents::timerFinish()
{
    if(timer.interval()!=cycle)
        timer.start(cycle);
    CatchChallenger::Client::setEvent(event,value);
}
