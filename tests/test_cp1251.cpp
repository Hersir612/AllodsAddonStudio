#include <optional>
#include <QtTest>

#include <QByteArray>
#include <QString>

#include "io/cp1251.h"

using namespace aoui;

// The Windows-1251 codec the script editor uses for its ANSI mode: without it a
// cp1251 .lua decodes to mojibake under both UTF-8 and Latin-1.
namespace {

class TestCp1251 : public QObject {
    Q_OBJECT

private slots:
    void decodesCyrillic() {
        // "Тест" in cp1251: Т=0xD2 е=0xE5 с=0xF1 т=0xF2.
        const QByteArray raw("\xD2\xE5\xF1\xF2", 4);
        QCOMPARE(io::decodeCp1251(raw), QString::fromUtf8("Тест"));
    }

    void asciiIsIdentity() {
        const QByteArray raw = "local x = 1 -- ok";
        QCOMPARE(io::decodeCp1251(raw), QString::fromLatin1(raw));
    }

    void roundTripsTheReportedComment() {
        // The exact string from the field report that showed as garbage before.
        const QString text = QString::fromUtf8("анимация по кругу 0 -вверх 1 вниз");
        const std::optional<QByteArray> bytes = io::encodeCp1251(text);
        QVERIFY(bytes.has_value());
        QCOMPARE(io::decodeCp1251(*bytes), text);
    }

    void encodeRejectsUnrepresentable() {
        // A CJK character has no Windows-1251 byte -> save must be refused.
        QVERIFY(!io::encodeCp1251(QString::fromUtf8("漢")).has_value());
    }

    void allBytesRoundTrip() {
        // Every assigned byte decodes to a code point that encodes back to it
        // (0x98 is the one unassigned byte -> U+FFFD, excluded).
        for (int b = 0; b < 256; ++b) {
            if (b == 0x98)
                continue;
            const QByteArray one(1, static_cast<char>(b));
            const QString dec = io::decodeCp1251(one);
            const std::optional<QByteArray> re = io::encodeCp1251(dec);
            QVERIFY2(re.has_value() && *re == one, qPrintable(QStringLiteral("byte 0x%1")
                                                                  .arg(b, 2, 16, QLatin1Char('0'))));
        }
    }
};

} // namespace

QTEST_APPLESS_MAIN(TestCp1251)
#include "test_cp1251.moc"
