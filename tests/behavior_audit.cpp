// Behaviour audit: runs every pet action for every crest through the real
// Widget (menu path and keyboard path), records what is actually shown and
// heard over time, and checks the recording against the game data.
//
//   python3 tests/run_behavior_audit.py        (after `make`)
//
// For each action it samples, every ~10 ms: current state, frame, feet
// position, velocity, facing, grounded, motion program, window position;
// and every clip the mixer starts.  Checks:
//   * the action starts the expected state and always comes back to rest;
//   * the visual does not end while the motion program still moves Hornet
//     (no sliding in a resting pose) nor freeze long after it;
//   * an idle pose never drifts; walk/run poses face the way she moves;
//   * the window stays centred on her feet;
//   * every fixed sound of the action plays at its crest-actions.json time;
//   * the animation actually advances (no frozen frame).
// Results: printed table + JSON (argv[1]) for closer inspection.
#include "widget.h"
#include "heromotion.h"
#include "gameaudio.h"
#include "statemachine.h"
#include "attackstate.h"
#include "jumpstate.h"
#include "dashstate.h"
#include "defencestate.h"
#include "idlestate.h"
#include "phasedtimeline.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <cmath>
#include <functional>

static void waitMs(int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }

struct Sample { int t; QString state; int frame; double x, y, vx, vy; bool left, ground, program; int winCx; };
struct Sound { int t; QString file, action; };
struct Run {
    QString crest, label, via, expect;
    QVector<Sample> s;
    QVector<Sound> snd;
    QStringList issues, notes;
    int visualMs = -1, restMs = -1, programMs = -1;
};

static QJsonObject gActions;
static QVector<Run> gRuns;
static int gFail = 0;

static QString stateName(Widget &w) { State *s = w.stateMachine->getCurrentState(); return s ? s->getName() : QString(); }

static QRectF area() { return QGuiApplication::primaryScreen()->availableGeometry(); }

static void settle(Widget &w, double xFrac = 0.5)
{
    w.idleState->cancelSequence();
    w.motionCore()->setHeld(true);
    w.motionCore()->setHeld(false);
    w.stateMachine->changeState(w.idleState);
    const QRectF a = area();
    w.motionCore()->setFeet(QPointF(a.left() + a.width() * xFrac, a.top() + a.height()));
    w.motionCore()->drop();
    QElapsedTimer t; t.start();
    while (t.elapsed() < 1500) {
        waitMs(20);
        if (w.motionCore()->grounded() && std::abs(w.motionCore()->vx()) < 0.5 &&
            w.stateMachine->getCurrentState() == w.idleState && t.elapsed() > 120)
            break;
    }
    waitMs(450); // attack cooldowns (attackReadyAt) expire
}

using Script = QList<QPair<int, std::function<void()>>>; // (ms, action), run while sampling

static Run record(Widget &w, const QString &label, const QString &via, const QString &expect,
                  const std::function<void()> &trigger, int maxMs = 5000,
                  const std::function<void(int)> &during = {}, Script script = {})
{
    fprintf(stderr, "> %s %s\n", qPrintable(via), qPrintable(label));
    std::stable_sort(script.begin(), script.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Run r;
    r.crest = QString::number(w.crestStyle());
    r.label = label; r.via = via; r.expect = expect;
    QElapsedTimer clock;
    auto conn = QObject::connect(w.audioEngine(), &GameAudio::voiceStarted,
                                 [&](const QString &file, const QString &action) {
        r.snd.append({int(clock.elapsed()), file, action});
    });
    clock.start();
    trigger();
    int restSince = -1;
    while (clock.elapsed() < maxMs) {
        const int t = int(clock.elapsed());
        if (during) during(t);
        while (!script.isEmpty() && script.first().first <= t) {
            script.first().second();
            script.removeFirst();
        }
        HeroMotion *m = w.motionCore();
        State *st = w.stateMachine->getCurrentState();
        Sample s{t, st ? st->getName() : QString(), st ? st->getMovie()->currentFrameNumber() : -1,
                 m->feet().x(), m->feet().y(), m->vx(), m->vy(), m->facingLeft(), m->grounded(),
                 m->programRunning(), w.x() + w.width() / 2};
        r.s.append(s);
        const bool rest = st == w.idleState && m->grounded() && std::abs(m->vx()) < 0.5 &&
                          !m->programRunning() && !m->dashing() && !m->skidding();
        if (rest && t > 60 && script.isEmpty()) {
            if (restSince < 0) restSince = t;
            if (t - restSince > 250) break;
        } else {
            restSince = -1;
        }
        waitMs(8);
    }
    QObject::disconnect(conn);
    r.restMs = restSince;
    return r;
}

// --- checks ----------------------------------------------------------------
static double clipLengthMs(const QString &file)
{
    static QHash<QString, double> cache;
    if (cache.contains(file)) return cache[file];
    QImageReader rd(file); double total = 0;
    while (rd.canRead()) { if (rd.read().isNull()) break; total += qMax(1, rd.nextImageDelay()); }
    return cache[file] = total;
}

static double programReleaseMs(const QString &action)
{
    const QJsonArray p = gActions.value(action).toObject().value("program").toArray();
    for (const QJsonValue &v : p)
        if (v.toObject().value("release").toBool())
            return v.toObject().value("t").toDouble() * 1000;
    return -1;
}

static void analyse(Widget &w, Run &r, State *expected, bool expectGroundEnd = true)
{
    auto issue = [&](const QString &s) { r.issues << s; };
    // 1. started
    int firstSeen = -1, lastSeen = -1;
    for (const Sample &s : r.s)
        if (s.state == r.expect) { if (firstSeen < 0) firstSeen = s.t; lastSeen = s.t; }
    if (firstSeen < 0) { issue("never entered " + r.expect); return; }
    if (firstSeen > 400) r.notes << QString("entered after %1 ms").arg(firstSeen);
    r.visualMs = lastSeen - firstSeen;
    // 2. comes back to rest
    if (r.restMs < 0 && expectGroundEnd)
        issue(QString("did not return to idle within %1 ms (last state %2)")
                  .arg(r.s.last().t).arg(r.s.last().state));
    // 3. motion program vs visual
    const QString action = w.audioActionFor(r.expect);
    const double release = programReleaseMs(action);
    r.programMs = int(release);
    int progEnd = -1;
    for (const Sample &s : r.s) if (s.program) progEnd = s.t;
    // A motion program is cancelled when its state ends: the animation must
    // last until the program's own release, or the move is cut short.
    if (release > 0 && r.visualMs + 60 < release) {
        bool landed = false; // endOnLand moves legitimately finish early
        for (const Sample &s : r.s) if (s.state == r.expect && s.ground && s.t > firstSeen + 60) landed = true;
        if (!landed)
            issue(QString("motion cut short: animation %1 ms, program releases at %2 ms")
                      .arg(r.visualMs).arg(int(release)));
    }
    if (progEnd > lastSeen + 40)
        issue(QString("motion program runs %1 ms after the animation ended (sliding in another pose)")
                  .arg(progEnd - lastSeen));
    // 3b. a move that lasts until landing (endOnLand, no release) must not
    //     end while Hornet is still in the air: that cancels its motion.
    bool untilLand = false, hasRelease = false;
    for (const QJsonValue &v : gActions.value(action).toObject().value("program").toArray()) {
        if (v.toObject().value("endOnLand").toBool()) untilLand = true;
        if (v.toObject().value("release").toBool()) hasRelease = true;
    }
    if (untilLand && !hasRelease) {
        const Sample *lastIn = nullptr, *after = nullptr;
        for (const Sample &s : r.s) {
            if (s.state == r.expect) { lastIn = &s; after = nullptr; }
            else if (lastIn && !after) after = &s;
        }
        // Ended between two samples: fine if the very next sample is landed.
        if (lastIn && !lastIn->ground && lastIn->program && !(after && after->ground))
            issue(QString("move ended in mid-air at %1 ms while its leap was still running (motion cancelled)").arg(lastIn->t));
    }
    // 4. animation advances
    if (expected && expected->getMovie()) {
        QSet<int> frames; for (const Sample &s : r.s) if (s.state == r.expect) frames.insert(s.frame);
        const int total = expected->getMovie()->frameCount();
        if (total > 3 && frames.size() < 2)
            issue(QString("animation frozen on one frame (%1 frames in clip)").arg(total));
        const double clip = clipLengthMs(expected->getMovie()->fileName());
        r.notes << QString("clip %1 ms, shown %2 ms, %3/%4 frames").arg(int(clip)).arg(r.visualMs)
                       .arg(frames.size()).arg(total);
        // A plain one-shot clip should be shown for about its own length.
        // Phase-driven moves hold/loop clips for their FSM state times: compare
        // with the timeline (program release + recovery clip), not the file.
        const PhasedTimeline *tl = PhasedTimeline::find(expected->getMovie()->fileName());
        bool relative = false;
        if (tl) for (const auto &st : tl->steps) if (st.relative) relative = true;
        bool landTimed = untilLand && !hasRelease;
        if (tl) for (const auto &st : tl->steps) if (st.untilRelease && landTimed) relative = true;
        if (tl && !tl->steps.isEmpty() && relative) {
            // Phases timed from a landing (Shaman air bind): length depends on the fall.
        } else if (tl && !tl->steps.isEmpty()) {
            double expect = 0;
            for (const auto &st : tl->steps) if (!st.untilRelease) expect = st.untilMs;
            if (release > expect) expect = release;
            if (!tl->tailAir.isEmpty()) expect += tl->duration(tl->tailAir);
            if (r.visualMs > expect + 250 && !r.label.contains("down"))
                issue(QString("phased move lasts %1 ms, expected about %2 ms").arg(r.visualMs).arg(int(expect)));
        } else if (qobject_cast<AttackState *>(expected) && clip > 0 && r.visualMs > clip + 400 &&
                   !r.label.contains("down")) {
            issue(QString("held %1 ms beyond the clip length").arg(int(r.visualMs - clip)));
        }
    }
    // 4b. no crest mix-ups: a crest's move shows its own crest's animation
    //     and plays no other crest's sounds (except reuses the game itself
    //     makes: Beast NeedleArt "Warrior2 Slash" -> hornet_reaper_needle_art,
    //     Witch RevengeSlash object -> hornet_reaper_down_slash, Shaman dash
    //     "Shaman Antic" -> hornet_beast_dash_attack_foley).
    static const char *const crestIds[] = {"hunter", "wanderer", "reaper", "beast", "witch", "architect", "shaman"};
    bool isCrest = false;
    for (const char *c : crestIds) if (r.crest == QLatin1String(c)) isCrest = true;
    if (isCrest && expected && expected->getMovie()) {
        const QString file = QFileInfo(expected->getMovie()->fileName()).fileName();
        static const QStringList shared = {"harpoon_dash_common.webp", "defence.webp", "defence_ground.webp",
                                           "crest_taunt.webp", "dash.webp", "jump1.webp", "double_jump.webp"};
        if (!shared.contains(file) && !file.startsWith("crest_" + r.crest + "_") &&
            !(r.crest == "beast" && file == "crest_beast_taunt.webp"))
            issue(QString("%1 move shows another crest's animation (%2)").arg(r.crest, file));
        if (!action.startsWith(r.crest + "_") && !action.startsWith("needle") && !action.startsWith("defence") &&
            !action.startsWith("dash") && !action.startsWith("jump") && !action.startsWith("double"))
            issue(QString("%1 move uses another crest's action data (%2)").arg(r.crest, action));
        static const QHash<QString, QStringList> owners = {
            {"wanderer", {"wanderer"}}, {"reaper", {"reaper"}}, {"beast", {"beast", "garama"}},
            {"witch", {"witch"}}, {"architect", {"architect"}}, {"shaman", {"shaman"}}};
        static const QSet<QString> gameReuse = {
            "beast|hornet_reaper_needle_art.wav", "witch|hornet_reaper_down_slash.wav",
            "shaman|hornet_beast_dash_attack_foley.wav"};
        for (const Sound &sd : r.snd)
            for (auto it = owners.begin(); it != owners.end(); ++it)
                if (it.key() != r.crest && std::any_of(it.value().begin(), it.value().end(),
                        [&](const QString &t) { return sd.file.toLower().contains(t); }) &&
                    !gameReuse.contains(r.crest + "|" + sd.file))
                    issue(QString("%1 move played %2's sound %3").arg(r.crest, it.key(), sd.file));
    }
    // 5. idle drift, facing, window tracking
    for (int i = 1; i < r.s.size(); ++i) {
        const Sample &a = r.s[i - 1], &b = r.s[i];
        if (a.state == "idle" && b.state == "idle" && a.ground && b.ground && std::abs(b.x - a.x) > 1.5) {
            issue(QString("idle pose slides %1 px at %2 ms").arg(b.x - a.x, 0, 'f', 1).arg(b.t)); break; }
    }
    for (const Sample &s : r.s)
        if ((s.state == "lwalk" && s.vx > 30) || (s.state == "rwalk" && s.vx < -30)) {
            issue(QString("walk pose faces against the motion at %1 ms").arg(s.t)); break; }
    const QRectF a = area();
    for (const Sample &s : r.s)
        if (s.x > a.left() + 40 && s.x < a.right() - 40 && std::abs(s.winCx - s.x) > 3) {
            issue(QString("window off the feet by %1 px at %2 ms (%3)").arg(int(s.winCx - s.x)).arg(s.t).arg(s.state)); break; }
    // 6. fixed sounds at their times
    const QJsonArray sounds = gActions.value(action).toObject().value("sounds").toArray();
    for (const QJsonValue &v : sounds) {
        const QJsonObject e = v.toObject();
        if (!e.contains("clip")) continue; // voice tables are random by design
        const QString file = e.value("clip").toString();
        const int at = qRound(e.value("t").toDouble() * 1000);
        if (r.visualMs >= 0 && at > r.visualMs + 60) {
            issue(QString("sound %1 at %2 ms plays after the action ended (%3 ms)").arg(file).arg(at).arg(r.visualMs));
            continue; }
        int best = 1 << 30;
        for (const Sound &sd : r.snd)
            if (sd.file == file) best = qMin(best, std::abs(sd.t - firstSeen - at));
        if (best > 60)
            issue(best == (1 << 30) ? QString("sound %1 never played").arg(file)
                                    : QString("sound %1 off by %2 ms").arg(file).arg(best));
    }
    if (!r.issues.isEmpty()) ++gFail;
}

static void key(Widget &w, int k, bool press, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QKeyEvent e(press ? QEvent::KeyPress : QEvent::KeyRelease, k, mods);
    QCoreApplication::sendEvent(&w, &e);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QCoreApplication::setOrganizationName("HornetAudit");
    QCoreApplication::setApplicationName("HornetAudit");
    QSettings().clear();
    {
        QFile f(":/gifs/crest-actions.json"); f.open(QIODevice::ReadOnly);
        gActions = QJsonDocument::fromJson(f.readAll()).object().value("actions").toObject();
    }
    Widget w; w.show(); w.setClimbWindows(false); w.setControlMode(false);
    waitMs(300);
    const char *crests[] = {"hunter", "wanderer", "reaper", "beast", "witch", "architect", "shaman"};

    const bool onlyScenarios = qEnvironmentVariable("HORNET_AUDIT_ONLY") == "scenarios";
    for (int c = 0; c < Widget::CrestCount && !onlyScenarios; ++c) {
        w.setCrestStyle(c);
        struct Item { QString label; std::function<State *()> state; bool air; };
        const QList<Item> items = {
            {"attack", [&] { return w.attackState; }, false},
            {"attack_alt", [&] { return w.attackAltState; }, false},
            {"attack_up", [&] { return w.attackUpState; }, false},
            {"attack_down", [&] { return w.attackDownState; }, false},
            {"attack_dash", [&] { return w.attackDashState; }, false},
            {"attack_charged", [&] { return w.attackChargedState; }, false},
            {"bind_ground", [&] { return w.bindGroundState; }, false},
            {"bind_air", [&] { return w.bindAirState; }, true},
            {"special1", [&] { return w.specialState(0); }, false},
            {"special2", [&] { return w.specialState(1); }, false},
            {"special3", [&] { return w.specialState(2); }, false},
            {"needle_throw", [&] { return w.needleThrowState; }, false},
            {"parry", [&] { return w.parryState(); }, false},
            {"parry_air", [&] { return static_cast<State *>(w.defenceState); }, true},
        };
        for (const Item &it : items) {
            State *st = it.state();
            if (!st) continue;
            settle(w, c % 2 ? 0.35 : 0.65);
            if (it.air) {
                // Start the aerial version from high up (as the menu does in the air).
                const QRectF a = area();
                w.motionCore()->setFeet(QPointF(a.center().x(), a.top() + a.height() - 420));
                w.motionCore()->drop(); waitMs(20);
            }
            QString expect = st->getName();
            Run r = record(w, it.label, "menu", expect, [&] {
                if (it.air) { w.setFacingLeft(true); w.stateMachine->restartState(st); }
                else w.performState(st);
            });
            r.crest = crests[c];
            analyse(w, r, st);
            gRuns.append(r);
        }
        // Challenge (taunt) through the menu entry.
        settle(w);
        {
            State *t = c == Widget::Beast ? static_cast<State *>(w.beastTauntState) : static_cast<State *>(w.tauntState);
            Run r = record(w, "challenge", "menu", t->getName(), [&] { w.triggerChallenge(); });
            r.crest = crests[c]; analyse(w, r, t); gRuns.append(r);
        }
    }

    // Locomotion through the menu (crest independent).
    w.setCrestStyle(0);
    const auto loco = [&](const QString &label, State *st) {
        settle(w);
        Run r = record(w, label, "menu", st->getName(), [&] { w.performState(st); });
        r.crest = "-"; analyse(w, r, st); gRuns.append(r);
    };
    if (!onlyScenarios) {
    loco("dash", w.dashState);
    loco("jump", w.jumpState);
    loco("double_jump", w.doubleJumpState);
    loco("look_down", w.duckState);
    }

    // Keyboard path (default bindings) for every crest.
    w.setControlMode(true);
    for (int c = 0; c < Widget::CrestCount && !onlyScenarios; ++c) {
        w.setCrestStyle(c);
        const auto keyRun = [&](const QString &label, const QString &expect, const Script &script,
                                int maxMs = 5000, double xFrac = 0.5) {
            settle(w, xFrac);
            Run r = record(w, label, "keys", expect, [] {}, maxMs, {}, script);
            r.crest = crests[c];
            State *exp = nullptr;
            for (State *s : {static_cast<State *>(w.attackState), static_cast<State *>(w.attackAltState),
                             static_cast<State *>(w.attackUpState), static_cast<State *>(w.attackDownState),
                             static_cast<State *>(w.attackDashState), static_cast<State *>(w.attackChargedState),
                             static_cast<State *>(w.bindGroundState), static_cast<State *>(w.needleThrowState),
                             static_cast<State *>(w.dashState), static_cast<State *>(w.jumpState),
                             static_cast<State *>(w.doubleJumpState), static_cast<State *>(w.defenceGroundState),
                             static_cast<State *>(w.specialState(0)), static_cast<State *>(w.specialState(1)),
                             static_cast<State *>(w.specialState(2))})
                if (s && s->getName() == expect) exp = s;
            analyse(w, r, exp);
            gRuns.append(r);
        };
        const auto P = [&](int k, Qt::KeyboardModifiers m = Qt::NoModifier) { return [&w, k, m] { key(w, k, true, m); }; };
        const auto R = [&](int k) { return [&w, k] { key(w, k, false); }; };
        const auto tapAt = [&](int t, int k) { return Script{{t, P(k)}, {t + 30, R(k)}}; };
        keyRun("J attack", w.attackState->getName(), tapAt(0, Qt::Key_J));
        if (w.attackAltState) keyRun("K attack alt", w.attackAltState->getName(), tapAt(0, Qt::Key_K));
        if (w.attackUpState) keyRun("W+J up attack", w.attackUpState->getName(),
                                    Script{{0, P(Qt::Key_W)}} + tapAt(20, Qt::Key_J) + Script{{80, R(Qt::Key_W)}});
        if (w.attackDownState) keyRun("Space, S+J down attack", w.attackDownState->getName(),
                                      Script{{0, P(Qt::Key_Space)}, {200, R(Qt::Key_Space)}, {220, P(Qt::Key_S)}}
                                      + tapAt(240, Qt::Key_J) + Script{{300, R(Qt::Key_S)}});
        if (w.attackDashState) keyRun("Shift, J dash attack", w.attackDashState->getName(),
                                      Script{{0, P(Qt::Key_Shift, Qt::ShiftModifier)}} + tapAt(40, Qt::Key_J)
                                      + Script{{120, R(Qt::Key_Shift)}});
        if (w.attackChargedState) keyRun("hold J charged", w.attackChargedState->getName(),
                                         Script{{0, P(Qt::Key_J)}, {1500, R(Qt::Key_J)}}, 7000);
        if (w.bindGroundState) keyRun("E bind", w.bindGroundState->getName(), tapAt(0, Qt::Key_E));
        keyRun("L parry", w.defenceGroundState->getName(), tapAt(0, Qt::Key_L));
        keyRun("R needle", w.needleThrowState->getName(), tapAt(0, Qt::Key_R));
        if (State *taunt = c == 3 ? w.beastTauntState : w.tauntState)
            keyRun("T taunt", taunt->getName(), tapAt(0, Qt::Key_T));
        for (int i = 0; i < 3; ++i)
            if (w.specialState(i))
                keyRun(QString("%1 special").arg(i + 1), w.specialState(i)->getName(), tapAt(0, Qt::Key_1 + i));
        if (c == 0) {
            keyRun("Shift dash", "dash", tapAt(0, Qt::Key_Shift));
            keyRun("Space jump", "jump1", tapAt(0, Qt::Key_Space));
            keyRun("hold Space jump", "jump1", Script{{0, P(Qt::Key_Space)}, {900, R(Qt::Key_Space)}});
            keyRun("Space x2 double jump (held)", "double_jump",
                   Script{{0, P(Qt::Key_Space)}, {380, R(Qt::Key_Space)}, {400, P(Qt::Key_Space)}, {1300, R(Qt::Key_Space)}});
            keyRun("hold D run", "rwalk", Script{{0, P(Qt::Key_D)}, {600, R(Qt::Key_D)}});
            keyRun("hold A run", "lwalk", Script{{0, P(Qt::Key_A)}, {600, R(Qt::Key_A)}});
            keyRun("hold D + Shift sprint", "dash", Script{{0, P(Qt::Key_D)}, {80, P(Qt::Key_Shift, Qt::ShiftModifier)},
                                                          {700, R(Qt::Key_Shift)}, {700, R(Qt::Key_D)}}, 5000, 0.12);
            keyRun("sprint then release D (skid)", "dash", Script{{0, P(Qt::Key_D)}, {80, P(Qt::Key_Shift, Qt::ShiftModifier)},
                                                                  {600, R(Qt::Key_D)}, {900, R(Qt::Key_Shift)}}, 5000, 0.12);
        }
    }
    w.setControlMode(false);

    // --- scenarios -------------------------------------------------------------
    w.setCrestStyle(0); // Hunter: has every generic move the scenarios use
    const QRectF A = area();
    auto scenario = [&](const QString &label, int ms, const std::function<void()> &start, Script script,
                        const std::function<void(Run &)> &check) {
        script.append({ms - 5, [] {}}); // keep recording for the whole scenario
        Run r = record(w, label, "scenario", QString(), start, ms, {}, script);
        r.crest = "-";
        auto issue = [&](const QString &x) { r.issues << x; };
        // Generic: on screen, window on the feet, no idle drift, no stuck pose.
        QString stuck; int since = 0; QString cur;
        for (const Sample &x : r.s) {
            if (x.x < A.left() - 2 || x.x > A.right() + 2 || x.y > A.bottom() + 3 || x.y < A.top() - 2) {
                issue(QString("left the screen at %1 ms (%2,%3)").arg(x.t).arg(int(x.x)).arg(int(x.y))); break; }
            if (x.state != cur) { cur = x.state; since = x.t; }
            const bool resting = cur == "idle" || cur == "duck" || cur.startsWith("home") || cur == "lwall" || cur == "rwall";
            if (!resting && x.t - since > 4000 && stuck.isEmpty()) stuck = QString("%1 for over 4 s at %2 ms").arg(cur).arg(x.t);
        }
        if (!stuck.isEmpty()) issue("stuck in " + stuck);
        for (int i = 1; i < r.s.size(); ++i)
            if (r.s[i].state == "idle" && r.s[i - 1].state == "idle" && r.s[i].ground && r.s[i - 1].ground &&
                std::abs(r.s[i].x - r.s[i - 1].x) > 1.5) { issue(QString("idle pose slides at %1 ms").arg(r.s[i].t)); break; }
        for (const Sample &x : r.s)
            if (!x.state.startsWith("home") && x.x > A.left() + 40 && x.x < A.right() - 40 && std::abs(x.winCx - x.x) > 3) {
                issue(QString("window off the feet by %1 px at %2 ms (%3)").arg(int(x.winCx - x.x)).arg(x.t).arg(x.state)); break; }
        check(r);
        QSet<QString> seen; for (const Sample &x : r.s) seen.insert(x.state);
        QStringList l(seen.begin(), seen.end()); l.sort();
        r.notes << "states: " + l.join(",");
        if (!r.issues.isEmpty()) ++gFail;
        gRuns.append(r);
    };
    auto seenState = [](const Run &r, const QString &st) { for (const Sample &x : r.s) if (x.state == st) return true; return false; };

    for (auto mode : {StateMachine::WanderMode, StateMachine::ActiveMode, StateMachine::QuietMode}) {
        settle(w);
        const QString name = mode == StateMachine::WanderMode ? "auto: wander" : mode == StateMachine::ActiveMode ? "auto: active" : "auto: quiet";
        scenario(name, mode == StateMachine::QuietMode ? 30000 : 60000,
                 [&, mode] { w.stateMachine->setAutoMode(mode); }, {}, [&, mode](Run &r) {
            QSet<QString> acts; for (const Sample &x : r.s) if (x.state != "idle") acts.insert(x.state);
            if (mode != StateMachine::QuietMode && acts.size() < 3) r.issues << QString("only %1 kinds of action in a minute").arg(acts.size());
            if (mode == StateMachine::QuietMode) for (const Sample &x : r.s) if (std::abs(x.vx) > 1) { r.issues << "quiet mode moved"; break; }
        });
        w.stateMachine->setAutoMode(StateMachine::ManualMode);
    }
    settle(w);
    scenario("demo combo", 6000, [&] { w.idleState->playSequence({w.dashState, w.attackState, w.attackAltState, w.doubleJumpState}); }, {},
             [&](Run &r) {
        QStringList order; for (const Sample &x : r.s) if (x.state != "idle" && (order.isEmpty() || order.last() != x.state)) order << x.state;
        r.notes << "order: " + order.join(" > ");
        for (const QString &want : {QString("dash"), w.attackState->getName(), w.attackAltState->getName(), QString("double_jump")})
            if (!order.contains(want)) r.issues << "combo skipped " + want;
        if (r.s.last().state != "idle") r.issues << "combo did not end in idle";
    });
    // Dragging is driven by the real mouse-button state (QApplication::mouseButtons),
    // which synthetic events cannot set; it is checked on the live app instead.
    // Parry, then click her: the counterattack ("back") plays.
    settle(w);
    scenario("parry + click counter", 3000, [&] { w.performState(w.parryState()); }, {
        {150, [&] { const QPointF f = w.motionCore()->feet() - QPointF(0, 60);
                    QMouseEvent p(QEvent::MouseButtonPress, w.mapFromGlobal(f), f, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(&w, &p);
                    QMouseEvent rl(QEvent::MouseButtonRelease, w.mapFromGlobal(f), f, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(&w, &rl); }},
    }, [&](Run &r) {
        if (!seenState(r, "back")) r.issues << "click during parry did not counterattack";
        if (r.s.last().state != "idle") r.issues << "counter did not return to idle";
    });
    // Screen-edge wall: run into it, cling, climb up, wall jump away, land.
    w.setControlMode(true);
    settle(w, 0.08);
    {
        const auto P = [&](int k) { return [&w, k] { key(w, k, true); }; };
        const auto Rl = [&](int k) { return [&w, k] { key(w, k, false); }; };
        scenario("wall: cling, climb, wall jump", 6000, [] {}, {
            {0, P(Qt::Key_A)}, {0, P(Qt::Key_W)}, {2200, Rl(Qt::Key_W)},
            {2300, P(Qt::Key_Space)}, {2330, Rl(Qt::Key_A)}, {2600, Rl(Qt::Key_Space)},
        }, [&](Run &r) {
            double best = 1e9; bool clung = false, airAfter = false;
            for (const Sample &x : r.s) { if (x.state == "lwall") { clung = true; best = qMin(best, x.y); } if (clung && x.t > 2300 && !x.ground && x.state != "lwall") airAfter = true; }
            if (!clung) r.issues << "never clung to the screen edge";
            else if (A.bottom() - best < 150) r.issues << QString("climbed only %1 px").arg(int(A.bottom() - best));
            if (!airAfter) r.issues << "wall jump did not leave the wall";
            if (!r.s.last().ground) r.issues << "did not land after the wall jump";
        });
    }
    // Wall controls: holding toward the wall clings in place (no pose
    // flicker), Up climbs, letting go slides down.
    settle(w, 0.08);
    {
        const auto P = [&](int k) { return [&w, k] { key(w, k, true); }; };
        const auto Rl = [&](int k) { return [&w, k] { key(w, k, false); }; };
        scenario("wall: hold, climb, slide", 5200, [] {}, {
            {0, P(Qt::Key_W)}, {700, Rl(Qt::Key_W)},            // walk in with Up: grab the screen edge
            {0, P(Qt::Key_A)}, {2200, P(Qt::Key_W)}, {3000, Rl(Qt::Key_W)}, {3600, Rl(Qt::Key_A)},
        }, [&](Run &r) {
            auto at = [&](int t) { const Sample *b = nullptr; for (const Sample &x : r.s) if (x.t <= t) b = &x; return b; };
            const Sample *h0 = at(1300), *h1 = at(2150), *c1 = at(2950), *s1 = at(4300);
            if (!h0 || h0->state != "lwall") { r.issues << "did not cling to the screen edge"; return; }
            if (std::abs(h1->y - h0->y) > 2) r.issues << QString("holding toward the wall moved %1 px").arg(h1->y - h0->y);
            if (c1->y > h1->y - 20) r.issues << "Up did not climb";
            if (s1->y < c1->y + 15 && s1->state == "lwall") r.issues << "releasing did not slide down";
            int switches = 0; QString last;
            for (const Sample &x : r.s) if (x.t > 400 && x.t < 3500) { if (!last.isEmpty() && x.state != last) ++switches; last = x.state; }
            if (switches > 2) r.issues << QString("pose switched %1 times while on the wall (flicker)").arg(switches);
        });
    }
    w.setControlMode(false);
    // A slash in mid-air hands over to the falling pose, never a standing one.
    for (State *st : {static_cast<State *>(w.attackUpState), static_cast<State *>(w.attackState)}) {
        settle(w);
        w.motionCore()->setFeet(QPointF(A.center().x(), A.bottom() - 500)); w.motionCore()->drop(); waitMs(20);
        scenario(QString("mid-air %1 ends falling").arg(st->getName()), 1500, [&, st] { w.stateMachine->restartState(st); }, {},
                 [&, st](Run &r) {
            for (int i = 1; i < r.s.size(); ++i)
                if (r.s[i - 1].state == st->getName() && r.s[i].state != st->getName()) {
                    if (!r.s[i].ground && r.s[i].state == "idle") r.issues << "ended in the standing pose in mid-air";
                    break;
                }
        });
    }
    w.setControlMode(true);
    // Esc leaves keyboard control.
    settle(w);
    key(w, Qt::Key_Escape, true); key(w, Qt::Key_Escape, false);
    if (w.controlMode()) { Run r; r.crest = "-"; r.label = "Esc leaves control"; r.via = "scenario"; r.issues << "Esc did not leave keyboard control"; ++gFail; gRuns.append(r); }
    // Bellhome: walk home, wake on click, leave.
    settle(w, 0.3);
    scenario("bellhome: walk home, wake, leave", 20000, [&] { w.goHome(); }, {}, [&](Run &r) {
        if (!seenState(r, "home_bell") && !seenState(r, "home_sit") && !seenState(r, "home_wake"))
            r.issues << "never entered Bellhome";
    });
    if (w.homeMode()) {
        w.setHomeMode(false); waitMs(800);
        Run r; r.crest = "-"; r.label = "leave bellhome"; r.via = "scenario";
        if (w.homeMode() || w.stateMachine->getCurrentState() != w.idleState) { r.issues << "could not leave Bellhome"; ++gFail; }
        gRuns.append(r);
    }

    // --- report ---------------------------------------------------------------
    QJsonArray out;
    for (const Run &r : gRuns) {
        QJsonObject o{{"crest", r.crest}, {"label", r.label}, {"via", r.via}, {"state", r.expect},
                      {"visual_ms", r.visualMs}, {"program_release_ms", r.programMs},
                      {"issues", QJsonArray::fromStringList(r.issues)}, {"notes", QJsonArray::fromStringList(r.notes)}};
        QJsonArray sn; for (const Sound &s : r.snd) sn.append(QJsonArray{s.t, s.file});
        o["sounds"] = sn;
        QJsonArray tl; QString last;
        for (const Sample &s : r.s) if (s.state != last) { tl.append(QJsonArray{s.t, s.state}); last = s.state; }
        o["states"] = tl;
        QJsonArray xs; for (int i = 0; i < r.s.size(); i += 3)
            xs.append(QJsonArray{r.s[i].t, r.s[i].state, r.s[i].frame, qRound(r.s[i].x), qRound(r.s[i].y),
                                 qRound(r.s[i].vx), qRound(r.s[i].vy), r.s[i].ground});
        o["samples"] = xs;
        out.append(o);
        printf("%-10s %-8s %-32s %-28s vis %5d prog %5d  %s\n", qPrintable(r.crest), qPrintable(r.via),
               qPrintable(r.label), qPrintable(r.expect), r.visualMs, r.programMs,
               r.issues.isEmpty() ? "ok" : qPrintable("ISSUE: " + r.issues.join(" | ")));
        if (r.via == "scenario") for (const QString &n : r.notes) printf("           %s\n", qPrintable(n));
    }
    if (argc > 1) {
        QFile f(argv[1]); f.open(QIODevice::WriteOnly);
        f.write(QJsonDocument(out).toJson());
    }
    printf("\n%d runs, %d with issues\n", int(gRuns.size()), gFail);
    QSettings().clear();
    return gFail ? 1 : 0;
}
