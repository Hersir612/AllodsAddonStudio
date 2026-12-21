#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QObject>
#include <QtGlobal>

QT_BEGIN_NAMESPACE
class QBuffer;
class QAudioSink;
class QTimer;
QT_END_NAMESPACE

namespace aoui::io {

// Plays interleaved 16-bit PCM (as produced by decodeAudioFile) through
// Qt Multimedia's QAudioSink. Built as a thin, UI-friendly transport: play /
// pause / stop / seek plus position notifications for a slider and clock.
class AudioPlayer : public QObject {
    Q_OBJECT

public:
    explicit AudioPlayer(QObject* parent = nullptr);
    ~AudioPlayer() override;
    // QObject identity type: copies and moves are deleted.
    AudioPlayer(const AudioPlayer&) = delete("a QObject is an identity, not a value");
    AudioPlayer& operator=(const AudioPlayer&) = delete("a QObject is an identity, not a value");
    AudioPlayer(AudioPlayer&&) = delete("a QObject is an identity, not a value");
    AudioPlayer& operator=(AudioPlayer&&) = delete("a QObject is an identity, not a value");

    // Load a PCM buffer (does not start playback). Resamples/adapts to the
    // output device if it cannot take the source format. Returns false if there
    // is no usable audio device.
    [[nodiscard]] bool load(std::vector<std::int16_t> pcm, int sampleRate, int channels);

    void play();
    void pause();
    void stop();
    [[nodiscard]] bool isPlaying() const;
    [[nodiscard]] bool hasClip() const;

    [[nodiscard]] qint64 positionFrames() const;
    [[nodiscard]] qint64 totalFrames() const;
    void seekFrames(qint64 frame);

    // Output sample rate actually in use (after any resampling), for time math.
    [[nodiscard]] int sampleRate() const { return m_rate; }

signals:
    void stateChanged();    // playing/paused/stopped transition
    void positionChanged(); // periodic while playing (for the slider/clock)
    void finished();        // reached the end of the clip

private:
    void onSinkStateChanged();
    void reachedEnd(); // notify end-of-clip once, without tearing the sink down

    // Declaration order matters: members destruct in reverse, so the sink
    // (declared last) is torn down first, before the buffer/bytes it pulls from.
    QByteArray m_bytes;                // the interleaved PCM the buffer wraps
    std::unique_ptr<QBuffer> m_buffer; // reads from m_bytes; QAudioSink pulls it
    std::unique_ptr<QAudioSink> m_sink;
    QTimer* m_tick = nullptr;          // periodic positionChanged while playing
    int m_rate = 0;
    int m_channels = 0;
    int m_bytesPerFrame = 0;
    bool m_finishedEmitted = false;
};

} // namespace aoui::io
