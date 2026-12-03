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
#include "support/PlatformGeometry.h"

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
    GridItem *grid = nullptr;
    QQuickItem *handle = nullptr;
    QQuickItem *input = nullptr;
    QObject *metrics = nullptr;
    QQuickItem *panel = nullptr;
    QQuickItem *row = nullptr;
    QQuickItem *shell = nullptr;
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
    scene.handle = scene.window->findChild<QQuickItem *>(QStringLiteral("chatResizeHandle"));
    scene.input = scene.window->findChild<QQuickItem *>(QStringLiteral("chatInput"));
    scene.panel = scene.window->findChild<QQuickItem *>(QStringLiteral("chatPanel"));
    scene.row = scene.window->findChild<QQuickItem *>(QStringLiteral("chatInputRow"));
    scene.shell = scene.window->findChild<QQuickItem *>(QStringLiteral("shell"));
    scene.toggle = scene.window->findChild<QQuickItem *>(QStringLiteral("chatToggle"));
    QVERIFY2(scene.handle, "chatResizeHandle not found in scene");
    QVERIFY(scene.grid && scene.input && scene.panel && scene.row && scene.shell && scene.toggle);
    scene.metrics = scene.shell->property("metrics").value<QObject *>();
    QVERIFY(scene.metrics);
    QVERIFY(waitUntil([&] { return scene.window->activeFocusItem() == scene.grid; }, 3000));
    QVERIFY(!scene.panel->isVisible());
}

// Native pointer events allow the fractional positions the grip boundary checks need.
ulong mouseTimestamp = 1UL << 30;

void sendMouse(QQuickWindow *window, QEvent::Type type, QPointF local, Qt::MouseButtons buttons,
               Qt::MouseButton button) {
    mouseTimestamp += 10000;
    QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::SynchronousDelivery>(
        window, mouseTimestamp, QHighDpi::toNativeLocalPosition(local, window),
        QHighDpi::toNativeGlobalPosition(window->mapToGlobal(local), window), buttons, button,
        type);
}

void pressAt(QQuickWindow *window, QPointF local) {
    sendMouse(window, QEvent::MouseButtonPress, local, Qt::LeftButton, Qt::LeftButton);
}

void moveTo(QQuickWindow *window, QPointF local, Qt::MouseButtons held = Qt::LeftButton) {
    sendMouse(window, QEvent::MouseMove, local, held, Qt::NoButton);
}

void releaseAt(QQuickWindow *window, QPointF local) {
    sendMouse(window, QEvent::MouseButtonRelease, local, Qt::NoButton, Qt::LeftButton);
}

CellMetrics sceneMetrics(const Scene &s, const NvimConnector &conn) {
    return fontMetricsOracle(*s.grid, conn.linespace(), s.window->devicePixelRatio());
}

qreal chatAllocation(const Scene &s) { return s.window->width() - sceneRect(s.panel).x(); }

int fittedColumnsFromActualShell(const Scene &s, const NvimConnector &conn) {
    return qFloor(s.shell->width() / sceneMetrics(s, conn).cellWidth + 1e-6);
}

QString draft(const Scene &s) { return s.input->property("text").toString(); }

bool handlePressed(const Scene &s) { return s.handle && s.handle->property("pressed").toBool(); }

qreal preferredChat(const Scene &s) { return s.metrics->property("preferredChatAllocation").toReal(); }

QPointF gripPoint(const Scene &s) {
    return { sceneRect(s.handle).center().x(), sceneRect(s.panel).center().y() };
}

// Pointer position that proposes window width b as the chat's left edge for a drag pressed at
// start while the chat's left edge was at boundary.
QPointF dragPointer(QPointF start, qreal boundary, qreal b) {
    return { start.x() + b - boundary, start.y() };
}

// Editor-only window width that fits the middle of `cols` columns.
qreal columnMiddle(const CellMetrics &cm, qreal dpr, qreal cols) {
    return gridOriginOracle(cm, dpr).x() + 10 + (cols + 0.5) * cm.cellWidth;
}

bool settleFit(NvimConnector &conn, const Scene &s) {
    conn.resizeCoalescer()->flushNow();
    return waitUntil([&] {
        return liveCells(conn) == cellsOracle(s.shell->size(), sceneMetrics(s, conn));
    }, 5000);
}

bool setFont(NvimConnector &conn, const GridItem &grid, int points) {
    conn.command(QStringLiteral("set guifont=Cascadia\\ Code:h%1 linespace=0").arg(points));
    return waitUntil([&] { return grid.fontSize() == points && conn.linespace() == 0; }, 5000);
}

bool openChat(const Scene &s) {
    clickItem(s.window, s.toggle);
    return waitUntil([&] { return s.panel->isVisible() && s.window->activeFocusItem() == s.input; },
                     3000);
}

bool startResizeScene(NvimConnector &conn, QQmlApplicationEngine &engine, Scene &scene) {
    startScene(conn, engine, scene);
    return !QTest::currentTestFailed() && setFont(conn, *scene.grid, 12) && openChat(scene);
}

void resizeWindow(const Scene &s, int width) {
    deliverPlatformGeometry(
        s.window, QRect(s.window->geometry().topLeft(), QSize(width, s.window->height())));
}

QString firstBufferLine(NvimConnector &conn) {
    const auto line = evalSync(conn, QStringLiteral("getline(1)"));
    return line ? line->toString() : QStringLiteral("<eval failed>");
}

void typeInEditor(QQuickWindow *window, const QString &text) {
    QTest::keyClick(window, Qt::Key_I);
    for(const QChar ch: text) QTest::keyClick(window, ch.toLatin1());
    QTest::keyClick(window, Qt::Key_Escape);
}

bool messageVisible(QQuickItem *panel, const QString &text) {
    auto *transcript = panel->findChild<QQuickItem *>(QStringLiteral("chatTranscript"));
    auto *message = findTextItem(panel, text);
    if(!transcript || !message || !message->isVisible()) return false;
    const auto rect = message->mapRectToItem(transcript, message->boundingRect());
    return !rect.isEmpty() && transcript->boundingRect().contains(rect);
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
        QQuickItem *handle = nullptr;
        qreal preferred = 0;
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
            handle = window->findChild<QQuickItem *>(QStringLiteral("chatResizeHandle"));
            QVERIFY2(handle, "chatResizeHandle not found in scene");
            const QPointF grip(sceneRect(handle).center().x(), sceneRect(panel).center().y());
            const QPointF dragged = grip - QPointF(3 * grid->cellWidth(), 0);
            pressAt(window, grip);
            QVERIFY(handle->property("pressed").toBool());
            moveTo(window, dragged);
            releaseAt(window, dragged);
            preferred = metrics->property("preferredChatAllocation").toReal();
            QVERIFY(preferred != 360);
            QTRY_COMPARE(window->width() - sceneRect(panel).x(), qreal(qRound(preferred)));
            QCOMPARE(window->activeFocusItem(), input);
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
            QCOMPARE(window->findChild<QQuickItem *>(QStringLiteral("chatResizeHandle")), handle);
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
            QCOMPARE(metrics->property("preferredChatAllocation").toReal(), preferred);
            const qreal dpr = window->devicePixelRatio();
            const auto expected =
                paneOracle(window->size(), true, fontMetricsOracle(*grid, conn.linespace(), dpr),
                           dpr, preferred);
            QTRY_COMPARE(liveCells(conn), expected.cells);
            QCOMPARE(window->width() - sceneRect(panel).x(), qreal(qRound(preferred)));
            comparePaneScene(window, expected);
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

    void resizeChatKeepsFitAndFocus() {
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        auto *model = s.window->findChild<ChatModel *>();
        QVERIFY(model);
        const QString reply = QStringLiteral("wrapping reply ").repeated(80);
        model->appendBlock(QStringLiteral("assistant"), reply);
        model->appendBlock(QStringLiteral("system"), QStringLiteral("Turn complete"));
        const auto newestVisible = [&] { return messageVisible(s.panel, model->textAt(model->count() - 1)); };
        QTest::keyClick(s.window, Qt::Key_D);
        QCOMPARE(draft(s), QStringLiteral("d"));
        QVERIFY(settleFit(conn, s));
        QTRY_VERIFY(newestVisible());
        // Rewrapping can recreate the delegate, so look the reply up again for each check.
        const auto replyLines = [&] {
            auto *message = findTextItem(s.panel, reply);
            return message ? message->property("lineCount").toInt() : -1;
        };
        const int defaultLines = replyLines();
        QVERIFY(defaultLines > 2);

        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const int width = s.window->width();
        const int lo = chatMinimumAllocationOracle(cm);
        const int hi = width - editorMinimumExtentOracle(cm, dpr);
        const int n0 = liveCells(conn).width();
        const int rows = liveCells(conn).height();
        QCOMPARE(chatAllocation(s), 360.0);
        QCOMPARE(preferredChat(s), 360.0);
        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);
        QSignalSpy shellWidthSpy(s.shell, &QQuickItem::widthChanged);

        const QPointF grip(sceneRect(s.handle).left() + 1, sceneRect(s.handle).center().y());
        moveTo(s.window, grip, Qt::NoButton);
        QVERIFY(settleFit(conn, s));
        QVERIFY(!handlePressed(s));
        QCOMPARE(chatAllocation(s), 360.0);
        QCOMPARE(resizeSpy.count(), 0);

        pressAt(s.window, grip);
        QVERIFY(handlePressed(s));
        QCOMPARE(s.window->activeFocusItem(), s.input);
        QCOMPARE(preferredChat(s), 360.0);
        QCOMPARE(chatAllocation(s), 360.0);
        const qreal boundary = width - chatAllocation(s);
        const qreal stop = dragPointer(grip, boundary, columnMiddle(cm, dpr, n0 - 2)).x();
        int cols = n0;
        int crossed = 0;
        for(qreal x = grip.x() - 1; x >= stop; x -= 1) {
            const int before = resizeSpy.count();
            const auto widthsBefore = shellWidthSpy.count();
            moveTo(s.window, QPointF(x, grip.y()));
            const qreal b = x - grip.x() + boundary;
            const int target = std::min(
                n0, qFloor((b - gridOriginOracle(cm, dpr).x() - 10) / cm.cellWidth + 1e-6));
            if(target != cols) {
                cols = target;
                ++crossed;
                QTRY_COMPARE(resizeSpy.count(), before + 1);
                QCOMPARE(resizeSpy.last(), QVariantList({ cols, rows }));
                QTRY_COMPARE(liveCells(conn), QSize(cols, rows));
            } else {
                QVERIFY(settleFit(conn, s));
                QCOMPARE(shellWidthSpy.count(), widthsBefore);
                QCOMPARE(resizeSpy.count(), before);
            }
            const qreal expected = cols == n0 ? 360.0 : width - extentOracle(cols, cm, dpr);
            QCOMPARE(chatAllocation(s), expected);
            QCOMPARE(preferredChat(s), expected);
            QCOMPARE(liveCells(conn), QSize(cols, rows));
        }
        QCOMPARE(crossed, 2);
        QCOMPARE(shellWidthSpy.count(), 2);
        const int reverseCols = n0 - 1;
        const int beforeReverse = resizeSpy.count();
        const qreal reverseEdge = gridOriginOracle(cm, dpr).x() + 10 + reverseCols * cm.cellWidth + 0.5;
        moveTo(s.window, dragPointer(grip, boundary, reverseEdge));
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(width - extentOracle(reverseCols, cm, dpr)));
        QCOMPARE(liveCells(conn), QSize(reverseCols, rows));
        QCOMPARE(resizeSpy.count(), beforeReverse + 1);
        QCOMPARE(resizeSpy.last(), QVariantList({ reverseCols, rows }));

        // Reverse within one event turn: Neovim still reports the fit from before the first move.
        const auto acked = liveCells(conn);
        const int transientCols = reverseCols - 1;
        moveTo(s.window, dragPointer(grip, boundary, columnMiddle(cm, dpr, transientCols)));
        QCOMPARE(fittedColumnsFromActualShell(s, conn), transientCols);
        QCOMPARE(liveCells(conn), acked);
        moveTo(s.window, dragPointer(grip, boundary, reverseEdge));
        QCOMPARE(fittedColumnsFromActualShell(s, conn), reverseCols);
        QCOMPARE(chatAllocation(s), qreal(width - extentOracle(reverseCols, cm, dpr)));
        QVERIFY(settleFit(conn, s));
        QCOMPARE(liveCells(conn), acked);
        QCOMPARE(resizeSpy.count(), beforeReverse + 1);
        QTest::keyClick(s.window, Qt::Key_E);
        QCOMPARE(draft(s), QStringLiteral("de"));

        moveTo(s.window,
               dragPointer(grip, boundary, editorMinimumExtentOracle(cm, dpr) - 3 * cm.cellWidth));
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(hi));
        QCOMPARE(preferredChat(s), qreal(hi));
        QCOMPARE(liveCells(conn).width(), 12);
        QVERIFY(fittedColumnsFromActualShell(s, conn) >= 12);
        QTRY_VERIFY(replyLines() > 0 && replyLines() < defaultLines);
        QTRY_VERIFY(newestVisible());

        const QPointF minimum = dragPointer(grip, boundary, width - lo + 3 * cm.cellWidth);
        moveTo(s.window, minimum);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(lo));
        QCOMPARE(preferredChat(s), qreal(lo));
        QTRY_VERIFY(replyLines() > defaultLines);
        QTRY_VERIFY(newestVisible());
        releaseAt(s.window, minimum);
        QVERIFY(!handlePressed(s));
        QTest::keyClick(s.window, Qt::Key_F);
        QCOMPARE(draft(s), QStringLiteral("def"));
        QCOMPARE(s.window->activeFocusItem(), s.input);
        QCOMPARE(firstBufferLine(conn), QString());

        const qreal p = preferredChat(s);
        const int narrow = editorMinimumExtentOracle(cm, dpr) + qRound(p) + 1;
        const int narrowHi = narrow - editorMinimumExtentOracle(cm, dpr);
        resizeWindow(s, narrow);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(liveCells(conn).width(), 12);
        QCOMPARE(chatAllocation(s), p);
        QVERIFY(chatAllocation(s) < narrowHi);
        const int emitted = resizeSpy.count();
        const QPointF narrowGrip = gripPoint(s);
        const QPointF beyond = narrowGrip - QPointF(4 * cm.cellWidth, 0);
        pressAt(s.window, narrowGrip);
        moveTo(s.window, narrowGrip - QPointF(narrowHi - p, 0));
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(narrowHi));
        QCOMPARE(liveCells(conn).width(), 12);
        QCOMPARE(resizeSpy.count(), emitted);
        moveTo(s.window, beyond);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(narrowHi));
        QCOMPARE(liveCells(conn).width(), 12);
        QCOMPARE(resizeSpy.count(), emitted);
        const auto lowerEdge = dragPointer(narrowGrip, narrow - p, narrow - lo);
        moveTo(s.window, lowerEdge);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(lo));
        QCOMPARE(preferredChat(s), qreal(lo));
        QCOMPARE(liveCells(conn).width(), 12);
        QCOMPARE(resizeSpy.count(), emitted);
        releaseAt(s.window, lowerEdge);
        resizeWindow(s, width);
        QVERIFY(settleFit(conn, s));
        QTRY_VERIFY(newestVisible());
    }

    void resizeHandleHitTestingAndEditorFocus() {
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        QVERIFY(s.metrics->setProperty("preferredChatAllocation", 420));
        QTest::keyClick(s.window, Qt::Key_D);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), 420.0);
        QCOMPARE(draft(s), QStringLiteral("d"));
        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const int width = s.window->width();

        clickItem(s.window, s.grid);
        QTRY_COMPARE(s.window->activeFocusItem(), s.grid);
        const qreal y = sceneRect(s.row).center().y();
        const QPointF gridEdge(sceneRect(s.shell).right() - 0.5, y);
        pressAt(s.window, gridEdge);
        QVERIFY(!handlePressed(s));
        releaseAt(s.window, gridEdge);
        const qreal held = preferredChat(s);
        const QPointF gripEdge(sceneRect(s.panel).x() + 2 - 0.5, y);
        pressAt(s.window, gripEdge);
        QVERIFY(handlePressed(s));
        QCOMPARE(s.window->activeFocusItem(), s.grid);
        QCOMPARE(preferredChat(s), held);
        releaseAt(s.window, gripEdge);
        QCOMPARE(preferredChat(s), held);
        const QPointF inputEdge(sceneRect(s.panel).x() + 2 + 0.5, y);
        pressAt(s.window, inputEdge);
        releaseAt(s.window, inputEdge);
        QTRY_COMPARE(s.window->activeFocusItem(), s.input);

        clickItem(s.window, s.grid);
        QTRY_COMPARE(s.window->activeFocusItem(), s.grid);
        QVERIFY(settleFit(conn, s));
        const int editorCols = liveCells(conn).width();
        const QPointF editorGrip = gripPoint(s);
        const QPointF editorTarget =
            dragPointer(editorGrip, width - chatAllocation(s), columnMiddle(cm, dpr, editorCols - 1));
        pressAt(s.window, editorGrip);
        moveTo(s.window, editorTarget);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(width - extentOracle(editorCols - 1, cm, dpr)));
        releaseAt(s.window, editorTarget);
        QCOMPARE(s.window->activeFocusItem(), s.grid);
        typeInEditor(s.window, QStringLiteral("ab"));
        QTRY_COMPARE(firstBufferLine(conn), QStringLiteral("ab"));
        QCOMPARE(draft(s), QStringLiteral("d"));
        checkNoResizeEcho(conn);

        clickItem(s.window, s.toggle);
        QTRY_VERIFY(!s.panel->isVisible());
        QTRY_COMPARE(s.window->activeFocusItem(), s.grid);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(liveCells(conn), paneOracle(s.window->size(), false, cm, dpr).cells);
        conn.command(QStringLiteral("enew!"));
        QTRY_COMPARE(firstBufferLine(conn), QString());
        typeInEditor(s.window, QStringLiteral("x"));
        QTRY_COMPARE(firstBufferLine(conn), QStringLiteral("x"));
    }

    void resizeHandleLostGrab() {
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        QTest::keyClick(s.window, Qt::Key_D);
        QVERIFY(settleFit(conn, s));
        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const int width = s.window->width();
        const int lo = chatMinimumAllocationOracle(cm);
        const int hi = width - editorMinimumExtentOracle(cm, dpr);
        const int n0 = liveCells(conn).width();
        const auto description = [&] {
            return QStringLiteral("Chat width %1 pixels, minimum %2, maximum %3")
                .arg(qRound(s.panel->width()))
                .arg(qRound(paneOracle(s.window->size(), true, cm, dpr, lo).chatPane.width()))
                .arg(qRound(paneOracle(s.window->size(), true, cm, dpr, hi).chatPane.width()));
        };

        QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(s.handle);
        QVERIFY(iface);
        QCOMPARE(iface->role(), QAccessible::Grip);
        QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Resize chat"));
        QCOMPARE(iface->text(QAccessible::Description), description());
        QVERIFY(iface->valueInterface() == nullptr);
        if(QAccessibleActionInterface *actions = iface->actionInterface()) {
            QVERIFY(!actions->actionNames().contains(QAccessibleActionInterface::increaseAction()));
            QVERIFY(!actions->actionNames().contains(QAccessibleActionInterface::decreaseAction()));
        }
        QVERIFY(!s.handle->activeFocusOnTab());

        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);
        const QPointF grip = gripPoint(s);
        const qreal boundary = width - chatAllocation(s);
        pressAt(s.window, grip);
        QVERIFY(handlePressed(s));
        moveTo(s.window, dragPointer(grip, boundary, columnMiddle(cm, dpr, n0 - 1)));
        QVERIFY(settleFit(conn, s));
        const qreal oneColumn = width - extentOracle(n0 - 1, cm, dpr);
        QCOMPARE(chatAllocation(s), oneColumn);
        QCOMPARE(iface->text(QAccessible::Description), description());

        const qreal preference = preferredChat(s);
        const QSize cells = liveCells(conn);
        const int emitted = resizeSpy.count();
        s.handle->ungrabMouse();
        QVERIFY(!handlePressed(s));
        QCOMPARE(s.window->mouseGrabberItem(), nullptr);
        QCOMPARE(s.window->activeFocusItem(), s.input);
        moveTo(s.window, dragPointer(grip, boundary, columnMiddle(cm, dpr, n0 - 2)));
        const QPointF stale = dragPointer(grip, boundary, columnMiddle(cm, dpr, n0 - 3));
        moveTo(s.window, stale);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(preferredChat(s), preference);
        QCOMPARE(chatAllocation(s), oneColumn);
        QCOMPARE(liveCells(conn), cells);
        QCOMPARE(resizeSpy.count(), emitted);
        QVERIFY(!handlePressed(s));
        releaseAt(s.window, stale);

        const QPointF fresh = gripPoint(s);
        const QPointF freshTarget =
            dragPointer(fresh, width - chatAllocation(s), columnMiddle(cm, dpr, n0 - 2));
        pressAt(s.window, fresh);
        QVERIFY(handlePressed(s));
        moveTo(s.window, freshTarget);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(width - extentOracle(n0 - 2, cm, dpr)));
        releaseAt(s.window, freshTarget);
        QCOMPARE(s.window->activeFocusItem(), s.input);
        QCOMPARE(draft(s), QStringLiteral("d"));
    }

    void disablingOpenPanelCancelsDrag() {
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        QVERIFY(settleFit(conn, s));
        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const QPointF grip = gripPoint(s);
        const qreal preference = preferredChat(s);
        const int cols = liveCells(conn).width() - 1;
        const int width = s.window->width();
        const QPointF target = dragPointer(grip, width - chatAllocation(s), columnMiddle(cm, dpr, cols));
        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);

        pressAt(s.window, grip);
        QVERIFY(handlePressed(s));
        s.panel->setEnabled(false);
        QVERIFY(s.panel->isVisible());
        QVERIFY(conn.colorPalette()->chromeValid() && conn.colorPalette()->paneValid());
        QVERIFY(width >= pairMinimumWidthOracle(cm, dpr));
        QVERIFY(!s.handle->property("enabled").toBool());
        QVERIFY(!s.handle->isVisible());
        QVERIFY(!handlePressed(s));
        QCOMPARE(s.window->mouseGrabberItem(), nullptr);
        moveTo(s.window, target);
        s.panel->setEnabled(true);
        QTRY_VERIFY(s.handle->property("enabled").toBool() && s.handle->isVisible());
        moveTo(s.window, grip);
        moveTo(s.window, target);
        releaseAt(s.window, target);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), preference);
        QCOMPARE(preferredChat(s), preference);
        QCOMPARE(resizeSpy.count(), 0);

        pressAt(s.window, grip);
        QVERIFY(handlePressed(s));
        moveTo(s.window, target);
        releaseAt(s.window, target);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), width - extentOracle(cols, cm, dpr));
        QCOMPARE(liveCells(conn).width(), cols);
    }

    void externalChangeCancelsDrag_data() {
        QTest::addColumn<QString>("change");
        QTest::newRow("shrink") << QStringLiteral("shrink");
        QTest::newRow("move") << QStringLiteral("move");
        QTest::newRow("font") << QStringLiteral("font");
    }

    void externalChangeCancelsDrag() {
        QFETCH(QString, change);
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        QTest::keyClick(s.window, Qt::Key_D);
        QVERIFY(settleFit(conn, s));
        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const QRect original = s.window->geometry();
        const int dragCols = liveCells(conn).width() - 1;
        const int chosen = original.width() - extentOracle(dragCols, cm, dpr);
        QVERIFY(chosen != preferredChat(s));
        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);

        const QPointF grip = gripPoint(s);
        const qreal boundary = original.width() - chatAllocation(s);
        pressAt(s.window, grip);
        QVERIFY(handlePressed(s));
        moveTo(s.window, dragPointer(grip, boundary, columnMiddle(cm, dpr, dragCols)));
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), chosen);
        QCOMPARE(preferredChat(s), chosen);
        QVERIFY(handlePressed(s));
        if(change == QStringLiteral("shrink")) {
            const int shrunk =
                editorMinimumExtentOracle(cm, dpr) + chosen - 2 * qCeil(cm.cellWidth);
            QVERIFY(shrunk >= pairMinimumWidthOracle(cm, dpr));
            resizeWindow(s, shrunk);
        } else if(change == QStringLiteral("move")) {
            deliverPlatformGeometry(s.window, original.translated(37, 0));
        } else {
            QVERIFY(setFont(conn, *s.grid, 16));
        }
        QTRY_VERIFY(!handlePressed(s));
        QCOMPARE(s.window->mouseGrabberItem(), nullptr);
        QTRY_VERIFY(s.handle->isVisible());
        QVERIFY(settleFit(conn, s));
        const auto changed = sceneMetrics(s, conn);
        QVERIFY(s.window->width() >= pairMinimumWidthOracle(changed, dpr));
        const int expected = change == QStringLiteral("shrink")
                                 ? s.window->width() - editorMinimumExtentOracle(changed, dpr)
                                 : chosen;
        QCOMPARE(chatAllocation(s), expected);
        QCOMPARE(preferredChat(s), chosen);
        const int emitted = resizeSpy.count();
        moveTo(s.window, grip - QPointF(5 * cm.cellWidth, 0));
        const QPointF stale = grip + QPointF(5 * cm.cellWidth, 0);
        moveTo(s.window, stale);
        QVERIFY(settleFit(conn, s));
        QVERIFY(!handlePressed(s));
        QCOMPARE(preferredChat(s), chosen);
        QCOMPARE(chatAllocation(s), expected);
        QCOMPARE(resizeSpy.count(), emitted);
        releaseAt(s.window, stale);
        QCOMPARE(preferredChat(s), chosen);
        if(change == QStringLiteral("shrink")) {
            resizeWindow(s, original.width());
            QVERIFY(settleFit(conn, s));
            QCOMPARE(chatAllocation(s), chosen);
        }

        const int width = s.window->width();
        const int cols = liveCells(conn).width();
        const QPointF fresh = gripPoint(s);
        const QPointF target =
            dragPointer(fresh, width - chatAllocation(s), columnMiddle(changed, dpr, cols - 1));
        pressAt(s.window, fresh);
        QVERIFY(handlePressed(s));
        moveTo(s.window, target);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(width - extentOracle(cols - 1, changed, dpr)));
        releaseAt(s.window, target);
        QCOMPARE(draft(s), QStringLiteral("d"));
        QCOMPARE(s.window->activeFocusItem(), s.input);
    }

    void clampedDragKeepsPreference_data() {
        QTest::addColumn<bool>("upper");
        QTest::addColumn<bool>("inward");
        QTest::newRow("lower-inward") << false << true;
        QTest::newRow("lower-outward") << false << false;
        QTest::newRow("upper-inward") << true << true;
        QTest::newRow("upper-outward") << true << false;
    }

    void clampedDragKeepsPreference() {
        QFETCH(bool, inward);
        QFETCH(bool, upper);
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        QVERIFY(settleFit(conn, s));
        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const int width = s.window->width();
        if(!upper) {
            // A minimum preference guarantees a larger font raises the minimum above it.
            const QPointF grip = gripPoint(s);
            const QPointF target = grip + QPointF(width, 0);
            pressAt(s.window, grip);
            moveTo(s.window, target);
            releaseAt(s.window, target);
            QVERIFY(settleFit(conn, s));
            QCOMPARE(chatAllocation(s), qreal(chatMinimumAllocationOracle(cm)));
        }
        const qreal p = preferredChat(s);
        if(upper)
            resizeWindow(s,
                         editorMinimumExtentOracle(cm, dpr) + qRound(p) - 3 * qCeil(cm.cellWidth));
        else QVERIFY(setFont(conn, *s.grid, 16));
        QVERIFY(settleFit(conn, s));
        const auto clamped = sceneMetrics(s, conn);
        const int lo = chatMinimumAllocationOracle(clamped);
        const int hi = s.window->width() - editorMinimumExtentOracle(clamped, dpr);
        QVERIFY(s.window->width() >= pairMinimumWidthOracle(clamped, dpr));
        QVERIFY(upper ? p > hi : lo > p);
        const qreal limit = upper ? hi : lo;
        QCOMPARE(chatAllocation(s), limit);

        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);
        const QPointF grip = gripPoint(s);
        const int cols = liveCells(conn).width() + (inward ? (upper ? 1 : -1) : 0);
        const qreal expected = inward ? s.window->width() - extentOracle(cols, clamped, dpr) : limit;
        if(inward) QVERIFY(expected > lo && expected < hi);
        const qreal edge = inward ? columnMiddle(clamped, dpr, cols)
                                  : s.window->width() - limit + (upper ? -8 : 8) * clamped.cellWidth;
        const QPointF target = dragPointer(grip, s.window->width() - limit, edge);
        pressAt(s.window, grip);
        QVERIFY(handlePressed(s));
        moveTo(s.window, target);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), expected);
        QCOMPARE(liveCells(conn).width(), cols);
        const qreal expectedPreference = inward ? expected : p;
        QCOMPARE(preferredChat(s), expectedPreference);
        releaseAt(s.window, target);
        QCOMPARE(preferredChat(s), expectedPreference);
        conn.resizeCoalescer()->flushNow();
        QCOMPARE(resizeSpy.count(), inward ? 1 : 0);

        if(upper) resizeWindow(s, width);
        else QVERIFY(setFont(conn, *s.grid, 12));
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), expectedPreference);
        QCOMPARE(preferredChat(s), expectedPreference);
    }

    void narrowWindowClampsChatHandle_data() {
        QTest::addColumn<bool>("font");
        QTest::newRow("shrink") << false;
        QTest::newRow("font") << true;
    }

    void narrowWindowClampsChatHandle() {
        QFETCH(bool, font);
        NvimConnector conn;
        QQmlApplicationEngine engine;
        Scene s;
        QVERIFY(startResizeScene(conn, engine, s));
        QTest::keyClick(s.window, Qt::Key_D);
        QVERIFY(settleFit(conn, s));
        const auto cm = sceneMetrics(s, conn);
        const qreal dpr = s.window->devicePixelRatio();
        const int width = s.window->width();
        const int n0 = liveCells(conn).width();
        const QPointF grip = gripPoint(s);
        const QPointF target =
            dragPointer(grip, width - chatAllocation(s), columnMiddle(cm, dpr, n0 - 1));
        pressAt(s.window, grip);
        moveTo(s.window, target);
        releaseAt(s.window, target);
        QVERIFY(settleFit(conn, s));
        const qreal chosen = preferredChat(s);
        QCOMPARE(chosen, qreal(width - extentOracle(n0 - 1, cm, dpr)));
        if(font) {
            resizeWindow(s, pairMinimumWidthOracle(cm, dpr) + 2);
        } else {
            clickItem(s.window, s.toggle);
            QTRY_VERIFY(!s.panel->isVisible());
            resizeWindow(s, pairMinimumWidthOracle(cm, dpr));
            QVERIFY(s.toggle->isEnabled());
            QVERIFY(openChat(s));
            QCOMPARE(chatAllocation(s), qreal(chatMinimumAllocationOracle(cm)));
        }
        QVERIFY(settleFit(conn, s));
        QVERIFY(s.panel->isVisible());
        QVERIFY(s.toggle->isEnabled());
        QSignalSpy activatedSpy(s.toggle, SIGNAL(activated()));
        QVERIFY(activatedSpy.isValid());
        const QPointF held = gripPoint(s);
        pressAt(s.window, held);
        QVERIFY(handlePressed(s));
        if(font) QVERIFY(setFont(conn, *s.grid, 16));
        else resizeWindow(s, pairMinimumWidthOracle(cm, dpr) - 1);
        QTRY_VERIFY(!s.panel->isVisible());
        QVERIFY(!handlePressed(s));
        QCOMPARE(s.window->mouseGrabberItem(), nullptr);
        releaseAt(s.window, held);
        QTRY_COMPARE(s.window->activeFocusItem(), s.grid);
        QVERIFY(settleFit(conn, s));
        const auto narrow = sceneMetrics(s, conn);
        const auto expected = paneOracle(s.window->size(), true, narrow, dpr, chosen);
        QVERIFY(!expected.chatVisible);
        comparePaneScene(s.window, expected);
        QCOMPARE(liveCells(conn), expected.cells);
        typeInEditor(s.window, QStringLiteral("x"));
        QTRY_COMPARE(firstBufferLine(conn), QStringLiteral("x"));

        QVERIFY(!s.toggle->isEnabled());
        QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(s.toggle);
        QVERIFY(iface && iface->actionInterface());
        QVERIFY(iface->state().disabled);
        clickItem(s.window, s.toggle);
        iface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QTest::qWait(50);
        QCOMPARE(activatedSpy.count(), 0);
        QVERIFY(!s.panel->isVisible());

        resizeWindow(s, width);
        QVERIFY(settleFit(conn, s));
        QTRY_VERIFY(s.toggle->isEnabled());
        QTest::qWait(50);
        QVERIFY(!s.panel->isVisible());
        QVERIFY(openChat(s));
        QCOMPARE(activatedSpy.count(), 1);
        QCOMPARE(draft(s), QStringLiteral("d"));
        QCOMPARE(preferredChat(s), chosen);
        QVERIFY(settleFit(conn, s));
        QCOMPARE(chatAllocation(s), qreal(qRound(chosen)));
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
