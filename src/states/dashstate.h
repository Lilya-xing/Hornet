#ifndef DASHSTATE_H
#define DASHSTATE_H

#include "state.h"
#include <QElapsedTimer>
#include <QString>

class PhasedTimeline;

// Dash and its Sprint FSM follow-ups.  The GIF holds the game's clips as
// segments (Dash, Skid End 1+2, Sprint, Sprint Air + Loop); the shown clip
// follows HeroMotion -- dashing, skidding, ground sprint, air sprint -- and
// control returns to the resting pose as soon as none of them applies.
class DashState : public State
{
    Q_OBJECT
public:
    DashState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine);
    virtual~DashState();
    void  enter()override;
    void  exit()override;
protected slots:
    void onMouseEvent(QMouseEvent*event,QPoint mousePoint,int eventType)override;
private:
    void tick();
    const PhasedTimeline *timeline = nullptr;
    QTimer *ticker = nullptr;
    QElapsedTimer segmentClock;
    QString segment;
};

#endif // DASHSTATE_H
