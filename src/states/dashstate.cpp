#include "dashstate.h"
#include "widget.h"
#include "statemachine.h"
#include "heromotion.h"
#include "phasedtimeline.h"

DashState::DashState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&DashState::onMouseEvent);
    movie->setCacheMode(QMovie::CacheAll);
    timeline = PhasedTimeline::find(movie->fileName());
    ticker = new QTimer(this);
    ticker->setInterval(10);
    connect(ticker, &QTimer::timeout, this, &DashState::tick);
}

DashState::~DashState() = default;

void DashState::enter()
{
    HeroMotion *motion = widget->motionCore();
    // Re-entering for a sprint / skid after a jump or attack is silent;
    // only an actual dash plays hero_dash + the grunt.
    if (motion && motion->dashing())
        widget->playActionSound(name);
    segment.clear();
    State::enter();
    movie->setPaused(true);
    tick();
    ticker->start();
}

void DashState::exit()
{
    ticker->stop();
    State::exit();
}

void DashState::tick()
{
    if (stateMachine->getCurrentState() != this) {
        ticker->stop();
        return;
    }
    HeroMotion *m = widget->motionCore();
    QString want;
    if (m->dashing())
        want = QStringLiteral("dash");                 // HeroController: "Dash"
    else if (m->skidding())
        want = QStringLiteral("skid");                 // Skid End 1 -> Skid End 2
    else if (m->sprinting() && m->grounded())
        want = QStringLiteral("sprint");               // Ground Sprint: "Sprint"
    else if (m->airSprinting() || (m->sprinting() && m->inAir()))
        want = QStringLiteral("sprint_air");           // Air Sprint -> Air Sprint Loop
    if (want.isEmpty() || !timeline || !timeline->has(want)) {
        ticker->stop();
        widget->returnToRest();
        return;
    }
    if (want != segment) {
        segment = want;
        segmentClock.start();
    }
    const int frame = timeline->frameAt(segment, segmentClock.elapsed());
    if (movie->currentFrameNumber() != frame)
        movie->jumpToFrame(frame);
}

void DashState::onMouseEvent(QMouseEvent *event, QPoint mousePoint,  int eventType)
{
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);
}
