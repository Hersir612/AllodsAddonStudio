// AudioPlayer (io/audio_player.h): device-independent behaviour. Actual sound
// output needs a real audio device (not present in CI), so this covers the
// input guards only.
#include <vector>

#include <QtTest/QtTest>

#include "io/audio_player.h"

using namespace aoui;

namespace {

class TestAudioPlayer : public QObject {
    Q_OBJECT

private slots:
    void emptyClipIsRejected() {
        io::AudioPlayer p;
        QVERIFY(!p.load({}, 44100, 2));      // no samples
        QVERIFY(!p.load({1, 2, 3}, 0, 1));   // bad sample rate
        QVERIFY(!p.load({1, 2, 3}, 44100, 0)); // bad channel count
        QVERIFY(!p.hasClip());
        QCOMPARE(p.totalFrames(), qint64(0));
        QCOMPARE(p.positionFrames(), qint64(0));
        QVERIFY(!p.isPlaying());
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestAudioPlayer)
#include "test_audio_player.moc"
