#ifndef GAMEAUDIO_H
#define GAMEAUDIO_H

#include <QObject>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QSharedPointer>
#include <QVector>
#include <QElapsedTimer>

class QAudioSink;
class QIODevice;

// Plays Silksong's own sounds the way the game does.
//
// * Every sound is a one-shot voice in a small software mixer, so several
//   layers (voice line + weapon + cloak) overlap like Unity AudioSources.
// * Pitch is applied as Unity does it: by changing the playback rate.
// * RandomAudioClipTable is ported: chance to play (totalProbability), "fair"
//   re-weighting of unpicked clips (unselectedMultiplier), no immediate
//   repeat, cooldowns shared with other tables (addCooldownTo) and the single
//   player-voice slot with priorities (a new Hornet line stops the old one).
// * Action sound timelines come from crest-actions.json (generated from the
//   game by tools/build_game_audio.py).  playAction() schedules a timeline;
//   starting another action cancels the not-yet-played part, like leaving an
//   FSM state before its later states run.
class GameAudio : public QObject
{
    Q_OBJECT
public:
    explicit GameAudio(QObject *parent = nullptr);
    ~GameAudio() override;

    bool hasAction(const QString &action) const;
    // Plays an action's timeline. Returns false if the action is unknown.
    bool playAction(const QString &action, bool cancelPending = true);
    void cancelPending();
    // Looping sounds started by an action (e.g. nail charge ready) stop here.
    void stopAction(const QString &action, bool includeOneShots = false);
    // Plain clip from audio/ (bell etc.); volume is game volume (0..1).
    void playFile(const QString &resource, float volume = 1.0f);
    void setMasterVolume(float volume) { master = volume; }

signals:
    // Every clip the mixer starts (file name, owning action).  Emitted even
    // without an audio device, so tests can check what an action plays.
    void voiceStarted(const QString &file, const QString &action);

private:
    struct Clip {
        QVector<float> samples; // interleaved stereo at rate
        int rate = 44100;
        int frames = 0;
    };
    struct Voice {
        QSharedPointer<Clip> clip;
        double pos = 0;
        double step = 1;
        float volume = 1;
        bool loop = false;
        int id = 0;
        QString action;
    };
    struct Table {
        QVector<double> probability;
        QVector<QString> files;
        QVector<double> current;
        double pitchMin = 1, pitchMax = 1, volumeMin = 1, volumeMax = 1;
        double chance = 1, fair = 1, cooldown = 0;
        bool noRepeat = false, voice = false;
        int priority = 0;
        QStringList cooldownTo;
        QString previous;
        double nextPlayTime = 0;
    };

    void load();
    void startOutput();
    QSharedPointer<Clip> clip(const QString &file);
    int startVoice(const QString &file, double pitch, float volume, bool loop, const QString &action);
    void stopVoice(int id);
    void playEntry(const QJsonObject &entry, const QString &action);
    void playTable(const QString &name, float sourceVolume, const QString &action);
    double now() const { return clock.elapsed() / 1000.0; }
    static double range(double a, double b);
    qint64 mix(char *data, qint64 maxSize);

    friend class MixerDevice;
    QJsonObject actions;
    QHash<QString, Table> tables;
    QHash<QString, QSharedPointer<Clip>> clips;
    QHash<QString, double> clipLength;
    QVector<Voice> voices;
    QMutex mutex;
    QAudioSink *sink = nullptr;
    QIODevice *device = nullptr;
    int outRate = 48000;
    bool outFloat = true;
    int nextId = 1;
    int generation = 0;
    float master = 0.5f;
    QElapsedTimer clock;
    // RandomAudioClipTable._lastPlayedInfos[AudioTypes.Player]
    int lastVoiceId = 0;
    int lastVoicePriority = 0;
    double lastVoiceEnd = -1;
};

#endif // GAMEAUDIO_H
