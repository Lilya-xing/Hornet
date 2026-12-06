#include "rwallstate.h"
#include"widget.h"
#include"statemachine.h"

RWallState::RWallState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&RWallState::onMouseEvent);
}

RWallState::~RWallState() = default;

void RWallState::enter()
{
    State::enter();
}

void RWallState::setClimbing(bool climbing)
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

void RWallState::onMouseEvent(QMouseEvent *event, QPoint mousePoint, int eventType)
{
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);
    if(eventType==State::MY_MOUSE_MOVE){
        const int target=(event->globalPosition().toPoint() - mousePoint).x();
        if(widget->pos().x()>target)
            stateMachine->changeState(widget->lwalkState);
    }
}
