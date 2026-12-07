#include "state.h"
#include"statemachine.h"
#include "widget.h"
#include <QImageReader>
#include "phasedtimeline.h"
#include <algorithm>
State::State(QString name, QMovie *movie,Widget *widget,StateMachine *stateMachine)
    :name(name)
    ,movie(movie)
    ,widget(widget)
    ,stateMachine(stateMachine)
    ,animation(nullptr)
    ,delayTimer(nullptr)
    ,switchTimer(nullptr)
{

}
State::~State(){
    if(movie)
        delete movie;
    if(animation)
        delete animation;
    if(delayTimer)
        delete delayTimer;
    if(switchTimer)
        delete switchTimer;
}
QString State::getName(){
    return name;
}

QMovie *State::getMovie(){
    return movie;
}
void State::enter(){
    movie->stop();
    movie->jumpToFrame(0);
    emit enterState(this);
    movie->start();
}
void State::exit(){
    stopClockPlayback();
    if (movie)
        movie->stop();
    if (animation)
        animation->stop();
    if (delayTimer)
        delayTimer->stop();
}
void State::update(){

}
void State::onMouseEvent(QMouseEvent*event,QPoint mousePosition,int eventType)
{

}

void State::startClockPlayback()
{
    if (!movie)
        return;
    if (clockFile != movie->fileName()) {
        clockFile = movie->fileName();
        // Frame timings, once per file for the whole run: from the action
        // timeline when the builder wrote one (no decoding at all), else by
        // reading the file.  Decoding a wide clip on every start delayed its
        // first frame behind its sounds.
        static QHash<QString, QVector<int>> cache;
        auto it = cache.find(clockFile);
        if (it == cache.end()) {
            QVector<int> ends;
            int total = 0;
            if (const PhasedTimeline *tl = PhasedTimeline::find(clockFile); tl && !tl->frameMs.isEmpty()) {
                for (double ms : tl->frameMs) {
                    total += qMax(1, int(qRound(ms)));
                    ends.append(total);
                }
            } else {
                QImageReader reader(clockFile);
                while (reader.canRead()) {
                    if (reader.read().isNull())
                        break;
                    total += qMax(1, reader.nextImageDelay());
                    ends.append(total);
                }
            }
            it = cache.insert(clockFile, ends);
        }
        clockFrameEnds = it.value();
    }
    if (clockFrameEnds.isEmpty())
        return;
    if (!clockTicker) {
        clockTicker = new QTimer(this);
        clockTicker->setInterval(10);
        connect(clockTicker, &QTimer::timeout, this, &State::clockTick);
    }
    movie->setPaused(true);
    clockElapsed.start();
    clockTicker->start();
}

void State::stopClockPlayback()
{
    if (clockTicker)
        clockTicker->stop();
}

void State::clockTick()
{
    if (stateMachine->getCurrentState() != this) {
        stopClockPlayback();
        return;
    }
    const qint64 t = clockElapsed.elapsed();
    if (t >= clockFrameEnds.last()) {
        stopClockPlayback();
        clockFinished();
        return;
    }
    const int frame = int(std::upper_bound(clockFrameEnds.begin(), clockFrameEnds.end(), int(t))
                          - clockFrameEnds.begin());
    if (movie->currentFrameNumber() != frame)
        movie->jumpToFrame(frame);
}

void State::clockFinished()
{
    if (stateMachine->getCurrentState() == this)
        widget->returnToRest();
}
