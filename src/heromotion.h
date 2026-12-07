#ifndef HEROMOTION_H
#define HEROMOTION_H

#include <QObject>
#include <QPointF>
#include <QRectF>
#include "platformworld.h"
#include "motionconfig.h"
#include <QVector>

// Hornet's body in screen space.  It integrates the same kind of motion the
// game's HeroController does (instant run speed, held-jump rise, gravity with
// a terminal fall speed, fixed-time dashes, wall cling/slide/jump) against
// the desktop described by PlatformWorld.  Animation states only *display*
// this motion; they never move the window themselves.
class HeroMotion : public QObject
{
    Q_OBJECT
public:
    enum Phase { Grounded, Airborne, WallCling, Dashing, Scripted };
    enum JumpKind { NoJump = 0, GroundJump, DoubleJump, WallJump };
    struct Input { bool left = false, right = false, up = false, down = false, jump = false, dash = false; };

    explicit HeroMotion(PlatformWorld *world, QObject *parent = nullptr);

    void setInput(const Input &input) { in = input; }
    const Input &input() const { return in; }
    void setFeet(const QPointF &point) { pos = point; }
    QPointF feet() const { return pos; }
    void setHeld(bool held);
    bool held() const { return heldFlag; }
    void drop(bool snapToWindow = false);
    void step(double dt);

    JumpKind pressJump();
    bool pressDash(int direction);
    // Forward/vertical in screen points (forward follows facing).  delay
    // holds Hornet before the move; gravity=false suspends falling for the
    // whole script (aerial hovers, harpoon pull, diagonal downspike).
    void startScript(double forward, double vertical, double duration, double delay, bool gravity);
    void cancelScript();
    // Runs one of crest-actions.json's motion programs (FSM-derived phases
    // stepped on the game's fixed time step).  Returns false if unknown.
    bool startProgram(const QString &name);
    double wallDistanceAhead(double units) const;
    bool programRunning() const { return phaseValue == Scripted && programActive; }
    void setRooted(bool rooted) { rootedFlag = rooted; }
    bool rooted() const { return rootedFlag; }

    Phase phase() const { return phaseValue; }
    bool grounded() const { return phaseValue == Grounded; }
    bool inAir() const { return phaseValue == Airborne; }
    bool dashing() const { return phaseValue == Dashing; }
    bool scripted() const { return phaseValue == Scripted; }
    bool mantling() const { return phaseValue == Scripted && mantle; }
    int wallSide() const { return phaseValue == WallCling || mantle ? wallSideValue : 0; }
    bool wallIsScreenEdge() const { return wallWindow == 0; }
    bool atScreenWallTop() const { return wallIsScreenEdge() && pos.y() <= wallTop + 121.0; }
    double wallTime() const { return wallTimer; }
    bool climbing() const { return climbingFlag; }
    // Holding toward the wall without Up: Hornet clings in place.
    bool wallHolding() const { return phaseValue == WallCling && holdingFlag; }
    bool sprinting() const { return sprintFlag; }
    // Sprint FSM "Do Sprint Skid" -> "Skid End 1/2": a dash or sprint that
    // ends without input slides to a stop instead of halting dead.
    bool skidding() const { return skidFlag; }
    // Air hang (AIR_HANG_GRAVITY): 0 not reached yet, 1 hanging, 2 finished.
    int airHangPhase() const { return !didAirHang ? 0 : (gravityScale < 1.0 ? 1 : 2); }
    bool airSprinting() const { return airSprint; }
    void cancelSkid() { skidFlag = false; }
    bool facingLeft() const { return facingLeftFlag; }
    // True if the last landing followed BIG_FALL_TIME at terminal speed.
    bool lastLandingHard() const { return hardLandingFlag; }
    void setFacingLeft(bool left) { facingLeftFlag = left; }
    double vx() const { return velocity.x(); }
    double vy() const { return velocity.y(); }
    bool runningOnGround() const { return phaseValue == Grounded && qAbs(velocity.x()) > 1.0; }
    quint32 groundWindowId() const { return groundWindow; }

signals:
    void jumped(int kind);
    void landed(double impactSpeed);
    void dashStarted();
    void dashEnded();
    void wallGrabbed(int side);
    void mantled();

private:
    void fixedStep(double dt);
    void stepFree(double dt);
    void stepProgram(double dt);
    void applyPhase(const ProgramPhase &p);
    void endProgram();
    void stepDash(double dt);
    void stepWall(double dt);
    void stepScript(double dt);
    void followSurfaces();
    const PlatformWorld::Wall *moveX(double dx);
    bool moveY(double dy);
    void land(const PlatformWorld::Floor *floor);
    void becomeAirborne();
    void grabWall(const PlatformWorld::Wall *wall);
    // Mantle FSM: pull up over a ledge whose top is within reach.
    bool tryMantle(int side, quint32 window, double edgeX, double top);
    void releaseWall();
    void finishScript();
    void endDash();
    void startSkid();
    int inputDirection() const;

    PlatformWorld *world;
    Input in;
    QPointF pos;
    QPointF velocity;
    Phase phaseValue = Airborne;
    bool heldFlag = false;
    bool rootedFlag = false;
    bool facingLeftFlag = true;
    bool sprintFlag = false;
    bool sprintLeft = false;
    bool skidFlag = false;
    double skidTimer = 0, skidDecel = 0.85;
    double sprintTime = 0;       // Sprint FSM "Sprint Timer" (dash + sprint)
    bool doubleUsed = false;
    int airDashesUsed = 0;
    // HeroController jump state (counted in fixed steps).
    bool jumping = false, doubleJumping = false;
    int jumpStepCount = 0, jumpedSteps = 0, doubleJumpSteps = 0;
    bool didAirHang = false;
    double gravityScale = 1.0;
    double accumulator = 0;
    double airSprintTimer = 0;
    double airCarry = 0;          // HeroController extraAirMoveVelocities (px/s)
    double airCarryDecay = 0;
    bool airSprint = false;
    double fallTimer = 0;
    bool hardLandingFlag = false;
    double coyote = 0;
    double dashTimer = 0;
    double dashCooldown = 0;
    int dashDirection = 1;
    bool dashFromGround = false;
    double inputLock = 0;
    double pushTimer = 0;

    quint32 groundWindow = 0;
    QRectF groundRect;

    int wallSideValue = 0;
    quint32 wallWindow = 0;
    QRectF wallRect;
    double wallX = 0, wallTop = 0, wallBottom = 0;
    double wallTimer = 0;
    bool climbingFlag = false;
    bool holdingFlag = false;

    // Scripted motion: either a lunge (velocity with collisions) or a mantle
    // path over a ledge (two straight segments, no collisions).
    bool mantle = false;
    double scriptTime = 0, scriptDelay = 0, scriptDuration = 0;
    QPointF scriptVelocity;
    bool scriptGravity = true;
    double scriptFall = 0;
    QPointF mantleStart, mantleCorner, mantleEnd;

    // Motion program state (units/s, up positive, forward = facing).
    bool programActive = false;
    QVector<ProgramPhase> program;
    int programIndex = 0;
    double programTime = 0;
    int programDir = 1;
    double pvx = 0, pvy = 0;           // program velocity in game units
    bool pGravity = true;
    double pDecelX = 1.0, pDecelY = 1.0, pExtraGravity = 0;
    double pCurveTime = 0, pCurveStart = 0;
    QVector<QPair<double, double>> pCurve;
    bool pEveryVx = false, pEveryVy = false, pClamp = false, pAccelY = false;
    double pVxSet = 0, pVySet = 0, pClampMin = 0, pClampMax = 0, pAccel = 0, pAccelTarget = 0;
    bool pEndOnLand = false, pKeepInput = false;
    bool pGrounded = false;
};

#endif // HEROMOTION_H
