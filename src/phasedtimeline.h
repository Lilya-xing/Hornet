#ifndef PHASEDTIMELINE_H
#define PHASEDTIMELINE_H

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <cmath>

// Frame layout of a phase-driven GIF (tools/build_phased_moves.py ->
// action-timelines.json).  Each named segment is one of the game's tk2d
// clips: its frames, their exact durations and the clip's loop start.  The
// owning State decides *which* segment shows from HeroMotion (dashing,
// skidding, program released, landed ...), the way HeroController and the
// FSMs switch clips in game; this class only maps segment time -> frame.
class PhasedTimeline
{
public:
    struct Segment { int start = 0, count = 0, loop = -1; };
    // A phase lasts until an absolute time, until the motion program releases
    // ("release"), or for a time measured from its own start ("+1.2", after a
    // landing of unknown length).  `sound` is an action played as it begins.
    struct Step { QString segment; double untilMs = 0; bool untilRelease = false;
                  bool relative = false; QString sound; };

    QVector<double> frameMs;
    QHash<QString, Segment> segments;
    QVector<Step> steps;              // ordered phases of a one-shot move
    QString tailAir, tailGround;      // after the steps: recovery / landing clip
    double landRootMs = 0;            // control locked during the landing clip

    static const PhasedTimeline *find(const QString &resource)
    {
        static const QHash<QString, PhasedTimeline> all = load();
        const auto it = all.constFind(QFileInfo(resource).fileName());
        return it == all.constEnd() ? nullptr : &it.value();
    }

    bool has(const QString &name) const { return segments.contains(name); }

    double duration(const QString &name) const
    {
        const Segment s = segments.value(name);
        double total = 0;
        for (int i = 0; i < s.count; ++i)
            total += frameMs.value(s.start + i);
        return total;
    }

    // Frame of `name` after `ms` in it.  Once-clips hold their last frame
    // (finished = true); looping clips wrap back to their loop start.
    int frameAt(const QString &name, double ms, bool *finished = nullptr) const
    {
        const Segment s = segments.value(name);
        if (finished)
            *finished = false;
        if (s.count <= 0)
            return 0;
        const double total = duration(name);
        if (ms >= total) {
            if (s.loop < 0 || s.loop >= s.count) {
                if (finished)
                    *finished = true;
                return s.start + s.count - 1;
            }
            double head = 0;
            for (int i = 0; i < s.loop; ++i)
                head += frameMs.value(s.start + i);
            const double span = total - head;
            ms = span > 0 ? head + std::fmod(ms - head, span) : head;
        }
        double t = 0;
        for (int i = 0; i < s.count; ++i) {
            t += frameMs.value(s.start + i);
            if (ms < t)
                return s.start + i;
        }
        return s.start + s.count - 1;
    }

private:
    static QHash<QString, PhasedTimeline> load()
    {
        QHash<QString, PhasedTimeline> out;
        QFile f(QStringLiteral(":/gifs/action-timelines.json"));
        if (!f.open(QIODevice::ReadOnly))
            return out;
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        for (auto it = root.begin(); it != root.end(); ++it) {
            const QJsonObject o = it.value().toObject();
            PhasedTimeline t;
            for (const QJsonValue &v : o.value(QStringLiteral("frames_ms")).toArray())
                t.frameMs.append(v.toDouble());
            const QJsonObject segs = o.value(QStringLiteral("segments")).toObject();
            for (auto s = segs.begin(); s != segs.end(); ++s) {
                const QJsonObject so = s.value().toObject();
                Segment seg;
                seg.start = so.value(QStringLiteral("start")).toInt();
                seg.count = so.value(QStringLiteral("count")).toInt();
                seg.loop = so.value(QStringLiteral("loop")).isNull() ? -1
                                                                      : so.value(QStringLiteral("loop")).toInt(-1);
                t.segments.insert(s.key(), seg);
            }
            for (const QJsonValue &v : o.value(QStringLiteral("steps")).toArray()) {
                const QJsonArray a = v.toArray();
                Step st;
                st.segment = a.at(0).toString();
                if (a.at(1).isString() && a.at(1).toString().startsWith(QLatin1Char('+'))) {
                    st.relative = true;
                    st.untilMs = a.at(1).toString().mid(1).toDouble() * 1000.0;
                } else if (a.at(1).isString()) {
                    st.untilRelease = true;   // "release": the motion program ended
                } else {
                    st.untilMs = a.at(1).toDouble() * 1000.0;
                }
                st.sound = a.at(2).toString();
                t.steps.append(st);
            }
            const QJsonObject tail = o.value(QStringLiteral("tail")).toObject();
            t.tailAir = tail.value(QStringLiteral("air")).toString();
            t.tailGround = tail.value(QStringLiteral("ground")).toString();
            t.landRootMs = o.value(QStringLiteral("land_root_ms")).toDouble();
            out.insert(it.key(), t);
        }
        return out;
    }
};

#endif // PHASEDTIMELINE_H
