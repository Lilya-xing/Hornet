#include "attackstate.h"
#include"widget.h"
#include"statemachine.h"
#include "heromotion.h"
#include "phasedtimeline.h"
#include "gameaudio.h"
#include <QDateTime>

AttackState::AttackState(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :State(name,movie,widget,stateMachine)
{
    connect(widget,&Widget::mouseEvent,this,&AttackState::onMouseEvent);
    timeline = PhasedTimeline::find(movie->fileName());
    if (timeline && timeline->steps.isEmpty())
        timeline = nullptr; // plain one-shot clip (e.g. charged slashes)
    if (timeline) {
        movie->setCacheMode(QMovie::CacheAll);
        ticker = new QTimer(this);
        ticker->setInterval(10);
        connect(ticker, &QTimer::timeout, this, &AttackState::phasedTick);
    }
    // Do not transition immediately on frameChanged(last): that signal is
    // emitted while the last slash frame is being painted. Pause on it for
    // its normal frame delay, then return to the resting pose (idle, run,
    // fall or wall) so the weapon trail stays visually connected.
    connect(movie, &QMovie::frameChanged, this, [this, movie](int frameNumber) {
        if (this->timeline || this->clockDriven) // timed elsewhere
            return;
        if (this->stateMachine->getCurrentState() != this || frameNumber != movie->frameCount() - 1)
            return;
        const int delay = qMax(1, movie->nextFrameDelay());
        movie->setPaused(true);
        QTimer::singleShot(delay, this, [this] {
            if (this->stateMachine->getCurrentState() == this)
                this->widget->returnToRest();
        });
    });
}

AttackState::~AttackState() = default;

qint64 AttackState::elapsedMs() const
{
    return QDateTime::currentMSecsSinceEpoch() - startedAt;
}

void AttackState::enter()
{
    startedAt = QDateTime::currentMSecsSinceEpoch();
    // Harpoon Dash FSM "Antic" plays its voice and needle sound at once.
    widget->playActionSound(name);
    widget->beginActionMotion(name);
    State::enter();
    clockDriven = false;
    if (name == QStringLiteral("needle_throw")) {
        movie->setPaused(true); // physicsTick drives both pose and displacement
    } else if (!timeline) {
        clockDriven = true;
        startClockPlayback();
    }
    if (timeline) {
        movie->setPaused(true);
        clock.start();
        step = 0;
        inTail = false;
        rootedForLanding = false;
        beginSegment(timeline->steps.value(0).segment, 0);
        phasedTick();
        ticker->start();
    }
}

void AttackState::exit()
{
    if (ticker)
        ticker->stop();
    widget->endActionMotion(name);
    State::exit();
}

void AttackState::beginSegment(const QString &name, double atMs)
{
    segment = name;
    segmentStart = atMs;
}

void AttackState::phasedTick()
{
    if (stateMachine->getCurrentState() != this) {
        ticker->stop();
        return;
    }
    HeroMotion *m = widget->motionCore();
    const double now = clock.elapsed();
    // FSM states: advance on each state's time, or when the motion program
    // released control (thrust ended by its timer or by hitting the floor).
    while (!inTail && step < timeline->steps.size()) {
        const PhasedTimeline::Step &st = timeline->steps[step];
        const double end = st.relative ? segmentStart + st.untilMs : st.untilMs;
        const bool done = st.untilRelease ? !m->programRunning() : now >= end;
        if (!done)
            break;
        const double at = st.untilRelease ? now : end;
        ++step;
        if (step < timeline->steps.size()) {
            const PhasedTimeline::Step &next = timeline->steps[step];
            beginSegment(next.segment, at);
            if (!next.sound.isEmpty()) {
                // Sounds that follow a landing (e.g. Shaman bind burst) and the
                // end of the bind loop that the burst stops.
                if (next.sound.contains(QStringLiteral("burst")))
                    widget->audioEngine()->stopAction(widget->audioActionFor(name));
                widget->audioEngine()->playAction(next.sound, false);
            }
            continue;
        }
        // Recovery: "Downspike Recovery Land" when the thrust reached the
        // floor (DOWNSPIKE_LAND_RECOVERY_TIME without control), otherwise
        // the aerial "Downspike Recovery" while falling.
        const QString tail = m->grounded() ? timeline->tailGround : timeline->tailAir;
        if (tail.isEmpty()) {
            if (m->programRunning()) {      // hold the pose until the move lands
                --step;
                break;
            }
            ticker->stop();
            widget->returnToRest();
            return;
        }
        inTail = true;
        beginSegment(tail, at);
        if (tail == timeline->tailGround && timeline->landRootMs > 0) {
            m->setRooted(true);
            rootedForLanding = true;
        }
    }
    // Landing during the aerial recovery switches to the landing clip -- but
    // only when that is a different clip (Shaman uses "BindCharge End" for
    // both, which must not restart on every tick).
    if (inTail && segment == timeline->tailAir && m->grounded() && !timeline->tailGround.isEmpty() &&
        timeline->tailGround != timeline->tailAir) {
        beginSegment(timeline->tailGround, now);
        if (timeline->landRootMs > 0) {
            m->setRooted(true);
            rootedForLanding = true;
        }
    }
    bool finished = false;
    const double inSegment = now - segmentStart;
    const int frame = timeline->frameAt(segment, inSegment, &finished);
    if (movie->currentFrameNumber() != frame)
        movie->jumpToFrame(frame);
    if (rootedForLanding && inSegment >= timeline->landRootMs) {
        m->setRooted(false);
        rootedForLanding = false;
    }
    if (inTail && finished && !m->programRunning()) {
        ticker->stop();
        widget->returnToRest();
    }
}

void AttackState::clockFinished()
{
    // A leap/lunge that lasts until landing (endOnLand) keeps its last pose
    // until the motion is done; ending the state would cancel the move.
    if (stateMachine->getCurrentState() == this && widget->motionCore()->programRunning()) {
        QTimer::singleShot(16, this, [this] { clockFinished(); });
        return;
    }
    State::clockFinished();
}

void AttackState::onMouseEvent(QMouseEvent *event, QPoint mousePoint,  int eventType)
{
    if(stateMachine->getCurrentState()!=this)
        return ;
    State::onMouseEvent(event,mousePoint,eventType);
}
