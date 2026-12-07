#include "lwalkstate.h"
#include"widget.h"
#include"statemachine.h"

// Run visual.  HeroMotion moves Hornet at the game's RUN_SPEED (or sprint
// speed); this state only plays the run clip, faster while sprinting.
LWalkState::LWalkState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&LWalkState::onMouseEvent);
}

LWalkState::~LWalkState() = default;

void LWalkState::enter()
{
    widget->setFacingLeft(true);
    State::enter();
}

void LWalkState::onMouseEvent(QMouseEvent *event, QPoint mousePoint, int eventType)
{
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);
    // While Hornet is being dragged the run clip follows the drag direction.
    if(eventType==State::MY_MOUSE_MOVE){
        const int target=(event->globalPosition().toPoint() - mousePoint).x();
        if(widget->pos().x()<target)
            stateMachine->changeState(widget->rwalkState);
    }
}
