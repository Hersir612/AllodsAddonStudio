#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include "app/manifest.h"

namespace {

class ManifestTest : public QObject {
    Q_OBJECT

private slots:
    void editLicense_data() {
        QTest::addColumn<QByteArray>("license");
        QTest::newRow("GPL2+") << QByteArray("GPL-2.0-or-later");
        QTest::newRow("GPL3+") << QByteArray("GPL-3.0-or-later");
    }

    void editLicense() {
        QFETCH(QByteArray, license);
        const QTemporaryDir root;
        QVERIFY(root.isValid());
        QFile sample(":/registry/addon-manifest.json");
        QVERIFY(sample.open(QIODevice::ReadOnly));
        auto bytes = sample.readAll();
        QFile file(root.filePath("addon-manifest.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();

        QTimer::singleShot(0, [&] {
            const auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            // Close even when a check inside this nested event loop fails.
            QTimer::singleShot(1000, dialog, &QDialog::reject);
            auto* editor = dialog->findChild<QPlainTextEdit*>();
            const auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(editor && buttons);
            auto* save = buttons->button(QDialogButtonBox::Save);
            QVERIFY(save);
            editor->setPlainText(QString::fromUtf8(QByteArray(bytes).replace("MIT", "GPL")));
            QVERIFY(!save->isEnabled());
            editor->selectAll();
            editor->insertPlainText(QString::fromUtf8(bytes.replace("MIT", license)));
            QVERIFY(save->isEnabled());
            save->click();
        });
        aoui::app::editManifest(nullptr, root.path(), {}, {});
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), bytes);
    }
};

} // namespace

QTEST_MAIN(ManifestTest)
#include "test_manifest.moc"
