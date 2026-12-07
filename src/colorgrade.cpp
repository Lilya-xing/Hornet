#include "colorgrade.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImageReader>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPainter>
#include <cmath>

ColorGrade &ColorGrade::instance()
{
    static ColorGrade grade;
    return grade;
}

ColorGrade::ColorGrade()
{
    cache.setMaxCost(128 * 1024); // KiB of graded (cropped) frames
    pool.setMaxThreadCount(1);
    pool.setExpiryTimeout(-1);
    QFile hf(QStringLiteral(":/gifs/harpoon-timeline.json"));
    if (hf.open(QIODevice::ReadOnly)) {
        const QJsonObject h = QJsonDocument::fromJson(hf.readAll()).object();
        QVector<QRect> rects;
        for (const QJsonValue &v : h.value(QStringLiteral("object_rects")).toArray()) {
            const QJsonArray r = v.toArray();
            rects.append(r.size() == 4 ? QRect(QPoint(r.at(0).toInt(), r.at(1).toInt()),
                                               QPoint(r.at(2).toInt() - 1, r.at(3).toInt() - 1))
                                       : QRect());
        }
        if (!rects.isEmpty())
            objectRects.insert(h.value(QStringLiteral("file")).toString(), rects);
    }
    QFile f(QStringLiteral(":/gifs/color-grade.json"));
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonArray l = root.value(QStringLiteral("luminance")).toArray();
    for (int i = 0; i < 3 && i < l.size(); ++i)
        lum[i] = float(l.at(i).toDouble());
    const QJsonObject bloom = root.value(QStringLiteral("bloom")).toObject();
    threshold = float(bloom.value(QStringLiteral("threshold")).toDouble(0.35));
    intensity = float(bloom.value(QStringLiteral("intensity")).toDouble(0.43));
    downsample = qMax(1, bloom.value(QStringLiteral("downsample")).toInt(4));
    for (const QJsonValue &p : bloom.value(QStringLiteral("passes")).toArray())
        passes.append({float(p.toArray().at(0).toDouble()), float(p.toArray().at(1).toDouble())});
    for (const QJsonValue &k : bloom.value(QStringLiteral("kernel")).toArray())
        kernel.append(float(k.toDouble()));
    defaultPreset = root.value(QStringLiteral("default")).toString();
    for (const QJsonValue &v : root.value(QStringLiteral("presets")).toArray()) {
        const QJsonObject o = v.toObject();
        Preset p;
        p.id = o.value(QStringLiteral("id")).toString();
        p.label = o.value(QStringLiteral("label")).toString();
        const QJsonArray mul = o.value(QStringLiteral("ambientMul")).toArray();
        for (int i = 0; i < 3; ++i)
            p.ambientMul[i] = float(mul.at(i).toDouble(1));
        p.heroDesaturation = float(o.value(QStringLiteral("heroDesaturation")).toDouble());
        p.saturation = float(o.value(QStringLiteral("saturation")).toDouble(1));
        const QJsonObject lut = o.value(QStringLiteral("lut")).toObject();
        const char *const names[3] = {"r", "g", "b"};
        for (int c = 0; c < 3; ++c) {
            const QJsonArray a = lut.value(QLatin1String(names[c])).toArray();
            for (int i = 0; i < 256; ++i)
                p.lut[c][i] = a.size() == 256 ? float(a.at(i).toDouble()) : i / 255.0f;
        }
        list.append(p);
    }
}

void ColorGrade::setPreset(const QString &id)
{
    int found = -1;
    for (int i = 0; i < list.size(); ++i)
        if (list[i].id == id)
            found = i;
    if (found == current)
        return;
    current = found;
    QMutexLocker lock(&mutex);
    ++generation;
    cache.clear();
    queued.clear();
    colourMemo.clear();
    objectMemo.clear();
}

QRect ColorGrade::objectRect(const QString &file, int frame) const
{
    const auto it = objectRects.constFind(QFileInfo(file).fileName());
    return it == objectRects.constEnd() ? QRect() : it->value(frame);
}

namespace {
// The needle (and the mask and outlines) are near-grey in the atlas, while
// her cloak is a saturated red.  The scene curves warm every grey, which on
// a bare desktop makes the silver needle read pink, so near-grey sprite
// pixels keep the grade's brightness but lose its tint.  Returns how much a
// raw pixel is treated that way: 1 up to HSV saturation 0.20, 0 from 0.35.
float neutralWeight(QRgb px)
{
    const int mx = qMax(qRed(px), qMax(qGreen(px), qBlue(px)));
    if (mx <= 0)
        return 1.0f;
    const int mn = qMin(qRed(px), qMin(qGreen(px), qBlue(px)));
    const float t = qBound(0.0f, ((mx - mn) / float(mx) - 0.20f) / 0.15f, 1.0f);
    return 1.0f - t * t * (3 - 2 * t);
}

void neutralise(float c[3], float w, const float lum[3])
{
    if (w <= 0)
        return;
    const float l = c[0] * lum[0] + c[1] * lum[1] + c[2] * lum[2];
    for (int i = 0; i < 3; ++i)
        c[i] += w * (l - c[i]);
}
} // namespace

QRgb ColorGrade::colourOnly(QRgb px, bool hero)
{
    // The grade without bloom: hero shader, curves, saturation.
    QHash<QRgb, QRgb> &memo = hero ? colourMemo : objectMemo;
    const auto it = memo.constFind(px);
    if (it != memo.constEnd())
        return *it;
    const Preset &p = list[current];
    float c[3] = {qRed(px) / 255.0f * p.ambientMul[0], qGreen(px) / 255.0f * p.ambientMul[1],
                  qBlue(px) / 255.0f * p.ambientMul[2]};
    const float l = qBound(0.0f, c[0] * lum[0] + c[1] * lum[1] + c[2] * lum[2], 1.0f);
    for (int i = 0; i < 3; ++i) {
        const float v = qBound(0.0f, c[i] + (hero ? p.heroDesaturation : 0.0f) * (l - c[i]), 1.0f);
        c[i] = p.lut[i][qMin(255, int(v * 256.0f))];
    }
    const float l2 = c[0] * lum[0] + c[1] * lum[1] + c[2] * lum[2];
    for (int i = 0; i < 3; ++i)
        c[i] = qBound(0.0f, l2 + p.saturation * (c[i] - l2), 1.0f);
    neutralise(c, neutralWeight(px), lum);
    const QRgb out = qRgba(int(c[0] * 255 + 0.5f), int(c[1] * 255 + 0.5f), int(c[2] * 255 + 0.5f), qAlpha(px));
    memo.insert(px, out);
    return out;
}

void ColorGrade::prepare(const QString &file)
{
    if (current < 0 || file.isEmpty())
        return;
    QMutexLocker lock(&mutex);
    if (queued.contains(file))
        return;
    queued.insert(file);
    const Preset preset = list[current];
    const int gen = generation;
    const QVector<QRect> objects = objectRects.value(QFileInfo(file).fileName());
    pool.start([this, file, preset, gen, objects] {
        QImageReader reader(file);
        for (int i = 0; reader.canRead(); ++i) {
            const QImage raw = reader.read();
            if (raw.isNull())
                break;
            const QString key = file + QLatin1Char(':') + QString::number(i);
            {
                QMutexLocker lock(&mutex);
                if (gen != generation)
                    return;
                if (cache.contains(key))
                    continue;
            }
            auto *g = new Graded;
            g->image = grade(raw, preset, &g->offset, objects.value(i));
            QMutexLocker lock(&mutex);
            if (gen != generation) {
                delete g;
                return;
            }
            cache.insert(key, g, qMax<qsizetype>(1, g->image.sizeInBytes() / 1024));
            lock.unlock();
            QMetaObject::invokeMethod(this, [this, file, i] { emit frameReady(file, i); },
                                      Qt::QueuedConnection);
        }
        QMutexLocker lock(&mutex);
        if (gen == generation)
            queued.remove(file); // evicted frames are graded again on request
    });
}

QPixmap ColorGrade::frame(const QString &file, int frame, const QPixmap &raw)
{
    if (current < 0 || raw.isNull())
        return raw;
    const QString key = file + QLatin1Char(':') + QString::number(frame);
    {
        QMutexLocker lock(&mutex);
        if (const Graded *g = cache.object(key)) {
            QPixmap out(raw.size());
            out.fill(Qt::transparent);
            QPainter painter(&out);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(g->offset, g->image);
            painter.end();
            return out;
        }
    }
    prepare(file);
    // Not graded yet: colours now, bloom once the worker has the frame.
    QImage img = raw.toImage().convertToFormat(QImage::Format_ARGB32);
    const QRect object = objectRect(file, frame);
    for (int y = 0; y < img.height(); ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(row[x]))
                row[x] = colourOnly(row[x], !object.contains(x, y));
    }
    return QPixmap::fromImage(img);
}

QImage ColorGrade::grade(const QImage &source, QPoint *offset) const
{
    if (current < 0) {
        if (offset)
            *offset = QPoint();
        return source;
    }
    return grade(source, list[current], offset);
}

QImage ColorGrade::grade(const QImage &input, const Preset &p, QPoint *offset, const QRect &object) const
{
    const QImage src = input.convertToFormat(QImage::Format_ARGB32);
    const int W = src.width(), H = src.height();
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(src.constScanLine(y));
        for (int x = 0; x < W; ++x)
            if (qAlpha(row[x])) {
                x0 = qMin(x0, x); x1 = qMax(x1, x);
                y0 = qMin(y0, y); y1 = qMax(y1, y);
            }
    }
    if (offset)
        *offset = QPoint();
    if (x1 < 0)
        return QImage();
    // Margin covering the bloom spread (downsample + blur taps).
    float rx = 2, ry = 2;
    for (const auto &pass : passes) { rx += 3 * pass.first; ry += 3 * pass.second; }
    const int mx = int(std::ceil(rx * downsample)), my = int(std::ceil(ry * downsample));
    x0 = qMax(0, x0 - mx); y0 = qMax(0, y0 - my);
    x1 = qMin(W - 1, x1 + mx); y1 = qMin(H - 1, y1 + my);
    const int rw = x1 - x0 + 1, rh = y1 - y0 + 1;
    if (offset)
        *offset = QPoint(x0, y0);
    QImage out(rw, rh, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);

    // 1. Hero shader into a black, transparent target (premultiplied).
    QVector<float> s(rw * rh * 4, 0.0f);
    for (int y = 0; y < rh; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(src.constScanLine(y + y0)) + x0;
        for (int x = 0; x < rw; ++x) {
            const QRgb px = row[x];
            const float a = qAlpha(px) / 255.0f;
            if (a <= 0)
                continue;
            float c[3] = {qRed(px) / 255.0f * p.ambientMul[0], qGreen(px) / 255.0f * p.ambientMul[1],
                          qBlue(px) / 255.0f * p.ambientMul[2]};
            const float l = qBound(0.0f, c[0] * lum[0] + c[1] * lum[1] + c[2] * lum[2], 1.0f);
            float *o = &s[(y * rw + x) * 4];
            const float d = object.contains(x + x0, y + y0) ? 0.0f : p.heroDesaturation;
            for (int i = 0; i < 3; ++i)
                o[i] = qBound(0.0f, c[i] + d * (l - c[i]), 1.0f) * a;
            o[3] = a;
        }
    }

    // 2. BloomOptimized: downsample with threshold, blur, add.
    const int ds = downsample;
    const int qw = (rw + ds - 1) / ds, qh = (rh + ds - 1) / ds;
    QVector<float> b(qw * qh * 3, 0.0f), t(qw * qh * 3, 0.0f);
    for (int qy = 0; qy < qh; ++qy)
        for (int qx = 0; qx < qw; ++qx) {
            float sum[3] = {0, 0, 0};
            for (int dy = 0; dy < ds; ++dy)
                for (int dx = 0; dx < ds; ++dx) {
                    const int x = qx * ds + dx, y = qy * ds + dy;
                    if (x >= rw || y >= rh)
                        continue;
                    const float *v = &s[(y * rw + x) * 4];
                    sum[0] += v[0]; sum[1] += v[1]; sum[2] += v[2];
                }
            for (int i = 0; i < 3; ++i)
                b[(qy * qw + qx) * 3 + i] = qMax(0.0f, sum[i] / (ds * ds) - threshold) * intensity;
        }
    const auto sample = [&](const QVector<float> &buf, float x, float y, int c) {
        // Bilinear, clamp to edge.
        x = qBound(0.0f, x, float(qw - 1)); y = qBound(0.0f, y, float(qh - 1));
        const int ix = int(x), iy = int(y);
        const int jx = qMin(ix + 1, qw - 1), jy = qMin(iy + 1, qh - 1);
        const float fx = x - ix, fy = y - iy;
        const float a = buf[(iy * qw + ix) * 3 + c] * (1 - fx) + buf[(iy * qw + jx) * 3 + c] * fx;
        const float d = buf[(jy * qw + ix) * 3 + c] * (1 - fx) + buf[(jy * qw + jx) * 3 + c] * fx;
        return a * (1 - fy) + d * fy;
    };
    const int taps = kernel.size(), half = taps / 2;
    for (const auto &pass : passes) {
        for (int y = 0; y < qh; ++y)
            for (int x = 0; x < qw; ++x)
                for (int c = 0; c < 3; ++c) {
                    float v = 0;
                    for (int k = 0; k < taps; ++k)
                        v += kernel[k] * sample(b, x + (k - half) * pass.first, y, c);
                    t[(y * qw + x) * 3 + c] = v;
                }
        for (int y = 0; y < qh; ++y)
            for (int x = 0; x < qw; ++x)
                for (int c = 0; c < 3; ++c) {
                    float v = 0;
                    for (int k = 0; k < taps; ++k)
                        v += kernel[k] * sample(t, x, y + (k - half) * pass.second, c);
                    b[(y * qw + x) * 3 + c] = v;
                }
    }

    // Cells of the bloom buffer that carry light; pixels whose four bilinear
    // neighbours are all dark skip the upsample.
    QVector<uchar> lit(qw * qh, 0);
    for (int i = 0; i < qw * qh; ++i)
        lit[i] = (b[i * 3] > 1e-5f || b[i * 3 + 1] > 1e-5f || b[i * 3 + 2] > 1e-5f) ? 1 : 0;
    const auto anyLit = [&](float x, float y) {
        x = qBound(0.0f, x, float(qw - 1)); y = qBound(0.0f, y, float(qh - 1));
        const int ix = int(x), iy = int(y);
        const int jx = qMin(ix + 1, qw - 1), jy = qMin(iy + 1, qh - 1);
        return lit[iy * qw + ix] | lit[iy * qw + jx] | lit[jy * qw + ix] | lit[jy * qw + jx];
    };
    // 3. ColorCorrectionCurves: point-sampled RGB LUT, then saturation.
    for (int y = 0; y < rh; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(out.scanLine(y));
        const float uy = (y + 0.5f) / ds - 0.5f;
        for (int x = 0; x < rw; ++x) {
            const float ux = (x + 0.5f) / ds - 0.5f;
            const float *v = &s[(y * rw + x) * 4];
            const bool bloomHere = anyLit(ux, uy);
            if (!bloomHere && v[3] <= 0)
                continue;
            float bl[3] = {0, 0, 0};
            if (bloomHere)
                for (int i = 0; i < 3; ++i)
                    bl[i] = sample(b, ux, uy, i);
            // ColorCorrectionCurves on one (straight, not premultiplied) colour.
            const auto curves = [&](const float in[3], float out[3]) {
                for (int i = 0; i < 3; ++i)
                    out[i] = p.lut[i][qMin(255, int(qBound(0.0f, in[i], 1.0f) * 256.0f))];
                const float l = out[0] * lum[0] + out[1] * lum[1] + out[2] * lum[2];
                for (int i = 0; i < 3; ++i)
                    out[i] = qBound(0.0f, l + p.saturation * (out[i] - l), 1.0f);
            };
            float c[3];
            float a = v[3];
            const float w = a > 0 ? neutralWeight(reinterpret_cast<const QRgb *>(
                                        src.constScanLine(y + y0))[x + x0]) : 0.0f;
            if (a >= 1.0f) {
                const float in[3] = {v[0] + bl[0], v[1] + bl[1], v[2] + bl[2]};
                curves(in, c);
                neutralise(c, w, lum);
                a = 1.0f;
            } else {
                // Anti-aliased edge (or empty) texel: the sprite's own colour
                // graded at its coverage, over the additive bloom light that
                // the camera adds around her on the desktop.
                float glow[3] = {0, 0, 0}, gmax = 0;
                if (bloomHere) {
                    curves(bl, glow);
                    gmax = qMax(glow[0], qMax(glow[1], glow[2]));
                }
                if (a > 0) {
                    const float in[3] = {v[0] / a + bl[0], v[1] / a + bl[1], v[2] / a + bl[2]};
                    curves(in, c);
                    neutralise(c, w, lum);
                    for (int i = 0; i < 3; ++i)
                        c[i] = c[i] * a + glow[i] * (1 - a);
                } else {
                    for (int i = 0; i < 3; ++i)
                        c[i] = glow[i];
                }
                a = a + (1 - a) * gmax;
                if (a < 2.0f / 255)
                    continue;
                for (int i = 0; i < 3; ++i)
                    c[i] = qMin(c[i], a);
            }
            row[x] = qRgba(int(c[0] * 255 + 0.5f), int(c[1] * 255 + 0.5f), int(c[2] * 255 + 0.5f),
                           int(a * 255 + 0.5f));
        }
    }
    return out;
}
