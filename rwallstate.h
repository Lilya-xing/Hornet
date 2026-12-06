#ifndef RWALLSTATE_H
#define RWALLSTATE_H

#include "state.h"

// Wall cling / scramble visual (wall on Hornet's right).  The source
// wall_scramble clip loops while climbing and holds a frame while sliding.
class RWallState : public State
{
    Q_OBJECT
public:
    RWallState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine);
    virtual~RWallState();
    void  enter()override;
    void setClimbing(bool climbing);
protected slots:
    void onMouseEvent(QMouseEvent*event,QPoint mousePoint,int eventType)override;
};

#endif
