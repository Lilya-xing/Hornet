#include "lwallstate.h"
#include"widget.h"
#include"statemachine.h"

LWallState::LWallState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&LWallState::onMouseEvent);
}

LWallState::~LWallState() = default;

void LWallState::enter()
{
    State::enter();
}

void LWallState::setClimbing(bool climbing)
{
    if (movie->state() == QMovie::NotRunning) {
        movie->start();
    }
    // Sliding holds the grip pose (frame 1); climbing runs the scramble.
    if (!climbing && movie->currentFrameNumber() != 1) {
        movie->setPaused(true);
        movie->jumpToFrame(1);
    }
    movie->setPaused(!climbing);
}

void LWallState::onMouseEvent(QMouseEvent *event, QPoint mousePoint, int eventType)
{
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);
    if(eventType==State::MY_MOUSE_MOVE){
        const int target=(event->globalPosition().toPoint() - mousePoint).x();
        if(widget->pos().x()<target)
            stateMachine->changeState(widget->rwalkState);
    }
}
