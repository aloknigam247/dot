#include "BridgeProtocol.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace dot {

BridgeRecord BridgeRecord::parse(const QByteArray &line) {
    BridgeRecord record;
    const auto object = QJsonDocument::fromJson(line).object();
    const auto type = object.value(QStringLiteral("type"));
    record.requestId = object.value(QStringLiteral("request_id")).toString();
    record.turnId = object.value(QStringLiteral("turn_id")).toString();
    const auto name = type.toString();
    if(name == QStringLiteral("cancel_acknowledged") || name == QStringLiteral("cancel_rejected")) {
        record.kind = Kind::CancelReply;
    } else if(name == QStringLiteral("error")) {
        record.kind = Kind::Error;
    } else if(name == QStringLiteral("item")) {
        const auto item = object.value(QStringLiteral("item")).toString();
        const auto source = object.value(QStringLiteral("source")).toString();
        if(!item.isEmpty() &&
           (source == QStringLiteral("lifecycle") || source == QStringLiteral("session"))) {
            record.kind = Kind::Item;
            record.rowText = item;
            return record;
        }
    } else if(name == QStringLiteral("ready")) {
        const auto protocol = object.value(QStringLiteral("protocol"));
        record.kind = protocol.isDouble() && protocol.toDouble() == 1.0 ? Kind::Ready
                                                                        : Kind::IncompatibleReady;
    } else if(name == QStringLiteral("send_accepted")) {
        if(!record.requestId.isEmpty() && !record.turnId.isEmpty())
            record.kind = Kind::SendAccepted;
    } else if(name == QStringLiteral("send_rejected")) {
        if(!record.requestId.isEmpty()) record.kind = Kind::SendRejected;
    } else if(name == QStringLiteral("turn_ended")) {
        const auto outcome = object.value(QStringLiteral("outcome")).toString();
        if(!record.requestId.isEmpty() && !record.turnId.isEmpty() &&
           (outcome == QStringLiteral("aborted") || outcome == QStringLiteral("completed") ||
            outcome == QStringLiteral("failed")))
            record.kind = Kind::TurnEnded;
    } else if(type.isString()) {
        record.kind = Kind::Other;
    }
    record.rowText = QString::fromUtf8(line);
    return record;
}

} // namespace dot
