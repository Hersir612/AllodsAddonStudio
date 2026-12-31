// The LSP client against tests/data/fake_lsp.py: Content-Length framing,
// initialize handshake, publishDiagnostics on open/change, completion items
// and hover text. No real lua-language-server required.

#include <vector>
#include <utility>
#include <cstddef>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include "app/LspClient.h"
#include "io/lsp_stubs.h"

using namespace aoui::app;

namespace {

[[nodiscard]] QString fakeServer() {
    return QString::fromLocal8Bit(qgetenv("AOUI_TEST_DATA")) +
           QStringLiteral("/fake_lsp.py");
}

} // namespace

namespace {

class TestLsp : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        m_python = QStandardPaths::findExecutable(QStringLiteral("python3"));
        if (m_python.isEmpty())
            QSKIP("python3 not available");
    }

    void lifecycleAndDiagnostics() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        QSignalSpy diags(&client, &LspClient::diagnosticsReceived);

        // The client runs `program` with no args — wrap python via a tiny
        // launcher trick: program = python3 won't get the script… so start
        // python3 with the script through a shim: use /usr/bin/env? Simplest:
        // the client supports plain programs; make the script executable.
        QVERIFY(QFile::exists(fakeServer()));
        QFile::setPermissions(fakeServer(),
                              QFile::permissions(fakeServer()) | QFileDevice::ExeOwner);
        client.start(fakeServer(), QDir::tempPath(), {});
        QVERIFY(client.running());
        QTRY_VERIFY(ready.count() > 0);
        QVERIFY(client.ready());

        client.openDocument(QDir::tempPath() + QStringLiteral("/t.lua"),
                            QStringLiteral("local x = 1\n"));
        QTRY_VERIFY(diags.count() > 0);
        const auto list =
            diags.last().at(1).value<std::vector<LspClient::Diagnostic>>();
        QCOMPARE(int(list.size()), 1);
        QCOMPARE(list.at(0).line, 0);
        QCOMPARE(list.at(0).startCol, 6);
        QCOMPARE(list.at(0).severity, 2);
        QCOMPARE(list.at(0).message, QStringLiteral("fake warning"));

        // didChange re-publishes; the fake server advertises incremental
        // sync, so the edit goes over as a range change (the "+range" echo).
        diags.clear();
        client.changeDocument(QStringLiteral("local y = 2\n"));
        QTRY_VERIFY(diags.count() > 0);
        QCOMPARE(diags.last()
                     .at(1)
                     .value<std::vector<LspClient::Diagnostic>>()
                     .at(0)
                     .message,
                 QStringLiteral("fake warning+range"));

        client.stop();
        QVERIFY(!client.running());
    }

    // The prefix/suffix diff behind incremental sync: minimal ranges in the
    // OLD text's line/column coordinates, surrogate pairs never split.
    void diffChange() {
        using CC = LspClient::ContentChange;
        // Mid-line replacement.
        CC c = LspClient::diffChange(QStringLiteral("local x = 1\n"),
                                     QStringLiteral("local yy = 1\n"));
        QCOMPARE(c.startLine, 0);
        QCOMPARE(c.startChar, 6);
        QCOMPARE(c.endLine, 0);
        QCOMPARE(c.endChar, 7);
        QCOMPARE(c.text, QStringLiteral("yy"));

        // Append at the end.
        c = LspClient::diffChange(QStringLiteral("a\nb\n"), QStringLiteral("a\nb\nc\n"));
        QCOMPARE(c.startLine, 2);
        QCOMPARE(c.startChar, 0);
        QCOMPARE(c.endLine, 2);
        QCOMPARE(c.endChar, 0);
        QCOMPARE(c.text, QStringLiteral("c\n"));

        // Multi-line deletion.
        c = LspClient::diffChange(QStringLiteral("a\nkill me\nb\n"),
                                  QStringLiteral("a\nb\n"));
        QCOMPARE(c.startLine, 1);
        QCOMPARE(c.endLine, 2);
        QCOMPARE(c.text, QString());

        // A surrogate pair (🌟 = 2 UTF-16 units) is replaced whole.
        const QString star = QStringLiteral("x = \"🌟\"");
        const QString moon = QStringLiteral("x = \"🌙\"");
        c = LspClient::diffChange(star, moon);
        QCOMPARE(c.startChar, 5);
        QCOMPARE(c.endChar, 7);
        QCOMPARE(c.text, QStringLiteral("🌙"));
    }

    void completionAndHover() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        client.openDocument(QDir::tempPath() + QStringLiteral("/t.lua"),
                            QStringLiteral("fak\n"));

        QSignalSpy completions(&client, &LspClient::completionsReceived);
        client.requestCompletion(0, 3);
        QTRY_VERIFY(completions.count() > 0);
        const auto items =
            completions.last()
                .at(0)
                .value<std::vector<LspClient::CompletionItem>>();
        QCOMPARE(int(items.size()), 2);
        QCOMPARE(items.at(0).label, QStringLiteral("fakeFunc"));
        QCOMPARE(items.at(0).detail, QStringLiteral("from-lsp"));
        QCOMPARE(items.at(0).kind, 3);
        QVERIFY(items.at(0).snippet); // insertTextFormat 2 → the snippet engine
        QCOMPARE(items.at(0).insertText, QStringLiteral("fakeFunc($1)$0"));
        QVERIFY(!items.at(1).snippet);

        // completionItem/resolve fills the lazy documentation.
        QString resolved;
        client.resolveCompletion(items.at(0).raw,
                                 [&resolved](const QString& doc) { resolved = doc; });
        QTRY_COMPARE(resolved, QStringLiteral("docs for fakeFunc"));

        QSignalSpy hover(&client, &LspClient::hoverReceived);
        client.requestHover(0, 1);
        QTRY_VERIFY(hover.count() > 0);
        QCOMPARE(hover.last().at(0).toString(), QStringLiteral("fake hover text"));
    }

    // Background documents stay open beside the active one: both publish
    // diagnostics, and re-opening an open file re-syncs instead of re-opening.
    void multiDocument() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        QSignalSpy diags(&client, &LspClient::diagnosticsReceived);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);

        const QString a = QDir::tempPath() + QStringLiteral("/a.lua");
        const QString b = QDir::tempPath() + QStringLiteral("/b.lua");
        client.openBackgroundDocument(b, QStringLiteral("local b = 1\n"));
        client.openDocument(a, QStringLiteral("local a = 1\n"));
        QTRY_COMPARE(diags.count(), 2);
        QSet<QString> uris;
        for (int i = 0; i < diags.count(); ++i)
            uris.insert(diags.at(i).at(0).toUrl().toLocalFile());
        QCOMPARE(uris, (QSet<QString>{a, b}));
        QCOMPARE(client.documentUri().toLocalFile(), a); // background kept active

        // Switching to an already-open document re-syncs (a didChange, so
        // one more publish) and moves the active pointer.
        diags.clear();
        client.openDocument(b, QStringLiteral("local b = 2\n"));
        QTRY_COMPARE(diags.count(), 1);
        QCOMPARE(client.documentUri().toLocalFile(), b);
    }

    // definition / references / documentSymbol against the fake server:
    // location parsing (uri → local path, 0-based ranges) and the
    // hierarchical symbol flattening with container names.
    void navigation() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        const QString doc = QDir::tempPath() + QStringLiteral("/nav.lua");
        client.openDocument(doc, QStringLiteral("local x = 1\n"));

        QSignalSpy defs(&client, &LspClient::definitionReceived);
        client.requestDefinition(0, 6);
        QTRY_VERIFY(defs.count() > 0);
        const auto locs = defs.last().at(0).value<std::vector<LspClient::Location>>();
        QCOMPARE(int(locs.size()), 1);
        QCOMPARE(locs.at(0).filePath, doc);
        QCOMPARE(locs.at(0).line, 4);
        QCOMPARE(locs.at(0).startCol, 9);

        QSignalSpy refs(&client, &LspClient::referencesReceived);
        client.requestReferences(0, 6);
        QTRY_VERIFY(refs.count() > 0);
        const auto uses = refs.last().at(0).value<std::vector<LspClient::Location>>();
        QCOMPARE(int(uses.size()), 2);
        QCOMPARE(uses.at(1).line, 7);

        QSignalSpy sigs(&client, &LspClient::signatureHelpReceived);
        client.requestSignatureHelp(0, 9);
        QTRY_VERIFY(sigs.count() > 0);
        const auto help = sigs.last().at(0).value<LspClient::SignatureHelp>();
        QCOMPARE(help.label, QStringLiteral("fakeFunc(alpha, beta)"));
        QCOMPARE(help.documentation, QStringLiteral("does fake things"));
        QCOMPARE(int(help.parameters.size()), 2);
        QCOMPARE(help.parameters.at(0), (std::pair<int, int>{9, 14})); // offsets
        QCOMPARE(help.parameters.at(1), (std::pair<int, int>{16, 20})); // by string
        QCOMPARE(help.activeParameter, 1);

        QSignalSpy renames(&client, &LspClient::renameReceived);
        client.requestRename(0, 6, QStringLiteral("shiny"));
        QTRY_VERIFY(renames.count() > 0);
        const auto edit = renames.last().at(0).value<LspClient::WorkspaceEdit>();
        QCOMPARE(edit.size(), 1);
        const auto ops = edit.value(doc);
        QCOMPARE(int(ops.size()), 2);
        QCOMPARE(ops.at(0).startLine, 0);
        QCOMPARE(ops.at(1).startLine, 2);
        QCOMPARE(ops.at(0).newText, QStringLiteral("shiny"));

        QSignalSpy syms(&client, &LspClient::documentSymbolsReceived);
        client.requestDocumentSymbols();
        QTRY_VERIFY(syms.count() > 0);
        const auto symbols =
            syms.last().at(0).value<std::vector<LspClient::SymbolInfo>>();
        QCOMPARE(int(symbols.size()), 2);
        QCOMPARE(symbols.at(0).name, QStringLiteral("OnEvent"));
        QCOMPARE(symbols.at(0).kind, 12);
        QCOMPARE(symbols.at(0).line, 2);
        QCOMPARE(symbols.at(1).name, QStringLiteral("count"));
        QCOMPARE(symbols.at(1).container, QStringLiteral("OnEvent"));
    }

    void aBadPathStaysFailedUntilCorrected() {
        LspClient client;
        const QSignalSpy states(&client, &LspClient::stateChanged);
        const QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto missing = root.filePath(QStringLiteral("missing-server"));
        client.start(missing, root.path(), {});
        QTRY_COMPARE(client.state(), LspClient::State::FailedToStart);
        QCOMPARE(states.last().at(1).toString(), missing);
        QVERIFY(!client.running());
        client.restart(fakeServer());
        QTRY_COMPARE(client.state(), LspClient::State::Ready);
    }

    void automaticRestartsAreBounded() {
        LspClient client;
        const QSignalSpy states(&client, &LspClient::stateChanged);
        client.start(fakeServer(), QDir::tempPath() + QStringLiteral("/exit-before-ready"), {});
        QVERIFY(QTest::qWaitFor([&client] { return client.state() == LspClient::State::Exhausted; },
                                std::chrono::seconds{25}));
        int retries = 0;
        for (const auto& event : states)
            if (event.at(0).value<LspClient::State>() == LspClient::State::Retrying)
                ++retries;
        QCOMPARE(retries, 3);
        QVERIFY(!client.running());
    }

    // Lifecycle: states walk Off→Starting→Ready. An unexpected exit
    // schedules a retry with backoff, reaching Ready again.
    void restartAfterCrash() {
        LspClient client;
        QSignalSpy states(&client, &LspClient::stateChanged);
        QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        QCOMPARE(client.state(), LspClient::State::Ready);

        // Make only this client's fake server exit unexpectedly.
        states.clear();
        client.openDocument(QDir::tempPath() + QStringLiteral("/r.lua"),
                            QStringLiteral("x = 1\n"));
        client.executeCommand({{QStringLiteral("command"), QStringLiteral("fake.exit")}});
        QVERIFY(QTest::qWaitFor([&ready] { return ready.count() >= 2; },
                                std::chrono::seconds{15}));
        QCOMPARE(client.state(), LspClient::State::Ready);
        bool sawRetry = false;
        for (int i = 0; i < states.count(); ++i)
            sawRetry |= states.at(i).at(0).value<LspClient::State>() == LspClient::State::Retrying;
        QVERIFY(sawRetry);
        client.stop();
        QCOMPARE(client.state(), LspClient::State::Off);
    }

    // Inlay hints: plain and part-list labels decode with kind/position.
    void inlayHints() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        client.openDocument(QDir::tempPath() + QStringLiteral("/hint.lua"),
                            QStringLiteral("f(value) -- call\n"));

        QSignalSpy hints(&client, &LspClient::inlayHintsReceived);
        client.requestInlayHints(1);
        QTRY_VERIFY(hints.count() > 0);
        const auto list =
            hints.last().at(0).value<std::vector<LspClient::InlayHint>>();
        QCOMPARE(int(list.size()), 2);
        QCOMPARE(list.at(0).label, QStringLiteral("name:"));
        QCOMPARE(list.at(0).kind, 2);
        QCOMPARE(list.at(0).character, 8);
        QCOMPARE(list.at(1).label, QStringLiteral("→ WidgetSafe")); // parts joined
        QCOMPARE(list.at(1).kind, 1);
    }

    // documentHighlight resolves against the active document's path.
    void documentHighlight() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        const QString doc = QDir::tempPath() + QStringLiteral("/hl.lua");
        client.openDocument(doc, QStringLiteral("local x = 1\n\n\nx = 2\n"));

        QSignalSpy highlights(&client, &LspClient::documentHighlightsReceived);
        client.requestDocumentHighlight(0, 6);
        QTRY_VERIFY(highlights.count() > 0);
        const auto ranges =
            highlights.last().at(0).value<std::vector<LspClient::Location>>();
        QCOMPARE(int(ranges.size()), 2);
        QCOMPARE(ranges.at(0).filePath, doc);
        QCOMPARE(ranges.at(1).line, 3);
        QCOMPARE(ranges.at(1).startCol, 2);
    }

    // Semantic tokens: the relative-encoded stream decodes against the
    // server legend into absolute positions with modifier names.
    void semanticTokens() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        client.openDocument(QDir::tempPath() + QStringLiteral("/sem.lua"),
                            QStringLiteral("local x = 1\nG = 2\nt.p = 3\n"));

        QSignalSpy tokens(&client, &LspClient::semanticTokensReceived);
        client.requestSemanticTokens();
        QTRY_VERIFY(tokens.count() > 0);
        const auto list =
            tokens.last().at(0).value<std::vector<LspClient::SemanticToken>>();
        QCOMPARE(int(list.size()), 3);
        QCOMPARE(list.at(0).type, QStringLiteral("parameter"));
        QCOMPARE(list.at(0).line, 0);
        QCOMPARE(list.at(0).startCol, 6);
        QCOMPARE(list.at(1).type, QStringLiteral("variable"));
        QCOMPARE(list.at(1).line, 1);
        QCOMPARE(list.at(1).modifiers, QStringList{QStringLiteral("global")});
        QCOMPARE(list.at(2).type, QStringLiteral("property"));
        QCOMPARE(list.at(2).line, 2);
        QCOMPARE(list.at(2).startCol, 4);
    }

    // Code actions: edit-bearing quick fixes parse with their kind/preferred
    // flags; command actions round-trip through executeCommand and come back
    // as a server-initiated workspace/applyEdit.
    void codeActions() {
        LspClient client;
        const QSignalSpy ready(&client, &LspClient::serverReady);
        client.start(fakeServer(), QDir::tempPath(), {});
        QTRY_VERIFY(ready.count() > 0);
        const QString doc = QDir::tempPath() + QStringLiteral("/act.lua");
        client.openDocument(doc, QStringLiteral("local x = 1\nlocal y = 2\n"));

        QSignalSpy actions(&client, &LspClient::codeActionsReceived);
        client.requestCodeActions(0, 0, {});
        QTRY_VERIFY(actions.count() > 0);
        const auto list =
            actions.last().at(0).value<std::vector<LspClient::CodeAction>>();
        QCOMPARE(int(list.size()), 2);
        QCOMPARE(list.at(0).title, QStringLiteral("Fix it"));
        QVERIFY(list.at(0).preferred);
        QCOMPARE(list.at(0).edit.value(doc).size(), std::size_t{1});
        QCOMPARE(list.at(0).edit.value(doc).at(0).newText, QStringLiteral("-- fixed\n"));
        QCOMPARE(list.at(1).title, QStringLiteral("Run command"));
        QVERIFY(list.at(1).edit.isEmpty());
        QVERIFY(!list.at(1).command.isEmpty());

        // A line the server has nothing to say about answers with an empty
        // list rather than with silence -- which is what puts the editor's
        // gutter bulb out again.
        client.requestCodeActions(1, 0, {});
        QTRY_COMPARE(actions.count(), 2);
        QVERIFY(actions.last().at(0).value<std::vector<LspClient::CodeAction>>().empty());

        QSignalSpy applies(&client, &LspClient::applyEditRequested);
        client.executeCommand(list.at(1).command);
        QTRY_VERIFY(applies.count() > 0);
        const auto edit = applies.last().at(0).value<LspClient::WorkspaceEdit>();
        QCOMPARE(edit.value(doc).at(0).newText, QStringLiteral("-- by command\n"));
        const auto reply = applies.last().at(1).value<LspClient::EditReply>();
        QVERIFY(reply);
        reply(false); // a declined batch must not break the next request

        // Formatting: whole-document and range variants hit their methods
        // and come back as edits for the active document.
        QSignalSpy fmt(&client, &LspClient::formattingReceived);
        client.requestFormatting();
        QTRY_COMPARE(fmt.count(), 1);
        auto fmtEdit = fmt.last().at(0).value<LspClient::WorkspaceEdit>();
        QCOMPARE(fmtEdit.value(doc).at(0).newText, QStringLiteral("-- full\n"));
        // A whole-file reply that predates a modification is stale. The
        // subsequent range reply must be the only one delivered.
        client.requestFormatting();
        const auto modified = QStringLiteral("local changed = 1\nlocal y = 2\n");
        client.changeDocument(modified);
        QCOMPARE(client.shadowText(doc), modified);
        client.requestRangeFormatting(0, 0, 1, 0);
        QTRY_COMPARE(fmt.count(), 2);
        fmtEdit = fmt.last().at(0).value<LspClient::WorkspaceEdit>();
        QCOMPARE(fmtEdit.value(doc).at(0).newText, QStringLiteral("-- range\n"));
    }

    // The embedded LuaCATS stub library unpacks into app-data once and is a
    // valid ---@meta file; a second call is a cheap no-op with the same path.
    void stubsUnpack() {
        QStandardPaths::setTestModeEnabled(true);
        const auto dir = aoui::io::ensureLspStubs();
        QVERIFY2(dir.has_value(), qPrintable(dir.error_or(QString())));
        const QString file = *dir + QStringLiteral("/allods_api.lua");
        QVERIFY(QFile::exists(file));
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray head = f.read(64);
        QVERIFY(head.startsWith("---@meta"));
        const QDateTime written = QFileInfo(file).lastModified();
        const auto again = aoui::io::ensureLspStubs();
        QVERIFY(again.has_value());
        QCOMPARE(*again, *dir);
        QCOMPARE(QFileInfo(file).lastModified(), written); // unchanged content: no rewrite
    }

private:
    QString m_python;
};

} // namespace

QTEST_MAIN(TestLsp)
#include "test_lsp.moc"
