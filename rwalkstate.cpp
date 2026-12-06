#include "rwalkstate.h"
#include"widget.h"
#include"statemachine.h"

// Run visual.  HeroMotion moves Hornet at the game's RUN_SPEED (or sprint
// speed); this state only plays the run clip, faster while sprinting.
RWalkState::RWalkState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&RWalkState::onMouseEvent);
}

RWalkState::~RWalkState() = default;

void RWalkState::enter()
{
    widget->setFacingLeft(false);
    State::enter();
}

void RWalkState::onMouseEvent(QMouseEvent *event, QPoint mousePoint, int eventType)
{
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);
    // While Hornet is being dragged the run clip follows the drag direction.
    if(eventType==State::MY_MOUSE_MOVE){
        const int target=(event->globalPosition().toPoint() - mousePoint).x();
        if(widget->pos().x()>target)
            stateMachine->changeState(widget->lwalkState);
    }
}
