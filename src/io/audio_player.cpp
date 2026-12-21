#include "io/audio_player.h"
#include <chrono>
#include <vector>
#include <cstdint>
#include <utility>
#include <memory>

#include <QBuffer>
#include <QTimer>

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QMediaDevices>

#include "io/audio_decode.h" // resampleLinear / downmixToMono for format adaptation

namespace aoui::io {

namespace {
constexpr std::chrono::milliseconds kTick{60}; // positionChanged cadence while playing (slider/clock)
} // namespace

AudioPlayer::AudioPlayer(QObject* parent) : QObject(parent), m_tick(new QTimer(this)) {
    m_tick->setInterval(kTick);
    connect(m_tick, &QTimer::timeout, this, [this] {
        emit positionChanged();
        // QAudioSink stays Active until the pull buffer is drained; detect the
        // clip end here too (some backends only flip to Idle lazily). Never tear
        // the sink down here -- see reachedEnd().
        if (m_buffer && m_buffer->atEnd())
            reachedEnd();
    });
}

AudioPlayer::~AudioPlayer() = default;

bool AudioPlayer::load(std::vector<std::int16_t> pcm, int sampleRate, int channels) {
    stop();
    if (pcm.empty() || sampleRate <= 0 || channels <= 0)
        return false;

    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (dev.isNull())
        return false;

    // Adapt to what the device accepts: clamp channel count and, if the exact
    // int16 format at this rate is unsupported, resample to the device default.
    DecodedAudio audio{.pcm = std::move(pcm), .sampleRate = sampleRate, .channels = channels};
    if (channels > dev.maximumChannelCount() && dev.maximumChannelCount() >= 1) {
        downmixToMono(audio);
    }
    QAudioFormat fmt;
    fmt.setSampleRate(audio.sampleRate);
    fmt.setChannelCount(audio.channels);
    fmt.setSampleFormat(QAudioFormat::Int16);
    if (!dev.isFormatSupported(fmt)) {
        const QAudioFormat pref = dev.preferredFormat();
        if (pref.sampleRate() > 0 && pref.sampleRate() != audio.sampleRate)
            resampleLinear(audio, pref.sampleRate());
        fmt.setSampleRate(audio.sampleRate);
        fmt.setSampleFormat(QAudioFormat::Int16);
        if (!dev.isFormatSupported(fmt))
            return false;
    }

    m_rate = fmt.sampleRate();
    m_channels = fmt.channelCount();
    m_bytesPerFrame = m_channels * static_cast<int>(sizeof(std::int16_t));
    // Byte view of the PCM samples: int16 -> char is the sanctioned byte-type
    // aliasing (см. docs/guideline-exceptions.md#14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    m_bytes = QByteArray(reinterpret_cast<const char*>(audio.pcm.data()),
                         static_cast<qsizetype>(audio.pcm.size() * sizeof(std::int16_t)));
    m_buffer = std::make_unique<QBuffer>();
    m_buffer->setBuffer(&m_bytes);
    m_buffer->open(QIODevice::ReadOnly);

    m_sink = std::make_unique<QAudioSink>(dev, fmt);
    connect(m_sink.get(), &QAudioSink::stateChanged, this, &AudioPlayer::onSinkStateChanged);
    m_finishedEmitted = false;
    emit stateChanged();
    emit positionChanged();
    return true;
}

void AudioPlayer::play() {
    if (!m_sink || !m_buffer)
        return;
    if (m_buffer->atEnd())
        m_buffer->seek(0); // replay from the start
    m_finishedEmitted = false;
    if (m_sink->state() == QAudio::SuspendedState)
        m_sink->resume();
    else
        m_sink->start(m_buffer.get());
    m_tick->start();
    emit stateChanged();
}

void AudioPlayer::pause() {
    if (m_sink && m_sink->state() == QAudio::ActiveState) {
        m_sink->suspend();
        m_tick->stop();
        emit stateChanged();
    }
}

void AudioPlayer::stop() {
    // Stop = halt playback and rewind. The sink and buffer are kept alive so the
    // clip can be replayed; they are only torn down in load()/the destructor.
    // Crucially we never delete the sink from inside its own stateChanged slot.
    if (m_tick)
        m_tick->stop();
    if (m_sink)
        m_sink->stop();
    if (m_buffer)
        m_buffer->seek(0);
    m_finishedEmitted = false;
    emit stateChanged();
    emit positionChanged();
}

// The clip drained naturally (Idle) or the buffer hit its end. Stop the ticker
// and notify once, but leave the sink intact (deleting it here would free the
// object whose signal is currently on the stack).
void AudioPlayer::reachedEnd() {
    if (m_finishedEmitted)
        return;
    m_finishedEmitted = true;
    if (m_tick)
        m_tick->stop();
    emit stateChanged();
    emit finished();
}

bool AudioPlayer::isPlaying() const {
    return m_sink && m_sink->state() == QAudio::ActiveState;
}

bool AudioPlayer::hasClip() const { return !m_bytes.isEmpty(); }

qint64 AudioPlayer::positionFrames() const {
    return (m_buffer && m_bytesPerFrame > 0) ? m_buffer->pos() / m_bytesPerFrame : 0;
}

qint64 AudioPlayer::totalFrames() const {
    return m_bytesPerFrame > 0 ? m_bytes.size() / m_bytesPerFrame : 0;
}

void AudioPlayer::seekFrames(qint64 frame) {
    if (m_buffer && m_bytesPerFrame > 0) {
        const qint64 pos = qBound<qint64>(0, frame * m_bytesPerFrame, m_bytes.size());
        m_buffer->seek(pos);
        emit positionChanged();
    }
}

void AudioPlayer::onSinkStateChanged() {
    if (!m_sink)
        return;
    // IdleState = pull buffer drained (natural end of the clip).
    if (m_sink->state() == QAudio::IdleState)
        reachedEnd();
}

} // namespace aoui::io
