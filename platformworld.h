#ifndef PLATFORMWORLD_H
#define PLATFORMWORLD_H

#include <QHash>
#include <QRectF>
#include <QVector>

// The desktop as a Silksong room: the bottom of each screen's work area is a
// floor, screen sides are walls, and (on macOS) every visible application
// window becomes a box whose top edge is a one-way platform and whose sides
// are climbable walls.  Parts of an edge hidden behind a window in front are
// removed so Hornet never stands on an invisible ledge.
class PlatformWorld
{
public:
    struct Floor { double y, x0, x1; quint32 window; };
    // solidSide: -1 = solid region is left of x (hit while moving left),
    //            +1 = solid region is right of x (hit while moving right).
    struct Wall { double x, y0, y1; int solidSide; quint32 window; };

    void refresh();
    void setUseWindows(bool enabled) { useWindows = enabled; }
    bool windowsEnabled() const { return useWindows; }
    // Test hook: use these boxes (front-to-back) instead of the live window list.
    void setFakeWindows(const QVector<QPair<quint32, QRectF>> &boxes) { fakeWindows = boxes; useFake = true; }

    const QVector<Floor> &floors() const { return floorList; }
    const QVector<Wall> &walls() const { return wallList; }
    QRectF windowRect(quint32 id) const { return windowRects.value(id); }
    bool hasWindow(quint32 id) const { return id == 0 || windowRects.contains(id); }
    QRectF screenAt(const QPointF &point) const;
    double screenTopAt(const QPointF &point) const;
    double minimumVisibleFeetY(const QPointF &point) const;
    bool insideScreens(const QPointF &feet) const;

    // Highest floor crossed when the feet move from prevY to newY (downwards).
    const Floor *floorCrossed(double x, double halfFoot, double prevY, double newY) const;
    // Floor the feet are standing on, if any.
    const Floor *floorAt(double x, double halfFoot, double y, double tolerance = 1.5) const;
    // Nearby visible window edges for a drag release. Screen edges are
    // deliberately excluded: ordinary gravity handles those.
    const Floor *nearbyWindowTop(double x, double halfFoot, double y,
                                 double above, double below) const;
    const Wall *nearbyWindowWall(double x, double bodyTop, double bodyBottom,
                                 double outsideReach, double insideReach) const;
    // Wall crossed by the body's leading edge.  bodyTop/bodyBottom in screen y.
    const Wall *wallCrossed(double prevEdge, double newEdge, double bodyTop, double bodyBottom) const;
    const Wall *findWall(quint32 window, int solidSide, double nearX, double y) const;

private:
    bool useWindows = true;
    QVector<Floor> floorList;
    QVector<Wall> wallList;
    QHash<quint32, QRectF> windowRects;
    QVector<QRectF> screens;
    QVector<QRectF> fullScreens;
    QVector<QPair<quint32, QRectF>> fakeWindows;
    bool useFake = false;
};

#endif // PLATFORMWORLD_H
