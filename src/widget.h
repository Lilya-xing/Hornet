#ifndef WIDGET_H
#define WIDGET_H

#include <QWidget>
#include <QJsonArray>
#include<QMouseEvent>
#include<QApplication>
#include<QMenu>
#include<QDir>
#include<QMovie>
#include<QPropertyAnimation>
#include<QTimer>
#include<QSet>
#include<QHash>
#include<QVector>
#include<QElapsedTimer>
#include<QPointF>
#include<functional>
#include "jumpstate.h"
#include"statemachine.h"
#include"attackstate.h"
#include"duckstate.h"
#include"idlestate.h"
#include"dashstate.h"
#include"defencestate.h"
#include"lwalkstate.h"
#include"rwalkstate.h"
#include"lwallstate.h"
#include"rwallstate.h"
#include"backstate.h"
#include"trayicon.h"
#include"inputsettings.h"
#include"platformworld.h"
#include"heromotion.h"
#include"gameaudio.h"
#ifdef HORNET_HAS_SDL2
// Qt owns main(); SDL must not rename it to SDL_main (Windows).
#define SDL_MAIN_HANDLED
#if __has_include(<SDL2/SDL.h>)
#include <SDL2/SDL.h>      // Homebrew, vcpkg
#else
#include <SDL.h>           // SDL2 development package for Visual C++
#endif
#endif
QT_BEGIN_NAMESPACE
namespace Ui {
class Widget;
}
QT_END_NAMESPACE

class Widget : public QWidget
{
    Q_OBJECT

public:
    static constexpr int CrestCount = 7;
    static constexpr int SpecialCount = 3;
    enum CrestStyle { Hunter = 0, Wanderer, Reaper, Beast, Witch, Architect, Shaman };
    Widget(QWidget *parent = nullptr);
    ~Widget();
    void initState();
    void setAlwaysOnTop(bool enabled);
    bool alwaysOnTop() const { return alwaysOnTopEnabled; }
    void recoverToScreen();
    void setCrestStyle(int style);
    void setControlMode(bool enabled);
    void setGamepadEnabled(bool enabled);
    bool gamepadEnabled() const { return gamepadEnabledFlag; }
    bool controlMode() const { return controlModeEnabled; }
    void showKeyBindingsDialog();
    void clearHeldInput();
    void triggerChallenge();
    void playActionSound(const QString &actionName);
    QString audioActionFor(const QString &stateName) const;
    void setHomeMode(bool enabled);
    bool homeMode() const { return homeModeEnabled; }
    bool manualMovement() const { return manualMovementEnabled; }
    void setFacingLeft(bool left) { facingLeftState = left; }
    bool facingLeft() const { return facingLeftState; }
    void paintSprite();
    void setColorGrade(const QString &id); // "off" or a color-grade.json preset
    QString colorGrade() const;
    int crestStyle() const { return currentCrest; }

    // Physics-driven motion (see heromotion.h).  States call these.
    HeroMotion *motionCore() const { return motion; }
    GameAudio *audioEngine() const { return audio; }
    void returnToRest();
    void performState(State *state);
    void beginActionMotion(const QString &name);
    void endActionMotion(const QString &name);
    bool doJump();
    bool doDash();
    void aiWalk(bool left, int milliseconds);

    // Bellhome: Hornet walks to the anchor and goes inside.
    void goHome();
    void setHomeAnchorHere();
    bool homeTravelling() const { return homeTravel; }
    void setClimbWindows(bool enabled);
    bool climbWindows() const { return world.windowsEnabled(); }
    StateMachine *stateMachine;
    IdleState *idleState;
    LWalkState *lwalkState;
    RWalkState *rwalkState;
    LWallState *lwallState;
    RWallState* rwallState;
    DashState* dashState;
    DefenceState *defenceState;        // air parry ("Parry Stance")
    DefenceState *defenceGroundState;  // "Parry Stance Ground"
    DefenceState *parryState() const;
    BackState *backState;
    AttackState *attackState;
    AttackState *attackAltState;
    AttackState *attackUpState;
    AttackState *attackDownState;
    AttackState *attackDashState;
    AttackState *attackChargedState;
    AttackState *bindGroundState;
    AttackState *bindAirState;
    AttackState *needleThrowState;
    AttackState *tauntState = nullptr;      // Knight "Taunt"
    AttackState *beastTauntState = nullptr; // Beast crest "Taunt"
    State *homeState = nullptr;
    State *homeWakeState = nullptr;
    State *homeSitState = nullptr;
    AttackState *crestAttackStates[CrestCount]{};
    AttackState *crestAttackAltStates[CrestCount]{};
    AttackState *crestAttackUpStates[CrestCount]{};
    AttackState *crestAttackDownStates[CrestCount]{};
    AttackState *crestAttackDashStates[CrestCount]{};
    AttackState *crestAttackChargedStates[CrestCount]{};
    AttackState *crestBindGroundStates[CrestCount]{};
    AttackState *crestBindAirStates[CrestCount]{};
    AttackState *crestSpecialStates[CrestCount][SpecialCount]{};
    AttackState *specialState(int slot) const {
        return slot >= 0 && slot < SpecialCount ? crestSpecialStates[currentCrest][slot] : nullptr;
    }
    DuckState*duckState;
    JumpState*jumpState;
    JumpState*doubleJumpState;
    bool mousePressed;//鼠标是否按下
protected slots:
    void on_enterState();
signals:
    void widgetLocation(QPoint);
    void mouseEvent(QMouseEvent *event, QPoint mousePoint, int eventType);
protected:
    /* 重写鼠标移动窗口事件 */
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;


    Ui::Widget *ui;
    TrayIcon *trayIcon;
    //应对部分动画播放后人物产生偏移
    QPoint lastPosition;//播放动画前的坐标

    QPoint mousePoint;//鼠标相对原始精灵画布的位置
    int spriteTopCrop = 0; // transparent canvas hidden above the screen

    bool isdefending;//正在防御
    int currentCrest;
    bool facingLeftState = true;
    QMetaObject::Connection frameConnection;

    InputSettings inputSettings;
    QHash<int, int> pressedKeys;
    QSet<int> pressedMouseButtons;
    QTimer *controlTimer = nullptr;
    QTimer *gamepadTimer = nullptr;
    QJsonArray needleFrameEnds;
    double needleElapsed = 0;
    double needleEndMs = 500;
    GameAudio *audio = nullptr;
    // Suffix for a game variant of the current action's sounds
    // ("_alt" Wanderer down slash, wall slash ...); cleared per action.
    QString actionVariant;
    bool chargeBegun = false;
    bool wallSlashPending = false;
    int lastAttackDir = -1;
    QTimer *homeWakeTimer = nullptr;
    bool alwaysOnTopEnabled = false;
    bool controlModeEnabled = false;
    bool manualMovementEnabled = false;
    bool homeModeEnabled = false;
    bool gamepadEnabledFlag = false;
    bool gamepadLeft = false;
    bool gamepadRight = false;
    bool gamepadUp = false;
    bool gamepadDown = false;
#ifdef HORNET_HAS_SDL2
    SDL_GameController *gamepad = nullptr;
    QSet<int> gamepadButtons;
#endif
    PlatformWorld world;
    HeroMotion *motion = nullptr;
    QTimer *physicsTimer = nullptr;
    QTimer *worldTimer = nullptr;
    QElapsedTimer physicsClock;
    QPropertyAnimation *fadeAnimation = nullptr;
    // Autonomous movement (wander/active modes and walking home).
    int aiDir = 0;
    qint64 aiWalkUntil = 0;
    bool aiJumpHeld = false;
    void stepDoubleJump(int stage, qint64 startedAt);
    bool homeTravel = false;
    qint64 homeTravelDeadline = 0;
    bool homeTransition = false;
    QPointF homeAnchor;
    QRect homeCanvasClip;
    QPoint homeWindowPos;
    // Combat timing (per crest, from motion-config.json).
    qint64 attackReadyAt = 0;
    qint64 lastSlashAt = 0;
    bool lastSlashAlt = false; // next ordinary slash uses the alternate object
    qint64 attackPressedAt = -1;
    // Nail charge glow ("NA Charge" / "NA Charged" hero effects) drawn over
    // whatever pose Hornet is in while Attack is held.
    QVector<QImage> chargeGlowFrames, chargeReadyFrames;
    QElapsedTimer chargeClock;
    void drawChargeGlow(QPixmap &frame) const;
    bool chargeReady = false;
    bool lookUpWasHeld = false;
    StateMachine::AutoMode modeBeforeHome = StateMachine::ManualMode;
    bool controlModeBeforeHome = false;

    void applyAlwaysOnTop();
    void showEvent(QShowEvent *event) override;
    void physicsTick();
    void gamepadTick();
    void syncVisual();
    State *restingState() const;
    bool isLocomotion(State *state) const;
    void placeWindow();
    void positionSpriteWindow(const QPoint &canvasOrigin);
    QPointF footOffset() const;
    void doAttack(bool alt);
    void updateCharge(bool held);
    void updateHomePlacement();
    void enterHomeNow();
    void leaveHomeNow();
    void fadeTo(double opacity, int milliseconds, std::function<void()> done = {});
    bool gamepadHeld(InputSettings::Action action) const;
    void updateAi(HeroMotion::Input &input);
    void triggerInput(InputSettings::Action action);
    bool actionHeld(InputSettings::Action action) const;
    bool isBound(InputSettings::Action action, int key, Qt::KeyboardModifiers modifiers) const;
    void wakeHome();

};
#endif // WIDGET_H
