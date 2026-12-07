#include "defencestate.h"

#include"widget.h"
#include"statemachine.h"
DefenceState::DefenceState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&DefenceState::onMouseEvent);

    connect(movie, &QMovie::frameChanged, this, [this, movie](int frameNumber) {
        if (clockDriven || frameNumber != movie->frameCount() - 1)
            return;
        const int delay = qMax(1, movie->nextFrameDelay());
        movie->setPaused(true);
        QTimer::singleShot(delay, this, [this] {
            if (this->stateMachine->getCurrentState() == this)
                this->widget->returnToRest();
        });
    });
}

DefenceState::~DefenceState() = default;

void DefenceState::enter()
{
    widget->playActionSound(name);
    // Parry stance holds Hornet in place; gravity still applies in the air.
    widget->beginActionMotion(name);
    State::enter();
    clockDriven = true;
    startClockPlayback();
}

void DefenceState::exit()
{
    widget->endActionMotion(name);
    State::exit();
}

void DefenceState::onMouseEvent(QMouseEvent *event, QPoint mousePoint, int eventType)
{
    //如果状态机不处于本状态则不管
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);

    if(eventType==State::MY_MOUSE_PRESS&&event->button()== Qt::LeftButton)
        stateMachine->changeState(widget->backState);//反击
}
