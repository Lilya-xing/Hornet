#ifndef JUMPSTATE_H
#define JUMPSTATE_H

#include "state.h"
#include <QElapsedTimer>
#include <QJsonObject>
#include <QVector>

// Airborne visual.  The GIF is a rise/fall/land timeline rendered from the
// game clips (see tools/build_pet_sprites.py); this state picks frames from
// the matching segment according to HeroMotion's vertical velocity, so the
// pose always agrees with the physics instead of a fixed tween.
class JumpState : public State
{
    Q_OBJECT
public:
    JumpState(QString name,QMovie*movie,Widget *widget,StateMachine *stateMachine);
    virtual ~JumpState();
    void enter()override;
    void exit()override;
    bool landing() const { return mode == Land; }
private:
    enum Mode { Rise, Fall, Land };
    void tick();
    void showTime(int ms);
    QElapsedTimer clock;
    QJsonObject timing;
    QVector<int> frameStarts;
    void phasedTick(class HeroMotion *motion);
    // Double jump: the whole "Double Jump" clip (wings + flip) at its own
    // rate, then "Fall" (looping) and "Land" -- see action-timelines.json.
    const class PhasedTimeline *phased = nullptr;
    Mode mode = Rise;
    int duration = 0;
    int riseStart = 0, riseEnd = 0, fallStart = 0, landStart = 0;
};

#endif // JUMPSTATE_H
