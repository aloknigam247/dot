#include "BridgeProtocol.h"
#include "ChatBackend.h"
#include "support/FakeBridgeFixture.h"

#include <memory>

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace dot;
using namespace dot::test;

namespace {

const QString ready = QStringLiteral(R"({"type":"ready","protocol":1,"cli":{"protocol":99}})");
const QString accepted =
    QStringLiteral(R"({"type":"send_accepted","request_id":"{request_id_1}","turn_id":"turn-1"})");
const QString ended = QStringLiteral(
    R"({"type":"turn_ended","request_id":"{request_id_1}","turn_id":"turn-1","outcome":"completed"})");
const QString session =
    QStringLiteral(R"({"type":"session.start","data":{"sessionId":"sdk-session"}})");

QString itemLine(const QString &item, const QString &source = QStringLiteral("session")) {
    return QString::fromUtf8(QJsonDocument(QJsonObject{
                                               { QStringLiteral("item"), item },
                                               { QStringLiteral("source"), source },
                                               { QStringLiteral("type"), QStringLiteral("item") },
                                           })
                                 .toJson(QJsonDocument::Compact));
}

QJsonArray concat(QJsonArray head, const QJsonArray &tail) {
    for(const auto &command: tail) head.append(command);
    return head;
}

QString exactly(const QString &text) {
    return QRegularExpression::anchoredPattern(QRegularExpression::escape(text));
}

QString resolved(QString line, const QString &id) {
    return line.replace(QStringLiteral("{request_id_1}"), id);
}

void verifyRows(const ChatModel &model, const QStringList &rows) {
    QCOMPARE(model.count(), rows.size());
    for(int i = 0; i < rows.size(); ++i) {
        QCOMPARE(model.authorAt(i), QStringLiteral("system"));
        QCOMPARE(model.textAt(i).toUtf8(), rows[i].toUtf8());
    }
}

struct PendingFailure {
    QJsonArray script;
    // Pattern for the final row, the single dot: diagnostic.
    QString last;
    // Row before the diagnostic, with {request_id_1} resolved; empty skips the check.
    QString previous;
    int requests = 1;
    QJsonArray eofBytes;
    int acceptTimeoutMs = 60000;
    int readyTimeoutMs = 60000;
    // Bridge file name in the fixture directory instead of the fake bridge.
    QString program;
};

} // namespace

Q_DECLARE_METATYPE(PendingFailure)

class TestChatBackend : public QObject {
    Q_OBJECT

private slots:
    void extraction_data() {
        QTest::addColumn<QString>("source");
        QTest::newRow("lifecycle") << QStringLiteral("lifecycle");
        QTest::newRow("session") << QStringLiteral("session");
    }

    void extraction() {
        QFETCH(QString, source);
        const auto serialized =
            QStringLiteral("{\"type\":\"unknown.item\",\"new\":{\"text\":\"\\\"\\\\\\/\\u2028 "
                           "caf\\u00e9 \U0001f642\"}}")
                .toUtf8();
        const auto record =
            BridgeRecord::parse(itemLine(QString::fromUtf8(serialized), source).toUtf8());
        QCOMPARE(record.kind, BridgeRecord::Kind::Item);
        QCOMPARE(record.rowText.toUtf8(), serialized);
    }

    void parsing_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<BridgeRecord::Kind>("kind");
        const QList<QPair<QByteArray, BridgeRecord::Kind>> cases{
            { "not json", BridgeRecord::Kind::Malformed },
            { "[]", BridgeRecord::Kind::Malformed },
            { "{}", BridgeRecord::Kind::Malformed },
            { R"({"type":1})", BridgeRecord::Kind::Malformed },
            { R"({"type":"cancel_acknowledged","request_id":"c","turn_id":"t"})",
              BridgeRecord::Kind::CancelReply },
            { R"({"type":"cancel_rejected","request_id":"c","kind":"no_active_turn"})",
              BridgeRecord::Kind::CancelReply },
            { R"({"type":"item","item":12,"source":"session"})", BridgeRecord::Kind::Malformed },
            { R"({"type":"item","item":"","source":"session"})", BridgeRecord::Kind::Malformed },
            { R"({"type":"item","item":"{}"})", BridgeRecord::Kind::Malformed },
            { R"({"type":"item","item":"{}","source":"other"})", BridgeRecord::Kind::Malformed },
            { R"({"type":"ready"})", BridgeRecord::Kind::IncompatibleReady },
            { R"({"type":"ready","cli":{"protocol":1}})", BridgeRecord::Kind::IncompatibleReady },
            { R"({"type":"ready","protocol":"1"})", BridgeRecord::Kind::IncompatibleReady },
            { R"({"type":"ready","protocol":2})", BridgeRecord::Kind::IncompatibleReady },
            { R"({"type":"ready","protocol":1.5})", BridgeRecord::Kind::IncompatibleReady },
            { ready.toUtf8(), BridgeRecord::Kind::Ready },
            { R"({"type":"future","unknown":[1,2]})", BridgeRecord::Kind::Other },
            { R"({"type":"error","kind":"session_start_failed"})", BridgeRecord::Kind::Error },
        };
        for(qsizetype i = 0; i < cases.size(); ++i) {
            QTest::newRow(qPrintable(QString::number(i))) << cases[i].first << cases[i].second;
        }
        for(const auto *outcome: { "aborted", "completed", "failed" }) {
            const auto line =
                resolved(ended, QStringLiteral("r"))
                    .replace(QStringLiteral("completed"), QString::fromLatin1(outcome))
                    .toUtf8();
            QTest::newRow(outcome) << line << BridgeRecord::Kind::TurnEnded;
        }
        for(const auto &type: { "send_accepted", "send_rejected", "turn_ended" }) {
            for(const auto &key: { "request_id", "turn_id" }) {
                if(QByteArray(type) == "send_rejected" && QByteArray(key) == "turn_id") continue;
                for(const QJsonValue &bad:
                    { QJsonValue(QJsonValue::Undefined), QJsonValue(""), QJsonValue(7) }) {
                    QJsonObject object{ { "type", type },
                                        { "outcome", "completed" },
                                        { "request_id", "r" },
                                        { "turn_id", "t" } };
                    object.insert(QString::fromLatin1(key), bad);
                    const auto line = QJsonDocument(object).toJson(QJsonDocument::Compact);
                    QTest::newRow(line.constData()) << line << BridgeRecord::Kind::Malformed;
                }
            }
        }
    }

    void parsing() {
        QFETCH(QByteArray, line);
        QFETCH(BridgeRecord::Kind, kind);
        const auto record = BridgeRecord::parse(line);
        QCOMPARE(record.kind, kind);
        QCOMPARE(record.rowText.toUtf8(), line);
    }

    void emptyDraftAndWorkingDirectory() {
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(backend, { bridgeCommand("line", ready), bridgeCommand("flush"),
                                           bridgeCommand("read") }));
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(!backend.send({}));
        QTest::qWait(30);
        QVERIFY(fixture.entries(QStringLiteral("pid")).isEmpty());
        QVERIFY(backend.findChildren<QProcess *>().isEmpty());
        QCOMPARE(acceptedSpy.count(), 0);
        QCOMPARE(model.count(), 0);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
        QCOMPARE(fixture.entries(QStringLiteral("cwd")).first().toString(), QDir::currentPath());
    }

    void modelLifetime() {
        FakeBridgeFixture fixture;
        ChatBackend backend;
        QSignalSpy modelSpy(&backend, &ChatBackend::modelChanged);
        QTest::ignoreMessage(QtWarningMsg, "ChatBackend: cannot send without a transcript model");
        QVERIFY(!backend.send(QStringLiteral("hello")));
        QVERIFY(backend.findChildren<QProcess *>().isEmpty());
        auto previous = std::make_unique<ChatModel>();
        auto model = std::make_unique<ChatModel>();
        backend.setModel(previous.get());
        backend.setModel(previous.get());
        QCOMPARE(modelSpy.count(), 1);
        backend.setModel(model.get());
        previous.reset();
        QCOMPARE(backend.model(), model.get());
        QCOMPARE(modelSpy.count(), 2);
        QVERIFY(fixture.prepare(backend, { bridgeCommand("line", ready), bridgeCommand("flush"),
                                           bridgeCommand("read"), bridgeCommand("line", accepted),
                                           bridgeCommand("flush"), fixture.gate(),
                                           QJsonObject{ { "op", "exit" }, { "code", 0 } } }));
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(acceptedSpy.count(), 1);
        model.reset();
        QCOMPARE(backend.model(), nullptr);
        QCOMPARE(modelSpy.count(), 3);
        QTest::ignoreMessage(QtWarningMsg,
                             "ChatBackend: no transcript model: dot: Bridge exited with code 0.");
        QVERIFY(fixture.release());
        QTRY_COMPARE(backend.findChild<QProcess *>()->state(), QProcess::NotRunning);
    }

    void handshake_data() {
        QTest::addColumn<QString>("line");
        QTest::addColumn<bool>("compatible");
        QTest::newRow("compatible") << ready << true;
        QTest::newRow("unsupported")
            << QStringLiteral(R"({"type":"ready","protocol":2,"cli":{"protocol":1}})") << false;
    }

    void handshake() {
        QFETCH(QString, line);
        QFETCH(bool, compatible);
        const QString prompt = QStringLiteral("quoted \"text\" \\ caf\u00e9 \U0001f642");
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QJsonArray script{ fixture.gate(), bridgeCommand("probe"), bridgeCommand("line", line),
                           bridgeCommand("flush") };
        if(compatible) {
            script.append(bridgeCommand("read"));
            script.append(bridgeCommand("line", accepted));
            script.append(bridgeCommand("flush"));
        }
        QVERIFY(fixture.prepare(backend, script));
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(prompt));
        QCOMPARE(acceptedSpy.count(), 0);
        QTRY_COMPARE(fixture.entries(QStringLiteral("pid")).size(), 1);
        QTest::qWait(50);
        QCOMPARE(model.count(), 0);
        QVERIFY(fixture.release());
        QTRY_COMPARE(fixture.entries(QStringLiteral("available")).size(), 1);
        QCOMPARE(fixture.entries(QStringLiteral("available")).first().toInt(), 0);
        if(compatible) {
            QTRY_COMPARE(acceptedSpy.count(), 1);
            const auto requests = fixture.entries(QStringLiteral("request"));
            QCOMPARE(requests.size(), 1);
            QCOMPARE(requests.first().toObject().value(QStringLiteral("prompt")).toString(),
                     prompt);
            verifyRows(model, { line, resolved(accepted, fixture.requestId()) });
        } else {
            QTRY_COMPARE(model.count(), 2);
            QTRY_COMPARE(fixture.entries(QStringLiteral("eof_bytes")).size(), 1);
            QCOMPARE(fixture.entries(QStringLiteral("eof_bytes")).first().toInt(), 0);
            QCOMPARE(model.textAt(0), line);
            QCOMPARE(model.textAt(1),
                     QStringLiteral("dot: Unsupported or missing bridge protocol version."));
            QCOMPARE(acceptedSpy.count(), 0);
        }
    }

    void turnCorrelation_data() {
        QTest::addColumn<bool>("replay");
        QTest::newRow("accepted") << false;
        QTest::newRow("replayed_end") << true;
    }

    void turnCorrelation() {
        QFETCH(bool, replay);
        const QString busy = QStringLiteral(
            "dot: A send or turn is already in progress; restart dot if it never ends.");
        const QString future = QStringLiteral(R"({"type":"future","unknown":[1]})");
        const QString secondAcceptance = QStringLiteral(
            R"({"type":"send_accepted","request_id":"{request_id_2}","turn_id":"turn-2"})");
        const QString user =
            QStringLiteral(R"({"type":"user.message","data":{"content":"hello"}})");
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(
            fixture.prepare(backend, {
                                         bridgeCommand("line", ready),
                                         bridgeCommand("flush"),
                                         bridgeCommand("read"),
                                         fixture.gate(),
                                         bridgeCommand("line", future),
                                         bridgeCommand("line", itemLine(user)),
                                         bridgeCommand("line", accepted),
                                         bridgeCommand("flush"),
                                         fixture.gate(QStringLiteral("end")),
                                         bridgeCommand("line", future),
                                         bridgeCommand("line", ended),
                                         bridgeCommand("flush"),
                                         bridgeCommand("read"),
                                         bridgeCommand("line", replay ? ended : secondAcceptance),
                                         bridgeCommand("flush"),
                                     }));
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
        const auto id = fixture.requestId();
        QVERIFY(!id.isEmpty());
        QTRY_COMPARE(model.count(), 1);
        QVERIFY(fixture.release());
        QTRY_COMPARE(acceptedSpy.count(), 1);
        QStringList expected{ ready, future, user, resolved(accepted, id) };
        QTRY_COMPARE(model.count(), expected.size());
        verifyRows(model, expected);
        QVERIFY(!backend.send(QStringLiteral("busy")));
        expected.append(busy);
        verifyRows(model, expected);
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
        QVERIFY(fixture.release(QStringLiteral("end")));
        expected.append({ future, resolved(ended, id) });
        QTRY_COMPARE(model.count(), expected.size());
        verifyRows(model, expected);
        backend.setAcceptTimeoutMs(1000);
        QVERIFY(backend.send(QStringLiteral("again")));
        QTRY_COMPARE(fixture.entries(QStringLiteral("request")).size(), 2);
        const auto secondId = fixture.requestId(1);
        QVERIFY(secondId != id && !secondId.isEmpty());
        if(replay) {
            expected.append(
                { resolved(ended, id),
                  QStringLiteral(
                      "dot: Bridge reply does not match the pending request or active turn.") });
            QTRY_COMPARE(model.count(), expected.size());
            verifyRows(model, expected);
            QCOMPARE(acceptedSpy.count(), 1);
            QVERIFY(!backend.send(QStringLiteral("after replay")));
            QCOMPARE(
                model.textAt(model.count() - 1),
                QStringLiteral("dot: Bridge connection is closed; restart dot to send again."));
            return;
        }
        QTRY_COMPARE(acceptedSpy.count(), 2);
        // Acceptance must cancel the deadline, so an active turn outlives it.
        QTest::qWait(1500);
        expected.append(
            QString(secondAcceptance).replace(QStringLiteral("{request_id_2}"), secondId));
        verifyRows(model, expected);
        QCOMPARE(fixture.entries(QStringLiteral("pid")).size(), 1);
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 2);
    }

    void queuedReply_data() {
        QTest::addColumn<QString>("reply");
        QTest::newRow("accepted") << QStringLiteral(
            R"({"type":"send_accepted","request_id":"2","turn_id":"turn-2"})");
        QTest::newRow("rejected") << QStringLiteral(
            R"({"type":"send_rejected","request_id":"2","kind":"turn_active"})");
    }

    void queuedReply() {
        QFETCH(QString, reply);
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(backend, { bridgeCommand("line", ready), bridgeCommand("flush"),
                                           bridgeCommand("read"), bridgeCommand("line", accepted),
                                           bridgeCommand("line", ended),
                                           bridgeCommand("line", reply), bridgeCommand("flush") }));
        // Queue the follow-up while the premature reply is being displayed, before its deferred
        // write can run.
        connect(&model, &ChatModel::countChanged, &backend, [&] {
            if(model.textAt(model.count() - 1) == reply)
                QVERIFY(backend.send(QStringLiteral("second")));
        });
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(QStringLiteral("first")));
        QTRY_COMPARE(
            model.textAt(model.count() - 1),
            QStringLiteral("dot: Bridge reply does not match the pending request or active turn."));
        QTRY_COMPARE(fixture.entries(QStringLiteral("eof_bytes")), QJsonArray{ 0 });
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
        QCOMPARE(acceptedSpy.count(), 1);
    }

    void startupErrorBeforeExit() {
        const QString error =
            QStringLiteral(R"({"type":"error","kind":"session_start_failed","message":"failed"})");
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(
            backend, { bridgeCommand("line", error), bridgeCommand("flush"), fixture.gate() }));
        backend.setReadyTimeoutMs(20000);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(model.count(), 2);
        QCOMPARE(model.textAt(0), error);
        QCOMPARE(model.textAt(1), QStringLiteral("dot: Bridge startup failed."));
        QCOMPARE(backend.findChild<QProcess *>()->state(), QProcess::Running);
        QVERIFY(fixture.release());
        QTRY_COMPARE(backend.findChild<QProcess *>()->state(), QProcess::NotRunning);
        QCOMPARE(model.count(), 2);
        QVERIFY(fixture.entries(QStringLiteral("request")).isEmpty());
    }

    void pendingFailures_data() {
        QTest::addColumn<PendingFailure>("failure");
        const QJsonObject exit7{ { "op", "exit" }, { "code", 7 } };
        const auto flush = bridgeCommand("flush");
        const auto gate = FakeBridgeFixture::gate();
        const auto line = [](const QString &text) { return bridgeCommand("line", text); };
        const auto afterRequest = [&](const QJsonArray &tail) {
            return concat({ line(ready), flush, bridgeCommand("read") }, tail);
        };
        const auto earlyError =
            QStringLiteral(R"({"type":"error","request_id":"1","message":"early"})");
        const auto exited = QStringLiteral("dot: Bridge exited with code 7.");
        const auto mismatch =
            QStringLiteral("dot: Bridge reply does not match the pending request or active turn.");
        const auto outOfSequence = QStringLiteral("dot: Bridge record arrived out of sequence.");
        const auto truncated = QStringLiteral("{\"type\":\"it");
        // A fresh backend's first request ID is "1", so these replies correlate except by state.
        const auto earlyReply = [&](const QString &text) {
            return PendingFailure{ .script = { line(text), flush },
                                   .last = exactly(mismatch),
                                   .previous = text,
                                   .requests = 0,
                                   .eofBytes = { 0 } };
        };
        const auto reply = [&](const QString &text, const QString &diagnostic) {
            return PendingFailure{ .script = afterRequest({ line(text), flush }),
                                   .last = exactly(diagnostic),
                                   .previous = text,
                                   .eofBytes = { 0 } };
        };
        QTest::newRow("accept_timeout") << PendingFailure{
            .script = afterRequest({ gate, line(accepted), flush }),
            .last = exactly(QStringLiteral(
                "dot: Bridge acceptance timed out after 150 ms; delivery is uncertain.")),
            .eofBytes = { 0 },
            .acceptTimeoutMs = 150
        };
        QTest::newRow("blank_stderr") << PendingFailure{
            .script = afterRequest({ bridgeCommand("stderr", QStringLiteral(" \t")), exit7 }),
            .last = exactly(exited)
        };
        QTest::newRow("cancel_reply") << reply(
            QStringLiteral(
                R"({"type":"cancel_rejected","kind":"no_active_turn","message":"no","request_id":"c"})"),
            outOfSequence);
        QTest::newRow("crash") << PendingFailure{
            .script = afterRequest({ line(itemLine(session)), flush,
                                     bridgeCommand("stderr", QStringLiteral("crash stderr")),
                                     bridgeCommand("crash") }),
            .last = QRegularExpression::anchoredPattern(
                QStringLiteral("dot: Bridge exited with code -?\\d+\\.\\ncrash stderr")),
            .previous = session
        };
        QTest::newRow("early_accepted") << earlyReply(
            QStringLiteral(R"({"type":"send_accepted","request_id":"1","turn_id":"turn-1"})"));
        QTest::newRow("early_error")
            << PendingFailure{ .script = { line(earlyError), flush },
                               .last = exactly(QStringLiteral("dot: Bridge startup failed.")),
                               .previous = earlyError,
                               .requests = 0,
                               .eofBytes = { 0 } };
        QTest::newRow("early_item") << PendingFailure{ .script = { line(itemLine(session)), flush },
                                                       .last = exactly(outOfSequence),
                                                       .previous = session,
                                                       .requests = 0,
                                                       .eofBytes = { 0 } };
        QTest::newRow("early_rejected") << earlyReply(QStringLiteral(
            R"({"type":"send_rejected","kind":"turn_active","request_id":"1","message":"no"})"));
        QTest::newRow("error") << reply(
            QStringLiteral(R"({"type":"error","request_id":"{request_id_1}","message":"no"})"),
            QStringLiteral("dot: Bridge reported a fatal error."));
        QTest::newRow("exit") << PendingFailure{ .script = afterRequest({ exit7 }),
                                                 .last = exactly(exited) };
        QTest::newRow("late_incompatible_ready")
            << reply(QStringLiteral(R"({"type":"ready","protocol":2})"), outOfSequence);
        QTest::newRow("late_ready") << reply(ready, outOfSequence);
        QTest::newRow("malformed")
            << PendingFailure{ .script = afterRequest({ line(QStringLiteral("not json")),
                                                        line(itemLine(session)), flush }),
                               .last = exactly(QStringLiteral("dot: Malformed bridge output.")),
                               .previous = QStringLiteral("not json"),
                               .eofBytes = { 0 } };
        QTest::newRow("missing") << PendingFailure{ .script = {},
                                                    .last = QRegularExpression::anchoredPattern(
                                                        QStringLiteral(
                                                            "dot: Bridge process error: .+")),
                                                    .requests = 0,
                                                    .program = QStringLiteral("absent.exe") };
        QTest::newRow("ready_timeout") << PendingFailure{
            .script = { gate, line(ready), flush },
            .last = exactly(QStringLiteral(
                "dot: Bridge startup timed out after 500 ms; the prompt was not sent.")),
            .requests = 0,
            .eofBytes = { 0 },
            .readyTimeoutMs = 500
        };
        QTest::newRow("rejected") << reply(
            QStringLiteral(
                R"({"type":"send_rejected","kind":"turn_active","request_id":"{request_id_1}","message":"no"})"),
            QStringLiteral("dot: Bridge cannot accept more prompts."));
        QTest::newRow("stderr") << PendingFailure{
            .script = afterRequest(
                { bridgeCommand("stderr", QStringLiteral("known fatal stderr")), exit7 }),
            .last = exactly(exited + QStringLiteral("\nknown fatal stderr"))
        };
        const auto stderrStream =
            QStringLiteral("HEAD\n%1\n%2\nTAIL\n").arg(QString(3000, 'x'), QString(3000, 'y'));
        QJsonArray stderrTail;
        for(const auto &part: stderrStream.split('\n', Qt::SkipEmptyParts))
            stderrTail.append(bridgeCommand("stderr", part));
        stderrTail.append(exit7);
        QTest::newRow("stderr_tail")
            << PendingFailure{ .script = afterRequest(stderrTail),
                               .last =
                                   exactly(exited + '\n' + stderrStream.right(4096).chopped(1)) };
        QTest::newRow("truncated") << PendingFailure{
            .script = afterRequest({ bridgeCommand("buffer", truncated), flush, exit7 }),
            .last = exactly(QStringLiteral("dot: Bridge exited with code 7 mid-record.")),
            .previous = truncated
        };
        QTest::newRow("uncorrelated_accepted") << reply(
            QStringLiteral(R"({"type":"send_accepted","request_id":"stale","turn_id":"old"})"),
            mismatch);
        QTest::newRow("uncorrelated_rejected") << reply(
            QStringLiteral(
                R"({"type":"send_rejected","kind":"turn_active","request_id":"stale","message":"stale"})"),
            mismatch);
    }

    void pendingFailures() {
        QFETCH(PendingFailure, failure);
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(backend, failure.script));
        if(!failure.program.isEmpty())
            backend.setBridgeProgram(fixture.dir.filePath(failure.program));
        backend.setAcceptTimeoutMs(failure.acceptTimeoutMs);
        backend.setReadyTimeoutMs(failure.readyTimeoutMs);
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QCOMPARE(model.count(), 0);
        QTRY_VERIFY(model.textAt(model.count() - 1).startsWith(QStringLiteral("dot:")));
        const auto last = model.textAt(model.count() - 1);
        QVERIFY2(QRegularExpression(failure.last).match(last).hasMatch(), qPrintable(last));
        if(!failure.previous.isEmpty())
            QCOMPARE(model.textAt(model.count() - 2),
                     resolved(failure.previous, fixture.requestId()));
        int dotRows = 0;
        for(int i = 0; i < model.count(); ++i)
            dotRows += model.textAt(i).startsWith(QStringLiteral("dot:")) ? 1 : 0;
        QCOMPARE(dotRows, 1);
        const auto count = model.count();
        QVERIFY(fixture.release());
        QTRY_COMPARE(backend.findChild<QProcess *>()->state(), QProcess::NotRunning);
        QCOMPARE(model.count(), count);
        QCOMPARE(acceptedSpy.count(), 0);
        QVERIFY(!backend.send(QStringLiteral("never resend")));
        QCOMPARE(model.count(), count + 1);
        QCOMPARE(model.textAt(count),
                 QStringLiteral("dot: Bridge connection is closed; restart dot to send again."));
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), failure.requests);
        QCOMPARE(fixture.entries(QStringLiteral("eof_bytes")), failure.eofBytes);
    }

    void activeFailures_data() {
        QTest::addColumn<QJsonArray>("tail");
        QTest::addColumn<QString>("reason");
        const auto mismatch =
            QStringLiteral("dot: Bridge reply does not match the pending request or active turn.");
        const auto output = [](const QString &line) {
            return QJsonArray{ bridgeCommand("line", line), bridgeCommand("flush") };
        };
        const auto outOfSequence = QStringLiteral("dot: Bridge record arrived out of sequence.");
        QTest::newRow("cancel_reply")
            << output(QStringLiteral(
                   R"({"type":"cancel_acknowledged","request_id":"c","turn_id":"turn-1"})"))
            << outOfSequence;
        QTest::newRow("exit") << QJsonArray{ QJsonObject{ { "op", "exit" }, { "code", 3 } } }
                              << QStringLiteral("dot: Bridge exited with code 3.");
        QTest::newRow("fatal_error")
            << output(QStringLiteral(
                   R"({"type":"error","kind":"event_stream_closed","message":"closed"})"))
            << QStringLiteral("dot: Bridge reported a fatal error.");
        QTest::newRow("late_ready") << output(ready) << outOfSequence;
        QTest::newRow("malformed")
            << output(QStringLiteral("bad")) << QStringLiteral("dot: Malformed bridge output.");
        QTest::newRow("outcome_missing")
            << output(QStringLiteral(
                   R"({"type":"turn_ended","request_id":"{request_id_1}","turn_id":"turn-1"})"))
            << QStringLiteral("dot: Malformed bridge output.");
        QTest::newRow("outcome_unknown")
            << output(QString(ended).replace(QStringLiteral("completed"), QStringLiteral("other")))
            << QStringLiteral("dot: Malformed bridge output.");
        QTest::newRow("reply_accepted") << output(accepted) << mismatch;
        QTest::newRow("reply_rejected")
            << output(QStringLiteral(
                   R"({"type":"send_rejected","kind":"turn_active","request_id":"{request_id_1}","message":"late"})"))
            << mismatch;
        QTest::newRow("stale_request")
            << output(QStringLiteral(
                   R"({"type":"turn_ended","request_id":"old","turn_id":"turn-1","outcome":"completed"})"))
            << mismatch;
        QTest::newRow("stale_turn")
            << output(QStringLiteral(
                   R"({"type":"turn_ended","request_id":"{request_id_1}","turn_id":"turn-0","outcome":"completed"})"))
            << mismatch;
    }

    void activeFailures() {
        QFETCH(QJsonArray, tail);
        QFETCH(QString, reason);
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(
            backend,
            concat({ bridgeCommand("line", ready), bridgeCommand("flush"), bridgeCommand("read"),
                     bridgeCommand("line", accepted), bridgeCommand("flush"), fixture.gate() },
                   tail)));
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(acceptedSpy.count(), 1);
        QVERIFY(fixture.release());
        QTRY_COMPARE(model.textAt(model.count() - 1), reason);
        QTRY_COMPARE(backend.findChild<QProcess *>()->state(), QProcess::NotRunning);
        const auto count = model.count();
        QVERIFY(!backend.send(QStringLiteral("never resend")));
        QCOMPARE(model.count(), count + 1);
        QCOMPARE(model.textAt(count),
                 QStringLiteral("dot: Bridge connection is closed; restart dot to send again."));
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
    }

    void writeFailure() {
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(backend, { bridgeCommand("line", ready), bridgeCommand("flush"),
                                           bridgeCommand("read"), bridgeCommand("line", accepted),
                                           bridgeCommand("line", ended), bridgeCommand("flush"),
                                           fixture.gate() }));
        QSignalSpy acceptedSpy(&backend, &ChatBackend::sendAccepted);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(model.count(), 3);
        backend.findChild<QProcess *>()->closeWriteChannel();
        QVERIFY(backend.send(QStringLiteral("again")));
        QTRY_COMPARE(model.count(), 4);
        QCOMPARE(model.textAt(model.count() - 1),
                 QStringLiteral("dot: Cannot write prompt to the bridge; delivery is uncertain."));
        QCOMPARE(acceptedSpy.count(), 1);
        QVERIFY(fixture.release());
        QTRY_COMPARE(backend.findChild<QProcess *>()->state(), QProcess::NotRunning);
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
        QCOMPARE(fixture.entries(QStringLiteral("eof_bytes")), QJsonArray{ 0 });
    }

    void gracefulRetirement() {
        FakeBridgeFixture fixture;
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(backend, { bridgeCommand("line", ready), bridgeCommand("flush"),
                                           bridgeCommand("read"), bridgeCommand("drain"),
                                           QJsonObject{ { "op", "sleep" }, { "ms", 300 } },
                                           bridgeCommand("mark", QStringLiteral("graceful")) }));
        backend.setAcceptTimeoutMs(150);
        backend.setRetireTimeoutMs(3000);
        QVERIFY(backend.send(QStringLiteral("hello")));
        QTRY_COMPARE(model.textAt(model.count() - 1),
                     QStringLiteral(
                         "dot: Bridge acceptance timed out after 150 ms; delivery is uncertain."));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.entries(QStringLiteral("marker")).size(), 1, 6000);
        QCOMPARE(fixture.entries(QStringLiteral("marker")).first().toString(),
                 QStringLiteral("graceful"));
        QTRY_COMPARE(backend.findChild<QProcess *>()->state(), QProcess::NotRunning);
    }

    void gracefulDestruction() {
        FakeBridgeFixture fixture;
        ChatModel model;
        auto backend = std::make_unique<ChatBackend>();
        backend->setModel(&model);
        QVERIFY(fixture.prepare(*backend, { bridgeCommand("line", ready), bridgeCommand("flush"),
                                            bridgeCommand("read"), bridgeCommand("line", accepted),
                                            bridgeCommand("flush") }));
        QSignalSpy acceptedSpy(backend.get(), &ChatBackend::sendAccepted);
        QVERIFY(backend->send(QStringLiteral("hello")));
        QTRY_COMPARE(acceptedSpy.count(), 1);
        const auto count = model.count();
        backend.reset();
        QCOMPARE(model.count(), count);
        // The fixture's final drain logs only after EOF, so a bridge killed first leaves no entry.
        const auto eof = fixture.entries(QStringLiteral("eof_bytes"));
        QCOMPARE(eof.size(), 1);
        QCOMPARE(eof.first().toInteger(), 0);
    }

#ifdef Q_OS_WIN
    void processTree_data() {
        QTest::addColumn<bool>("destroy");
        QTest::newRow("destroy-active") << true;
        QTest::newRow("retire-startup") << false;
    }

    void processTree() {
        QFETCH(bool, destroy);
        FakeBridgeFixture fixture;
        QJsonArray script{ bridgeCommand("spawn") };
        if(destroy) {
            script.append(bridgeCommand("line", ready));
            script.append(bridgeCommand("flush"));
            script.append(bridgeCommand("read"));
            script.append(bridgeCommand("line", accepted));
            script.append(bridgeCommand("flush"));
        }
        script.append(QJsonObject{ { "op", "sleep" }, { "ms", 30000 } });
        ChatModel model;
        auto backend = std::make_unique<ChatBackend>();
        backend->setModel(&model);
        QVERIFY(fixture.prepare(*backend, script));
        backend->setReadyTimeoutMs(2000);
        backend->setRetireTimeoutMs(2000);
        QSignalSpy acceptedSpy(backend.get(), &ChatBackend::sendAccepted);
        QVERIFY(backend->send(QStringLiteral("hello")));
        QTRY_COMPARE(fixture.entries(QStringLiteral("child_pid")).size(), 1);
        const auto parent = OpenProcess(
            SYNCHRONIZE, FALSE, static_cast<DWORD>(fixture.entries("pid").first().toInteger()));
        const auto child =
            OpenProcess(SYNCHRONIZE, FALSE,
                        static_cast<DWORD>(fixture.entries("child_pid").first().toInteger()));
        const auto close = qScopeGuard([&] {
            if(child) CloseHandle(child);
            if(parent) CloseHandle(parent);
        });
        QVERIFY(parent && child);
        QCOMPARE(WaitForSingleObject(parent, 0), WAIT_TIMEOUT);
        QCOMPARE(WaitForSingleObject(child, 0), WAIT_TIMEOUT);
        if(destroy) {
            QTRY_COMPARE(acceptedSpy.count(), 1);
            QElapsedTimer elapsed;
            elapsed.start();
            backend.reset();
            QVERIFY2(elapsed.elapsed() < 2500, "Backend destruction blocked for 2.5 seconds");
        } else {
            QTRY_COMPARE(
                model.textAt(model.count() - 1),
                QStringLiteral(
                    "dot: Bridge startup timed out after 2000 ms; the prompt was not sent."));
            // The bridge ignores EOF, so it survives until the grace ends.
            QCOMPARE(WaitForSingleObject(parent, 0), WAIT_TIMEOUT);
        }
        QTRY_COMPARE_WITH_TIMEOUT(WaitForSingleObject(parent, 0), WAIT_OBJECT_0,
                                  destroy ? 1500 : 4000);
        QTRY_COMPARE_WITH_TIMEOUT(WaitForSingleObject(child, 0), WAIT_OBJECT_0, 1500);
    }
#endif

    void burst() {
        FakeBridgeFixture fixture;
        QJsonArray script{ bridgeCommand("line", ready), bridgeCommand("flush"),
                           bridgeCommand("read"),        bridgeCommand("line", accepted),
                           bridgeCommand("flush"),       fixture.gate() };
        for(int i = 0; i < 5000; ++i) {
            script.append(bridgeCommand(
                "line", itemLine(QStringLiteral(R"({"type":"delta","index":%1})").arg(i))));
        }
        script.append(bridgeCommand("flush"));
        ChatModel model;
        ChatBackend backend;
        backend.setModel(&model);
        QVERIFY(fixture.prepare(backend, script));
        QVERIFY(backend.send(QStringLiteral("burst")));
        QTRY_COMPARE(model.count(), 2);
        QElapsedTimer elapsed;
        elapsed.start();
        QVERIFY(fixture.release());
        QTRY_COMPARE(model.count(), 5002);
        qInfo() << "5000-item backend-to-model drain ms:" << elapsed.elapsed();
        for(int i = 0; i < 5000; ++i) {
            QCOMPARE(model.authorAt(i + 2), QStringLiteral("system"));
            QCOMPARE(model.textAt(i + 2), QStringLiteral(R"({"type":"delta","index":%1})").arg(i));
        }
    }
};

QTEST_GUILESS_MAIN(TestChatBackend)
#include "test_chat_backend.moc"
