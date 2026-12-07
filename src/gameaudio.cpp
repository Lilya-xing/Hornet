#include "gameaudio.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QFile>
#include <QJsonDocument>
#include <QMediaDevices>
#include <QRandomGenerator>
#include <QSettings>
#include <QTimer>
#include <QtEndian>
#include <cstring>

// Pull-mode device: the sink asks for audio and gets the current mix.
class MixerDevice : public QIODevice
{
public:
    explicit MixerDevice(GameAudio *owner) : owner(owner) {}
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return 1 << 16; }
protected:
    qint64 readData(char *data, qint64 maxSize) override { return owner->mix(data, maxSize); }
    qint64 writeData(const char *, qint64) override { return -1; }
private:
    GameAudio *owner;
};

GameAudio::GameAudio(QObject *parent)
    : QObject(parent)
{
    clock.start();
    master = QSettings().value(QStringLiteral("Audio/masterVolume"), 0.5).toFloat();
    load();
    startOutput();
}

GameAudio::~GameAudio()
{
    if (sink)
        sink->stop();
}

void GameAudio::load()
{
    QFile file(QStringLiteral(":/gifs/crest-actions.json"));
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    actions = root.value(QStringLiteral("actions")).toObject();
    const QJsonObject clipInfo = root.value(QStringLiteral("clips")).toObject();
    for (auto it = clipInfo.begin(); it != clipInfo.end(); ++it) {
        const QJsonObject c = it.value().toObject();
        clipLength.insert(c.value(QStringLiteral("file")).toString(), c.value(QStringLiteral("length")).toDouble());
    }
    const QJsonObject tableData = root.value(QStringLiteral("tables")).toObject();
    for (auto it = tableData.begin(); it != tableData.end(); ++it) {
        const QJsonObject o = it.value().toObject();
        Table t;
        for (const QJsonValue &v : o.value(QStringLiteral("clips")).toArray()) {
            const QJsonArray pair = v.toArray();
            t.probability.append(pair.at(0).toDouble());
            t.files.append(pair.at(1).toString());
        }
        t.current = t.probability;
        const QJsonArray pitch = o.value(QStringLiteral("pitch")).toArray();
        const QJsonArray volume = o.value(QStringLiteral("volume")).toArray();
        t.pitchMin = pitch.at(0).toDouble(1);
        t.pitchMax = pitch.at(1).toDouble(1);
        t.volumeMin = volume.at(0).toDouble(1);
        t.volumeMax = volume.at(1).toDouble(1);
        t.chance = o.value(QStringLiteral("chance")).toDouble(1);
        t.fair = o.value(QStringLiteral("fair")).toDouble(1);
        t.cooldown = o.value(QStringLiteral("cooldown")).toDouble();
        t.noRepeat = o.value(QStringLiteral("noRepeat")).toBool();
        t.voice = o.value(QStringLiteral("voice")).toBool();
        t.priority = o.value(QStringLiteral("priority")).toInt();
        for (const QJsonValue &v : o.value(QStringLiteral("cooldownTo")).toArray())
            t.cooldownTo.append(v.toString());
        tables.insert(it.key(), t);
    }
}

void GameAudio::startOutput()
{
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (dev.isNull())
        return;
    QAudioFormat format;
    format.setSampleRate(48000);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Float);
    if (!dev.isFormatSupported(format)) {
        format.setSampleFormat(QAudioFormat::Int16);
        if (!dev.isFormatSupported(format))
            format = dev.preferredFormat();
    }
    outRate = format.sampleRate();
    outFloat = format.sampleFormat() == QAudioFormat::Float;
    if (format.channelCount() != 2 ||
        (format.sampleFormat() != QAudioFormat::Float && format.sampleFormat() != QAudioFormat::Int16))
        return; // unusual device; stay silent rather than produce noise
    sink = new QAudioSink(dev, format, this);
    // ~40 ms of buffering keeps the attack sounds tight to the animation.
    sink->setBufferSize(int(outRate * 0.04) * format.bytesPerFrame());
    device = new MixerDevice(this);
    device->open(QIODevice::ReadOnly);
    sink->start(device);
}


QSharedPointer<GameAudio::Clip> GameAudio::clip(const QString &file)
{
    if (const auto it = clips.constFind(file); it != clips.constEnd())
        return it.value();
    QSharedPointer<Clip> result;
    QFile f(file.startsWith(QLatin1Char(':')) ? file : QStringLiteral(":/audio/game/") + file);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray d = f.readAll();
        // Minimal RIFF/WAVE reader: PCM16 or float32, mono or stereo.
        int channels = 0, rate = 0, bits = 0, format = 0;
        qsizetype pos = 12;
        while (d.size() >= 12 && d.startsWith("RIFF") && pos + 8 <= d.size()) {
            const QByteArray id = d.mid(pos, 4);
            const quint32 size = qFromLittleEndian<quint32>(d.constData() + pos + 4);
            const char *body = d.constData() + pos + 8;
            if (id == "fmt " && size >= 16) {
                format = qFromLittleEndian<quint16>(body);
                channels = qFromLittleEndian<quint16>(body + 2);
                rate = int(qFromLittleEndian<quint32>(body + 4));
                bits = qFromLittleEndian<quint16>(body + 14);
            } else if (id == "data" && channels > 0) {
                const qsizetype available = qMin<qsizetype>(size, d.size() - pos - 8);
                const int bytes = bits / 8;
                const int frames = int(available / (bytes * channels));
                result.reset(new Clip);
                result->rate = rate;
                result->frames = frames;
                result->samples.resize(frames * 2);
                for (int i = 0; i < frames; ++i) {
                    for (int c = 0; c < 2; ++c) {
                        const int src = qMin(c, channels - 1);
                        const char *p = body + (qsizetype(i) * channels + src) * bytes;
                        float v = 0;
                        if (format == 3 && bits == 32) {
                            std::memcpy(&v, p, 4);
                        } else if (bits == 16) {
                            v = qFromLittleEndian<qint16>(p) / 32768.0f;
                        } else if (bits == 24) {
                            const int s = (int(quint8(p[0])) | (int(quint8(p[1])) << 8) | (int(qint8(p[2])) << 16));
                            v = s / 8388608.0f;
                        }
                        result->samples[i * 2 + c] = v;
                    }
                }
                break;
            }
            pos += 8 + size + (size & 1);
        }
    }
    clips.insert(file, result);
    return result;
}

double GameAudio::range(double a, double b)
{
    if (qFuzzyCompare(a, b))
        return b;
    return a + (b - a) * QRandomGenerator::global()->generateDouble();
}

int GameAudio::startVoice(const QString &file, double pitch, float volume, bool loop, const QString &action)
{
    const QSharedPointer<Clip> c = clip(file);
    if (c && c->frames > 0)
        emit voiceStarted(file, action);
    if (!c || c->frames == 0 || !sink)
        return 0;
    Voice v;
    v.clip = c;
    v.step = double(c->rate) / outRate * pitch;
    v.volume = volume;
    v.loop = loop;
    v.action = action;
    QMutexLocker lock(&mutex);
    v.id = nextId++;
    voices.append(v);
    return v.id;
}

void GameAudio::stopVoice(int id)
{
    if (!id)
        return;
    QMutexLocker lock(&mutex);
    for (int i = voices.size() - 1; i >= 0; --i)
        if (voices[i].id == id)
            voices.remove(i);
}

qint64 GameAudio::mix(char *data, qint64 maxSize)
{
    const int bytesPerFrame = outFloat ? 8 : 4;
    const int frames = int(maxSize / bytesPerFrame);
    if (frames <= 0)
        return 0;
    QVector<float> buffer(frames * 2, 0.0f);
    {
        QMutexLocker lock(&mutex);
        for (int vi = voices.size() - 1; vi >= 0; --vi) {
            Voice &v = voices[vi];
            const Clip &c = *v.clip;
            const float gain = v.volume * master;
            bool done = false;
            for (int i = 0; i < frames; ++i) {
                if (v.pos >= c.frames - 1) {
                    if (!v.loop) { done = true; break; }
                    v.pos -= c.frames - 1;
                }
                // Linear interpolation: resampling is how Unity applies pitch.
                const int i0 = int(v.pos);
                const float f = float(v.pos - i0);
                const float *s = c.samples.constData() + i0 * 2;
                buffer[i * 2] += (s[0] + (s[2] - s[0]) * f) * gain;
                buffer[i * 2 + 1] += (s[1] + (s[3] - s[1]) * f) * gain;
                v.pos += v.step;
            }
            if (done)
                voices.remove(vi);
        }
    }
    if (outFloat) {
        for (float &s : buffer)
            s = qBound(-1.0f, s, 1.0f);
        std::memcpy(data, buffer.constData(), size_t(frames) * 8);
    } else {
        qint16 *out = reinterpret_cast<qint16 *>(data);
        for (int i = 0; i < frames * 2; ++i)
            out[i] = qint16(qBound(-1.0f, buffer[i], 1.0f) * 32767.0f);
    }
    return qint64(frames) * bytesPerFrame;
}

bool GameAudio::hasAction(const QString &action) const
{
    return actions.contains(action);
}

void GameAudio::cancelPending()
{
    ++generation;
}

bool GameAudio::playAction(const QString &action, bool cancel)
{
    const auto it = actions.constFind(action);
    if (it == actions.constEnd())
        return false;
    if (cancel)
        cancelPending();
    const QJsonObject data = it.value().toObject();
    const int gen = generation;
    for (const QJsonValue &value : data.value(QStringLiteral("sounds")).toArray()) {
        const QJsonObject entry = value.toObject();
        const int ms = qRound(entry.value(QStringLiteral("t")).toDouble() * 1000);
        if (ms <= 0) {
            playEntry(entry, action);
        } else {
            QTimer::singleShot(ms, this, [this, entry, action, gen] {
                if (gen == generation)
                    playEntry(entry, action);
            });
        }
    }
    // FSM "AudioStop $Spawned Sound": cut a charge-up loop when the attack fires.
    const QJsonObject stop = data.value(QStringLiteral("stopAt")).toObject();
    if (!stop.isEmpty()) {
        const QString file = stop.value(QStringLiteral("clip")).toString() + QStringLiteral(".wav");
        QTimer::singleShot(qRound(stop.value(QStringLiteral("t")).toDouble() * 1000) + 1, this,
                           [this, file, action, gen] {
            if (gen != generation)
                return;
            QMutexLocker lock(&mutex);
            for (int i = voices.size() - 1; i >= 0; --i)
                if (voices[i].action == action && voices[i].clip == clips.value(file))
                    voices.remove(i);
        });
    }
    return true;
}

void GameAudio::stopAction(const QString &action, bool includeOneShots)
{
    QMutexLocker lock(&mutex);
    for (int i = voices.size() - 1; i >= 0; --i)
        if (voices[i].action == action && (voices[i].loop || includeOneShots))
            voices.remove(i);
}

void GameAudio::playEntry(const QJsonObject &entry, const QString &action)
{
    if (entry.contains(QStringLiteral("table"))) {
        playTable(entry.value(QStringLiteral("table")).toString(),
                  float(entry.value(QStringLiteral("sourceVolume")).toDouble(1.0)), action);
        return;
    }
    const QJsonArray pitch = entry.value(QStringLiteral("pitch")).toArray();
    startVoice(entry.value(QStringLiteral("clip")).toString(),
               range(pitch.at(0).toDouble(1), pitch.at(1).toDouble(1)),
               float(entry.value(QStringLiteral("volume")).toDouble(1)),
               entry.value(QStringLiteral("loop")).toBool(), action);
}

void GameAudio::playTable(const QString &name, float sourceVolume, const QString &action)
{
    auto it = tables.find(name);
    if (it == tables.end() || it->files.isEmpty())
        return;
    Table &t = *it;
    const double time = now();
    // CanPlay(): table cooldown, then the shared player-voice slot.
    if (time < t.nextPlayTime)
        return;
    if (t.voice && t.priority < lastVoicePriority && time < lastVoiceEnd)
        return;
    // SelectClip(): totalProbability is the chance that a line plays at all.
    if (QRandomGenerator::global()->generateDouble() > t.chance)
        return;
    // SelectRandomClip(): never the previous clip, "fair" weights if set.
    const bool fair = qAbs(t.fair - 1.0) >= 0.001;
    const QVector<double> &weights = fair ? t.current : t.probability;
    double total = 0;
    for (int i = 0; i < t.files.size(); ++i)
        if (!t.noRepeat || t.files[i] != t.previous)
            total += weights[i];
    int chosen = -1;
    if (total > 0) {
        double r = QRandomGenerator::global()->generateDouble() * total;
        for (int i = 0; i < t.files.size(); ++i) {
            if (t.noRepeat && t.files[i] == t.previous)
                continue;
            chosen = i;
            r -= weights[i];
            if (r <= 0)
                break;
        }
    } else {
        chosen = QRandomGenerator::global()->bounded(t.files.size());
    }
    if (fair)
        for (int i = 0; i < t.current.size(); ++i)
            t.current[i] = i == chosen ? t.probability[i] : t.current[i] * t.fair;
    const QString file = t.files[chosen];
    t.previous = file;
    const int id = startVoice(file, range(t.pitchMin, t.pitchMax),
                              float(range(t.volumeMin, t.volumeMax)) * sourceVolume, false, action);
    // ReportPlayed(): cooldowns, and a new Hornet line replaces the old one.
    t.nextPlayTime = time + t.cooldown;
    for (const QString &other : std::as_const(t.cooldownTo)) {
        auto o = tables.find(other);
        if (o != tables.end())
            o->nextPlayTime = time + t.cooldown;
    }
    if (t.voice && id) {
        if (lastVoiceId && time < lastVoiceEnd)
            stopVoice(lastVoiceId);
        lastVoiceId = id;
        lastVoicePriority = t.priority;
        lastVoiceEnd = time + clipLength.value(file, 0.5);
    }
}

void GameAudio::playFile(const QString &resource, float volume)
{
    startVoice(resource, 1.0, volume, false, QString());
}
