#include "heromotion.h"
#include "motionconfig.h"

#include <QtMath>

namespace {
constexpr double FootHalf = 14.0; // half width of the standing footprint, points
const MotionConfig &cfg() { return MotionConfig::instance(); }
}

HeroMotion::HeroMotion(PlatformWorld *world, QObject *parent)
    : QObject(parent), world(world)
{
}

int HeroMotion::inputDirection() const
{
    return (in.right ? 1 : 0) - (in.left ? 1 : 0);
}

void HeroMotion::setHeld(bool held)
{
    heldFlag = held;
    if (held) {
        velocity = {};
        sprintFlag = false;
        skidFlag = false;
        jumping = doubleJumping = airSprint = false;
        programActive = false;
        mantle = false;
        if (phaseValue == WallCling || phaseValue == Scripted || phaseValue == Dashing)
            phaseValue = Airborne;
    }
}

void HeroMotion::drop(bool snapToWindow)
{
    // A dragged sprite can overlap a window frame before it is released.
    // Recover the nearby visible edge rather than falling through a one-way
    // platform whose top has already been crossed while held.
    const MotionConfig &cfg = MotionConfig::instance();
    velocity = {};
    mantle = false;
    const double visibleY = world->minimumVisibleFeetY(pos);
    const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 3.0);
    if (floor && floor->y >= visibleY) {
        land(floor);
    } else if (snapToWindow) {
        const auto *top = world->nearbyWindowTop(pos.x(), FootHalf, pos.y(), 24.0, cfg.bodyHeight + 24.0);
        if (top && top->y >= visibleY) {
            pos.setY(top->y);
            land(top);
        } else if (const auto *wall = world->nearbyWindowWall(
                       pos.x(), pos.y() - cfg.bodyHeight, pos.y() - 6.0,
                       cfg.halfWidth + 24.0, 20.0)) {
            grabWall(wall);
        } else {
            becomeAirborne();
        }
    } else {
        becomeAirborne();
    }
    if (pos.y() < visibleY)
        pos.setY(visibleY);
}

void HeroMotion::step(double dt)
{
    if (heldFlag)
        return;
    // Unity runs HeroController movement in FixedUpdate: step the body on
    // the game's fixed time step (0.02 s) so step-counted jumps, decelerations
    // and accelerations behave exactly like the game.
    const double fixed = cfg().fixedStep;
    accumulator = qMin(accumulator + qBound(0.0, dt, 0.1), fixed * 6);
    while (accumulator >= fixed) {
        accumulator -= fixed;
        fixedStep(fixed);
        if (heldFlag)
            break;
    }
}

void HeroMotion::fixedStep(double dt)
{
    dashCooldown = qMax(0.0, dashCooldown - dt);
    inputLock = qMax(0.0, inputLock - dt);
    coyote = qMax(0.0, coyote - dt);
    if (phaseValue == Dashing || sprintFlag)
        sprintTime += dt;
    followSurfaces();
    switch (phaseValue) {
    case Dashing: stepDash(dt); break;
    case WallCling: stepWall(dt); break;
    case Scripted: programActive ? stepProgram(dt) : stepScript(dt); break;
    default: stepFree(dt); break;
    }
    // Never leave the desktop: if a window vanished or the screen layout
    // changed, put Hornet back on the work-area floor.
    const QRectF screen = world->screenAt(pos);
    if (screen.isValid()) {
        const double floorY = screen.top() + screen.height();
        const double hw = cfg().halfWidth;
        if (!world->insideScreens(pos)) {
            // Pushed outside every screen (e.g. a window moved under a
            // lunge): pull back onto the nearest one.
            pos.setX(qBound(screen.left() + hw, pos.x(), screen.left() + screen.width() - hw));
            pos.setY(qBound(world->screenTopAt(pos), pos.y(), floorY));
            if (phaseValue == WallCling)
                releaseWall();
            if (phaseValue == Grounded || phaseValue == WallCling)
                becomeAirborne();
        }
        const double visibleY = world->minimumVisibleFeetY(pos);
        if (pos.y() < visibleY) {
            pos.setY(visibleY);
            if (velocity.y() < 0) velocity.setY(0);
            jumping = doubleJumping = false;
            if (phaseValue == Grounded || mantle) {
                mantle = false;
                becomeAirborne();
            }
        }
        if (pos.y() > floorY + 1) {
            pos.setY(floorY);
            if (const auto *floor = world->floorAt(pos.x(), FootHalf, floorY, 3.0))
                land(floor);
        }
    }
}

void HeroMotion::followSurfaces()
{
    // Standing on (or clinging to) a window that moved: ride along with it,
    // like a moving platform in the game.  A closed window drops Hornet.
    if (phaseValue == Grounded && groundWindow) {
        if (!world->hasWindow(groundWindow)) {
            becomeAirborne();
            return;
        }
        const QRectF r = world->windowRect(groundWindow);
        if (groundRect.isValid() && r != groundRect)
            pos += QPointF(r.left() - groundRect.left(), r.top() - groundRect.top());
        groundRect = r;
    } else if (phaseValue == WallCling && wallWindow) {
        if (!world->hasWindow(wallWindow)) {
            releaseWall();
            becomeAirborne();
            return;
        }
        const QRectF r = world->windowRect(wallWindow);
        if (wallRect.isValid() && r != wallRect) {
            const QPointF delta(r.left() - wallRect.left(), r.top() - wallRect.top());
            pos += delta;
            wallX += delta.x();
            wallTop += delta.y();
            wallBottom += delta.y();
        }
        wallRect = r;
    }
}

const PlatformWorld::Wall *HeroMotion::moveX(double dx)
{
    if (qFuzzyIsNull(dx))
        return nullptr;
    const MotionConfig &cfg = MotionConfig::instance();
    const int side = dx > 0 ? 1 : -1;
    const double prevEdge = pos.x() + side * cfg.halfWidth;
    const double newEdge = prevEdge + dx;
    const auto *wall = world->wallCrossed(prevEdge, newEdge, pos.y() - cfg.bodyHeight, pos.y() - 6);
    if (wall) {
        pos.setX(wall->x - side * cfg.halfWidth);
        return wall;
    }
    pos.rx() += dx;
    return nullptr;
}

bool HeroMotion::moveY(double dy)
{
    double newY = pos.y() + dy;
    if (dy > 0) {
        if (const auto *floor = world->floorCrossed(pos.x(), FootHalf, pos.y(), newY)) {
            pos.setY(floor->y);
            land(floor);
            return true;
        }
    } else if (dy < 0) {
        const QRectF screen = world->screenAt(pos);
        // Allow the feet up to the physical top edge, including the menu-bar
        // area. The sprite can extend outside the screen while jumping onto a
        // high window; collision height must not block its feet 180px below it.
        const double topY = world->minimumVisibleFeetY(pos);
        if (screen.isValid() && newY < topY) {
            newY = topY;
            velocity.setY(0);
            jumping = doubleJumping = false;
        }
    }
    pos.setY(newY);
    return false;
}

void HeroMotion::land(const PlatformWorld::Floor *floor)
{
    const double impact = velocity.y();
    const bool wasGrounded = phaseValue == Grounded;
    hardLandingFlag = !wasGrounded && fallTimer > MotionConfig::instance().bigFallTime;
    airCarry = 0;
    fallTimer = 0;
    phaseValue = Grounded;
    pos.setY(floor->y);
    velocity.setY(0);
    jumping = doubleJumping = airSprint = false;
    didAirHang = false;
    gravityScale = 1.0;
    doubleUsed = false;
    airDashesUsed = 0;
    mantle = false;
    groundWindow = floor->window;
    groundRect = floor->window ? world->windowRect(floor->window) : QRectF();
    if (!wasGrounded)
        emit landed(impact);
}

void HeroMotion::becomeAirborne()
{
    if (phaseValue == Grounded)
        coyote = MotionConfig::instance().coyoteTime;
    phaseValue = Airborne;
    skidFlag = false;
    groundWindow = 0;
    groundRect = QRectF();
}

void HeroMotion::startSkid()
{
    // Sprint FSM: Do Sprint Skid sets the run speed to Sprint Speed Regular
    // (20 u/s) forward; Skid End 1 (0.2 s clip) and Skid End 2 (0.05 s) then
    // DecelerateXY by 0.85 per step, or 0.95 after a sprint longer than
    // Sprint Grace (0.3 s).  Any move input ends the skid ("Will Move").
    const MotionConfig &cfg = MotionConfig::instance();
    const int d = facingLeftFlag ? -1 : 1;
    skidFlag = true;
    skidTimer = 0.25;
    skidDecel = sprintTime < 0.3 ? 0.85 : 0.95;
    sprintFlag = false;
    velocity.setX(d * qMin(qAbs(velocity.x()), cfg.px(cfg.sprintSpeed)));
    if (qAbs(velocity.x()) < cfg.px(cfg.sprintSpeed) * 0.5)
        velocity.setX(d * cfg.px(cfg.sprintSpeed));
}

void HeroMotion::stepFree(double dt)
{
    const MotionConfig &cfg = MotionConfig::instance();
    int dir = rootedFlag ? 0 : inputDirection();
    if (dir && inputLock <= 0 && !rootedFlag && !skidFlag)
        facingLeftFlag = dir < 0;
    if (sprintFlag && (!in.dash || dir == 0 || (dir < 0) != sprintLeft)) {
        sprintFlag = false;
        // Ground Sprint -> SKID END when the stick is released; releasing
        // only Dash while still holding a direction runs on.
        if (phaseValue == Grounded && dir == 0 && !rootedFlag)
            startSkid();
    }
    if (skidFlag) {
        if (phaseValue != Grounded || dir != 0 || rootedFlag) {
            skidFlag = false;           // Skid End: Will Move / left the ground
        } else {
            velocity.rx() *= skidDecel;
            skidTimer -= dt;
            if (skidTimer <= 0) {
                skidFlag = false;       // Regain Control Normal
                velocity.setX(0);
            }
        }
    }
    if (dir && skidFlag == false && inputLock <= 0 && !rootedFlag)
        facingLeftFlag = dir < 0;
    if ((inputLock <= 0 || rootedFlag) && !airSprint && !skidFlag && !(sprintFlag && phaseValue == Grounded))
        velocity.setX(dir * cfg.px(sprintFlag ? cfg.sprintSpeed : cfg.runSpeed));
    if (!qFuzzyIsNull(airCarry)) {
        // DecayingVelocity (e.g. HarpoonDashEnd): decays every fixed step,
        // is skipped while there is move input, cancelled by turning round.
        airCarry -= airCarry * airCarryDecay * dt;
        if (phaseValue != Airborne || qAbs(airCarry) < cfg.px(0.01) || (dir && (dir > 0) != (airCarry > 0)))
            airCarry = 0;
        else if (dir == 0 && !airSprint)
            velocity.rx() += airCarry;
    }

    if (airSprint) {
        // Sprint FSM "Air Sprint": AccelerateToX toward Air Sprint Speed
        // (1.1 per fixed step) with gravity off for the state's 0.235 s.
        const int d = facingLeftFlag ? -1 : 1;
        double v = velocity.x() * d / cfg.ppu;
        v = v > cfg.airSprintSpeed ? qMax(cfg.airSprintSpeed, v - cfg.sprintAccel)
                                   : qMin(cfg.airSprintSpeed, v + cfg.sprintAccel);
        velocity.setX(d * cfg.px(v));
        airSprintTimer -= dt;
        if (airSprintTimer <= 0)
            airSprint = false;
    } else if (sprintFlag && phaseValue == Grounded) {
        // Ground Sprint: start at Dash Speed, AccelerateToX to Sprint Speed.
        const int d = sprintLeft ? -1 : 1;
        double v = qAbs(velocity.x()) / cfg.ppu;
        v = v > cfg.sprintSpeed ? qMax(cfg.sprintSpeed, v - cfg.sprintAccel)
                                : qMin(cfg.sprintSpeed, v + cfg.sprintAccel);
        velocity.setX(d * cfg.px(v));
    }

    if (phaseValue == Airborne) {
        // HeroController.FixedUpdate: Jump() / DoubleJump() set the rise
        // speed per fixed step; JumpReleased() halves it once the minimum
        // steps have passed.  Physics2D then adds gravity * gravityScale.
        double vy = -velocity.y() / cfg.ppu;            // game units, up +
        if (jumping) {
            if (!in.jump && vy > 0 && jumpedSteps >= cfg.jumpStepsMin) {
                vy *= 0.5;
                jumping = false;
            } else if (jumpStepCount <= cfg.jumpSteps) {
                vy = cfg.jumpSpeed;
                ++jumpStepCount;
                ++jumpedSteps;
            } else {
                jumping = false;
            }
        }
        if (doubleJumping) {
            if (doubleJumpSteps <= cfg.doubleJumpRiseSteps + cfg.doubleJumpFallSteps) {
                if (doubleJumpSteps > cfg.doubleJumpFallSteps)
                    vy = cfg.jumpSpeed * 1.1;
                ++doubleJumpSteps;
            } else {
                doubleJumping = false;
            }
        }
        // Air hang: the first time Hornet starts to fall gravity drops to
        // AIR_HANG_GRAVITY and recovers at AIR_HANG_ACCEL/s while Jump is held.
        // (Not during DoubleJump()'s own fall/rise steps: the hang belongs to
        // the top of the double jump, not to its brief dip before the boost.)
        if (!didAirHang && vy < 0 && !doubleJumping) {
            gravityScale = cfg.airHangGravity;
            didAirHang = true;
        }
        if (gravityScale < 1.0)
            gravityScale += cfg.airHangAccel * dt;
        if (gravityScale < 1.0 && !in.jump)
            gravityScale = 1.0;
        gravityScale = qMin(gravityScale, 1.0);
        if (!airSprint)
            vy -= cfg.gravity * gravityScale * dt;
        else
            vy = 0;
        vy = qMax(vy, -cfg.maxFallSpeed);
        velocity.setY(-cfg.px(vy));
        // FallCheck(): time spent at terminal velocity decides a hard landing.
        fallTimer = vy <= -cfg.maxFallSpeed + 1e-6 ? fallTimer + dt : 0.0;
    }

    if (const auto *wall = moveX(velocity.x() * dt)) {
        const bool toward = (wall->solidSide > 0 && dir > 0) || (wall->solidSide < 0 && dir < 0);
        velocity.setX(0);
        if (toward && phaseValue == Airborne && !rootedFlag) {
            // Ledge grab: the window's top edge is within reach of her hands
            // (between her feet and ~85% of her height above them) -> catch
            // the corner and pull up instead of clinging below it.
            const double reach = pos.y() - wall->y0;
            if (wall->window && reach > 0 && reach <= cfg.bodyHeight * 0.85 &&
                tryMantle(wall->solidSide, wall->window, wall->x, wall->y0))
                return;
            grabWall(wall);
            return;
        }
        if (toward && in.up && phaseValue == Grounded && !rootedFlag) {
            // Running into a window frame with Up held: after a short push
            // Hornet grabs it and starts scrambling up.
            pushTimer += dt;
            if (pushTimer >= cfg.wallGrabDelay) {
                grabWall(wall);
                return;
            }
        }
    } else {
        pushTimer = 0;
    }

    if (phaseValue == Grounded) {
        const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 2.0);
        if (floor) {
            pos.setY(floor->y);
            if (floor->window != groundWindow) {
                groundWindow = floor->window;
                groundRect = floor->window ? world->windowRect(floor->window) : QRectF();
            }
        } else {
            becomeAirborne();
        }
    } else {
        moveY(velocity.y() * dt);
    }
}

HeroMotion::JumpKind HeroMotion::pressJump()
{
    const MotionConfig &cfg = MotionConfig::instance();
    if (heldFlag || rootedFlag || phaseValue == Scripted)
        return NoJump;
    skidFlag = false; // Skid End: JUMP -> Ground Jump Cancel
    const auto startJump = [&] {
        // HeroJump(): Jump() then holds JUMP_SPEED for up to JUMP_STEPS steps.
        jumping = true;
        doubleJumping = false;
        jumpStepCount = 0;
        jumpedSteps = 0;
        didAirHang = false;
        gravityScale = 1.0;
        velocity.setY(-cfg.px(cfg.jumpSpeed));
    };
    if (phaseValue == WallCling) {
        const int away = -wallSideValue;
        releaseWall();
        phaseValue = Airborne;
        velocity.setX(away * cfg.px(cfg.wallJumpKick));
        startJump();
        inputLock = cfg.wallJumpLock;
        facingLeftFlag = away < 0;
        doubleUsed = false;
        airDashesUsed = 0;
        emit jumped(WallJump);
        return WallJump;
    }
    const bool fromDash = phaseValue == Dashing;
    const bool onGround = phaseValue == Grounded || coyote > 0 || (fromDash && dashFromGround);
    if (fromDash) {
        // Jumping out of a dash keeps sprint momentum when Dash is held.
        if (in.dash && inputDirection() == dashDirection) {
            sprintFlag = true;
            sprintLeft = dashDirection < 0;
        }
        phaseValue = Airborne;
        dashCooldown = cfg.dashCooldown;
        emit dashEnded();
    }
    if (onGround) {
        becomeAirborne();
        coyote = 0;
        airSprint = false;
        startJump();
        emit jumped(GroundJump);
        return GroundJump;
    }
    if (!doubleUsed) {
        // DoDoubleJump(): clamp the fall to MAX_FALL_VELOCITY_DJUMP, then
        // DoubleJump() waits DOUBLE_JUMP_FALL_STEPS and rises at
        // JUMP_SPEED * 1.1 for DOUBLE_JUMP_RISE_STEPS.
        doubleUsed = true;
        phaseValue = Airborne;
        airSprint = false;
        if (jumping && jumpStepCount <= cfg.jumpSteps)
            velocity.setY(-cfg.px(cfg.jumpSpeed));
        jumping = false;
        if (velocity.y() > cfg.px(cfg.doubleJumpFallClamp))
            velocity.setY(cfg.px(cfg.doubleJumpFallClamp));
        if (jumpedSteps < cfg.jumpStepsMin)
            jumpedSteps = cfg.jumpStepsMin;
        doubleJumping = true;
        doubleJumpSteps = 0;
        // The double jump gets its own hang at the top while Jump is held.
        didAirHang = false;
        gravityScale = 1.0;
        emit jumped(DoubleJump);
        return DoubleJump;
    }
    return NoJump;
}

bool HeroMotion::pressDash(int direction)
{
    const MotionConfig &cfg = MotionConfig::instance();
    if (heldFlag || rootedFlag || dashCooldown > 0 || phaseValue == Scripted || phaseValue == Dashing)
        return false;
    if (phaseValue == Airborne && airDashesUsed >= cfg.airDashes)
        return false;
    if (phaseValue == WallCling) {
        direction = -wallSideValue;
        releaseWall();
        phaseValue = Airborne;
    }
    if (direction == 0)
        direction = facingLeftFlag ? -1 : 1;
    facingLeftFlag = direction < 0;
    dashDirection = direction;
    dashFromGround = phaseValue == Grounded;
    // HeroDash(): DASH_TIME on the ground, AIR_DASH_TIME in the air, at
    // DASH_SPEED with gravity off.  The Sprint FSM takes over afterwards.
    dashTimer = dashFromGround ? cfg.dashTime : cfg.airDashTime;
    if (!dashFromGround)
        ++airDashesUsed;
    sprintFlag = false;
    skidFlag = false;
    sprintTime = 0;
    airSprint = false;
    jumping = doubleJumping = false;
    velocity = QPointF(direction * cfg.px(cfg.dashSpeed), 0);
    phaseValue = Dashing;
    emit dashStarted();
    return true;
}

void HeroMotion::stepDash(double dt)
{
    const MotionConfig &cfg = MotionConfig::instance();
    velocity = QPointF(dashDirection * cfg.px(cfg.dashSpeed), 0);
    if (const auto *wall = moveX(velocity.x() * dt)) {
        if (!dashFromGround) {
            dashCooldown = cfg.dashCooldown;
            emit dashEnded();
            grabWall(wall);
            return;
        }
        endDash();
        return;
    }
    if (dashFromGround) {
        // A ground dash that leaves a ledge carries on horizontally, then
        // falls once it ends, as in the game.
        if (const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 2.0)) {
            groundWindow = floor->window;
            groundRect = floor->window ? world->windowRect(floor->window) : QRectF();
        } else {
            dashFromGround = false;
            groundWindow = 0;
        }
    }
    dashTimer -= dt;
    if (dashTimer <= 0)
        endDash();
}

void HeroMotion::endDash()
{
    const MotionConfig &cfg = MotionConfig::instance();
    dashCooldown = cfg.dashCooldown;
    // FinishedDashing() sends TRY SPRINT: on the ground Hornet keeps
    // sprinting while Dash is held; in the air the Sprint FSM's
    // "Air Sprint" carries her flat for 0.235 s.
    velocity.setY(0);
    if (const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 2.0)) {
        const bool sprint = in.dash && inputDirection() == dashDirection;
        phaseValue = Airborne; // land() emits from a non-grounded phase
        land(floor);
        if (sprint) {
            sprintFlag = true;
            sprintLeft = dashDirection < 0;
        } else if (inputDirection() == 0) {
            // Dashed -> TRY SPRINT -> Ground Sprint with Sprint Stop Wait 0:
            // a tapped dash immediately becomes the sprint skid.
            startSkid();
        }
    } else {
        phaseValue = Airborne;
        groundWindow = 0;
        airSprint = true;
        airSprintTimer = cfg.airSprintTime;
        if (in.dash && inputDirection() == dashDirection) {
            sprintFlag = true;
            sprintLeft = dashDirection < 0;
        }
    }
    emit dashEnded();
}

void HeroMotion::grabWall(const PlatformWorld::Wall *wall)
{
    const MotionConfig &cfg = MotionConfig::instance();
    const bool wasGrounded = phaseValue == Grounded;
    phaseValue = WallCling;
    airCarry = 0;
    wallSideValue = wall->solidSide;
    wallWindow = wall->window;
    wallRect = wall->window ? world->windowRect(wall->window) : QRectF();
    wallX = wall->x;
    wallTop = wall->y0;
    wallBottom = wall->y1;
    wallTimer = 0;
    pushTimer = 0;
    sprintFlag = false;
    skidFlag = false;
    jumping = doubleJumping = airSprint = false;
    doubleUsed = false;
    airDashesUsed = 0;
    velocity = {};
    groundWindow = 0;
    groundRect = QRectF();
    pos.setX(wallX - wallSideValue * cfg.wallSnap);
    // Lift the feet off the floor so the slide does not immediately "land".
    if (wasGrounded)
        pos.ry() -= 2;
    facingLeftFlag = wallSideValue > 0; // clinging Hornet faces away from the wall
    emit wallGrabbed(wallSideValue);
}

bool HeroMotion::tryMantle(int side, quint32 window, double edgeX, double top)
{
    // Screen walls border the inside of the display; windows are on the
    // opposite side.  A maximized window can share the screen edge, so step
    // inward when looking for its top instead of off-screen.
    const MotionConfig &cfg = MotionConfig::instance();
    const double overX = edgeX + (window ? side : -side) * (cfg.halfWidth + 10);
    const auto *floor = world->floorAt(overX, 4, top, 2.5);
    if (!floor || floor->y < world->minimumVisibleFeetY(QPointF(overX, floor->y)))
        return false;
    // Mantle: pull up to the edge, then step onto it.
    if (phaseValue == WallCling)
        climbingFlag = false;
    wallSideValue = side;
    wallWindow = window;
    wallX = edgeX;
    facingLeftFlag = side > 0;      // as on the wall; the pull-up faces the ledge
    mantle = true;
    phaseValue = Scripted;
    scriptTime = 0;
    scriptDuration = cfg.mantleTime;
    mantleStart = pos;
    mantleCorner = QPointF(pos.x(), floor->y);
    mantleEnd = QPointF(overX, floor->y);
    jumping = doubleJumping = airSprint = false;
    velocity = {};
    emit mantled();
    return true;
}

void HeroMotion::releaseWall()
{
    // While clinging the sprite hugs the wall line, so the collision box
    // overlaps it.  Step back out so the next move collides normally.
    if (phaseValue == WallCling)
        pos.setX(wallX - wallSideValue * (MotionConfig::instance().halfWidth + 0.5));
    climbingFlag = false;
    wallWindow = 0;
    wallRect = QRectF();
    if (phaseValue == WallCling)
        phaseValue = Airborne;
}

void HeroMotion::stepWall(double dt)
{
    const MotionConfig &cfg = MotionConfig::instance();
    // Re-read the wall: windows move and their visible spans change.
    const auto *wall = world->findWall(wallWindow, wallSideValue, wallX, pos.y() - cfg.bodyHeight * 0.5);
    if (!wall || qAbs(wall->x - wallX) > 2.5) {
        releaseWall();
        becomeAirborne();
        return;
    }
    wallX = wall->x;
    wallTop = wall->y0;
    wallBottom = wall->y1;
    pos.setX(wallX - wallSideValue * cfg.wallSnap);
    wallTimer += dt;

    const int dir = inputDirection();
    const bool toward = dir == wallSideValue;
    const bool away = dir == -wallSideValue;
    if (away && inputLock <= 0) {
        releaseWall();
        velocity = QPointF(-wallSideValue * cfg.px(cfg.runSpeed) * 0.5, 0);
        becomeAirborne();
        return;
    }
    // Up climbs; holding toward the wall clings in place; Down slides fast;
    // no input slides down the wall.
    climbingFlag = in.up && !in.down;
    holdingFlag = toward && !in.up && !in.down;
    if (climbingFlag)
        velocity.setY(-cfg.px(cfg.wallClimbSpeed));
    else if (holdingFlag)
        velocity.setY(0);
    else
        velocity.setY(cfg.px(in.down ? cfg.wallSlideFastSpeed : cfg.wallSlideSpeed));

    double newY = pos.y() + velocity.y() * dt;
    // The hands reach the top edge when the feet are ~45% of the body below it.
    // Screen edges have no platform to mantle onto; allow climbing to the
    // top of the visible area instead of stopping a body-length below it.
    const double reachY = qMax(wallTop + (wallWindow ? cfg.bodyHeight * 0.45 : 1.0),
                               world->minimumVisibleFeetY(pos));
    if (climbingFlag && newY <= reachY) {
        // Screen walls border the inside of the display; windows are on the
        // opposite side. A maximized window can share the screen edge, so
        // step inward when looking for its top instead of off-screen.
        if (tryMantle(wallSideValue, wallWindow, wallX, wallTop))
            return;
        newY = qMax(newY, reachY);
        if (newY <= reachY)
            velocity.setY(0);
    }
    if (velocity.y() > 0) {
        if (const auto *floor = world->floorCrossed(pos.x(), FootHalf, pos.y(), newY)) {
            releaseWall();
            phaseValue = Airborne;
            pos.setY(floor->y);
            land(floor);
            return;
        }
    }
    pos.setY(newY);
    if (pos.y() - cfg.bodyHeight * 0.3 > wallBottom) {
        releaseWall();
        becomeAirborne();
    }
}

void HeroMotion::startScript(double forward, double vertical, double duration, double delay, bool gravity)
{
    if (heldFlag)
        return;
    if (phaseValue == WallCling)
        releaseWall();
    const int dir = facingLeftFlag ? -1 : 1;
    mantle = false;
    scriptTime = 0;
    scriptDelay = qMax(0.0, delay);
    scriptDuration = qMax(0.0, duration);
    scriptVelocity = duration > 0 ? QPointF(dir * forward / duration, vertical / duration) : QPointF();
    scriptGravity = gravity;
    scriptFall = phaseValue == Airborne ? qMax(0.0, velocity.y()) : 0.0;
    sprintFlag = false;
    jumping = doubleJumping = airSprint = false;
    velocity = {};
    // Remember whether the lunge starts on the ground: groundWindow stays set
    // while the script runs so a ground lunge can follow the platform.
    if (phaseValue != Grounded)
        groundWindow = 0;
    phaseValue = Scripted;
}

void HeroMotion::cancelScript()
{
    if (phaseValue != Scripted || mantle)
        return;
    if (programActive)
        endProgram();
    else
        finishScript();
}

double HeroMotion::wallDistanceAhead(double units) const
{
    // RayCastHeroBlocker from the hero's origin, 0.5 u below its centre.
    const MotionConfig &cfg = MotionConfig::instance();
    const int dir = facingLeftFlag ? -1 : 1;
    const double y = pos.y() - cfg.bodyHeight * 0.5 + cfg.px(0.5);
    const auto *wall = world->wallCrossed(pos.x(), pos.x() + dir * cfg.px(units), y - 1, y + 1);
    return wall ? qAbs(wall->x - pos.x()) : -1.0;
}

bool HeroMotion::startProgram(const QString &name)
{
    const MotionConfig &cfg = MotionConfig::instance();
    const auto it = cfg.programs.constFind(name);
    if (heldFlag || it == cfg.programs.constEnd() || it->isEmpty())
        return false;
    if (phaseValue == WallCling)
        releaseWall();
    programDir = facingLeftFlag ? -1 : 1;
    airCarry = 0;
    // Continue from the current body velocity, like an FSM state that only
    // changes some of the Rigidbody2D's velocity components.
    pvx = phaseValue == Grounded && !sprintFlag ? 0.0 : velocity.x() * programDir / cfg.ppu;
    pvy = phaseValue == Grounded ? 0.0 : -velocity.y() / cfg.ppu;
    pGrounded = phaseValue == Grounded;
    if (!pGrounded)
        groundWindow = 0;
    pGravity = true;
    pDecelX = pDecelY = 1.0;
    pExtraGravity = 0;
    pCurve.clear();
    pEveryVx = pEveryVy = pClamp = pAccelY = pEndOnLand = pKeepInput = false;
    program = *it;
    programIndex = 0;
    programTime = 0;
    programActive = true;
    mantle = false;
    sprintFlag = false;
    skidFlag = false;
    jumping = doubleJumping = airSprint = false;
    phaseValue = Scripted;
    return true;
}

void HeroMotion::applyPhase(const ProgramPhase &p)
{
    const MotionConfig &cfg = MotionConfig::instance();
    if (p.gravity >= 0)
        pGravity = p.gravity == 1;
    const bool apply = !p.onlyGrounded || pGrounded;
    if (p.hasVx) {
        pVxSet = p.vx;
        if (apply)
            pvx = p.vx;
    }
    if (p.hasVy) {
        pVySet = p.vy;
        if (apply)
            pvy = p.vy;
        if (apply && p.vy > 0)
            pGrounded = false;
    }
    if (p.hasAddVx)
        pvx = qBound(-p.clampVx, pvx + p.addVx, p.clampVx);
    pEveryVx = p.everyVx;
    pEveryVy = p.everyVy;
    pDecelX = p.decelX;
    pDecelY = p.decelY;
    pExtraGravity = p.extraGravity;
    pCurve = p.vyCurve;
    pCurveTime = p.curveTime;
    pCurveStart = programTime;
    pClamp = p.hasClamp;
    pClampMin = p.clampMin;
    pClampMax = p.clampMax;
    pAccelY = p.hasAccelY;
    pAccel = p.accelY;
    pAccelTarget = p.accelYTarget;
    pEndOnLand = p.endOnLand;
    pKeepInput = p.keepInput;
    if (p.lift > 0 && pGrounded) {
        // "Kick Up?": Translate the hero up off the floor before the move.
        pos.ry() -= cfg.px(p.lift);
        pGrounded = false;
        groundWindow = 0;
    }
    if (p.wallSlash) {
        // Attack() from a wall: WallSlashSlowdown halves the slide speed.
        pvy *= 0.5;
        if (pvy < -5)
            pvy = -5;
    }
}

void HeroMotion::endProgram()
{
    const MotionConfig &cfg = MotionConfig::instance();
    programActive = false;
    phaseValue = Airborne;
    velocity = QPointF(programDir * cfg.px(pvx), -cfg.px(pvy));
    didAirHang = false;
    gravityScale = 1.0;
    if (const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 2.0); floor && pvy <= 0)
        land(floor);
    else
        groundWindow = 0;
}

void HeroMotion::stepProgram(double dt)
{
    const MotionConfig &cfg = MotionConfig::instance();
    while (programIndex < program.size() && program[programIndex].t <= programTime + 1e-6) {
        const ProgramPhase p = program[programIndex++];
        applyPhase(p);
        if (p.release) {
            if (p.grabWall) {
                // Wall Slide? -> Wallslide Cancel: still touching the wall the
                // move ran into, so Hornet goes straight into a wall slide.
                const double edge = pos.x() + programDir * cfg.halfWidth;
                if (const auto *wall = world->wallCrossed(edge - programDir, edge + programDir * 3.0,
                                                          pos.y() - cfg.bodyHeight, pos.y() - 6)) {
                    programActive = false;
                    phaseValue = Airborne;
                    grabWall(wall);
                    return;
                }
            }
            endProgram();
            if (p.airCarry > 0 && phaseValue == Airborne && !qFuzzyIsNull(velocity.x())) {
                airCarry = velocity.x();
                airCarryDecay = p.airCarry;
            }
            return;
        }
    }
    programTime += dt;
    if (pEveryVx)
        pvx = pVxSet;
    if (pEveryVy)
        pvy = pVySet;
    if (pKeepInput) {
        // Recoil(): forward push added to the run input, never below it.
        const double run = inputDirection() * programDir * cfg.runSpeed;
        pvx = qMax(pVxSet, run + pVxSet);
    }
    if (!pCurve.isEmpty() && pCurveTime > 0) {
        // CurveFloat: keys with flat tangents (Hermite = smoothstep).
        const double u = qBound(0.0, (programTime - pCurveStart) / pCurveTime, 1.0);
        double v = pCurve.last().second;
        for (int k = 0; k + 1 < pCurve.size(); ++k) {
            if (u <= pCurve[k + 1].first) {
                const double span = pCurve[k + 1].first - pCurve[k].first;
                const double s = span > 0 ? (u - pCurve[k].first) / span : 1.0;
                v = pCurve[k].second + (pCurve[k + 1].second - pCurve[k].second) * s * s * (3 - 2 * s);
                break;
            }
        }
        pvy = v;
    }
    pvx *= pDecelX;
    pvy *= pDecelY;
    if (pAccelY)
        pvy = pvy > pAccelTarget ? qMax(pAccelTarget, pvy - pAccel) : qMin(pAccelTarget, pvy + pAccel);
    if (pClamp)
        pvy = qBound(pClampMin, pvy, pClampMax);
    // While an FSM holds control HeroController does not clamp the fall to
    // MAX_FALL_VELOCITY, and AddForce2d can add to Physics2D gravity.
    if (pGrounded && pvy <= 0) {
        pvy = 0;
    } else {
        if (pGravity)
            pvy -= cfg.gravity * dt;
        pvy -= pExtraGravity * dt;
    }

    const double dx = programDir * cfg.px(pvx) * dt;
    if (!qFuzzyIsNull(dx) && moveX(dx))
        pvx = 0;
    const double dy = -cfg.px(pvy) * dt;
    if (dy > 0) {
        if (const auto *floor = world->floorCrossed(pos.x(), FootHalf, pos.y(), pos.y() + dy)) {
            pos.setY(floor->y);
            const double impact = -cfg.px(pvy);
            pvy = 0;
            const bool wasAir = !pGrounded;
            pGrounded = true;
            groundWindow = floor->window;
            groundRect = floor->window ? world->windowRect(floor->window) : QRectF();
            if (pEndOnLand) {
                velocity.setY(impact);
                programActive = false;
                phaseValue = Airborne;
                velocity.setX(programDir * cfg.px(pvx));
                land(floor);
                return;
            }
            if (wasAir)
                emit landed(impact);
        } else {
            pos.ry() += dy;
            pGrounded = false;
        }
    } else if (dy < 0) {
        pGrounded = false;
        groundWindow = 0;
        moveY(dy);
        if (phaseValue != Scripted)
            phaseValue = Scripted;
        if (pvy > 0 && pos.y() <= world->minimumVisibleFeetY(pos) + 0.5)
            pvy = 0; // head reached the top of the screen
    } else if (pGrounded && !world->floorAt(pos.x(), FootHalf, pos.y(), 2.0)) {
        pGrounded = false; // walked off a ledge during the move
        groundWindow = 0;
    }
    if (programIndex >= program.size() && !pEndOnLand && programTime > program.last().t + 3.0)
        endProgram(); // safety: never stay scripted forever
}

void HeroMotion::finishScript()
{
    const MotionConfig &cfg = MotionConfig::instance();
    mantle = false;
    const double carry = scriptVelocity.y() > 0 ? qMin(scriptVelocity.y(), cfg.px(cfg.maxFallSpeed)) : 0.0;
    phaseValue = Airborne;
    velocity = QPointF(0, carry);
    if (const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 2.0))
        land(floor);
    else
        groundWindow = 0;
}

void HeroMotion::stepScript(double dt)
{
    const MotionConfig &cfg = MotionConfig::instance();
    scriptTime += dt;
    if (mantle) {
        const double t = qMin(1.0, scriptTime / qMax(0.01, scriptDuration));
        const double split = 0.55;
        if (t < split)
            pos = mantleStart + (mantleCorner - mantleStart) * (t / split);
        else
            pos = mantleCorner + (mantleEnd - mantleCorner) * ((t - split) / (1 - split));
        if (t >= 1.0) {
            mantle = false;
            phaseValue = Airborne;
            velocity = {};
            if (const auto *floor = world->floorAt(pos.x(), FootHalf, pos.y(), 3.0))
                land(floor);
        }
        return;
    }

    // Integrate only the part of this tick inside the pull interval.
    const double activeDt = qMax(0.0, qMin(scriptTime, scriptDelay + scriptDuration)
                                      - qMax(scriptTime - dt, scriptDelay));
    QPointF step = scriptVelocity * activeDt;
    const bool onGround = world->floorAt(pos.x(), FootHalf, pos.y(), 2.0) != nullptr;
    if (scriptGravity && !onGround) {
        scriptFall = qMin(scriptFall + cfg.px(cfg.gravity) * dt, cfg.px(cfg.maxFallSpeed));
        step.ry() += scriptFall * dt;
    }
    if (!qFuzzyIsNull(step.x()))
        moveX(step.x());
    if (step.y() > 0) {
        if (const auto *floor = world->floorCrossed(pos.x(), FootHalf, pos.y(), pos.y() + step.y())) {
            pos.setY(floor->y);
            scriptFall = 0;
            // A downward strike ends when it hits the ground.
            if (scriptVelocity.y() > 0) {
                scriptVelocity = {};
                finishScript();
                return;
            }
        } else {
            pos.ry() += step.y();
        }
    } else if (step.y() < 0) {
        moveY(step.y());
        velocity.setY(0);
        if (phaseValue != Scripted) // moveY can land; keep the script running
            phaseValue = Scripted;
    }
    if (scriptTime >= scriptDelay + scriptDuration)
        finishScript();
}
