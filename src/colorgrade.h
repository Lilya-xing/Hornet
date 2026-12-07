#ifndef COLORGRADE_H
#define COLORGRADE_H

#include <QCache>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QSet>
#include <QString>
#include <QThreadPool>
#include <QVector>

// Silksong's colour pipeline for the hero (see tools/build_color_grade.py):
// hero sprite shader (ambient light + _HeroDesaturation), camera bloom,
// then ColorCorrectionCurves (RGB curves + saturation).  Values come from a
// scene's CustomSceneManager, exported as presets in color-grade.json.
//
// Grading a frame takes a few milliseconds, too slow to do while QMovie is
// waiting for the next frame (its timer starts after frameChanged returns,
// so the animation would drift behind the physics).  Whole GIFs are graded
// on a worker thread instead; until a frame is ready the colour part of the
// grade (no bloom) is applied on the spot from a per-colour table.
class ColorGrade : public QObject
{
    Q_OBJECT
public:
    struct Preset {
        QString id, label;
        float ambientMul[3] = {1, 1, 1};
        float heroDesaturation = 0;
        float saturation = 1;
        float lut[3][256];
    };

    static ColorGrade &instance();
    const QVector<Preset> &presets() const { return list; }
    QString defaultId() const { return defaultPreset; }
    // Unknown id or "off": raw atlas colours.
    void setPreset(const QString &id);
    QString presetId() const { return current >= 0 ? list[current].id : QString(); }
    bool enabled() const { return current >= 0; }

    // Graded frame `frame` of the GIF `file` (raw = that frame as decoded).
    QPixmap frame(const QString &file, int frame, const QPixmap &raw);
    // Start grading every frame of a GIF in the background.
    void prepare(const QString &file);
    // Wait for queued work (tests).
    void waitForDone() { pool.waitForDone(); }

    // Full grade of one frame; `offset` receives where the returned (cropped)
    // image sits in the source canvas.
    QImage grade(const QImage &source, QPoint *offset = nullptr) const;

signals:
    void frameReady(const QString &file, int frame);

private:
    ColorGrade();
    struct Graded { QImage image; QPoint offset; };
    QRgb colourOnly(QRgb px, bool hero = true);
    // Objects baked into a hero GIF that are not part of her sprite (the
    // thrown harpoon needle): no hero shader there, only the camera grade.
    QRect objectRect(const QString &file, int frame) const;
    QImage grade(const QImage &source, const Preset &p, QPoint *offset, const QRect &object = QRect()) const;

    QVector<Preset> list;
    QString defaultPreset;
    int current = -1;
    int generation = 0;
    float lum[3] = {0.22f, 0.707f, 0.071f};
    float threshold = 0.35f, intensity = 0.43f;
    int downsample = 4;
    QVector<QPair<float, float>> passes;
    QVector<float> kernel;
    QMutex mutex;                       // guards cache, queued
    QCache<QString, Graded> cache;
    QSet<QString> queued;
    QHash<QRgb, QRgb> colourMemo;       // GUI thread only
    QHash<QRgb, QRgb> objectMemo;       // GUI thread only
    QHash<QString, QVector<QRect>> objectRects;   // file name -> per frame
    QThreadPool pool;
};

#endif // COLORGRADE_H
