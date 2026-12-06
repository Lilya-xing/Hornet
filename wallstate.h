#ifndef WALLSTATE_H
#define WALLSTATE_H

#include "state.h"
#include <QElapsedTimer>
#include <QString>

class PhasedTimeline;

// On a wall (and pulling up over a ledge).  wall.webp holds the game's clips
// as segments -- "Wall Cling" (holding toward the wall), "Wall Slide",
// "Wall Scramble"+"Repeat" (climbing with Up), "Mantle Cling"+"Mantle Vault"
// and "Mantle Land" -- and the shown segment follows HeroMotion.  Cling and
// slide face away from the wall; climbing and the mantle face it.
class WallState : public State
{
    Q_OBJECT
public:
    WallState(QString name, QMovie *movie, Widget *widget, StateMachine *stateMachine);
    ~WallState() override;
    void enter() override;
    void exit() override;
    bool facesWall() const override { return faceWall; }
    // The mantle's landing clip is still playing on the ledge.
    bool busy() const { return segment == QStringLiteral("mantle_land"); }
private:
    void tick();
    const PhasedTimeline *timeline = nullptr;
    QTimer *ticker = nullptr;
    QElapsedTimer segmentClock;
    QString segment;
    bool faceWall = false;
};

#endif // WALLSTATE_H
