// Tier-2 integration test: drive a real nvim --embed, run :set commands, and
// verify the option_set redraw events propagate live into NvimConnector's
// Q_PROPERTYs. Also verifies the resize policy on metric changes (guifont):
// rows/cols stay constant, window pixel size scales to match the new metrics.

#include <QFontMetricsF>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QtTest>

#include "GridItem.h"
#include "GridModel.h"
#include "IntegrationHelpers.h"
#include "NvimConnector.h"
#include "ResizeCoalescer.h"
#include "support/PaneGeometryOracle.h"
#include "support/PlatformGeometry.h"

using namespace dot;
using namespace dot::test;

namespace {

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

QQuickWindow *loadMainQml(QQmlApplicationEngine &engine, NvimConnector *conn) {
    engine.rootContext()->setContextProperty(QStringLiteral("$connector"), conn);
    engine.loadFromModule(QStringLiteral("Dot"), QStringLiteral("Main"));
    if(engine.rootObjects().isEmpty()) return nullptr;
    return qobject_cast<QQuickWindow *>(engine.rootObjects().first());
}

QRect paintedBounds(const QImage &image) {
    QRect bounds;
    for(int y = 0; y < image.height(); ++y) {
        for(int x = 0; x < image.width(); ++x) {
            if(image.pixelColor(x, y).alpha() != 0) bounds |= QRect(x, y, 1, 1);
        }
    }
    return bounds;
}

} // namespace

class TestRuntimeSetOptions : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        qRegisterMetaType<dot::Notification>("dot::Notification");
        qRegisterMetaType<dot::ObjectHandlePtr>("dot::ObjectHandlePtr");
    }

    // `:set guifont=...` round-trips through nvim and arrives as an
    // option_set redraw event. Spy on guifontChanged and assert the
    // Q_PROPERTY contains the new value.
    void setGuifontFiresSignal() {
        NvimConnector conn;
        FlushLatch initialFlush(&conn);
        QVERIFY(startTestNvim(conn));
        QSignalSpy attachSpy(&conn, &NvimConnector::attachedChanged);
        QVERIFY(conn.attachUi(80, 24));
        QVERIFY(attachSpy.wait(5000));
        QVERIFY(initialFlush.wait());

        QSignalSpy spy(&conn, &NvimConnector::guifontChanged);
        conn.command(QStringLiteral("set guifont=Cascadia\\ Mono:h14"));
        QVERIFY2(
            waitUntil([&] { return conn.guifont() == QStringLiteral("Cascadia Mono:h14"); }, 5000),
            qPrintable(QStringLiteral("guifont was '%1'").arg(conn.guifont())));
        QVERIFY(spy.count() >= 1);
    }

    void setLinespaceFiresSignal() {
        NvimConnector conn;
        FlushLatch initialFlush(&conn);
        QVERIFY(startTestNvim(conn));
        QSignalSpy attachSpy(&conn, &NvimConnector::attachedChanged);
        QVERIFY(conn.attachUi(80, 24));
        QVERIFY(attachSpy.wait(5000));
        QVERIFY(initialFlush.wait());

        QSignalSpy spy(&conn, &NvimConnector::linespaceChanged);
        conn.command(QStringLiteral("set linespace=4"));
        QVERIFY2(waitUntil([&] { return conn.linespace() == 4; }, 5000),
                 qPrintable(QStringLiteral("linespace was %1").arg(conn.linespace())));
        QVERIFY(spy.count() >= 1);
    }

    void dprChangeRefitsContent() {
        NvimConnector conn;
        QQmlApplicationEngine engine;
        QVERIFY(startTestNvim(conn));
        auto *window = loadMainQml(engine, &conn);
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto *grid = window->findChild<GridItem *>();
        auto *toggle = window->findChild<QQuickItem *>(QStringLiteral("chatToggle"));
        QVERIFY(grid && toggle);
        const qreal oldDpr = window->devicePixelRatio();
        QCOMPARE(oldDpr, 1.0);
        QVERIFY(window->width() >= 900);
        const auto initial = paneOracle(window->size(), true,
                                        fontMetricsOracle(*grid, conn.linespace(), oldDpr), oldDpr);
        QTest::mouseClick(window, Qt::LeftButton, {}, sceneRect(toggle).center().toPoint());
        QTRY_COMPARE(liveCells(conn), initial.cells);
        auto *handle = window->findChild<QQuickItem *>(QStringLiteral("chatResizeHandle"));
        auto *input = window->findChild<QQuickItem *>(QStringLiteral("chatInput"));
        auto *panel = window->findChild<QQuickItem *>(QStringLiteral("chatPanel"));
        auto *shell = window->findChild<QQuickItem *>(QStringLiteral("shell"));
        QVERIFY2(handle, "chatResizeHandle not found in scene");
        QVERIFY(input && panel && shell);
        QCOMPARE(window->activeFocusItem(), input);
        auto *metrics = shell->property("metrics").value<QObject *>();
        QVERIFY(metrics);
        const qreal preference = metrics->property("preferredChatAllocation").toReal();
        const QPoint grip(qRound(sceneRect(handle).center().x()),
                          qRound(sceneRect(panel).center().y()));
        QTest::mousePress(window, Qt::LeftButton, {}, grip);
        QVERIFY(handle->property("pressed").toBool());
        QSignalSpy fontSpy(grid, &GridItem::fontChanged);
        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);
        auto *screen = window->screen();
        const auto restore = qScopeGuard([&] { QHighDpiScaling::setScreenFactor(screen, oldDpr); });
        constexpr qreal dpr = 1.25;
        QVERIFY(handle->property("pressed").toBool());
        QCOMPARE(window->mouseGrabberItem(), handle);
        QHighDpiScaling::setScreenFactor(screen, dpr);
        QWindowSystemInterface::handleWindowDevicePixelRatioChanged<
            QWindowSystemInterface::SynchronousDelivery>(window);
        QWindowSystemInterface::flushWindowSystemEvents();
        const QRect logical = window->geometry();
        deliverPlatformGeometry(window, logical);
        QCOMPARE(window->devicePixelRatio(), dpr);
        QCOMPARE(grid->metricsDpr(), dpr);
        QVERIFY(!fontSpy.isEmpty());
        const auto cm = fontMetricsOracle(*grid, conn.linespace(), dpr);
        QVERIFY(logical.width() >= pairMinimumWidthOracle(cm, dpr));
        QTRY_VERIFY(!handle->property("pressed").toBool());
        QCOMPARE(window->mouseGrabberItem(), nullptr);
        QTest::mouseMove(window, grip - QPoint(qCeil(3 * cm.cellWidth), 0));
        QTest::mouseRelease(window, Qt::LeftButton, {}, grip - QPoint(qCeil(3 * cm.cellWidth), 0));
        QCOMPARE(metrics->property("preferredChatAllocation").toReal(), preference);
        const auto expected = paneOracle(logical.size(), true, cm, dpr);
        QVERIFY(initial.cells != expected.cells);
        QTRY_COMPARE(liveCells(conn), expected.cells);
        comparePaneScene(window, expected);
        QCOMPARE(window->activeFocusItem(), input);
        for(const auto edge: { expected.grid.x(), expected.grid.y() })
            QVERIFY(qAbs(edge * dpr - qRound(edge * dpr)) < 1e-6);
        QCOMPARE(resizeSpy.count(), 1);
        QCOMPARE(resizeSpy.first(),
                 QVariantList({ expected.cells.width(), expected.cells.height() }));
        checkNoResizeEcho(conn);

        const QSize small(15, 10);
        const QSize inverse = windowSizeOracle(small.width(), small.height(), true, cm, dpr);
        const QSize editorOnly = windowSizeOracle(small.width(), small.height(), false, cm, dpr);
        QVERIFY(small != expected.cells);
        QVERIFY(editorOnly.width() < kDefaultChatAllocation);
        QVERIFY(inverse.width() != 2 * editorOnly.width());
        resizeSpy.clear();
        conn.command(
            QStringLiteral("set columns=%1 lines=%2").arg(small.width()).arg(small.height()));
        QTRY_COMPARE(liveCells(conn), small);
        QCOMPARE(window->size(), inverse);
        deliverPlatformGeometry(window, window->geometry());
        comparePaneScene(window, paneOracle(inverse, true, cm, dpr));
        QCOMPARE(window->activeFocusItem(), input);
        checkNoResizeEcho(conn);
        QCOMPARE(resizeSpy.count(), 0);
        QCOMPARE(liveCells(conn), small);

        const QPointF fresh(sceneRect(handle).center().x(), sceneRect(panel).center().y());
        const qreal boundary = sceneRect(panel).x();
        const qreal origin = gridOriginOracle(cm, dpr).x();
        const qreal snap = origin - 10;
        QVERIFY(snap > 0);
        const qreal threshold = origin + 10 + small.width() * cm.cellWidth;
        const QPointF above = fresh + QPointF(threshold + snap / 2 - boundary, 0);
        const QPointF below = fresh + QPointF(threshold - snap / 2 - boundary, 0);
        pressAt(window, fresh);
        QVERIFY(handle->property("pressed").toBool());
        moveTo(window, above);
        conn.resizeCoalescer()->flushNow();
        QCOMPARE(resizeSpy.count(), 0);
        QCOMPARE(sceneRect(panel).x(), boundary);
        QCOMPARE(liveCells(conn), small);
        moveTo(window, below);
        QTRY_COMPARE(liveCells(conn), QSize(small.width() - 1, small.height()));
        QCOMPARE(window->width() - sceneRect(panel).x(),
                 qreal(window->width() - extentOracle(small.width() - 1, cm, dpr)));
        releaseAt(window, below);
        QCOMPARE(resizeSpy.count(), 1);
        QCOMPARE(resizeSpy.first(), QVariantList({ small.width() - 1, small.height() }));
    }

    void guifontPropagatesThroughQmlScene() {
        const QStringList backgrounds{ QStringLiteral("dark"), QStringLiteral("light") };
        const qreal fontSizes[]{ 6.0, 12.0, 24.0 };
        const QString inkText = QStringLiteral("Agjpqy|");
        const int lineSpaces[]{ 0, 6 };
        NvimConnector conn;
        QVERIFY(startTestNvim(conn));
        FlushLatch initialFlush(&conn);

        QQmlApplicationEngine engine;
        QQuickWindow *window = loadMainQml(engine, &conn);
        QVERIFY2(window, "Main.qml failed to load");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(waitForAttach(&conn));
        QVERIFY(initialFlush.wait());

        auto *grid = window->findChild<GridItem *>();
        auto *icon = window->findChild<QQuickItem *>(QStringLiteral("chatIcon"));
        auto *input = window->findChild<QQuickItem *>(QStringLiteral("chatInput"));
        auto *panel = window->findChild<QQuickItem *>(QStringLiteral("chatPanel"));
        auto *shell = window->findChild<QQuickItem *>(QStringLiteral("shell"));
        auto *toggle = window->findChild<QQuickItem *>(QStringLiteral("chatToggle"));
        QVERIFY(grid && icon && input && panel && shell && toggle);
        auto *metrics = shell->property("metrics").value<QObject *>();
        QVERIFY(metrics);
        QCOMPARE(metrics->property("grid").value<QObject *>(), grid);
        QCOMPARE(panel->property("metrics").value<QObject *>(), metrics);
        QCOMPARE(toggle->property("metrics").value<QObject *>(), metrics);

        const QPoint toggleCenter =
            toggle->mapToScene(QPointF(toggle->width() / 2, toggle->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, {}, toggleCenter);
        QVERIFY(waitUntil([&] { return input->hasActiveFocus(); }, 3000));

        QSignalSpy fontSpy(grid, &GridItem::fontChanged);
        QSignalSpy guifontSpy(&conn, &NvimConnector::guifontChanged);
        QSignalSpy paintedSpy(icon, SIGNAL(painted()));
        QVERIFY(paintedSpy.isValid());
        for(const QString &background: backgrounds) {
            for(qreal size: fontSizes) {
                for(int linespace: lineSpaces) {
                    const QString expectedFont = QStringLiteral("Cascadia Code:h%1").arg(size);
                    const bool fontChanges = conn.guifont() != expectedFont;
                    fontSpy.clear();
                    guifontSpy.clear();
                    paintedSpy.clear();
                    conn.command(
                        QStringLiteral("set background=%1 guifont=Cascadia\\ Code:h%2 linespace=%3")
                            .arg(background)
                            .arg(size)
                            .arg(linespace));
                    QVERIFY(waitUntil([&] {
                        return conn.guifont() == expectedFont && conn.linespace() == linespace &&
                               grid->fontSize() == size && !fontSpy.isEmpty();
                    }, 5000));
                    if(fontChanges) QVERIFY(!guifontSpy.isEmpty());
                    QVERIFY(waitUntil([&] { return !paintedSpy.isEmpty(); }, 3000));
                    QVERIFY(input->hasActiveFocus());
                    QCOMPARE(conn.guifontFamily(), QStringLiteral("Cascadia Code"));
                    QCOMPARE(conn.guifontSize(), size);
                    const auto actualBackground = evalSync(conn, QStringLiteral("&background"));
                    QVERIFY(actualBackground);
                    QCOMPARE(actualBackground->toString(), background);

                    const QFont inputFont = input->property("font").value<QFont>();
                    const QFontMetricsF fm(inputFont);
                    QCOMPARE(inputFont, grid->textFont());
                    QCOMPARE(metrics->property("textFont").value<QFont>(), grid->textFont());
                    QCOMPARE(metrics->property("cellBaseline").toReal(), grid->baseline());
                    QCOMPARE(metrics->property("cellWidth").toReal(), grid->cellWidth());
                    QCOMPARE(metrics->property("rowHeight").toReal(), grid->cellHeight());
                    QCOMPARE(fm.horizontalAdvance(QLatin1Char('M')), grid->cellWidth());
                    QCOMPARE(input->property("padding").toReal(), 4.0);
                    QCOMPARE(input->parentItem()->property("radius").toReal(), 4.0);
                    QCOMPARE(toggle->property("cornerRadius").toReal(), 4.0);
                    QCOMPARE(toggle->property("padding").toReal(), 4.0);
                    QCOMPARE(icon->property("cornerRadius").toReal(), 4.0);
                    QCOMPARE(icon->property("padding").toReal(), 4.0);
                    QCOMPARE(icon->position(), QPointF(0, 0));
                    QCOMPARE(icon->size(), toggle->size());
                    QCOMPARE(input->height() - 2 * input->property("padding").toReal(),
                             grid->cellHeight());
                    QCOMPARE(toggle->height() - 2 * toggle->property("padding").toReal(),
                             grid->cellHeight());
                    QCOMPARE(toggle->width(), toggle->height());
                    QVERIFY(grid->cellWidth() > 0 && grid->cellHeight() > 0);

                    QVERIFY(input->setProperty("text", inkText));
                    QTest::keyClick(window, Qt::Key_End);
                    const QRectF ink =
                        fm.tightBoundingRect(inkText).translated(0, input->baselineOffset());
                    const QRectF cursor = input->property("cursorRectangle").toRectF();
                    QVERIFY2(ink.top() >= 0 && ink.bottom() <= input->height(),
                             qPrintable(QStringLiteral("Ink %1..%2 exceeds input height %3")
                                            .arg(ink.top())
                                            .arg(ink.bottom())
                                            .arg(input->height())));
                    QVERIFY(cursor.top() >= 0 && cursor.bottom() <= input->height());

                    QVERIFY(input->setProperty("text", QStringLiteral("M")));
                    QTest::keyClick(window, Qt::Key_Home);
                    const qreal startX = input->property("cursorRectangle").toRectF().x();
                    QTest::keyClick(window, Qt::Key_End);
                    QCOMPARE(input->property("cursorRectangle").toRectF().x() - startX,
                             grid->cellWidth());

                    QVERIFY(input->setProperty("text", inkText.repeated(20)));
                    QVERIFY(input->property("contentWidth").toReal() > input->width());
                    for(Qt::Key key: { Qt::Key_Home, Qt::Key_End }) {
                        QTest::keyClick(window, key);
                        const QRectF visibleCursor = input->property("cursorRectangle").toRectF();
                        QVERIFY(visibleCursor.left() >= 0 &&
                                visibleCursor.right() <= input->width());
                        QVERIFY(visibleCursor.top() >= 0 &&
                                visibleCursor.bottom() <= input->height());
                    }

                    const auto grab = icon->grabToImage();
                    QVERIFY(grab);
                    QVERIFY(waitUntil([&] { return !grab->image().isNull(); }, 3000));
                    const QImage image = grab->image();
                    const QRect bounds = paintedBounds(image);
                    QVERIFY2(!bounds.isEmpty(), "The chat icon has no painted ink");
                    QVERIFY2(bounds.left() > 0 && bounds.top() > 0 &&
                                 bounds.right() < image.width() - 1 &&
                                 bounds.bottom() < image.height() - 1,
                             qPrintable(
                                 QStringLiteral("Icon ink %1,%2..%3,%4 reaches texture edge %5x%6")
                                     .arg(bounds.left())
                                     .arg(bounds.top())
                                     .arg(bounds.right())
                                     .arg(bounds.bottom())
                                     .arg(image.width())
                                     .arg(image.height())));
                }
            }
        }
    }

    void gridDetachmentDoesNotRequestResize() {
        NvimConnector conn;
        QQuickWindow window;
        GridItem grid;
        grid.setConnector(&conn);
        grid.setSize(QSizeF(800, 600));
        grid.setParentItem(window.contentItem());
        conn.resizeCoalescer()->flushNow();

        const qreal cellHeight = grid.cellHeight();
        const qreal cellWidth = grid.cellWidth();
        QSignalSpy fontSpy(&grid, &GridItem::fontChanged);
        QSignalSpy resizeSpy(conn.resizeCoalescer(), &ResizeCoalescer::resizeRequested);
        grid.setParentItem(nullptr);
        conn.resizeCoalescer()->flushNow();
        QCoreApplication::processEvents();
        QCOMPARE(fontSpy.count(), 0);
        QCOMPARE(resizeSpy.count(), 0);
        QCOMPARE(grid.cellHeight(), cellHeight);
        QCOMPARE(grid.cellWidth(), cellWidth);

        grid.setParentItem(window.contentItem());
        QVERIFY(!fontSpy.isEmpty());
        QCOMPARE(grid.cellHeight(), cellHeight);
        QCOMPARE(grid.cellWidth(), cellWidth);
        grid.setParentItem(nullptr);
    }
};

QTEST_MAIN(TestRuntimeSetOptions)
#include "test_runtime_set_options.moc"
