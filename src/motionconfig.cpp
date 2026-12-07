#include "motionconfig.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

MotionConfig &MotionConfig::instance()
{
    static MotionConfig config;
    return config;
}

MotionConfig::MotionConfig()
{
    load();
}

void MotionConfig::load()
{
    QFile game(QStringLiteral(":/gifs/crest-actions.json"));
    if (game.open(QIODevice::ReadOnly))
        applyGame(game.readAll());
    QFile builtIn(QStringLiteral(":/gifs/motion-config.json"));
    if (builtIn.open(QIODevice::ReadOnly))
        apply(builtIn.readAll());
    // Optional user override: ~/Library/Preferences/HornetProtector/Hornet/motion-config.json
    // on macOS (QStandardPaths::AppConfigLocation).
    const QString overridePath = QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                                     .filePath(QStringLiteral("motion-config.json"));
    QFile user(overridePath);
    if (user.open(QIODevice::ReadOnly))
        apply(user.readAll());
}

static const char *const CrestKeys[7] = {
    "hunter", "wanderer", "reaper", "beast", "witch", "architect", "shaman"
};

void MotionConfig::applyGame(const QByteArray &json)
{
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    if (root.isEmpty())
        return;
    sourceLabel = QStringLiteral("game");
    fixedStep = root.value(QStringLiteral("fixedStep")).toDouble(fixedStep);
    gravity = root.value(QStringLiteral("gravity")).toDouble(gravity);
    const QJsonObject h = root.value(QStringLiteral("hero")).toObject();
    const auto d = [&h](const char *k, double &v) { v = h.value(QLatin1String(k)).toDouble(v); };
    const auto i = [&h](const char *k, int &v) { v = h.value(QLatin1String(k)).toInt(v); };
    d("RUN_SPEED", runSpeed);
    d("WALK_SPEED", walkSpeed);
    d("JUMP_SPEED", jumpSpeed);
    i("JUMP_STEPS", jumpSteps);
    i("JUMP_STEPS_MIN", jumpStepsMin);
    d("AIR_HANG_GRAVITY", airHangGravity);
    d("AIR_HANG_ACCEL", airHangAccel);
    i("DOUBLE_JUMP_RISE_STEPS", doubleJumpRiseSteps);
    i("DOUBLE_JUMP_FALL_STEPS", doubleJumpFallSteps);
    d("MAX_FALL_VELOCITY_DJUMP", doubleJumpFallClamp);
    d("DASH_SPEED", dashSpeed);
    d("DASH_TIME", dashTime);
    d("AIR_DASH_TIME", airDashTime);
    d("DASH_COOLDOWN", dashCooldown);
    d("MAX_FALL_VELOCITY", maxFallSpeed);
    d("NAIL_CHARGE_TIME", chargeTime);
    d("NAIL_CHARGE_BEGIN_TIME", chargeBeginTime);
    d("ALT_ATTACK_RESET", altAttackReset);
    d("BIG_FALL_TIME", bigFallTime);
    const QJsonObject s = root.value(QStringLiteral("sprint")).toObject();
    sprintSpeed = s.value(QStringLiteral("sprintSpeed")).toDouble(sprintSpeed);
    airSprintSpeed = s.value(QStringLiteral("airSprintSpeed")).toDouble(airSprintSpeed);
    sprintAccel = s.value(QStringLiteral("accelerate")).toDouble(sprintAccel);
    airSprintTime = s.value(QStringLiteral("airSprintTime")).toDouble(airSprintTime);

    const QJsonObject crestObj = root.value(QStringLiteral("crests")).toObject();
    for (int c = 0; c < 7; ++c) {
        const QJsonObject o = crestObj.value(QLatin1String(CrestKeys[c])).toObject();
        CrestMotion &m = crests[c];
        m.attackDuration = o.value(QStringLiteral("attackDuration")).toDouble(m.attackDuration);
        m.attackRecovery = o.value(QStringLiteral("attackRecoveryTime")).toDouble(m.attackRecovery);
        m.attackCooldown = o.value(QStringLiteral("attackCooldownTime")).toDouble(m.attackCooldown);
        m.downSlashType = o.value(QStringLiteral("downSlashType")).toInt(m.downSlashType);
    }

    const QJsonObject actions = root.value(QStringLiteral("actions")).toObject();
    for (auto it = actions.begin(); it != actions.end(); ++it) {
        const QJsonArray program = it.value().toObject().value(QStringLiteral("program")).toArray();
        if (program.isEmpty())
            continue;
        QVector<ProgramPhase> phases;
        for (const QJsonValue &v : program) {
            const QJsonObject o = v.toObject();
            ProgramPhase p;
            p.t = o.value(QStringLiteral("t")).toDouble();
            if (o.contains(QStringLiteral("gravity")))
                p.gravity = o.value(QStringLiteral("gravity")).toBool() ? 1 : 0;
            p.hasVx = o.contains(QStringLiteral("vx"));
            p.hasVy = o.contains(QStringLiteral("vy"));
            p.vx = o.value(QStringLiteral("vx")).toDouble();
            p.vy = o.value(QStringLiteral("vy")).toDouble();
            const QJsonValue every = o.value(QStringLiteral("every"));
            if (every.isBool() && every.toBool()) {
                p.everyVx = p.hasVx;
                p.everyVy = p.hasVy;
            } else if (every.toString() == QStringLiteral("vx")) {
                p.everyVx = p.hasVx;
            }
            const double both = o.value(QStringLiteral("decel")).toDouble(1.0);
            p.decelX = o.value(QStringLiteral("decelX")).toDouble(both);
            p.decelY = o.value(QStringLiteral("decelY")).toDouble(both);
            p.hasAddVx = o.contains(QStringLiteral("addVx"));
            p.addVx = o.value(QStringLiteral("addVx")).toDouble();
            p.clampVx = o.value(QStringLiteral("clampVx")).toDouble(1e9);
            p.extraGravity = o.value(QStringLiteral("extraGravity")).toDouble();
            const QJsonObject curve = o.value(QStringLiteral("vyCurve")).toObject();
            p.curveTime = curve.value(QStringLiteral("time")).toDouble();
            for (const QJsonValue &k : curve.value(QStringLiteral("keys")).toArray())
                p.vyCurve.append({k.toArray().at(0).toDouble(), k.toArray().at(1).toDouble()});
            const QJsonArray clamp = o.value(QStringLiteral("clampVy")).toArray();
            if (clamp.size() == 2) {
                p.hasClamp = true;
                p.clampMin = clamp.at(0).toDouble();
                p.clampMax = clamp.at(1).toDouble();
            }
            const QJsonArray accel = o.value(QStringLiteral("accelY")).toArray();
            if (accel.size() == 2) {
                p.hasAccelY = true;
                p.accelY = accel.at(0).toDouble();
                p.accelYTarget = accel.at(1).toDouble();
            }
            p.endOnLand = o.value(QStringLiteral("endOnLand")).toBool();
            p.release = o.value(QStringLiteral("release")).toBool();
            p.onlyGrounded = o.value(QStringLiteral("onlyGrounded")).toBool();
            p.keepInput = o.value(QStringLiteral("keepInput")).toBool();
            p.wallSlash = o.value(QStringLiteral("wallSlash")).toBool();
            p.lift = o.value(QStringLiteral("lift")).toDouble();
            p.airCarry = o.value(QStringLiteral("airCarry")).toDouble();
            p.grabWall = o.value(QStringLiteral("grabWall")).toBool();
            phases.append(p);
        }
        programs.insert(it.key(), phases);
    }
}

void MotionConfig::apply(const QByteArray &json)
{
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    if (root.isEmpty())
        return;
    ppu = root.value(QStringLiteral("pixelsPerUnit")).toDouble(ppu);

    const QJsonObject body = root.value(QStringLiteral("body")).toObject();
    halfWidth = body.value(QStringLiteral("halfWidth")).toDouble(halfWidth);
    bodyHeight = body.value(QStringLiteral("height")).toDouble(bodyHeight);
    footX = body.value(QStringLiteral("footX")).toDouble(footX);
    footY = body.value(QStringLiteral("footY")).toDouble(footY);
    wallSnap = body.value(QStringLiteral("wallSnap")).toDouble(wallSnap);

    const QJsonObject h = root.value(QStringLiteral("hero")).toObject();
    if (h.isEmpty())
        return;
    if (root.contains(QStringLiteral("_source")))
        sourceLabel = root.value(QStringLiteral("_source")).toString(sourceLabel);
    const auto get = [&h](const char *name, double &target) {
        target = h.value(QLatin1String(name)).toDouble(target);
    };
    get("runSpeed", runSpeed);
    get("walkSpeed", walkSpeed);
    get("gravity", gravity);
    get("maxFallSpeed", maxFallSpeed);
    get("jumpSpeed", jumpSpeed);
    get("dashSpeed", dashSpeed);
    get("dashTime", dashTime);
    get("airDashTime", airDashTime);
    get("dashCooldown", dashCooldown);
    get("sprintSpeed", sprintSpeed);
    get("airSprintSpeed", airSprintSpeed);
    get("chargeTime", chargeTime);
    get("coyoteTime", coyoteTime);
    airDashes = h.value(QStringLiteral("airDashes")).toInt(airDashes);
    get("wallSlideSpeed", wallSlideSpeed);
    get("wallSlideFastSpeed", wallSlideFastSpeed);
    get("wallClimbSpeed", wallClimbSpeed);
    get("wallJumpKick", wallJumpKick);
    get("wallJumpLock", wallJumpLock);
    get("wallGrabDelay", wallGrabDelay);
    get("mantleTime", mantleTime);
}
