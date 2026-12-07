#include "widget.h"
#include "ui_widget.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QKeyEvent>
#include <QKeySequence>
#include <QScreen>
#include <QMessageBox>
#include <QFocusEvent>
#include <QRandomGenerator>
#include <QDateTime>
#include <QSettings>
#include <QImageReader>
#include <QPainter>
#include "phasedtimeline.h"
#include "colorgrade.h"
#include <QtMath>
#include "motionconfig.h"
#ifdef Q_OS_MACOS
#include "windowlevel_mac.h"
#endif

Widget::Widget(QWidget *parent)
    : QWidget(parent)
    , stateMachine(new StateMachine)
    , mousePressed(false)
    , ui(new Ui::Widget)
    , trayIcon(new TrayIcon(this))
    , lastPosition(0, 0)
    , mousePoint(0, 0)
    , isdefending(false)
    , currentCrest(Hunter)
{
    ui->setupUi(this);

    /* 设置窗口名称 */
    setWindowTitle("Hornet Protector");

    /* 设置窗口属性 */
    setAttribute(Qt::WA_TranslucentBackground, true);
    // Keep the pet out of the normal focus cycle. Restore the user's window
    // level; the default keeps the desktop companion visible.
    alwaysOnTopEnabled = QSettings().value(QStringLiteral("Window/alwaysOnTop"), true).toBool();
    // No drop shadow: on macOS the system shadow traces the sprite's opaque
    // pixels and shows as a dark rim around her.
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus
                            | Qt::NoDropShadowWindowHint;
    if (alwaysOnTopEnabled) flags |= Qt::WindowStaysOnTopHint;
    setWindowFlags(flags);
    setFocusPolicy(Qt::StrongFocus);
    // One physics clock drives Hornet in every mode (keyboard, gamepad,
    // wandering, walking home).  The desktop's window layout is re-read a
    // few times per second so moved/closed windows are picked up quickly.
    world.setUseWindows(QSettings().value(QStringLiteral("World/climbWindows"), true).toBool());
    ColorGrade::instance().setPreset(QSettings().value(QStringLiteral("Graphics/colorGrade"),
                                                       ColorGrade::instance().defaultId()).toString());
    // A frame shown with colours only gets its bloom once the worker is done.
    connect(&ColorGrade::instance(), &ColorGrade::frameReady, this, [this](const QString &file, int frame) {
        State *state = stateMachine ? stateMachine->getCurrentState() : nullptr;
        if (state && state->getMovie()->fileName() == file && state->getMovie()->currentFrameNumber() == frame)
            paintSprite();
    });
    world.refresh();
    motion = new HeroMotion(&world, this);
    connect(motion, &HeroMotion::jumped, this, [this](int kind) {
        playActionSound(kind == HeroMotion::DoubleJump ? QStringLiteral("double_jump")
                        : kind == HeroMotion::WallJump ? QStringLiteral("wall_jump")
                                                       : QStringLiteral("jump1"));
    });
    connect(motion, &HeroMotion::landed, this, [this](double) {
        // BackOnGround(): soft landing effect, or DoHardLandingEffect() after
        // BIG_FALL_TIME at terminal velocity.
        audio->playAction(motion->lastLandingHard() ? QStringLiteral("land_hard")
                                                    : QStringLiteral("land_soft"), false);
    });
    physicsTimer = new QTimer(this);
    physicsTimer->setTimerType(Qt::PreciseTimer);
    physicsTimer->setInterval(16);
    connect(physicsTimer, &QTimer::timeout, this, &Widget::physicsTick);
    worldTimer = new QTimer(this);
    worldTimer->setInterval(250);
    connect(worldTimer, &QTimer::timeout, this, [this] { world.refresh(); });
    gamepadTimer = new QTimer(this);
    gamepadTimer->setInterval(16);
    connect(gamepadTimer, &QTimer::timeout, this, &Widget::gamepadTick);
#ifdef HORNET_HAS_SDL2
    // SDL would otherwise turn SIGINT/SIGTERM into an SDL_QUIT event nobody
    // reads, so `kill` / a system shutdown could not stop the app.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetMainReady();
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) == 0) {
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            if (SDL_IsGameController(i)) {
                gamepad = SDL_GameControllerOpen(i);
                if (gamepad)
                    break;
            }
        }
    }
#endif
    // All sounds are the game's own clips, played with the game's pitch,
    // volume, timing and RandomAudioClipTable rules (see gameaudio.h).
    audio = new GameAudio(this);
    homeWakeTimer = new QTimer(this);
    homeWakeTimer->setSingleShot(true);
    connect(homeWakeTimer, &QTimer::timeout, this, [this] {
        if (homeModeEnabled && stateMachine->getCurrentState() == homeSitState)
            stateMachine->changeState(homeState);
    });
    /* 初始化所有状态 */
    initState();
    connect(trayIcon, &TrayIcon::recoverRequested, this, &Widget::recoverToScreen);

    const QRect available=screen()->availableGeometry();
    const QPointF defaultHome(available.left() + available.width() - 260.0,
                              available.top() + available.height());
    QSettings settings;
    homeAnchor = QPointF(settings.value(QStringLiteral("Home/anchorX"), defaultHome.x()).toDouble(),
                         settings.value(QStringLiteral("Home/anchorY"), defaultHome.y()).toDouble());
    if (!world.screenAt(homeAnchor).adjusted(-2, -2, 2, 2).contains(homeAnchor))
        homeAnchor = defaultHome;
    // Start standing on the Dock/work-area floor in the middle of the screen.
    motion->setFeet(QPointF(available.center().x(), available.top() + available.height()));
    motion->drop();

    /* 初状态设为idle */
    stateMachine->changeState(idleState);
    placeWindow();
    physicsClock.start();
    physicsTimer->start();
    worldTimer->start();
}

Widget::~Widget()
{
#ifdef HORNET_HAS_SDL2
    if (gamepad) SDL_GameControllerClose(gamepad);
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK);
#endif
    delete ui;
    delete stateMachine;
    delete trayIcon;
}

void Widget::recoverToScreen()
{
    if (homeTransition && fadeAnimation) fadeAnimation->stop();
    homeTransition = false;
    if (homeModeEnabled) leaveHomeNow();
    setWindowOpacity(1.0);
    mousePressed = false;
    clearHeldInput();
    homeTravel = false;
    aiDir = 0;
    idleState->cancelSequence();
    motion->setRooted(false);
    motion->setHeld(false);
    world.refresh();
    const QRect area = QGuiApplication::primaryScreen()->availableGeometry();
    motion->setFeet(QPointF(area.center().x(), area.top() + area.height()));
    motion->drop();
    stateMachine->changeState(idleState);
    placeWindow();
    show();
    raise();
}

void Widget::applyAlwaysOnTop()
{
#ifdef Q_OS_MACOS
    applyMacWindowLevel(this, alwaysOnTopEnabled);
#endif
}

void Widget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // A flag change can recreate the native window. Apply its level after Qt
    // has finished showing it and whenever the pet is shown again.
    QTimer::singleShot(0, this, [this] { applyAlwaysOnTop(); });
}

void Widget::setAlwaysOnTop(bool enabled)
{
    alwaysOnTopEnabled = enabled;
    QSettings().setValue(QStringLiteral("Window/alwaysOnTop"), enabled);
    const bool wasVisible = isVisible();
    const QPoint oldPosition = pos();
    if (windowFlags().testFlag(Qt::WindowStaysOnTopHint) != enabled) {
        setWindowFlag(Qt::WindowStaysOnTopHint, enabled);
        if (wasVisible) {
            show();
            move(oldPosition);
        }
    }
    applyAlwaysOnTop();
    if (enabled && wasVisible)
        raise();
}

void Widget::setCrestStyle(int style)
{
    if (style < 0 || style >= CrestCount)
        return;
    idleState->cancelSequence();
    if (style == currentCrest) {
        if (idleState)
            idleState->updateCrestActions();
        return;
    }

    // Finish the current move before swapping the state aliases.  This keeps
    // a crest change from leaving the state machine pointing at an old GIF.
    if (!homeModeEnabled && stateMachine->getCurrentState() != idleState)
        stateMachine->changeState(idleState);
    currentCrest = style;
    attackState = crestAttackStates[style];
    attackAltState = crestAttackAltStates[style];
    attackUpState = crestAttackUpStates[style];
    attackDownState = crestAttackDownStates[style];
    attackDashState = crestAttackDashStates[style];
    attackChargedState = crestAttackChargedStates[style];
    bindGroundState = crestBindGroundStates[style];
    bindAirState = crestBindAirStates[style];
    idleState->updateCrestActions();
}

void Widget::setControlMode(bool enabled)
{
    if (enabled && homeModeEnabled)
        setHomeMode(false);
    if (controlModeEnabled == enabled)
        return;
    clearHeldInput();
    mousePressed = false;
    controlModeEnabled = enabled;
    const bool wasVisible = isVisible();
    const QPoint oldPosition = pos();
    setWindowFlag(Qt::WindowDoesNotAcceptFocus, !enabled);
    if (wasVisible) {
        show();
        move(oldPosition);
    }
    applyAlwaysOnTop();
    if (enabled) {
        if (stateMachine->autoMode() != StateMachine::ManualMode)
            stateMachine->setAutoMode(StateMachine::ManualMode);
        activateWindow();
        setFocus(Qt::OtherFocusReason);
    } else {
        gamepadTimer->stop();
    }
    idleState->updateModeActions();
}

void Widget::setGamepadEnabled(bool enabled)
{
    gamepadEnabledFlag = enabled;
    if (enabled) {
        setControlMode(true);
        gamepadTimer->start();
#ifdef HORNET_HAS_SDL2
        if (!gamepad)
            QMessageBox::information(this, QStringLiteral("手柄控制"),
                                     QStringLiteral("没有检测到兼容的手柄。连接手柄后重新勾选此项即可。"));
#endif
    } else {
        gamepadTimer->stop();
        gamepadLeft = gamepadRight = gamepadUp = gamepadDown = false;
#ifdef HORNET_HAS_SDL2
        gamepadButtons.clear();
#endif
    }
}

void Widget::showKeyBindingsDialog()
{
    clearHeldInput();
    KeyBindingDialog dialog(&inputSettings, this);
    dialog.exec();
    clearHeldInput();
    if (controlModeEnabled) {
        activateWindow();
        setFocus(Qt::OtherFocusReason);
    }
}

void Widget::triggerChallenge()
{
    if (homeModeEnabled)
        setHomeMode(false);
    // Silk Specials FSM: "Taunt Check" only proceeds on the ground ("Air
    // Taunt" does nothing) and the taunt is cancelled if Hornet leaves it.
    if (!motion->grounded())
        return;
    State *taunt = currentCrest == Beast ? beastTauntState : tauntState;
    if (!taunt)
        return;
    facingLeftState = motion->facingLeft();
    stateMachine->restartState(taunt);
}

QString Widget::audioActionFor(const QString &stateName) const
{
    // GIF states that show a crest's real move under another name.
    static const QHash<QString, QString> aliases = {
        {QStringLiteral("jump1"), QStringLiteral("jump")},
        {QStringLiteral("reaper_v3_down_slash"), QStringLiteral("reaper_attack_down")},
        {QStringLiteral("reaper_dash_upper"), QStringLiteral("reaper_attack_dash")},
        {QStringLiteral("beast_spinball"), QStringLiteral("beast_attack_down")},
        {QStringLiteral("beast_needle_art_dash"), QStringLiteral("beast_attack_charged")},
    };
    static const char *const crestNames[CrestCount] = {
        "hunter", "wanderer", "reaper", "beast", "witch", "architect", "shaman"
    };
    if (stateName.startsWith(QStringLiteral("challenge")))
        return QLatin1String(crestNames[currentCrest]) + QStringLiteral("_taunt");
    QString key = aliases.value(stateName, stateName);
    if (wallSlashPending && (key.endsWith(QStringLiteral("_attack")) || key.endsWith(QStringLiteral("_attack_alt"))))
        return QLatin1String(crestNames[currentCrest]) + QStringLiteral("_wall_slash");
    if (!actionVariant.isEmpty() && audio->hasAction(key + actionVariant))
        key += actionVariant;
    return key;
}

void Widget::playActionSound(const QString &actionName)
{
    audio->playAction(audioActionFor(actionName));
}

DefenceState *Widget::parryState() const
{
    // Silk Specials "Parry Start": ConvertBoolToString($On Ground) picks the
    // "Parry Stance Ground" clip on the floor and "Parry Stance" in the air.
    return motion->grounded() ? defenceGroundState : defenceState;
}

void Widget::setHomeMode(bool enabled)
{
    if (homeModeEnabled == enabled || homeTransition)
        return;
    // Entering and leaving fade through the Bellhome door instead of
    // swapping the picture abruptly.
    homeTransition = true;
    fadeTo(0.0, 180, [this, enabled] {
        if (enabled)
            enterHomeNow();
        else
            leaveHomeNow();
        fadeTo(1.0, 260, [this] { homeTransition = false; });
    });
}

void Widget::updateHomePlacement()
{
    // The 640x560 source contains large transparent margins. Align the
    // visible doorway/floor to the saved anchor and only expose the portion
    // of the artwork on the target screen, avoiding Cocoa's window clamp.
    const QRect artwork(130, 28, 417, 498);
    const QRect area = world.screenAt(homeAnchor).toAlignedRect();
    const int doorX = 250, floorY = 456;
    QPoint origin(qRound(homeAnchor.x()) - doorX, qRound(homeAnchor.y()) - floorY);
    if (area.isValid() && area.width() >= artwork.width()) {
        const int minX = area.left() - artwork.left();
        const int maxX = area.right() + 1 - (artwork.x() + artwork.width());
        origin.setX(qBound(minX, origin.x(), maxX));
    }
    if (area.isValid() && area.height() >= artwork.height()) {
        const int minY = area.top() - artwork.top();
        const int maxY = area.bottom() + 1 - (artwork.y() + artwork.height());
        origin.setY(qBound(minY, origin.y(), maxY));
    }
    QRect visible = artwork;
    if (area.isValid())
        visible = artwork.intersected(area.translated(-origin));
    // The anchor is normally on a visible floor; keep a safe fallback if the
    // monitor layout changes between selecting a position and entering.
    if (visible.isEmpty()) {
        origin = QPoint(area.center().x() - doorX, area.bottom() - floorY);
        visible = artwork.intersected(area.translated(-origin));
    }
    if (visible.isEmpty()) visible = artwork;
    homeCanvasClip = visible;
    homeWindowPos = origin + visible.topLeft();
}

void Widget::enterHomeNow()
{
    homeTravel = false;
    aiDir = 0;
    homeModeEnabled = true;
    updateHomePlacement();
    if (homeWakeTimer)
        homeWakeTimer->stop();
    modeBeforeHome = stateMachine->autoMode();
    controlModeBeforeHome = controlModeEnabled;
    idleState->cancelSequence();
    stateMachine->setAutoMode(StateMachine::ManualMode);
    clearHeldInput();
    motion->setHeld(true);
    stateMachine->changeState(homeState);
    move(homeWindowPos);
    // A user explicitly entering Bellhome needs to see the room even if
    // another application had covered the desktop pet.
    raise();
    audio->playFile(QStringLiteral(":/audio/bell_deep.wav"), 0.9f);
    idleState->updateModeActions();
}

void Widget::leaveHomeNow()
{
    if (homeWakeTimer)
        homeWakeTimer->stop();
    homeModeEnabled = false;
    stateMachine->setAutoMode(modeBeforeHome);
    if (gamepadEnabledFlag)
        gamepadTimer->start();
    motion->setFeet(homeAnchor);
    motion->setHeld(false);
    motion->drop();
    stateMachine->changeState(idleState);
    placeWindow();
    if (controlModeEnabled) {
        activateWindow();
        setFocus(Qt::OtherFocusReason);
    }
    idleState->updateModeActions();
}

void Widget::fadeTo(double opacity, int milliseconds, std::function<void()> done)
{
    if (!fadeAnimation)
        fadeAnimation = new QPropertyAnimation(this, "windowOpacity", this);
    fadeAnimation->stop();
    disconnect(fadeAnimation, &QPropertyAnimation::finished, nullptr, nullptr);
    fadeAnimation->setDuration(milliseconds);
    fadeAnimation->setStartValue(windowOpacity());
    fadeAnimation->setEndValue(opacity);
    if (done)
        connect(fadeAnimation, &QPropertyAnimation::finished, this, [done] { done(); });
    fadeAnimation->start();
}

void Widget::goHome()
{
    if (homeModeEnabled || homeTransition)
        return;
    const QPointF f = motion->feet();
    if (qAbs(f.x() - homeAnchor.x()) < 40 && qAbs(f.y() - homeAnchor.y()) < 6 && motion->grounded()) {
        setHomeMode(true);
        return;
    }
    // Walk (run) home like the game's NPC pathing: along floors, dropping
    // off window tops and climbing frames in the way.  If the anchor cannot
    // be reached in time she simply fades over to it.
    idleState->cancelSequence();
    homeTravel = true;
    homeTravelDeadline = QDateTime::currentMSecsSinceEpoch() + 15000;
    idleState->updateModeActions();
}

void Widget::setHomeAnchorHere()
{
    if (!motion->grounded())
        return;
    homeAnchor = motion->feet();
    QSettings settings;
    settings.setValue(QStringLiteral("Home/anchorX"), homeAnchor.x());
    settings.setValue(QStringLiteral("Home/anchorY"), homeAnchor.y());
    // Show the result immediately so placing the home gives visible feedback.
    setHomeMode(true);
}

void Widget::setClimbWindows(bool enabled)
{
    world.setUseWindows(enabled);
    world.refresh();
    QSettings().setValue(QStringLiteral("World/climbWindows"), enabled);
}

void Widget::wakeHome()
{
    if (!homeModeEnabled || !homeSitState)
        return;
    if (stateMachine->getCurrentState() != homeSitState) {
        if (homeWakeTimer)
            homeWakeTimer->stop();
        stateMachine->changeState(homeWakeState);
        return;
    }
    // A click resets the quiet period. The source sit-up transition has
    // already completed, so the timer now measures seated inactivity.
    if (homeWakeTimer)
        homeWakeTimer->start(7000);
}

bool Widget::isBound(InputSettings::Action action, int key, Qt::KeyboardModifiers modifiers) const
{
    const int binding = inputSettings.key(action);
    const int base = binding & ~int(Qt::KeyboardModifierMask);
    // Plain keys remain usable while another action's modifier key is held.
    return binding && base == key &&
           ((binding & int(Qt::KeyboardModifierMask)) == 0 ||
            binding == InputSettings::fromEvent(key, modifiers));
}

bool Widget::actionHeld(InputSettings::Action action) const
{
    if (pressedMouseButtons.contains(inputSettings.mouseButton(action)))
        return true;
    const int binding = inputSettings.key(action);
    const int base = binding & ~int(Qt::KeyboardModifierMask);
    if (!binding || !pressedKeys.contains(base))
        return false;
    return !(binding & int(Qt::KeyboardModifierMask)) || pressedKeys.value(base) == binding;
}

void Widget::clearHeldInput()
{
    pressedKeys.clear();
    pressedMouseButtons.clear();
    gamepadLeft = gamepadRight = gamepadUp = gamepadDown = false;
#ifdef HORNET_HAS_SDL2
    gamepadButtons.clear();
#endif
    manualMovementEnabled = false;
    attackPressedAt = -1;
    chargeReady = false;
    if (motion)
        motion->setInput({});
}

void Widget::triggerInput(InputSettings::Action action)
{
    if (!controlModeEnabled) return;
    if (homeModeEnabled) {
        if (homeTransition) return;
        // Inside Bellhome: walking, jumping or pressing Interact steps back
        // out of the door; anything else wakes Hornet up.
        switch (action) {
        case InputSettings::MoveLeft:
        case InputSettings::MoveRight:
        case InputSettings::Jump:
        case InputSettings::Dash:
        case InputSettings::LookDown:
        case InputSettings::Interact:
            setHomeMode(false);
            break;
        default:
            wakeHome();
            break;
        }
        return;
    }
    idleState->cancelSequence();
    State *current = stateMachine->getCurrentState();
    auto *currentAction = qobject_cast<AttackState *>(current);
    const auto startAction = [this](State *state) {
        if (!state) return;
        facingLeftState = motion->facingLeft();
        stateMachine->restartState(state);
    };
    switch (action) {
    case InputSettings::MoveLeft:
    case InputSettings::MoveRight:
        homeTravel = false;
        return;
    case InputSettings::LookUp: {
        // Up at the Bellhome door goes inside, like interacting in game.
        const QPointF f = motion->feet();
        if (!currentAction && motion->grounded() &&
            qAbs(f.x() - homeAnchor.x()) < 40 && qAbs(f.y() - homeAnchor.y()) < 6)
            setHomeMode(true);
        return;
    }
    case InputSettings::LookDown:
        return;
    case InputSettings::Jump:
        doJump();
        break;
    case InputSettings::Dash:
        // Attacks commit for a moment before a dash can cancel them.
        if (currentAction && currentAction->elapsedMs() < 120)
            break;
        doDash();
        break;
    case InputSettings::Attack:
    case InputSettings::AttackAlt:
        doAttack(action == InputSettings::AttackAlt);
        break;
    case InputSettings::Defence:
        startAction(parryState());
        break;
    case InputSettings::Bind:
        startAction(motion->grounded() ? bindGroundState : bindAirState);
        break;
    case InputSettings::Special1:
    case InputSettings::Special2:
    case InputSettings::Special3:
        startAction(specialState(int(action) - int(InputSettings::Special1)));
        break;
    case InputSettings::NeedleThrow:
        startAction(needleThrowState);
        break;
    case InputSettings::Interact:
        goHome();
        break;
    case InputSettings::Taunt:
        triggerChallenge();
        break;
    default:
        break;
    }
}

void Widget::doAttack(bool alt)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const MotionConfig &cfg = MotionConfig::instance();
    const CrestMotion &crest = cfg.crests[currentCrest];
    attackPressedAt = now;
    chargeReady = false;
    chargeBegun = false;
    motion->cancelSkid(); // Skid End: ATTACK -> Attack Cancel
    // HeroController.DidAttack(): attack_cooldown = AttackCooldownTime of the
    // crest's HeroControllerConfig (never shorter than AttackDuration).
    if (now < attackReadyAt)
        return;
    const bool up = gamepadUp || actionHeld(InputSettings::LookUp);
    const bool down = gamepadDown || actionHeld(InputSettings::LookDown);
    State *target = nullptr;
    int dir = 0; // 0 normal, 1 up, 2 down (AttackDirection)
    actionVariant.clear();
    if ((motion->dashing() || motion->sprinting()) && attackDashState) {
        target = attackDashState; // Sprint FSM: ATTACK while sprinting = dash attack
        dir = 3;
    } else if (up && !down && attackUpState) {
        target = attackUpState;
        dir = 1;
    } else if (down && !up && !motion->grounded() && motion->wallSide() == 0 && attackDownState) {
        target = attackDownState; // down attacks are aerial only
        dir = 2;
    } else {
        target = attackState;
    }
    // Attack(): cState.altAttack resets when more than AttackRecoveryTime +
    // ALT_ATTACK_RESET passed or the direction changed; otherwise the normal
    // and alternate slash objects take turns.
    if (now - lastSlashAt > qint64((crest.attackRecovery + cfg.altAttackReset) * 1000) || dir != lastAttackDir)
        lastSlashAlt = false;
    const bool useAlt = alt || lastSlashAlt;
    if (dir == 0) {
        if (useAlt && attackAltState)
            target = attackAltState;
        lastSlashAlt = !useAlt && attackAltState;
    } else if (dir == 2 && currentCrest == Wanderer) {
        if (useAlt)
            actionVariant = QStringLiteral("_alt"); // DownSlashAlt
        lastSlashAlt = !useAlt;
    } else {
        lastSlashAlt = false;
    }
    lastAttackDir = dir;
    lastSlashAt = now;
    if (motion->wallSide() != 0 && dir == 0) {
        // Wall slash: Hornet strikes away from the wall with the crest's
        // WallSlashObject; Wanderer also has its own clip for it.
        motion->setFacingLeft(motion->wallSide() > 0);
        actionVariant.clear();
        wallSlashPending = true;
        if (currentCrest == Wanderer && specialState(0))
            target = specialState(0);
    }
    if (!target)
        return;
    attackReadyAt = now + qint64(qMax(crest.attackCooldown, crest.attackDuration) * 1000);
    facingLeftState = motion->facingLeft();
    stateMachine->restartState(target);
}

void Widget::updateCharge(bool held)
{
    if (attackPressedAt < 0)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const MotionConfig &cfg = MotionConfig::instance();
    if (held) {
        // HeroController nail charge: after NAIL_CHARGE_BEGIN_TIME the charge
        // effect and its sound start; at NAIL_CHARGE_TIME the "complete"
        // sting plays and the ready loop runs until Attack is released.
        if (!attackChargedState)
            return;
        const qint64 heldMs = now - attackPressedAt;
        if (!chargeBegun && heldMs > qint64(cfg.chargeBeginTime * 1000)) {
            chargeBegun = true;
            chargeClock.start();
            audio->playAction(QStringLiteral("nail_charge"), false);
        }
        if (!chargeReady && heldMs >= qint64(cfg.chargeTime * 1000)) {
            chargeReady = true;
            chargeClock.restart();
            audio->stopAction(QStringLiteral("nail_charge"), true);
            audio->playAction(QStringLiteral("nail_charge_ready"), false);
        }
        return;
    }
    audio->stopAction(QStringLiteral("nail_charge"), true);
    audio->stopAction(QStringLiteral("nail_charge_ready"));
    if (chargeReady && attackChargedState && !homeModeEnabled) {
        facingLeftState = motion->facingLeft();
        actionVariant.clear();
        stateMachine->restartState(attackChargedState);
        attackReadyAt = now + 250;
    }
    attackPressedAt = -1;
    chargeReady = false;
    chargeBegun = false;
}

bool Widget::doJump()
{
    if (homeModeEnabled || mousePressed)
        return false;
    const auto kind = motion->pressJump();
    if (kind == HeroMotion::NoJump)
        return false;
    State *current = stateMachine->getCurrentState();
    if (isLocomotion(current) || current == dashState) {
        facingLeftState = motion->facingLeft();
        stateMachine->restartState(kind == HeroMotion::DoubleJump ? doubleJumpState : jumpState);
    }
    return true;
}

bool Widget::doDash()
{
    if (homeModeEnabled || mousePressed)
        return false;
    const HeroMotion::Input &in = motion->input();
    const int dir = (in.right ? 1 : 0) - (in.left ? 1 : 0);
    if (!motion->pressDash(dir))
        return false;
    facingLeftState = motion->facingLeft();
    stateMachine->restartState(dashState);
    return true;
}

void Widget::aiWalk(bool left, int milliseconds)
{
    aiDir = left ? -1 : 1;
    aiWalkUntil = QDateTime::currentMSecsSinceEpoch() + milliseconds;
    motion->setFacingLeft(left);
}

void Widget::performState(State *state)
{
    if (!state || homeModeEnabled)
        return;
    // Menu / auto-mode entry point.  Locomotion goes through the physics so
    // a menu "dash" or "jump" moves exactly like a key press would.
    if (state == lwalkState || state == rwalkState) {
        aiWalk(state == lwalkState, 900 + QRandomGenerator::global()->bounded(900));
        return;
    }
    bool ok = true;
    if (state == jumpState) {
        ok = doJump();
    } else if (state == doubleJumpState) {
        // Hold Jump like a player would: the first jump rises for JUMP_STEPS
        // and hangs at the top (AIR_HANG_GRAVITY recovering at AIR_HANG_ACCEL),
        // then the double jump opens the silk wings and hangs again.
        ok = doJump();
        if (ok) {
            aiJumpHeld = true;
            stepDoubleJump(0, QDateTime::currentMSecsSinceEpoch());
        }
    } else if (state == dashState) {
        ok = doDash();
    } else if (state == attackDownState && motion->grounded()) {
        // Downspike needs air: hop first, then strike near the apex.
        ok = doJump();
        if (ok)
            QTimer::singleShot(280, this, [this] {
                if (!motion->grounded() && attackDownState) {
                    facingLeftState = motion->facingLeft();
                    stateMachine->restartState(attackDownState);
                }
            });
    } else {
        facingLeftState = motion->facingLeft();
        stateMachine->restartState(state);
    }
    if (!ok && stateMachine->getCurrentState() == idleState)
        idleState->schedule();
}

void Widget::stepDoubleJump(int stage, qint64 startedAt)
{
    // stage 0: first jump, waiting for its air hang to finish
    // stage 1: double jump, waiting for its air hang to finish
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!aiJumpHeld || motion->grounded() || motion->held() || now - startedAt > 3000 ||
        (motion->phase() != HeroMotion::Airborne && motion->phase() != HeroMotion::Dashing)) {
        aiJumpHeld = false;
        return;
    }
    if (motion->airHangPhase() == 2) {
        if (stage == 0) {
            if (!doJump()) {
                aiJumpHeld = false;
                return;
            }
            stage = 1;
        } else {
            aiJumpHeld = false; // second hang done: let go of Jump
            return;
        }
    }
    QTimer::singleShot(10, this, [this, stage, startedAt] { stepDoubleJump(stage, startedAt); });
}

void Widget::beginActionMotion(const QString &name)
{
    motion->setFacingLeft(facingLeftState);
    const QString key = audioActionFor(name);
    wallSlashPending = false;
    actionVariant.clear();
    if (name == QStringLiteral("needle_throw")) {
        // Harpoon Dash FSM: the motion program comes from crest-actions.json;
        // the GIF's frames are kept in step with the physics clock.
        QFile timeline(":/gifs/harpoon-timeline.json");
        timeline.open(QIODevice::ReadOnly);
        const auto data = QJsonDocument::fromJson(timeline.readAll()).object();
        needleFrameEnds = data.value("frame_end_ms").toArray();
        needleEndMs = data.value("end_ms").toDouble(500);
        needleElapsed = 0;
        motion->setRooted(false);
        // Left/Right: a wall within 9 u takes the needle -> "Hit Wall".
        if (motion->wallDistanceAhead(9.0) >= 0)
            audio->playAction(QStringLiteral("needle_wall_hit"), false);
        motion->startProgram(key);
        physicsClock.restart();
        return;
    }
    if (name.startsWith(QStringLiteral("defence")) || name.startsWith(QStringLiteral("challenge_")) ||
        name.contains(QStringLiteral("bind"))) {
        // Parry, taunt and bind take control from the player (Relinquish-
        // Control) and run their FSM motion: parry and bind hang gravity-free
        // and decelerate, the taunt stands still with gravity on.
        motion->setRooted(true);
        motion->startProgram(key);
        return;
    }
    // Crest moves: run the FSM-derived motion program for this move.  Moves
    // without one (ordinary slashes) leave Hornet under player control, as
    // HeroController.Attack() does.
    motion->startProgram(key);
}

void Widget::endActionMotion(const QString &name)
{
    Q_UNUSED(name);
    motion->setRooted(false);
    if (motion->scripted() && !motion->mantling())
        motion->cancelScript();
}

bool Widget::isLocomotion(State *state) const
{
    return state == idleState || state == lwalkState || state == rwalkState ||
           state == lwallState || state == rwallState ||
           state == jumpState || state == doubleJumpState;
}

State *Widget::restingState() const
{
    // Sprint FSM still in charge: ground sprint (e.g. after a sprint jump
    // lands with Dash held) or the skid that ends it.
    if (motion->skidding() || (motion->sprinting() && motion->grounded()))
        return dashState;
    if (motion->wallSide() < 0)
        return lwallState;
    if (motion->wallSide() > 0)
        return rwallState;
    if (!motion->grounded())
        return stateMachine->getCurrentState() == doubleJumpState
            ? static_cast<State *>(doubleJumpState) : static_cast<State *>(jumpState);
    if (motion->runningOnGround())
        return motion->vx() < 0 ? static_cast<State *>(lwalkState) : static_cast<State *>(rwalkState);
    return idleState;
}

void Widget::returnToRest()
{
    if (homeModeEnabled)
        return;
    motion->setRooted(false);
    if (motion->scripted() && !motion->mantling())
        motion->cancelScript();
    stateMachine->changeState(restingState());
}

void Widget::syncVisual()
{
    State *current = stateMachine->getCurrentState();
    if (!current || homeModeEnabled || mousePressed)
        return;
    if (current == dashState) {
        // DashState follows dash -> skid / sprint itself and hands back to
        // the resting pose when none of them applies any more.
        facingLeftState = motion->facingLeft();
        return;
    } else if ((current == lwallState || current == rwallState) &&
               static_cast<WallState *>(current)->busy()) {
        facingLeftState = motion->facingLeft();
        return; // the mantle's landing clip finishes first
    } else if (!isLocomotion(current)) {
        return; // attacks, binds and crest arts finish on their own
    }
    State *target = restingState();
    if ((current == jumpState || current == doubleJumpState) &&
        (target == jumpState || target == doubleJumpState || target == idleState))
        target = current; // JumpState plays its own fall/landing frames
    if (target != current)
        stateMachine->changeState(target);
    current = stateMachine->getCurrentState();
    facingLeftState = motion->facingLeft();
    if (current == lwalkState || current == rwalkState)
        current->getMovie()->setSpeed(motion->sprinting() ? 150 : 100);
    // Wall states pick cling / slide / climb / mantle themselves.
}

QPointF Widget::footOffset() const
{
    return QPointF(width() / 2.0, MotionConfig::instance().footY - spriteTopCrop);
}

void Widget::positionSpriteWindow(const QPoint &canvasOrigin)
{
    // Cocoa constrains a top-level window's top edge to the visible screen,
    // even when Qt reports a negative position. Crop the transparent portion
    // above that edge and preserve the original canvas-to-feet transform.
    QPoint origin = canvasOrigin;
    const QPointF feet(origin.x() + width() / 2.0,
                       origin.y() + MotionConfig::instance().footY);
    const QRectF screen = world.screenAt(feet);
    if (screen.isValid()) {
        const double x = qBound(screen.left() + 28.0, feet.x(), screen.right() - 28.0);
        const double y = qBound(world.minimumVisibleFeetY(feet), feet.y(), screen.bottom());
        origin = QPoint(qRound(x - width() / 2.0),
                        qRound(y - MotionConfig::instance().footY));
    }
    const int crop = screen.isValid() ? qBound(0, qCeil(screen.top() - origin.y()), 559) : 0;
    const bool cropChanged = crop != spriteTopCrop;
    spriteTopCrop = crop;
    const QSize targetSize(width(), 560 - spriteTopCrop);
    if (size() != targetSize) {
        setFixedSize(targetSize);
        ui->label->setFixedSize(targetSize);
    }
    if (cropChanged)
        paintSprite();
    const QPoint target(origin.x(), origin.y() + spriteTopCrop);
    if (pos() != target)
        move(target);
}

void Widget::placeWindow()
{
    if (homeModeEnabled || mousePressed || !motion)
        return;
    const QPointF feet = motion->feet();
    positionSpriteWindow(QPoint(qRound(feet.x() - width() / 2.0),
                                qRound(feet.y() - MotionConfig::instance().footY)));
}

bool Widget::gamepadHeld(InputSettings::Action action) const
{
#ifdef HORNET_HAS_SDL2
    if (!gamepadEnabledFlag)
        return false;
    switch (action) {
    case InputSettings::Jump: return gamepadButtons.contains(int(SDL_CONTROLLER_BUTTON_A));
    case InputSettings::Dash: return gamepadButtons.contains(int(SDL_CONTROLLER_BUTTON_B));
    case InputSettings::Attack: return gamepadButtons.contains(int(SDL_CONTROLLER_BUTTON_X));
    default: return false;
    }
#else
    Q_UNUSED(action);
    return false;
#endif
}

void Widget::updateAi(HeroMotion::Input &input)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (homeTravel) {
        if (now > homeTravelDeadline) {
            homeTravel = false;
            aiDir = 0;
            setHomeMode(true); // could not path there: fade over to the door
            return;
        }
        const QPointF f = motion->feet();
        const double dx = homeAnchor.x() - f.x();
        const double dy = homeAnchor.y() - f.y();
        if (motion->grounded() && qAbs(dx) < 24) {
            if (qAbs(dy) < 6) {
                homeTravel = false;
                aiDir = 0;
                input.left = input.right = false;
                setHomeMode(true);
                return;
            }
            if (dy > 0) {
                // The door is below (Hornet is on a window): walk off the
                // nearer end of this ledge and drop down.
                if (const auto *floor = world.floorAt(f.x(), 14, f.y(), 2.0))
                    aiDir = (f.x() - floor->x0 < floor->x1 - f.x()) ? -1 : 1;
            } else {
                homeTravel = false;
                setHomeMode(true);
                return;
            }
        } else if (motion->wallSide() == 0 && qAbs(dx) >= 24) {
            aiDir = dx < 0 ? -1 : 1;
        }
        input.left = aiDir < 0;
        input.right = aiDir > 0;
        input.up = aiDir != 0;   // climb window frames on the way (Up = climb)
        return;
    }
    if (aiDir == 0)
        return;
    if (motion->wallSide() != 0 || motion->mantling()) {
        // Keep pushing while climbing a window frame; at a screen edge only
        // scramble briefly, then let go and turn around.
        aiWalkUntil = qMax(aiWalkUntil, now + 500);
        if (motion->wallSide() != 0 && motion->wallIsScreenEdge() && motion->atScreenWallTop() && motion->wallTime() > 0.7)
            aiDir = -aiDir;
    } else if (now > aiWalkUntil && motion->grounded()) {
        aiDir = 0;
    }
    input.left = aiDir < 0;
    input.right = aiDir > 0;
    input.up = aiDir != 0;       // Up climbs walls; walking into a frame climbs it
}

void Widget::physicsTick()
{
    const double dt = physicsClock.restart() / 1000.0;
    if (!motion || homeModeEnabled)
        return;
    // A drag owns the window; when it ends Hornet falls from where she was
    // released (also covers a release outside the frameless window).
    if (mousePressed && !(QApplication::mouseButtons() & Qt::LeftButton))
        mousePressed = false;
    if (mousePressed)
        return;
    if (motion->held()) {
        motion->setFeet(QPointF(pos()) + footOffset());
        motion->setHeld(false);
        // Refresh at release, so a window moved during the drag is caught at
        // its current position rather than the last periodic snapshot.
        world.refresh();
        motion->drop(true);
    }
    const bool modal = QApplication::activePopupWidget() || QApplication::activeModalWidget();
    HeroMotion::Input in;
    bool manual = false;
    if (controlModeEnabled && !modal) {
        in.left = gamepadLeft || actionHeld(InputSettings::MoveLeft);
        in.right = gamepadRight || actionHeld(InputSettings::MoveRight);
        in.up = gamepadUp || actionHeld(InputSettings::LookUp);
        in.down = gamepadDown || actionHeld(InputSettings::LookDown);
        in.jump = actionHeld(InputSettings::Jump) || gamepadHeld(InputSettings::Jump);
        in.dash = actionHeld(InputSettings::Dash) || gamepadHeld(InputSettings::Dash);
        if (in.left && in.right)
            in.left = in.right = false;
        manual = in.left || in.right;
        if (manual) {
            homeTravel = false;
            aiDir = 0;
        }
        updateCharge(actionHeld(InputSettings::Attack) || gamepadHeld(InputSettings::Attack));
    }
    if (!manual && !homeTransition)
        updateAi(in);
    manualMovementEnabled = manual;
    if (homeModeEnabled) // updateAi may have walked through the door
        return;
    if (aiJumpHeld)
        in.jump = true; // menu / auto double jump keeps Jump held for the air hang
    motion->setInput(in);
    // Sub-step so a slow frame (first decode of a large GIF) keeps real-time
    // speed instead of slowing the movement down.
    double remaining = qMin(dt, 0.25);
    do {
        const double slice = qMin(remaining, 0.02);
        motion->step(slice);
        if (stateMachine->getCurrentState() == needleThrowState)
            needleElapsed += slice * 1000;
        remaining -= slice;
    } while (remaining > 1e-4 && !homeModeEnabled);
    if (attackPressedAt >= 0 && (chargeBegun || chargeReady))
        paintSprite();
    if (stateMachine->getCurrentState() == needleThrowState && needleElapsed >= needleEndMs &&
        !motion->programRunning() && !motion->grounded()) {
        // Control is back in the air (or on a wall): no idle tail mid-air.
        returnToRest();
        syncVisual();
        placeWindow();
        return;
    }
    if (stateMachine->getCurrentState() == needleThrowState && !needleFrameEnds.isEmpty()) {
        int frame = 0;
        while (frame + 1 < needleFrameEnds.size() && needleElapsed >= needleFrameEnds[frame].toInt())
            ++frame;
        if (needleThrowState->getMovie()->currentFrameNumber() != frame)
            needleThrowState->getMovie()->jumpToFrame(frame);
    }
    syncVisual();
    placeWindow();
}

void Widget::gamepadTick()
{
    if (!gamepadEnabledFlag || !controlModeEnabled ||
        QApplication::activePopupWidget() || QApplication::activeModalWidget())
        return;
#ifdef HORNET_HAS_SDL2
    if (!gamepad) {
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            if (SDL_IsGameController(i)) {
                gamepad = SDL_GameControllerOpen(i);
                if (gamepad)
                    break;
            }
        }
        if (!gamepad)
            return;
    }
    SDL_PumpEvents();
    SDL_GameControllerUpdate();
    if (!SDL_GameControllerGetAttached(gamepad)) {
        SDL_GameControllerClose(gamepad);
        gamepad = nullptr;
        gamepadButtons.clear();
        gamepadLeft = gamepadRight = gamepadUp = gamepadDown = false;
        return;
    }
    const int axis = SDL_GameControllerGetAxis(gamepad, SDL_CONTROLLER_AXIS_LEFTX);
    gamepadLeft = axis < -8000;
    gamepadRight = axis > 8000;
    const int vertical = SDL_GameControllerGetAxis(gamepad, SDL_CONTROLLER_AXIS_LEFTY);
    gamepadUp = vertical < -8000 || SDL_GameControllerGetButton(gamepad, SDL_CONTROLLER_BUTTON_DPAD_UP);
    gamepadDown = vertical > 8000 || SDL_GameControllerGetButton(gamepad, SDL_CONTROLLER_BUTTON_DPAD_DOWN);

    const struct ButtonAction { SDL_GameControllerButton button; InputSettings::Action action; } actions[] = {
        {SDL_CONTROLLER_BUTTON_A, InputSettings::Jump},
        {SDL_CONTROLLER_BUTTON_B, InputSettings::Dash},
        {SDL_CONTROLLER_BUTTON_X, InputSettings::Attack},
        {SDL_CONTROLLER_BUTTON_Y, InputSettings::AttackAlt},
        {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, InputSettings::Defence},
        {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, InputSettings::Bind},
        {SDL_CONTROLLER_BUTTON_DPAD_LEFT, InputSettings::Special1},
        {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, InputSettings::Special2},
        {SDL_CONTROLLER_BUTTON_BACK, InputSettings::Interact},
        {SDL_CONTROLLER_BUTTON_LEFTSTICK, InputSettings::NeedleThrow}
    };
    for (const auto &mapping : actions) {
        const bool down = SDL_GameControllerGetButton(gamepad, mapping.button);
        const int id = int(mapping.button);
        const bool wasDown = gamepadButtons.contains(id);
        if (down && !wasDown) {
            gamepadButtons.insert(id);
            triggerInput(mapping.action);
        } else if (!down && wasDown) {
            gamepadButtons.remove(id);
        }
    }
#endif
}

void Widget::initState()
{
    idleState = new IdleState("idle",new QMovie(":/gifs/idle.webp"),this,stateMachine);
    connect(idleState,&IdleState::enterState,this,&Widget::on_enterState);

    const QString crestNames[CrestCount] = {
        "hunter", "wanderer", "reaper", "beast", "witch", "architect", "shaman"
    };
    auto makeAttack = [this](const QString &name, const QString &resource) {
        auto *state = new AttackState(name, new QMovie(resource), this, stateMachine);
        connect(state, &AttackState::enterState, this, &Widget::on_enterState);
        return state;
    };
    for (int i = 0; i < CrestCount; ++i) {
        const QString prefix = QString(":/gifs/crest_%1_").arg(crestNames[i]);
        crestAttackStates[i] = makeAttack(crestNames[i] + "_attack", prefix + "attack.webp");
        crestAttackAltStates[i] = nullptr;
        crestAttackUpStates[i] = nullptr;
        crestAttackDownStates[i] = nullptr;
        crestAttackDashStates[i] = nullptr;
        crestAttackChargedStates[i] = nullptr;
        crestBindGroundStates[i] = nullptr;
        crestBindAirStates[i] = nullptr;
    }
    // Missing clips are intentionally left null; the menu disables those
    // actions instead of substituting another crest's animation.
    const auto addVariant = [&](AttackState **slot, int i, const char *suffix) {
        const QString path = QString(":/gifs/crest_%1_attack_%2.webp")
                                  .arg(crestNames[i], suffix);
        if (QFile::exists(path))
            *slot = makeAttack(crestNames[i] + "_attack_" + suffix, path);
    };
    const auto addSpecial = [&](AttackState **slot, int i, const char *suffix) {
        const QString path = QString(":/gifs/crest_%1_%2.webp")
                                  .arg(crestNames[i], suffix);
        if (QFile::exists(path))
            *slot = makeAttack(crestNames[i] + "_" + suffix, path);
    };
    const char *specialNames[CrestCount][Widget::SpecialCount] = {
        {nullptr, nullptr, nullptr},
        {"wall_slash", "dash_attack_alt", nullptr},
        {"dash_upper", "v3_down_slash", nullptr},
        {"spinball", "dash_spinball", "needle_art_dash"},
        {"revenge_slash", "downspike_followup", "sprint_followup"},
        {"drill_grind", "drill_grind_charged", nullptr},
        {nullptr, nullptr, nullptr},
    };
    for (int i = 0; i < CrestCount; ++i) {
        addVariant(&crestAttackAltStates[i], i, "alt");
        addVariant(&crestAttackUpStates[i], i, "up");
        addVariant(&crestAttackDownStates[i], i, "down");
        addVariant(&crestAttackDashStates[i], i, "dash");
        addVariant(&crestAttackChargedStates[i], i, "charged");
        addSpecial(&crestBindGroundStates[i], i, "bind_ground");
        addSpecial(&crestBindAirStates[i], i, "bind_air");
        for (int j = 0; j < SpecialCount; ++j)
            if (specialNames[i][j])
                addSpecial(&crestSpecialStates[i][j], i, specialNames[i][j]);
    }
    // Use each crest's real moves for the generic slots: in game Reaper's
    // down attack is the v3 Down Slash and its dash attack the Dash Upper,
    // Beast's down attack is the SpinBall and its Needle Art the NeedleArt
    // Dash.  (Shaman's down attack is its own DownSlash + travelling
    // DownSlashEffect, crest_shaman_attack_down.webp.)
    if (crestSpecialStates[Reaper][1])
        crestAttackDownStates[Reaper] = crestSpecialStates[Reaper][1];
    if (crestSpecialStates[Reaper][0])
        crestAttackDashStates[Reaper] = crestSpecialStates[Reaper][0];
    if (crestSpecialStates[Beast][0])
        crestAttackDownStates[Beast] = crestSpecialStates[Beast][0];
    if (crestSpecialStates[Beast][2])
        crestAttackChargedStates[Beast] = crestSpecialStates[Beast][2];
    attackState = crestAttackStates[Hunter];
    attackAltState = crestAttackAltStates[Hunter];
    attackUpState = crestAttackUpStates[Hunter];
    attackDownState = crestAttackDownStates[Hunter];
    attackDashState = crestAttackDashStates[Hunter];
    attackChargedState = crestAttackChargedStates[Hunter];
    bindGroundState = crestBindGroundStates[Hunter];
    bindAirState = crestBindAirStates[Hunter];
    idleState->updateCrestActions();

    lwalkState = new LWalkState("lwalk",new QMovie(":/gifs/lwalk.webp"),this,stateMachine);
    connect(lwalkState,&LWalkState::enterState,this,&Widget::on_enterState);

    rwalkState = new RWalkState("rwalk",new QMovie(":/gifs/rwalk.webp"),this,stateMachine);
    connect(rwalkState,&RWalkState::enterState,this,&Widget::on_enterState);

    lwallState = new LWallState("lwall",new QMovie(":/gifs/wall.webp"),this,stateMachine);
    connect(lwallState,&LWallState::enterState,this,&Widget::on_enterState);

    rwallState = new RWallState("rwall",new QMovie(":/gifs/wall.webp"),this,stateMachine);
    connect(rwallState,&RWallState::enterState,this,&Widget::on_enterState);

    dashState = new DashState("dash",new QMovie(":/gifs/dash.webp"),this,stateMachine);
    connect(dashState,&DashState::enterState,this,&Widget::on_enterState);


    defenceState = new DefenceState("defence",new QMovie(":/gifs/defence.webp"),this,stateMachine);
    connect(defenceState,&DefenceState::enterState,this,&Widget::on_enterState);
    defenceGroundState = new DefenceState("defence_ground",new QMovie(":/gifs/defence_ground.webp"),this,stateMachine);
    connect(defenceGroundState,&DefenceState::enterState,this,&Widget::on_enterState);

    backState = new BackState("back",new QMovie(":/gifs/back.webp"),this,stateMachine);
    connect(backState,&BackState::enterState,this,&Widget::on_enterState);

    duckState = new DuckState("duck",new QMovie(":/gifs/duck.webp"),this,stateMachine);
    connect(duckState,&DuckState::enterState,this,&Widget::on_enterState);

    jumpState = new JumpState("jump1",new QMovie(":/gifs/jump1.webp"),this,stateMachine);
    connect(jumpState,&JumpState::enterState,this,&Widget::on_enterState);

    doubleJumpState = new JumpState("double_jump",new QMovie(":/gifs/double_jump.webp"),this,stateMachine);
    connect(doubleJumpState,&JumpState::enterState,this,&Widget::on_enterState);

    for (auto [file, dst] : {std::pair<const char *, QVector<QImage> *>{":/gifs/charge_glow.webp", &chargeGlowFrames},
                             std::pair<const char *, QVector<QImage> *>{":/gifs/charge_ready.webp", &chargeReadyFrames}}) {
        QImageReader reader(QString::fromLatin1(file));
        while (reader.canRead()) {
            const QImage img = reader.read();
            if (img.isNull())
                break;
            dst->append(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        }
    }
    needleThrowState = new AttackState("needle_throw", new QMovie(":/gifs/harpoon_dash_common.webp"),
                                       this, stateMachine);
    // Decode once at startup: decoding a wide transparent GIF on the first
    // throw can otherwise consume a significant part of the 150 ms throw.
    QMovie *needleMovie = needleThrowState->getMovie();
    needleMovie->setCacheMode(QMovie::CacheAll);
    if (needleMovie->frameCount() > 0) {
        needleMovie->jumpToFrame(needleMovie->frameCount() - 1);
        needleMovie->jumpToFrame(0);
    }
    connect(needleThrowState, &AttackState::enterState, this, &Widget::on_enterState);

    // Challenge = the game's taunt (Silk Specials FSM): the hero clip "Taunt",
    // which the Beast crest overrides with its own.
    tauntState = new AttackState("challenge_taunt", new QMovie(":/gifs/crest_taunt.webp"),
                                 this, stateMachine);
    connect(tauntState, &AttackState::enterState, this, &Widget::on_enterState);
    beastTauntState = new AttackState("challenge_beast_taunt", new QMovie(":/gifs/crest_beast_taunt.webp"),
                                      this, stateMachine);
    connect(beastTauntState, &AttackState::enterState, this, &Widget::on_enterState);

    // Bellhome starts with the source lay-down transition and then holds its
    // final sleeping frame; clicking switches to the looping seated state.
    homeState = new State("home_bell", new QMovie(":/gifs/home_bell.webp"), this, stateMachine);
    connect(homeState, &State::enterState, this, &Widget::on_enterState);
    homeWakeState = new State("home_wake", new QMovie(":/gifs/home_wake.webp"), this, stateMachine);
    connect(homeWakeState, &State::enterState, this, &Widget::on_enterState);
    connect(homeWakeState->getMovie(), &QMovie::finished, this, [this] {
        if (homeModeEnabled && stateMachine->getCurrentState() == homeWakeState) {
            stateMachine->changeState(homeSitState);
            if (homeWakeTimer)
                homeWakeTimer->start(7000);
        }
    });
    homeSitState = new State("home_sit", new QMovie(":/gifs/home_sit.webp"), this, stateMachine);
    connect(homeSitState, &State::enterState, this, &Widget::on_enterState);
}

void Widget::on_enterState(){

    /* 设置动画 */
    QMovie *movie=stateMachine->getCurrentState()->getMovie();
    disconnect(frameConnection);
    ui->label->setMovie(nullptr);
    frameConnection=connect(movie,&QMovie::frameChanged,this,[this](int){paintSprite();});
    if (!stateMachine->getCurrentState()->getName().startsWith(QStringLiteral("home_")))
        ColorGrade::instance().prepare(movie->fileName());
    paintSprite();

    // Every animation uses the same 640x560 canvas and game-space pivot.
    // Include complete weapon trails without scaling the character. Do not
    // derive the window size from QMovie::frameRect(): during a state switch
    // that value can briefly describe a decoded frame and causes visible
    // jumps/zooming.
    if (homeModeEnabled)
        spriteTopCrop = 0;
    // Wide moves (harpoon, charged slashes) render on a wider canvas that
    // is still centred on Hornet's pivot; read the width from the GIF header.
    int canvasWidth = 640;
    if (!homeModeEnabled) {
        const QSize gifSize = QImageReader(movie->fileName()).size();
        if (gifSize.width() > 640)
            canvasWidth = gifSize.width();
    }
    const QSize spriteCanvas = homeModeEnabled ? homeCanvasClip.size()
                                               : QSize(canvasWidth, 560 - spriteTopCrop);
    this->setFixedSize(spriteCanvas);
    ui->label->setFixedSize(spriteCanvas);

    /* 设置居中显示 */
    ui->label->setAlignment(Qt::AlignCenter);
    placeWindow();
}
void Widget::drawChargeGlow(QPixmap &frame) const
{
    // HeroController nail charge: "NA Charge" glows from NAIL_CHARGE_BEGIN_TIME,
    // "NA Charged" loops once the charge is complete, until Attack is released.
    if (attackPressedAt < 0 || (!chargeBegun && !chargeReady) || frame.isNull())
        return;
    const QString file = chargeReady ? QStringLiteral(":/gifs/charge_ready.webp")
                                     : QStringLiteral(":/gifs/charge_glow.webp");
    const QVector<QImage> &frames = chargeReady ? chargeReadyFrames : chargeGlowFrames;
    const PhasedTimeline *tl = PhasedTimeline::find(file);
    if (frames.isEmpty() || !tl)
        return;
    const int i = tl->frameAt(QStringLiteral("loop"), chargeClock.elapsed());
    if (i < 0 || i >= frames.size())
        return;
    QPainter p(&frame);
    p.drawImage((frame.width() - frames[i].width()) / 2, 0, frames[i]);
}

void Widget::paintSprite()
{
    State *state=stateMachine->getCurrentState();
    if (!state) return;
    QMovie *movie=state->getMovie();
    QPixmap frame=movie->currentPixmap();
    const QString name=state->getName();
    // Silksong's hero shader + camera grade (bloom, curves, saturation).
    if (!name.startsWith(QStringLiteral("home_")))
        frame=ColorGrade::instance().frame(movie->fileName(), movie->currentFrameNumber(), frame);
    if (!name.startsWith(QStringLiteral("home_")))
        drawChargeGlow(frame);
    // Walk GIFs already encode their side. All other source sprites face left.
    const bool directional=name=="lwalk" || name=="rwalk";
    const bool facingLeft = state->facesWall() ? !facingLeftState : facingLeftState;
    if (!directional && !name.startsWith(QStringLiteral("home_")) && !facingLeft)
        frame=frame.transformed(QTransform().scale(-1,1));
    if (homeModeEnabled && !frame.isNull() && !homeCanvasClip.isEmpty())
        frame = frame.copy(homeCanvasClip);
    if (!homeModeEnabled && spriteTopCrop > 0 && !frame.isNull())
        frame = frame.copy(0, spriteTopCrop, frame.width(), frame.height() - spriteTopCrop);
    // The sprites are 1 texel per point.  On a Retina / 4K screen Qt would
    // blow each texel up to a hard 2x2 block (nearest neighbour), which made
    // the cloak, legs and needle look pixelated.  The game samples its atlas
    // with bilinear filtering, so upscale smoothly to the device resolution.
    const qreal dpr = devicePixelRatioF();
    if (dpr > 1.0 && !frame.isNull()) {
        frame.setDevicePixelRatio(1.0);
        frame = frame.scaled(QSize(qRound(frame.width() * dpr), qRound(frame.height() * dpr)),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        frame.setDevicePixelRatio(dpr);
    }
    ui->label->setPixmap(frame);
}
void Widget::mousePressEvent(QMouseEvent *event){
    if (controlModeEnabled) {
        for (int i = 0; i < InputSettings::ActionCount; ++i) {
            const auto action = InputSettings::Action(i);
            if (inputSettings.mouseButton(action) != int(event->button())) continue;
            setFocus(Qt::MouseFocusReason);
            if (!pressedMouseButtons.contains(int(event->button()))) {
                pressedMouseButtons.insert(int(event->button()));
                triggerInput(action);
            }
            event->accept();
            return;
        }
    }
    if (event->button()==Qt::RightButton) {
        idleState->showMenu(event->globalPosition().toPoint());
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && homeModeEnabled) {
        // Clicking Hornet in Bellhome wakes her into the seated pose.  The
        // inactivity timer puts her back to sleep without leaving Bellhome.
        wakeHome();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton)
    {
        idleState->cancelSequence();
        homeTravel = false;
        aiDir = 0;
        mousePressed=true;
        motion->setHeld(true);
        mousePoint = event->globalPosition().toPoint() - frameGeometry().topLeft()
                     + QPoint(0, spriteTopCrop);
        // A manual drag owns the window position.  Stop an automatic/action
        // state first so its animation cannot keep moving the window under
        // the pointer.  Defence is the one intentional exception: its
        // press handler turns the input into the counterattack state.
        State *current = stateMachine->getCurrentState();
        if (current && current != idleState && current != defenceState && current != defenceGroundState && !homeModeEnabled)
            stateMachine->changeState(idleState);
    }
    emit mouseEvent(event,mousePoint,State::MY_MOUSE_PRESS);
    QWidget::mousePressEvent(event);
}
void Widget::mouseMoveEvent(QMouseEvent *event){
    // If the pointer was released outside the frameless window, Qt may not
    // deliver mouseReleaseEvent.  Clear the stale drag state before moving.
    if (mousePressed && !(QApplication::mouseButtons() & Qt::LeftButton))
        mousePressed = false;
    if (mousePressed)
    {
        emit mouseEvent(event,mousePoint,State::MY_MOUSE_MOVE);
        positionSpriteWindow(event->globalPosition().toPoint() - mousePoint);
    }

    QWidget::mouseMoveEvent(event);
}
void Widget::mouseDoubleClickEvent(QMouseEvent *event)
{
    mousePressEvent(event);
}

void Widget::mouseReleaseEvent(QMouseEvent *event){
    if (pressedMouseButtons.remove(int(event->button()))) {
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton)
        mousePressed=false;
    emit mouseEvent(event,mousePoint,State::MY_MOUSE_RELEASE);
    QWidget::mouseReleaseEvent(event);
}

void Widget::keyPressEvent(QKeyEvent *event)
{
    if (!controlModeEnabled || event->isAutoRepeat()) {
        event->ignore();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        setControlMode(false);
        idleState->cancelSequence();
        stateMachine->changeState(idleState);
        event->accept();
        return;
    }
    if (pressedKeys.contains(event->key())) {
        event->accept();
        return;
    }
    pressedKeys.insert(event->key(), InputSettings::fromEvent(event->key(), event->modifiers()));
    // Prefer an exact modified binding before falling back to a plain key.
    int match = -1;
    for (int i = 0; i < InputSettings::ActionCount; ++i) {
        const auto action = InputSettings::Action(i);
        if (!isBound(action, event->key(), event->modifiers())) continue;
        if (match < 0) match = i;
        if (inputSettings.key(action) == InputSettings::fromEvent(event->key(), event->modifiers())) {
            match = i;
            break;
        }
    }
    if (match >= 0) triggerInput(InputSettings::Action(match));
    event->accept();
}

void Widget::keyReleaseEvent(QKeyEvent *event)
{
    if (!controlModeEnabled || event->isAutoRepeat()) {
        event->ignore();
        return;
    }
    // Release by physical key, even when Shift/Ctrl was released first.
    pressedKeys.remove(event->key());
    event->accept();
}

void Widget::focusOutEvent(QFocusEvent *event)
{
    clearHeldInput();
    QWidget::focusOutEvent(event);
}
void Widget::enterEvent(QEnterEvent *event){
    /* 当鼠标进入窗口时，改变鼠标指针为手型 */
    QApplication::setOverrideCursor(Qt::ClosedHandCursor);
    QWidget::enterEvent(event);
}
void Widget::leaveEvent(QEvent *event){
    /* 当鼠标离开窗口时，恢复默认指针 */
    QApplication::restoreOverrideCursor();
    QWidget::leaveEvent(event);
}
void Widget::moveEvent(QMoveEvent *event)
{
    // Position is owned by HeroMotion (feet on floors/window tops); the
    // canvas may hang below the work area, which is intended.
    QWidget::moveEvent(event);
}

void Widget::setColorGrade(const QString &id)
{
    ColorGrade::instance().setPreset(id);
    if (State *state = stateMachine->getCurrentState())
        ColorGrade::instance().prepare(state->getMovie()->fileName());
    QSettings().setValue(QStringLiteral("Graphics/colorGrade"), id.isEmpty() ? QStringLiteral("off") : id);
    paintSprite();
}

QString Widget::colorGrade() const
{
    return ColorGrade::instance().presetId();
}
