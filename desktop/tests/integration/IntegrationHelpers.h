#pragma once

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QQuickItem>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QString>
#include <QtTest>
#include <QVariant>

#include <memory>
#include <optional>

#include "GridModel.h"
#include "NvimConnector.h"

namespace dot::test {

inline QQuickItem *findTextItem(QQuickItem *root, const QString &text) {
    if(root->inherits("QQuickText") && root->property("text").toString() == text) return root;
    const auto children = root->childItems();
    for(QQuickItem *child: children) {
        if(auto *item = findTextItem(child, text)) return item;
    }
    return nullptr;
}

inline QString locateNvim() {
    const QString path = QStandardPaths::findExecutable(QStringLiteral("nvim"));
    return path.isEmpty() ? QStringLiteral("nvim") : path;
}

// Starts nvim with --clean (no user config, no plugins, no shada) and -n (no
// swap files) plus any caller-supplied args. Using --clean isolates tests from the developer's
// init.vim / init.lua, so assertions like "row 0 starts with 'abc'" don't
// break on machines whose config adds `set number`, `set cmdheight=0`, etc.
// Tests that need specific nvim options should pass them explicitly via
// `--cmd 'set ...'` or `-u <path-to-test-config.lua>` in extraArgs.
inline bool startTestNvim(NvimConnector &conn, const QStringList &extraArgs = {}) {
    QStringList args;
    args.reserve(extraArgs.size() + 2);
    args << QStringLiteral("--clean") << QStringLiteral("-n");
    args += extraArgs;
    return conn.start(locateNvim(), args);
}

inline bool waitForFlush(NvimConnector *conn, int timeoutMs = 5000) {
    QSignalSpy spy(conn, &NvimConnector::flush);
    return spy.wait(timeoutMs);
}

// Latches any flush since construction. Arm it before attaching: the initial redraw's flush can
// be delivered while a test is still spinning the event loop for attach or window exposure, and
// nvim sends no further flush until something changes, so a waitForFlush() armed later can miss it.
class FlushLatch {
public:
    explicit FlushLatch(NvimConnector *conn) : m_spy(conn, &NvimConnector::flush) {}

    bool wait(int timeoutMs = 5000) { return !m_spy.isEmpty() || m_spy.wait(timeoutMs); }

private:
    QSignalSpy m_spy;
};

inline bool waitForAttach(NvimConnector *conn, int timeoutMs = 5000) {
    if(conn->attached()) return true;
    QSignalSpy spy(conn, &NvimConnector::attachedChanged);
    return spy.wait(timeoutMs) && conn->attached();
}

// Reads a global via nvim_get_var, spinning the event loop until the async
// callback fires. Returns nullopt on timeout or if the variable is unset.
inline std::optional<QVariant> getVarSync(NvimConnector &conn, const QString &name,
                                          int timeoutMs = 3000) {
    struct Reply {
        bool done = false;
        std::optional<QVariant> value;
    };

    const auto reply = std::make_shared<Reply>();
    conn.getVar(name, [reply](std::optional<QVariant> v) {
        reply->value = std::move(v);
        reply->done = true;
    });

    QElapsedTimer timer;
    timer.start();
    while(!reply->done && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return reply->value;
}

// Evaluates a vimscript expression by round-tripping it through a scratch global.
// Avoids a dedicated nvim_eval path on NvimConnector for test-only needs.
inline std::optional<QVariant> evalSync(NvimConnector &conn, const QString &expr,
                                        int timeoutMs = 3000) {
    conn.command(QStringLiteral("let g:__dot_eval = %1").arg(expr));
    return getVarSync(conn, QStringLiteral("__dot_eval"), timeoutMs);
}

} // namespace dot::test
