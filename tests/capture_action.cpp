// Capture what the pet actually paints while a move plays (colour grade,
// HiDPI scaling and all), as a contact sheet:
//   HORNET_CAPTURE="reaper:dash_upper,wanderer:attack_charged" python3 tests/run_behavior_audit.py
// (run_behavior_audit.py builds this file when HORNET_AUDIT_SRC points to it)
#include "widget.h"
#include "heromotion.h"
#include "statemachine.h"
#include "attackstate.h"
#include <QApplication>
#include <QEventLoop>
#include <QLabel>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QTimer>
static void waitMs(int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("HornetAudit");
    QCoreApplication::setApplicationName("HornetCapture");
    QSettings().clear();
    Widget w; w.show(); w.setClimbWindows(false); waitMs(300);
    const QString out = argc > 1 ? argv[1] : "/tmp";
    const char *names[] = {"hunter", "wanderer", "reaper", "beast", "witch", "architect", "shaman"};
    for (const QString &item : qEnvironmentVariable("HORNET_CAPTURE").split(',', Qt::SkipEmptyParts)) {
        const QString crest = item.section(':', 0, 0), slot = item.section(':', 1, 1);
        if (slot == "charge") {      // hold Attack (keyboard control) and capture the glow
            const QRectF a = QGuiApplication::primaryScreen()->availableGeometry();
            w.stateMachine->changeState(w.idleState);
            w.motionCore()->setFeet(QPointF(a.center().x(), a.bottom())); w.motionCore()->drop(); waitMs(400);
            w.setControlMode(true);
            QKeyEvent press(QEvent::KeyPress, Qt::Key_J, Qt::NoModifier); QCoreApplication::sendEvent(&w, &press);
            QList<QImage> frames;
            for (int t = 0; t < 1800; t += 120) {
                QLabel *label = w.findChild<QLabel *>(); const QPixmap pm = label->pixmap();
                QImage f(QSize(640, 560), QImage::Format_ARGB32_Premultiplied); f.fill(QColor(55, 60, 75));
                QPainter p(&f); p.drawPixmap(QRect(QPoint((640 - pm.width() / pm.devicePixelRatio()) / 2, 0), pm.size() / pm.devicePixelRatio()), pm); p.end();
                frames << f; waitMs(120);
            }
            QKeyEvent rel(QEvent::KeyRelease, Qt::Key_J, Qt::NoModifier); QCoreApplication::sendEvent(&w, &rel);
            waitMs(900); w.setControlMode(false);
            QImage sheet(8 * 220, 2 * 200, QImage::Format_ARGB32_Premultiplied); sheet.fill(QColor(20, 20, 20));
            QPainter p(&sheet);
            for (int i = 0; i < frames.size() && i < 16; ++i)
                p.drawImage(QRect((i % 8) * 220, (i / 8) * 200, 220, 200), frames[i], QRect(150, 150, 340, 300));
            p.setPen(Qt::yellow); p.drawText(4, 14, item + " (every 120 ms)"); p.end();
            sheet.save(out + "/capture_charge.png"); printf("captured charge\n");
            continue;
        }
        int c = 0; for (int i = 0; i < 7; ++i) if (crest == names[i]) c = i;
        w.setCrestStyle(c);
        State *st = slot == "attack_dash" ? w.attackDashState : slot == "attack_charged" ? w.attackChargedState
                  : slot == "attack_down" ? w.attackDownState : slot == "bind_air" ? w.bindAirState
                  : slot == "bind_ground" ? w.bindGroundState : slot == "attack_up" ? w.attackUpState
                  : slot == "needle_throw" ? w.needleThrowState
                  : slot.startsWith("special") ? w.specialState(slot.right(1).toInt() - 1) : w.attackState;
        if (!st) { printf("no state for %s\n", qPrintable(item)); continue; }
        const QRectF a = QGuiApplication::primaryScreen()->availableGeometry();
        w.stateMachine->changeState(w.idleState);
        w.motionCore()->setFeet(QPointF(a.center().x(), a.bottom() - (slot.contains("air") || slot.contains("down") ? 350 : 0)));
        w.motionCore()->drop(); waitMs(500);
        w.setFacingLeft(true); w.motionCore()->setFacingLeft(true);
        w.stateMachine->restartState(st);
        QList<QImage> frames;
        const int stepMs = qEnvironmentVariableIntValue("HORNET_CAPTURE_STEP") > 0 ? qEnvironmentVariableIntValue("HORNET_CAPTURE_STEP") : 45;
        const QColor bg(qEnvironmentVariable("HORNET_CAPTURE_BG", "#373c4b"));
        for (int t = 0; t < 1100 && w.stateMachine->getCurrentState() == st; t += stepMs) {
            QLabel *label = w.findChild<QLabel *>();
            const QPixmap pm = label->pixmap();
            const int fw = qMax(640, int(pm.width() / pm.devicePixelRatio()));
            QImage f(QSize(fw, 560), QImage::Format_ARGB32_Premultiplied); f.fill(bg);
            QPainter p(&f); p.drawPixmap(QRect(QPoint((fw - pm.width() / pm.devicePixelRatio()) / 2, 0),
                                               pm.size() / pm.devicePixelRatio()), pm); p.end();
            frames << f; waitMs(stepMs);
        }
        const int cols = 8, cw = 220, ch = 200, rows = (frames.size() + cols - 1) / cols;
        QImage sheet(cols * cw, qMax(1, rows) * ch, QImage::Format_ARGB32_Premultiplied); sheet.fill(QColor(20, 20, 20));
        QPainter p(&sheet);
        for (int i = 0; i < frames.size(); ++i)
            p.drawImage(QRect((i % cols) * cw, (i / cols) * ch, cw, ch), frames[i], QRect(100, 120, 440, 400));
        if (qEnvironmentVariableIsSet("HORNET_CAPTURE_RAW"))
            for (int i = 0; i < frames.size(); ++i)
                frames[i].save(out + QString("/raw_%1_%2_%3.png").arg(crest, slot).arg(i, 2, 10, QChar('0')));
        p.setPen(Qt::yellow); p.drawText(4, 14, item);
        p.end();
        sheet.save(out + "/capture_" + crest + "_" + slot + ".png");
        printf("captured %s: %d frames\n", qPrintable(item), int(frames.size()));
    }
    QSettings().clear();
    return 0;
}
