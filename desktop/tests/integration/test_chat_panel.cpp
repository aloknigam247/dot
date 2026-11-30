// Drive the real Main.qml scene through Qt's focus chain so losing editor or
// chat focus fails the test instead of being bypassed by direct RPC input.

#include <QAbstractSocket>
#include <QAccessible>
#include <QColor>
#include <QHash>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSharedPointer>
#include <QTcpServer>
#include <QtTest>

#include "ChatBackend.h"
#include "ChatModel.h"
#include "CursorItem.h"
#include "GridItem.h"
#include "IntegrationHelpers.h"
#include "NvimConnector.h"
#include "support/FakeBridgeFixture.h"
#include "support/PaneGeometryOracle.h"

using namespace dot;
using namespace dot::test;

namespace {

QQuickWindow *loadMainQml(QQmlApplicationEngine &engine, NvimConnector *conn) {
    engine.rootContext()->setContextProperty(QStringLiteral("$connector"), conn);
    engine.loadFromModule(QStringLiteral("Dot"), QStringLiteral("Main"));
    if(engine.rootObjects().isEmpty()) return nullptr;
    return qobject_cast<QQuickWindow *>(engine.rootObjects().first());
}

template <typename F>
bool waitUntil(F &&predicate, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while(!predicate()) {
        if(t.elapsed() >= timeoutMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return true;
}

QImage grabItem(QQuickItem *item, int timeoutMs = 2000) {
    QSharedPointer<QQuickItemGrabResult> result = item->grabToImage();
    if(!result) return {};
    QElapsedTimer t;
    t.start();
    while(result->image().isNull() && t.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return result->image();
}

int distinctColours(const QImage &img) {
    QHash<QRgb, int> seen;
    for(int y = 0; y < img.height(); ++y) {
        for(int x = 0; x < img.width(); ++x) {
            seen.insert(img.pixel(x, y), 1);
            if(seen.size() > 1) return seen.size();
        }
    }
    return seen.size();
}

void clickItem(QQuickWindow *window, QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    QTest::mouseClick(window, Qt::LeftButton, {}, c.toPoint());
}

QString accessibleName(QQuickItem *item) {
    QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(item);
    return iface ? iface->text(QAccessible::Name) : QString();
}

QString itemEnvelope(const QString &item) {
    const QJsonObject envelope{ { "item", item }, { "source", "session" }, { "type", "item" } };
    return QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
}

struct Scene {
    QQuickItem *grid = nullptr;
    QQuickItem *input = nullptr;
    QQuickItem *panel = nullptr;
    QQuickItem *toggle = nullptr;
    QQuickWindow *window = nullptr;
};

// Loads Main against a live Neovim and waits until the grid owns focus.
void startScene(NvimConnector &conn, QQmlApplicationEngine &engine, Scene &scene) {
    FlushLatch initialFlush(&conn);
    QVERIFY(startTestNvim(conn));
    scene.window = loadMainQml(engine, &conn);
    QVERIFY2(scene.window, "Main.qml failed to load");
    QVERIFY(QTest::qWaitForWindowExposed(scene.window));
    QVERIFY(waitForAttach(&conn));
    QVERIFY(initialFlush.wait());
    scene.grid = scene.window->findChild<GridItem *>();
    scene.input = scene.window->findChild<QQuickItem *>(QStringLiteral("chatInput"));
    scene.panel = scene.window->findChild<QQuickItem *>(QStringLiteral("chatPanel"));
    scene.toggle = scene.window->findChild<QQuickItem *>(QStringLiteral("chatToggle"));
    QVERIFY(scene.grid && scene.input && scene.panel && scene.toggle);
    QVERIFY(waitUntil([&] { return scene.window->activeFocusItem() == scene.grid; }, 3000));
    QVERIFY(!scene.panel->isVisible());
}

} // namespace

class TestChatPanel : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        qRegisterMetaType<dot::Notification>("dot::Notification");
        qRegisterMetaType<dot::ObjectHandlePtr>("dot::ObjectHandlePtr");
    }

    void chatPanelEndToEnd_data() {
        QTest::addColumn<bool>("restart");
        QTest::newRow("default") << false;
        QTest::newRow("restart") << true;
    }

    void chatPanelEndToEnd() {
        const QString bridgeReady = QStringLiteral(R"({"type":"ready","protocol":1})");
        const QString smallFontCommand =
            QStringLiteral("set guifont=Cascadia\\ Code:h12 linespace=0");
        const QString userItem = QStringLiteral(R"({"type":"user.message","content":"hi"})");
        QFETCH(bool, restart);
        FakeBridgeFixture fixture;
        const auto reply = QStringLiteral(R"({"type":"assistant.message","content":"%1"})")
                               .arg(QStringLiteral("long reply ").repeated(600));
        const QJsonArray script{
            bridgeCommand("line", bridgeReady),
            bridgeCommand("flush"),
            bridgeCommand("read"),
            bridgeCommand("line", itemEnvelope(userItem)),
            bridgeCommand(
                "line",
                QStringLiteral(
                    R"({"type":"send_accepted","request_id":"{request_id_1}","turn_id":"t"})")),
            bridgeCommand("line", itemEnvelope(reply)),
            bridgeCommand("flush"),
            fixture.gate(),
            bridgeCommand(
                "line",
                QStringLiteral(
                    R"({"type":"turn_ended","request_id":"{request_id_1}","turn_id":"t","outcome":"completed"})")),
            bridgeCommand("flush"),
        };
        NvimConnector conn;
        FlushLatch initialFlush(&conn);
        QVERIFY(startTestNvim(conn));

        QQmlApplicationEngine engine;
        QQuickWindow *window = loadMainQml(engine, &conn);
        QVERIFY2(window, "Main.qml failed to load");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(waitForAttach(&conn));
        QVERIFY(initialFlush.wait());

        auto *backend = window->findChild<ChatBackend *>();
        QVERIFY(backend);
        QVERIFY(fixture.prepare(*backend, script));
        auto *toggle = window->findChild<QQuickItem *>(QStringLiteral("chatToggle"));
        auto *panel = window->findChild<QQuickItem *>(QStringLiteral("chatPanel"));
        auto *model = window->findChild<ChatModel *>();
        QVERIFY2(toggle, "chatToggle button not found in scene");
        QVERIFY2(panel, "chatPanel not found in scene");
        QVERIFY2(model, "ChatModel not found in scene");
        QSignalSpy activatedSpy(toggle, SIGNAL(activated()));
        QVERIFY(activatedSpy.isValid());

        auto *cursor = window->findChild<CursorItem *>();
        auto *grid = window->findChild<GridItem *>();
        auto *input = window->findChild<QQuickItem *>(QStringLiteral("chatInput"));
        auto *shell = window->findChild<QQuickItem *>(QStringLiteral("shell"));
        QVERIFY(cursor && grid && input && shell);
        auto *metrics = shell->property("metrics").value<QObject *>();
        QVERIFY(metrics);
        if(restart) {
            const auto apiLevel = evalSync(conn, QStringLiteral("api_info().version.api_level"));
            QVERIFY(apiLevel);
            if(apiLevel->toInt() < 14) QSKIP("nvim API level < 14: :restart UI event unavailable");
        }
        conn.command(smallFontCommand);
        QVERIFY(waitUntil([&] {
            return grid->fontSize() == 12.0 && conn.linespace() == 0 &&
                   conn.grid()->gridCols(1) == static_cast<int>(shell->width() / grid->cellWidth());
        }, 5000));

        // Focus starts on the grid; record it so we can prove it is restored.
        QQuickItem *gridFocus = window->activeFocusItem();
        QVERIFY2(gridFocus != nullptr, "No active focus item after attach");
        QVERIFY(!panel->isVisible());
        const int baseCols = conn.grid()->gridCols(1);
        QVERIFY(baseCols > 0);

        clickItem(window, toggle);
        QVERIFY2(waitUntil([&] { return panel->isVisible(); }, 3000),
                 "Panel did not become visible after clicking the toggle");
        QCOMPARE(activatedSpy.count(), 1);
        QVERIFY2(waitUntil(
                     [&] {
            QQuickItem *f = window->activeFocusItem();
            return f && f->objectName() == QStringLiteral("chatInput");
        }, 3000),
                 "Chat input did not take focus on open");

        QVERIFY2(waitUntil([&] { return conn.grid()->gridCols(1) < baseCols; }, 3000),
                 "Grid columns did not shrink when the panel opened");

        qInfo() << "Panel TCP servers:" << panel->findChildren<QTcpServer *>().size()
                << "sockets:" << panel->findChildren<QAbstractSocket *>().size();
        QVERIFY(panel->findChildren<QTcpServer *>().isEmpty());
        QVERIFY(panel->findChildren<QAbstractSocket *>().isEmpty());

        QTest::keyClick(window, Qt::Key_H);
        QTest::keyClick(window, Qt::Key_I);
        QCOMPARE(input->property("text").toString(), QStringLiteral("hi"));

        conn.command(QStringLiteral("set guifont=Cascadia\\ Code:h24 linespace=6"));
        QVERIFY(waitUntil([&] { return grid->fontSize() == 24.0 && conn.linespace() == 6; }, 5000));
        QCOMPARE(window->activeFocusItem(), input);
        QCOMPARE(input->property("text").toString(), QStringLiteral("hi"));
        QCOMPARE(input->property("font").value<QFont>(), grid->textFont());
        QCOMPARE(input->height() - 2 * input->property("padding").toReal(), grid->cellHeight());
        QCOMPARE(cursor->connector(), &conn);
        QCOMPARE(grid->connector(), &conn);
        QCOMPARE(cursor->cellHeight(), grid->cellHeight());
        QCOMPARE(cursor->cellWidth(), grid->cellWidth());
        QCOMPARE(cursor->baseline(), grid->baseline());
        QCOMPARE(cursor->fontName(), grid->fontName());
        QCOMPARE(cursor->fontSize(), grid->fontSize());

        if(restart) {
            int newPid = 0;
            const auto oldPid = evalSync(conn, QStringLiteral("getpid()"));
            QVERIFY(oldPid && oldPid->toInt() > 0);
            QSignalSpy disconnectedSpy(&conn, &NvimConnector::disconnected);
            conn.command(QStringLiteral("restart!"));
            QVERIFY2(waitUntil(
                         [&] {
                const auto pid = evalSync(conn, QStringLiteral("getpid()"), 1000);
                if(pid && pid->toInt() > 0 && pid->toInt() != oldPid->toInt())
                    newPid = pid->toInt();
                return newPid != 0 && conn.attached();
            }, 20000),
                     "Chat-open restart did not reconnect to a new Neovim process");
            QCOMPARE(disconnectedSpy.count(), 0);
            QCOMPARE(window->findChild<QQuickItem *>(QStringLiteral("chatInput")), input);
            QCOMPARE(window->findChild<QQuickItem *>(QStringLiteral("chatToggle")), toggle);
            QCOMPARE(window->findChild<CursorItem *>(), cursor);
            QCOMPARE(shell->property("metrics").value<QObject *>(), metrics);
            QCOMPARE(metrics->property("grid").value<QObject *>(), grid);
            QCOMPARE(window->activeFocusItem(), input);
            QCOMPARE(input->property("text").toString(), QStringLiteral("hi"));
            QCOMPARE(input->property("font").value<QFont>(), grid->textFont());
            QVERIFY(panel->isVisible());
            QVERIFY(toggle->property("selected").toBool());
            QVERIFY(panel->findChildren<QTcpServer *>().isEmpty());
            QVERIFY(panel->findChildren<QAbstractSocket *>().isEmpty());
            const qreal dpr = window->devicePixelRatio();
            const auto expected = paneOracle(window->size(), true,
                                             fontMetricsOracle(*grid, conn.linespace(), dpr), dpr);
            QTRY_COMPARE(liveCells(conn), expected.cells);
            comparePaneScene(window, expected, true);
            checkNoResizeEcho(conn);
        }

        conn.command(smallFontCommand);
        QVERIFY(waitUntil([&] { return grid->fontSize() == 12.0 && conn.linespace() == 0; }, 5000));
        QCOMPARE(window->activeFocusItem(), input);
        QCOMPARE(input->property("text").toString(), QStringLiteral("hi"));
        QCOMPARE(cursor->connector(), &conn);
        QCOMPARE(grid->connector(), &conn);
        QCOMPARE(cursor->cellHeight(), grid->cellHeight());
        QCOMPARE(cursor->cellWidth(), grid->cellWidth());
        QCOMPARE(cursor->baseline(), grid->baseline());
        QCOMPARE(cursor->fontName(), grid->fontName());
        QCOMPARE(cursor->fontSize(), grid->fontSize());
        const QColor messageColor("#12ac87");
        conn.command(QStringLiteral("highlight DotText guifg=#12ac87"));
        QTRY_COMPARE(conn.colorPalette()->text(), messageColor);
        QVERIFY(conn.colorPalette()->primaryText() != messageColor);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(input->property("text").toString(), QString());
        QTRY_COMPARE(model->count(), 4);
        const auto requestId = fixture.requestId();
        QStringList expected{
            bridgeReady,
            userItem,
            QStringLiteral(R"({"type":"send_accepted","request_id":"%1","turn_id":"t"})")
                .arg(requestId),
            reply,
        };
        for(int i = 0; i < expected.size(); ++i) {
            QCOMPARE(model->authorAt(i), QStringLiteral("system"));
            QCOMPARE(model->textAt(i), expected[i]);
        }

        auto *transcript = panel->findChild<QQuickItem *>(QStringLiteral("chatTranscript"));
        QVERIFY(transcript);
        QVERIFY2(waitUntil(
                     [&] {
            auto *message = findTextItem(panel, reply);
            if(!message || !message->isVisible() || message->height() <= transcript->height() ||
               message->property("color").value<QColor>() != messageColor)
                return false;
            const auto bottom = message->mapToItem(transcript, QPointF(0, message->height())).y();
            return bottom > 0 && bottom <= transcript->height();
        }, 3000),
                 "The tail of the tall SDK reply was not visible in the themed transcript");

        const QImage shot = grabItem(panel);
        QVERIFY2(!shot.isNull(), "grabToImage returned a null image for the panel");
        QVERIFY2(distinctColours(shot) > 1,
                 "Panel rendered a single flat colour (black-on-black / opacity-0 / z-order?)");

        QVERIFY(fixture.release());
        expected.append(
            QStringLiteral(
                R"({"type":"turn_ended","request_id":"%1","turn_id":"t","outcome":"completed"})")
                .arg(requestId));
        QTRY_COMPARE(model->count(), expected.size());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY2(waitUntil([&] { return !panel->isVisible(); }, 3000),
                 "Panel did not close on Escape");
        QVERIFY2(waitUntil([&] { return conn.grid()->gridCols(1) == baseCols; }, 3000),
                 "Grid columns did not restore after closing the panel");
        QVERIFY2(waitUntil([&] { return window->activeFocusItem() == gridFocus; }, 3000),
                 "Focus was not handed back to the grid after closing the panel");
        QVERIFY(!toggle->property("selected").toBool());
        QCOMPARE(accessibleName(toggle), QStringLiteral("Open chat"));

        // Keystrokes reach nvim again: enter insert mode, type 'x', escape.
        QTest::keyClick(window, Qt::Key_I);
        QTest::keyClick(window, Qt::Key_X);
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY2(
            waitUntil([&] { return conn.grid()->dumpAscii().contains(QLatin1Char('x')); }, 3000),
            "nvim did not receive keystrokes after the panel closed");

        clickItem(window, toggle);
        QVERIFY(waitUntil([&] { return panel->isVisible() && window->activeFocusItem() == input; },
                          3000));
        QCOMPARE(activatedSpy.count(), 2);
        QCOMPARE(window->findChild<ChatModel *>(), model);
        QCOMPARE(model->count(), expected.size());
        for(int i = 0; i < expected.size(); ++i) QCOMPARE(model->textAt(i), expected[i]);
        QVERIFY(toggle->property("selected").toBool());
        QCOMPARE(accessibleName(toggle), QStringLiteral("Close chat"));
        QVERIFY(panel->findChildren<QTcpServer *>().isEmpty());
        QVERIFY(panel->findChildren<QAbstractSocket *>().isEmpty());
        clickItem(window, toggle);
        QVERIFY(waitUntil(
            [&] { return !panel->isVisible() && window->activeFocusItem() == gridFocus; }, 3000));
        QCOMPARE(activatedSpy.count(), 3);
        QVERIFY(!toggle->property("selected").toBool());
        QCOMPARE(accessibleName(toggle), QStringLiteral("Open chat"));
        QCOMPARE(window->findChild<GridItem *>(), grid);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(window->activeFocusItem(), gridFocus);
        QVERIFY(!toggle->hasActiveFocus());
    }

    void chatToggleAccessibility() {
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene scene;
        startScene(conn, engine, scene);
        if(QTest::currentTestFailed()) return;

        QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(scene.toggle);
        QVERIFY(iface);
        QAccessibleActionInterface *actions = iface->actionInterface();
        QVERIFY(actions);
        QCOMPARE(iface->role(), QAccessible::Button);
        QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Open chat"));
        QCOMPARE(actions->actionNames().count(QAccessibleActionInterface::pressAction()), 1);
        QVERIFY(iface->state().checkable);
        QVERIFY(!iface->state().checked);

        actions->doAction(QAccessibleActionInterface::pressAction());
        QVERIFY(waitUntil([&] { return scene.panel->isVisible(); }, 3000));
        QVERIFY(waitUntil([&] { return scene.window->activeFocusItem() == scene.input; }, 3000));
        QVERIFY(iface->state().checked);
        QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Close chat"));

        actions->doAction(QAccessibleActionInterface::pressAction());
        QVERIFY(waitUntil([&] { return !scene.panel->isVisible(); }, 3000));
        QVERIFY(waitUntil([&] { return scene.window->activeFocusItem() == scene.grid; }, 3000));
        QVERIFY(!iface->state().checked);

        QSignalSpy activatedSpy(scene.toggle, SIGNAL(activated()));
        QVERIFY(activatedSpy.isValid());
        scene.toggle->setEnabled(false);
        QVERIFY(iface->state().disabled);
        actions->doAction(QAccessibleActionInterface::pressAction());
        QCOMPARE(activatedSpy.count(), 0);
        QVERIFY(!scene.panel->isVisible());
        QVERIFY(!scene.toggle->property("selected").toBool());
    }

    void sendDraft_data() {
        QTest::addColumn<QString>("scenario");
        for(const auto *name: { "active_send", "ime", "ime_at_send", "pending_edited",
                                "pending_second", "restored", "timeout", "untouched" }) {
            QTest::newRow(name) << QString::fromLatin1(name);
        }
    }

    void sendDraft() {
        QFETCH(QString, scenario);
        const QString userItem = QStringLiteral(R"({"type":"user.message","content":"hi"})");
        FakeBridgeFixture fixture;
        const QJsonArray script{
            fixture.gate(QStringLiteral("ready")),
            bridgeCommand("line", QStringLiteral(R"({"type":"ready","protocol":1})")),
            bridgeCommand("flush"),
            bridgeCommand("read"),
            fixture.gate(QStringLiteral("reply")),
            bridgeCommand("line", itemEnvelope(userItem)),
            bridgeCommand(
                "line",
                QStringLiteral(
                    R"({"type":"send_accepted","request_id":"{request_id_1}","turn_id":"t"})")),
            bridgeCommand("flush"),
        };
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene scene;
        startScene(conn, engine, scene);
        if(QTest::currentTestFailed()) return;
        auto *backend = scene.window->findChild<ChatBackend *>();
        auto *model = scene.window->findChild<ChatModel *>();
        QVERIFY(backend && model);
        QVERIFY(fixture.prepare(*backend, script));
        backend->setAcceptTimeoutMs(scenario == QStringLiteral("timeout") ? 150 : 60000);
        QSignalSpy acceptedSpy(backend, &ChatBackend::sendAccepted);
        clickItem(scene.window, scene.toggle);
        QTRY_COMPARE(scene.window->activeFocusItem(), scene.input);
        QTest::keyClick(scene.window, Qt::Key_H);
        QTest::keyClick(scene.window, Qt::Key_I);
        QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi"));
        if(scenario == QStringLiteral("ime_at_send")) {
            QInputMethodEvent preedit(QStringLiteral("\u3042"), {});
            QCoreApplication::sendEvent(scene.window, &preedit);
            QCOMPARE(scene.input->property("preeditText").toString(), QStringLiteral("\u3042"));
        }
        QTest::keyClick(scene.window, Qt::Key_Return);
        QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi"));
        QTRY_COMPARE(fixture.entries(QStringLiteral("pid")).size(), 1);
        QCOMPARE(model->count(), 0);
        if(scenario == QStringLiteral("restored")) {
            QTest::keyClick(scene.window, Qt::Key_Exclam);
            QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi!"));
            QTest::keyClick(scene.window, Qt::Key_Backspace);
        } else if(scenario == QStringLiteral("pending_edited") ||
                  scenario == QStringLiteral("pending_second")) {
            if(scenario == QStringLiteral("pending_edited"))
                QTest::keyClick(scene.window, Qt::Key_Exclam);
            QTest::keyClick(scene.window, Qt::Key_Return);
            QCOMPARE(model->count(), 1);
            QCOMPARE(model->textAt(0),
                     QStringLiteral("dot: A send or turn is already in progress; restart dot if it "
                                    "never ends."));
        }
        QVERIFY(fixture.release(QStringLiteral("ready")));
        QTRY_COMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
        const auto request = fixture.entries(QStringLiteral("request")).first().toObject();
        QCOMPARE(request.value(QStringLiteral("prompt")).toString(), QStringLiteral("hi"));
        for(int i = 0; i < model->count(); ++i) QVERIFY(model->textAt(i) != userItem);
        if(scenario == QStringLiteral("ime")) {
            QInputMethodEvent preedit(QStringLiteral("\u3042"), {});
            QCoreApplication::sendEvent(scene.window, &preedit);
            QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi"));
            QCOMPARE(scene.input->property("preeditText").toString(), QStringLiteral("\u3042"));
        }
        if(scenario == QStringLiteral("timeout")) {
            QTRY_COMPARE(
                model->textAt(model->count() - 1),
                QStringLiteral(
                    "dot: Bridge acceptance timed out after 150 ms; delivery is uncertain."));
            QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi"));
            QTest::keyClick(scene.window, Qt::Key_Exclam);
            const int count = model->count();
            QVERIFY(fixture.release(QStringLiteral("reply")));
            QTRY_COMPARE(backend->findChild<QProcess *>()->state(), QProcess::NotRunning);
            QCOMPARE(model->count(), count);
            QCOMPARE(acceptedSpy.count(), 0);
            QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi!"));
            QCOMPARE(scene.window->activeFocusItem(), scene.input);
            QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
            return;
        }
        QVERIFY(fixture.release(QStringLiteral("reply")));
        QTRY_COMPARE(acceptedSpy.count(), 1);
        bool hasUserItem = false;
        for(int i = 0; i < model->count(); ++i)
            hasUserItem = hasUserItem || model->textAt(i) == userItem;
        QVERIFY(hasUserItem);
        if(scenario == QStringLiteral("pending_edited")) {
            QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi!"));
        } else if(scenario == QStringLiteral("restored") || scenario.startsWith("ime")) {
            QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi"));
            if(scenario.startsWith("ime")) {
                QCOMPARE(scene.input->property("preeditText").toString(), QStringLiteral("\u3042"));
                QInputMethodEvent commit;
                commit.setCommitString(QStringLiteral("\u3042"));
                QCoreApplication::sendEvent(scene.window, &commit);
                QCOMPARE(scene.input->property("text").toString(), QStringLiteral("hi\u3042"));
                QCOMPARE(scene.input->property("preeditText").toString(), QString());
            }
        } else {
            QCOMPARE(scene.input->property("text").toString(), QString());
            if(scenario == QStringLiteral("active_send")) {
                const int count = model->count();
                QTest::keyClick(scene.window, Qt::Key_N);
                QTest::keyClick(scene.window, Qt::Key_E);
                QTest::keyClick(scene.window, Qt::Key_W);
                QTest::keyClick(scene.window, Qt::Key_Return);
                QCOMPARE(scene.input->property("text").toString(), QStringLiteral("new"));
                QCOMPARE(model->count(), count + 1);
                QCOMPARE(model->textAt(count),
                         QStringLiteral("dot: A send or turn is already in progress; restart dot "
                                        "if it never ends."));
            }
        }
        QCOMPARE(scene.window->activeFocusItem(), scene.input);
        QCOMPARE(fixture.entries(QStringLiteral("request")).size(), 1);
    }
};

QTEST_MAIN(TestChatPanel)
#include "test_chat_panel.moc"
