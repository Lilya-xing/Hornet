#include "platformworld.h"

#include <QGuiApplication>
#include <QScreen>
#include <QtGlobal>
#include <algorithm>
#include <limits>

#ifdef Q_OS_MACOS
#include <CoreGraphics/CoreGraphics.h>
#include <unistd.h>
#endif
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {

struct WindowBox { quint32 id; QRectF rect; };

QVector<WindowBox> visibleWindows()
{
    QVector<WindowBox> result;
#ifdef Q_OS_MACOS
    // Window bounds are available without the Screen Recording permission;
    // only titles need it, and they are never read here.  The list is in
    // front-to-back order, which is what the occlusion pass below expects.
    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list)
        return result;
    const pid_t self = getpid();
    const CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; ++i) {
        const auto info = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        int layer = 0, pid = 0, number = 0;
        double alpha = 1.0;
        if (auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowLayer)))
            CFNumberGetValue(value, kCFNumberIntType, &layer);
        if (layer != 0)
            continue; // menu bar, Dock, overlays, desktop icons
        if (auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowOwnerPID)))
            CFNumberGetValue(value, kCFNumberIntType, &pid);
        if (pid == self)
            continue; // Hornet's own windows
        if (auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowAlpha)))
            CFNumberGetValue(value, kCFNumberDoubleType, &alpha);
        if (alpha < 0.05)
            continue;
        if (auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowNumber)))
            CFNumberGetValue(value, kCFNumberIntType, &number);
        CGRect bounds;
        const auto boundsDict = static_cast<CFDictionaryRef>(CFDictionaryGetValue(info, kCGWindowBounds));
        if (!boundsDict || !CGRectMakeWithDictionaryRepresentation(boundsDict, &bounds))
            continue;
        if (bounds.size.width < 120 || bounds.size.height < 60)
            continue;
        result.append({quint32(number), QRectF(bounds.origin.x, bounds.origin.y,
                                               bounds.size.width, bounds.size.height)});
    }
    CFRelease(list);
#elif defined(Q_OS_WIN)
    // EnumWindows walks top-level windows front to back, like the macOS
    // list.  Only ordinary application windows count: visible, not
    // minimised, not cloaked (other virtual desktops, suspended UWP apps),
    // not tool windows, topmost overlays or click-through layers, and not
    // the desktop or taskbar.
    struct Collect { QVector<WindowBox> *out; DWORD self; };
    Collect collect{&result, GetCurrentProcessId()};
    EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
        auto *c = reinterpret_cast<Collect *>(param);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
            return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == c->self)
            return TRUE;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) || (ex & WS_EX_TOPMOST) || (ex & WS_EX_TRANSPARENT) ||
            (ex & WS_EX_NOACTIVATE))
            return TRUE;
        if (GetAncestor(hwnd, GA_ROOTOWNER) != hwnd && !(ex & WS_EX_APPWINDOW))
            return TRUE;   // owned popups (menus, tooltips, dialogs' shadows)
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            return TRUE;
        wchar_t cls[64] = {};
        GetClassNameW(hwnd, cls, 64);
        const QString className = QString::fromWCharArray(cls);
        if (className == QLatin1String("Progman") || className == QLatin1String("WorkerW") ||
            className == QLatin1String("Shell_TrayWnd") || className == QLatin1String("Shell_SecondaryTrayWnd"))
            return TRUE;
        // The visible frame, without the invisible resize borders.
        RECT r;
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) &&
            !GetWindowRect(hwnd, &r))
            return TRUE;
        // Physical pixels -> Qt's device-independent coordinates: a screen
        // keeps its native top-left and scales its extent by its own ratio.
        const QPoint centre((r.left + r.right) / 2, (r.top + r.bottom) / 2);
        QScreen *screen = QGuiApplication::primaryScreen();
        for (QScreen *s : QGuiApplication::screens()) {
            const QRect g = s->geometry();
            if (QRect(g.topLeft(), g.size() * s->devicePixelRatio()).contains(centre)) {
                screen = s;
                break;
            }
        }
        const QPointF origin = screen->geometry().topLeft();
        const double dpr = screen->devicePixelRatio();
        const QRectF rect(origin + (QPointF(r.left, r.top) - origin) / dpr,
                          QSizeF(r.right - r.left, r.bottom - r.top) / dpr);
        if (rect.width() < 120 || rect.height() < 60)
            return TRUE;
        c->out->append({quint32(reinterpret_cast<quintptr>(hwnd)), rect});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&collect));
#endif
    return result;
}

using Span = QPair<double, double>;

QVector<Span> subtract(QVector<Span> spans, double a, double b)
{
    QVector<Span> out;
    for (const Span &s : spans) {
        if (b <= s.first || a >= s.second) {
            out.append(s);
            continue;
        }
        if (a > s.first)
            out.append({s.first, a});
        if (b < s.second)
            out.append({b, s.second});
    }
    return out;
}

} // namespace

void PlatformWorld::refresh()
{
    floorList.clear();
    wallList.clear();
    windowRects.clear();
    screens.clear();
    fullScreens.clear();
    for (QScreen *screen : QGuiApplication::screens()) {
        screens.append(QRectF(screen->availableGeometry()));
        fullScreens.append(QRectF(screen->geometry()));
    }
    const auto coveredByOtherScreen = [this](const QPointF &point, int self) {
        for (int i = 0; i < screens.size(); ++i)
            if (i != self && screens.at(i).contains(point))
                return true;
        return false;
    };
    for (int i = 0; i < screens.size(); ++i) {
        const QRectF a = screens.at(i);
        const double left = a.left(), right = a.left() + a.width();
        const double top = a.top(), bottom = a.top() + a.height();
        if (!coveredByOtherScreen({left + 4, bottom + 4}, i))
            floorList.append({bottom, left, right, 0});
        if (!coveredByOtherScreen({left - 4, (top + bottom) / 2}, i))
            wallList.append({left, top, bottom, -1, 0});
        if (!coveredByOtherScreen({right + 4, (top + bottom) / 2}, i))
            wallList.append({right, top, bottom, +1, 0});
    }
    if (!useWindows)
        return;

    QVector<WindowBox> windows;
    if (useFake) {
        for (const auto &box : fakeWindows)
            windows.append({box.first, box.second});
    } else {
        windows = visibleWindows();
    }
    for (int i = 0; i < windows.size(); ++i) {
        const QRectF r = windows.at(i).rect;
        const quint32 id = windows.at(i).id;
        windowRects.insert(id, r);
        const double left = r.left(), right = r.left() + r.width();
        const double top = r.top(), bottom = r.top() + r.height();
        QVector<Span> topSpans{{left, right}};
        QVector<Span> leftSpans{{top, bottom}};
        QVector<Span> rightSpans{{top, bottom}};
        for (int j = 0; j < i; ++j) {
            const QRectF o = windows.at(j).rect;
            const double ol = o.left(), orr = o.left() + o.width();
            const double ot = o.top(), ob = o.top() + o.height();
            if (ot < top - 1 && ob > top)
                topSpans = subtract(topSpans, ol, orr);
            if (ol < left - 1 && orr > left + 1)
                leftSpans = subtract(leftSpans, ot, ob);
            if (ol < right - 1 && orr > right + 1)
                rightSpans = subtract(rightSpans, ot, ob);
        }
        for (const Span &s : topSpans)
            if (s.second - s.first >= 40)
                floorList.append({top, s.first, s.second, id});
        // A window's left side blocks movement to the right and vice versa.
        for (const Span &s : leftSpans)
            if (s.second - s.first >= 40)
                wallList.append({left, s.first, s.second, +1, id});
        for (const Span &s : rightSpans)
            if (s.second - s.first >= 40)
                wallList.append({right, s.first, s.second, -1, id});
    }
}

QRectF PlatformWorld::screenAt(const QPointF &point) const
{
    for (const QRectF &s : screens)
        if (s.adjusted(0, 0, 1, 1).contains(point))
            return s;
    // Fall back to the nearest screen horizontally.
    QRectF best = screens.isEmpty() ? QRectF() : screens.first();
    double distance = std::numeric_limits<double>::max();
    for (const QRectF &s : screens) {
        const double d = qAbs(s.center().x() - point.x()) + qAbs(s.center().y() - point.y());
        if (d < distance) {
            distance = d;
            best = s;
        }
    }
    return best;
}

double PlatformWorld::screenTopAt(const QPointF &point) const
{
    const QRectF available = screenAt(point);
    for (int i = 0; i < screens.size(); ++i) {
        if (screens[i] == available && i < fullScreens.size())
            return fullScreens[i].top();
    }
    return available.top();
}

double PlatformWorld::minimumVisibleFeetY(const QPointF &point) const
{
    // Keep enough of Hornet visible below the menu bar to find and drag her.
    const QRectF screen = screenAt(point);
    return screen.isValid() ? screen.top() + 120.0 : 0.0;
}

bool PlatformWorld::insideScreens(const QPointF &feet) const
{
    // Feet sit exactly on the bottom edge, so test a point just above them.
    const QPointF probe(feet.x(), feet.y() - 1);
    for (const QRectF &s : fullScreens)
        if (s.adjusted(-1, -1, 1, 1).contains(probe))
            return true;
    return fullScreens.isEmpty();
}

const PlatformWorld::Floor *PlatformWorld::floorCrossed(double x, double halfFoot, double prevY, double newY) const
{
    const Floor *best = nullptr;
    for (const Floor &f : floorList) {
        if (x + halfFoot < f.x0 || x - halfFoot > f.x1)
            continue;
        if (prevY <= f.y + 0.5 && newY >= f.y && (!best || f.y < best->y))
            best = &f;
    }
    return best;
}

const PlatformWorld::Floor *PlatformWorld::floorAt(double x, double halfFoot, double y, double tolerance) const
{
    const Floor *best = nullptr;
    for (const Floor &f : floorList) {
        if (x + halfFoot < f.x0 || x - halfFoot > f.x1)
            continue;
        if (qAbs(f.y - y) <= tolerance && (!best || f.y < best->y))
            best = &f;
    }
    return best;
}

const PlatformWorld::Floor *PlatformWorld::nearbyWindowTop(double x, double halfFoot,
                                                              double y, double above, double below) const
{
    const Floor *best = nullptr;
    double bestDistance = std::numeric_limits<double>::max();
    for (const Floor &f : floorList) {
        if (!f.window || x + halfFoot < f.x0 || x - halfFoot > f.x1)
            continue;
        const double dy = y - f.y;
        if (dy < -above || dy > below)
            continue;
        if (qAbs(dy) < bestDistance) {
            bestDistance = qAbs(dy);
            best = &f;
        }
    }
    return best;
}

const PlatformWorld::Wall *PlatformWorld::nearbyWindowWall(double x, double bodyTop,
                                                            double bodyBottom, double outsideReach,
                                                            double insideReach) const
{
    const Wall *best = nullptr;
    double bestDistance = std::numeric_limits<double>::max();
    for (const Wall &w : wallList) {
        if (!w.window || bodyBottom <= w.y0 || bodyTop >= w.y1)
            continue;
        // Negative is outside the window, positive is just inside its edge.
        const double inside = (x - w.x) * w.solidSide;
        if (inside < -outsideReach || inside > insideReach)
            continue;
        if (qAbs(inside) < bestDistance) {
            bestDistance = qAbs(inside);
            best = &w;
        }
    }
    return best;
}

const PlatformWorld::Wall *PlatformWorld::wallCrossed(double prevEdge, double newEdge,
                                                      double bodyTop, double bodyBottom) const
{
    const Wall *best = nullptr;
    for (const Wall &w : wallList) {
        if (bodyBottom <= w.y0 || bodyTop >= w.y1)
            continue;
        if (w.solidSide > 0 && newEdge > prevEdge && prevEdge <= w.x + 0.5 && newEdge > w.x) {
            if (!best || w.x < best->x)
                best = &w;
        } else if (w.solidSide < 0 && newEdge < prevEdge && prevEdge >= w.x - 0.5 && newEdge < w.x) {
            if (!best || w.x > best->x)
                best = &w;
        }
    }
    return best;
}

const PlatformWorld::Wall *PlatformWorld::findWall(quint32 window, int solidSide, double nearX, double y) const
{
    // Prefer the visible span of that window side that contains y; a side can
    // be split into several spans by windows in front of it.
    const Wall *best = nullptr;
    double bestScore = std::numeric_limits<double>::max();
    for (const Wall &w : wallList) {
        if (w.window != window || w.solidSide != solidSide)
            continue;
        const double outside = y < w.y0 ? w.y0 - y : (y > w.y1 ? y - w.y1 : 0.0);
        const double score = qAbs(w.x - nearX) + outside * 4;
        if (score < bestScore) {
            bestScore = score;
            best = &w;
        }
    }
    return best;
}
