#include "wallstate.h"
#include "widget.h"
#include "statemachine.h"
#include "heromotion.h"
#include "phasedtimeline.h"

WallState::WallState(QString name, QMovie *movie, Widget *widget, StateMachine *stateMachine)
    : State(name, movie, widget, stateMachine)
{
    movie->setCacheMode(QMovie::CacheAll);
    timeline = PhasedTimeline::find(movie->fileName());
    ticker = new QTimer(this);
    ticker->setInterval(10);
    connect(ticker, &QTimer::timeout, this, &WallState::tick);
}

WallState::~WallState() = default;

void WallState::enter()
{
    segment.clear();
    faceWall = false;
    State::enter();
    movie->setPaused(true);
    tick();
    if (stateMachine->getCurrentState() == this)
        ticker->start();
}

void WallState::exit()
{
    ticker->stop();
    segment.clear();
    State::exit();
}

void WallState::tick()
{
    if (stateMachine->getCurrentState() != this || !timeline) {
        ticker->stop();
        return;
    }
    HeroMotion *m = widget->motionCore();
    QString want;
    if (m->mantling()) {
        want = QStringLiteral("mantle");
    } else if ((segment == QStringLiteral("mantle") || segment == QStringLiteral("mantle_land")) && m->grounded()) {
        want = QStringLiteral("mantle_land");      // Mantle FSM "Land" on the ledge
    } else if (m->wallSide() != 0) {
        want = m->climbing() ? QStringLiteral("climb")
             : m->wallHolding() ? QStringLiteral("cling") : QStringLiteral("slide");
    } else {
        ticker->stop();
        segment.clear();
        widget->returnToRest();
        return;
    }
    if (want != segment) {
        segment = want;
        segmentClock.start();
    }
    // Every wall pose keeps the direction she climbs in (holding still on
    // the wall must not turn her round).
    faceWall = true;
    bool finished = false;
    const int frame = timeline->frameAt(segment, segmentClock.elapsed(), &finished);
    if (segment == QStringLiteral("mantle_land") && (finished || m->runningOnGround())) {
        ticker->stop();
        segment.clear();
        widget->returnToRest();
        return;
    }
    if (movie->currentFrameNumber() != frame)
        movie->jumpToFrame(frame);
    else
        widget->paintSprite();   // facing may change without a new frame
}
