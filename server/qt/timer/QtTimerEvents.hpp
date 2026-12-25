#ifndef QTTIMEREVENTS_H
#define QTTIMEREVENTS_H

#include <QTimer>
#include <cstdint>

class QtTimerEvents : public QObject
{
    Q_OBJECT
public:
    QtTimerEvents(const int &cycle/*ms*/,const int &firstStart/*ms*/,const uint8_t &event,const uint8_t &value);
private:
    const int cycle;
    const uint8_t event;
    const uint8_t value;
    QTimer timer;
private:
    void timerFinish();
};

#endif // QTTIMEREVENTS_H
