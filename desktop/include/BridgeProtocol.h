#ifndef BRIDGEPROTOCOL_H
#define BRIDGEPROTOCOL_H

#include <QByteArray>
#include <QString>

namespace dot {

struct BridgeRecord {
    enum class Kind {
        CancelReply,
        Error,
        IncompatibleReady,
        Item,
        Malformed,
        Other,
        Ready,
        SendAccepted,
        SendRejected,
        TurnEnded,
    };

    Kind kind = Kind::Malformed;
    QString requestId;
    QString rowText;
    QString turnId;

    static BridgeRecord parse(const QByteArray &line);
};

} // namespace dot

#endif
