#ifndef LWALLSTATE_H
#define LWALLSTATE_H

#include "state.h"

// Wall cling / scramble visual (wall on Hornet's left).  The source
// wall_scramble clip loops while climbing and holds a frame while sliding.
class LWallState : public State
{
    Q_OBJECT
public:
    LWallState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine);
    virtual~LWallState();
    void  enter()override;
    void setClimbing(bool climbing);
protected slots:
    void onMouseEvent(QMouseEvent*event,QPoint mousePoint,int eventType)override;
};

#endif
