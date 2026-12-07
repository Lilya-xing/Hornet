#ifndef ATTACKSTATE_H
#define ATTACKSTATE_H

#include "state.h"
#include <QElapsedTimer>
#include <QString>

class PhasedTimeline;

// One-shot action clip (attacks, binds, crest arts, harpoon, challenge).
// Its body motion -- lunges, downspikes, hovers -- is handed to HeroMotion
// through Widget::beginActionMotion() so it collides with window frames and
// floors instead of tweening the window blindly.
//
// Moves with an action-timelines.json entry (down spikes, dash attacks) are
// phase driven: each FSM state shows its own clip for that state's time,
// the thrust lasts until the motion program releases, and the recovery
// clip depends on whether Hornet landed (Downspike Recovery Land) or not.
class AttackState : public State
{
    Q_OBJECT
public:
    AttackState(QString name,QMovie*movie,Widget *widget,StateMachine *stateMachine);
    virtual ~AttackState();
    void enter()override;
    void exit()override;
    qint64 elapsedMs() const;
protected slots:
    void onMouseEvent(QMouseEvent*event,QPoint mousePoint,int eventType)override;
private:
    void phasedTick();
    void clockFinished() override;
    void beginSegment(const QString &segment, double atMs);
    qint64 startedAt = 0;
    const PhasedTimeline *timeline = nullptr;
    QTimer *ticker = nullptr;
    QElapsedTimer clock;
    int step = 0;
    QString segment;
    double segmentStart = 0;
    bool inTail = false;
    bool rootedForLanding = false;
    bool clockDriven = false;
};

#endif // ATTACKSTATE_H
