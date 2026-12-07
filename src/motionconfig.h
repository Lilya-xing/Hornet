#ifndef MOTIONCONFIG_H
#define MOTIONCONFIG_H

#include <QHash>
#include <QString>
#include <QVector>
#include <QPair>

// Game-space motion values. Everything is stored in Silksong units/seconds
// and converted to screen points with px().
//
// Hero physics, per-crest attack timings and the per-action motion programs
// come from :/gifs/crest-actions.json, which tools/build_game_audio.py
// generates from the installed game (HeroController, HeroControllerConfig,
// Physics2DSettings and the hero's PlayMaker FSMs).  :/gifs/motion-config.json
// holds the desktop-only values (sprite metrics, window-frame climbing); a
// copy of it in the app config folder overrides both files' "hero" values.
struct CrestMotion {
    // HeroControllerConfig
    double attackDuration = 0.35;
    double attackRecovery = 0.15;
    double attackCooldown = 0.41;
    int downSlashType = 0;            // 0 DownSpike, 1 Slash, 2 Custom (FSM)
};

// One phase of an action's motion (see crest-actions.json "program").
// Velocities are game units/s; forward follows Hornet's facing, up is +y.
struct ProgramPhase {
    double t = 0;
    int gravity = -1;                 // -1 unchanged, 0 off, 1 on
    bool hasVx = false, hasVy = false;
    double vx = 0, vy = 0;
    bool everyVx = false, everyVy = false; // re-applied every fixed step
    double decelX = 1.0, decelY = 1.0; // DecelerateV2 / DecelerateXY per fixed step
    bool hasAddVx = false;            // FloatAdd + FloatClamp on the x speed
    double addVx = 0, clampVx = 0;
    double extraGravity = 0;          // AddForce2d (0, -g) every fixed step
    double curveTime = 0;             // CurveFloat driving vy every step
    QVector<QPair<double, double>> vyCurve;
    bool hasClamp = false;
    double clampMin = 0, clampMax = 0;
    bool hasAccelY = false;
    double accelY = 0, accelYTarget = 0;
    bool endOnLand = false;
    bool release = false;             // control returns to the player
    bool onlyGrounded = false;        // velocity only applies when on ground
    bool keepInput = false;           // recoil push added to running input
    bool wallSlash = false;
    double lift = 0;                  // Translate y (units) when starting on the ground
    double airCarry = 0;              // on release in air: DecayingVelocity of vx, decay /s
    bool grabWall = false;            // on release: cling to a wall Hornet is touching
};

class MotionConfig
{
public:
    static MotionConfig &instance();
    void load();
    QString source() const { return sourceLabel; }

    double ppu = 64;
    double px(double units) const { return units * ppu; }

    // Body / sprite metrics in screen points.
    double halfWidth = 28, bodyHeight = 180, footX = 320, footY = 379, wallSnap = 3;

    // HeroController / Physics2D / Sprint FSM (game values).
    double fixedStep = 0.02;
    double gravity = 60.0, maxFallSpeed = 30.0;
    double runSpeed = 8.25, walkSpeed = 5.0;
    double jumpSpeed = 18.6;
    int jumpSteps = 8, jumpStepsMin = 2;
    double airHangGravity = 0.1, airHangAccel = 5.0;
    int doubleJumpRiseSteps = 4, doubleJumpFallSteps = 4;
    double doubleJumpFallClamp = 10.0;
    double dashSpeed = 28.0, dashTime = 0.1, airDashTime = 0.02, dashCooldown = 0.425;
    double sprintSpeed = 20.0, airSprintSpeed = 12.0, sprintAccel = 1.1, airSprintTime = 0.235;
    double chargeTime = 1.35, chargeBeginTime = 0.3;
    double altAttackReset = 0.5;
    double bigFallTime = 0.5;
    int airDashes = 1;

    // Desktop-only values (window frames are not game geometry).
    double coyoteTime = 0.08;
    double wallSlideSpeed = 5.0, wallSlideFastSpeed = 12.0, wallClimbSpeed = 3.6;
    double wallJumpKick = 10.0, wallJumpLock = 0.13, wallGrabDelay = 0.12;
    double mantleTime = 0.3;

    CrestMotion crests[7];
    QHash<QString, QVector<ProgramPhase>> programs;

private:
    MotionConfig();
    void applyGame(const QByteArray &json);
    void apply(const QByteArray &json);
    QString sourceLabel = QStringLiteral("built-in");
};

#endif // MOTIONCONFIG_H
