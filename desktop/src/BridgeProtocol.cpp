#include "BridgeProtocol.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace dot {

BridgeRecord BridgeRecord::parse(QByteArrayView line) {
    BridgeRecord record;
    record.rowText = QString::fromUtf8(line);
    const auto document = QJsonDocument::fromJson(QByteArray(line.data(), line.size()));
    if(!document.isObject()) return record;
    const auto object = document.object();
    const auto type = object.value(QStringLiteral("type"));
    if(!type.isString()) return record;

    record.requestId = object.value(QStringLiteral("request_id")).toString();
    record.turnId = object.value(QStringLiteral("turn_id")).toString();
    const auto name = type.toString();
    if(name == QStringLiteral("cancel_acknowledged") || name == QStringLiteral("cancel_rejected")) {
        record.kind = Kind::CancelReply;
    } else if(name == QStringLiteral("error")) {
        record.kind = Kind::Error;
    } else if(name == QStringLiteral("item")) {
        const auto item = object.value(QStringLiteral("item"));
        if(!item.isString()) return record;
        record.kind = Kind::Item;
        record.rowText = item.toString();
    } else if(name == QStringLiteral("ready")) {
        const auto protocol = object.value(QStringLiteral("protocol"));
        record.kind = protocol.isDouble() && protocol.toDouble() == 1.0 ? Kind::Ready
                                                                        : Kind::IncompatibleReady;
    } else if(name == QStringLiteral("send_accepted")) {
        if(record.requestId.isEmpty() || record.turnId.isEmpty()) return record;
        record.kind = Kind::SendAccepted;
    } else if(name == QStringLiteral("send_rejected")) {
        if(record.requestId.isEmpty()) return record;
        record.kind = Kind::SendRejected;
    } else if(name == QStringLiteral("turn_ended")) {
        if(record.requestId.isEmpty() || record.turnId.isEmpty()) return record;
        record.kind = Kind::TurnEnded;
    } else {
        record.kind = Kind::Other;
    }
    return record;
}

} // namespace dot
