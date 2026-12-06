#include "jumpstate.h"
#include "widget.h"
#include "heromotion.h"
#include <QFile>
#include <QJsonDocument>
#include "phasedtimeline.h"
#include <algorithm>

JumpState::JumpState(QString name,QMovie *movie,Widget *widget,StateMachine *machine)
    : State(name,movie,widget,machine)
{
    movie->setCacheMode(QMovie::CacheAll);
    phased = PhasedTimeline::find(movie->fileName());
    if (phased && !phased->has(QStringLiteral("boost")))
        phased = nullptr;
    int total=0;
    for (int i=0; movie->jumpToFrame(i); ++i) {
        frameStarts.append(total);
        total+=movie->nextFrameDelay();
    }
    movie->jumpToFrame(0);
    QFile file(":/gifs/jump-timelines.json");
    if (file.open(QIODevice::ReadOnly))
        timing=QJsonDocument::fromJson(file.readAll()).object()[name].toObject();
    duration=timing["duration_ms"].toInt(total);
    landStart=timing["landing_ms"].toInt(duration*6/10);
    const int boost=timing["boost_ms"].toInt();
    const int apex=timing["apex_ms"].toInt(landStart*2/3);
    // jump1:        rise [0, apex)           fall [apex, landing)  land [landing, end)
    // double_jump:  rise [0, boost) boost [boost, landing-fall) fall ... land ...
    // The double-jump state starts at its boost segment (the first part is
    // the ordinary take-off already shown by jump1).
    const int singleFall=220;
    if (boost>0) {
        riseStart=boost;
        fallStart=qMax(boost+20, landStart-singleFall);
    } else {
        riseStart=0;
        fallStart=apex;
    }
    riseEnd=fallStart;
    delayTimer=new QTimer(this);
    delayTimer->setInterval(16);
    connect(delayTimer,&QTimer::timeout,this,&JumpState::tick);
}

JumpState::~JumpState() = default;

void JumpState::enter()
{
    HeroMotion *motion=widget->motionCore();
    // Entering while already falling (walked off a ledge, dropped after a
    // drag, an air attack finished) starts directly on the fall frames.
    mode=(motion && motion->vy()<0) ? Rise : Fall;
    if (phased)
        mode=Rise; // entered on the double jump itself: always the full clip
    movie->stop();
    emit enterState(this);
    clock.start();
    if (phased)
        phasedTick(motion);
    else
        showTime(mode==Rise ? riseStart : fallStart);
    delayTimer->start();
}

void JumpState::exit()
{
    if (delayTimer)
        delayTimer->stop();
    State::exit();
}

void JumpState::showTime(int t)
{
    if (frameStarts.isEmpty() || movie->frameCount()<=0)
        return;
    const auto it=std::upper_bound(frameStarts.begin(),frameStarts.end(),t);
    const int index=qBound(0,int(it-frameStarts.begin())-1,movie->frameCount()-1);
    if (movie->currentFrameNumber()!=index)
        movie->jumpToFrame(index);
}

void JumpState::tick()
{
    if (stateMachine->getCurrentState()!=this) {
        delayTimer->stop();
        return;
    }
    HeroMotion *motion=widget->motionCore();
    if (phased) {
        phasedTick(motion);
        return;
    }
    const int elapsed=int(clock.elapsed());
    if (mode==Land) {
        const int t=landStart+elapsed;
        if (t>=duration || motion->runningOnGround() || !motion->grounded()) {
            delayTimer->stop();
            widget->returnToRest();
            return;
        }
        showTime(t);
        return;
    }
    if (motion->grounded()) {
        // Moving on landing goes straight into the run, like the game's
        // land-to-run transition; standing still shows the landing clip.
        if (motion->runningOnGround()) {
            delayTimer->stop();
            widget->returnToRest();
            return;
        }
        mode=Land;
        clock.restart();
        showTime(landStart);
        return;
    }
    if (mode==Rise) {
        if (motion->vy()>=0) {
            mode=Fall;
            clock.restart();
            showTime(fallStart);
            return;
        }
        showTime(qMin(riseStart+elapsed, riseEnd-20));
    } else {
        // Hold the last falling pose for long falls (from a window to the Dock).
        showTime(qMin(fallStart+elapsed, landStart-20));
    }
}

void JumpState::phasedTick(HeroMotion *motion)
{
    const double elapsed=clock.elapsed();
    bool finished=false;
    int frame=0;
    if (mode==Rise) {
        // HeroAnimationController keeps "Double Jump" playing to its end;
        // only touching the ground cuts it short.
        frame=phased->frameAt(QStringLiteral("boost"), elapsed, &finished);
        if (motion->grounded()) {
            if (motion->runningOnGround()) {
                delayTimer->stop();
                widget->returnToRest();
                return;
            }
            mode=Land;
            clock.restart();
            frame=phased->frameAt(QStringLiteral("land"), 0);
        } else if (finished) {
            mode=Fall;
            clock.restart();
            frame=phased->frameAt(QStringLiteral("fall"), 0);
        }
    } else if (mode==Fall) {
        if (motion->grounded()) {
            if (motion->runningOnGround()) {
                delayTimer->stop();
                widget->returnToRest();
                return;
            }
            mode=Land;
            clock.restart();
            frame=phased->frameAt(QStringLiteral("land"), 0);
        } else {
            frame=phased->frameAt(QStringLiteral("fall"), elapsed);
        }
    } else {
        frame=phased->frameAt(QStringLiteral("land"), elapsed, &finished);
        if (finished || motion->runningOnGround() || !motion->grounded()) {
            delayTimer->stop();
            widget->returnToRest();
            return;
        }
    }
    if (movie->currentFrameNumber()!=frame)
        movie->jumpToFrame(frame);
}
