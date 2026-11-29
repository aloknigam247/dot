#pragma once

#include "ChatBackend.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>

namespace dot::test {

inline QJsonObject bridgeCommand(const char *operation, const QString &text = {}) {
    return { { QStringLiteral("op"), QString::fromLatin1(operation) },
             { QStringLiteral("text"), text } };
}

// Scripts support/fake_copilot_bridge.cpp and reads its JSONL log.
class FakeBridgeFixture {
public:
    QTemporaryDir dir;

    QJsonArray entries(const QString &key) const {
        QJsonArray result;
        QFile log(dir.filePath(QStringLiteral("log.jsonl")));
        if(!log.open(QIODevice::ReadOnly)) return result;
        while(!log.atEnd()) {
            const auto entry = QJsonDocument::fromJson(log.readLine()).object();
            if(entry.contains(key)) result.append(entry.value(key));
        }
        return result;
    }

    static QJsonObject gate(const QString &name = QStringLiteral("gate")) {
        return { { QStringLiteral("op"), QStringLiteral("gate") },
                 { QStringLiteral("path"), name } };
    }

    bool prepare(ChatBackend &backend, QJsonArray commands) {
        if(!dir.isValid()) return false;
        commands.append(bridgeCommand("drain"));
        QFile script(dir.filePath(QStringLiteral("script.json")));
        if(!script.open(QIODevice::WriteOnly)) return false;
        const auto bytes = QJsonDocument(commands).toJson(QJsonDocument::Compact);
        if(script.write(bytes) != bytes.size()) return false;
        backend.setBridgeProgram(QStringLiteral(DOT_FAKE_BRIDGE_PATH));
        qputenv("DOT_FAKE_BRIDGE_LOG",
                QFile::encodeName(dir.filePath(QStringLiteral("log.jsonl"))));
        qputenv("DOT_FAKE_BRIDGE_SCRIPT", QFile::encodeName(script.fileName()));
        return true;
    }

    bool release(const QString &name = QStringLiteral("gate")) const {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly);
    }

    QString requestId(qsizetype index = 0) const {
        return entries(QStringLiteral("request"))
            .at(index)
            .toObject()
            .value(QStringLiteral("request_id"))
            .toString();
    }
};

} // namespace dot::test
