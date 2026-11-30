#ifndef CHATBACKEND_H
#define CHATBACKEND_H

#include "BridgeProtocol.h"
#include "ChatModel.h"
#include "DotMacros.h"

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <qqmlregistration.h>
#include <QTimer>

namespace dot {

class ChatBackend : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(ChatModel *model READ model WRITE setModel NOTIFY modelChanged)

public:
    explicit ChatBackend(QObject *parent = nullptr);
    ~ChatBackend() override;
    DOT_DISABLE_COPY_MOVE(ChatBackend)

    ChatModel *model() const { return m_model; }

    void setAcceptTimeoutMs(int milliseconds) { m_acceptTimeoutMs = milliseconds; }
    void setBridgeProgram(const QString &program) { m_bridgeProgram = program; }
    void setModel(ChatModel *model);
    void setReadyTimeoutMs(int milliseconds) { m_readyTimeoutMs = milliseconds; }
    void setRetireTimeoutMs(int milliseconds) { m_retireTimeoutMs = milliseconds; }

    Q_INVOKABLE bool send(const QString &prompt);

signals:
    void modelChanged();
    void sendAccepted();
    void sendFailed();

private:
    enum class State {
        Active,
        AwaitingAcceptance,
        Failed,
        Idle,
        Ready,
        Starting,
    };

    void appendRow(const QString &text);
    void clearActiveTurn();
    void closeJob();
    void consume(const BridgeRecord &record);
    void drainStderr();
    void drainStdout();
    void failConnection(const QString &reason);
    void settlePending(bool accepted);
    void startBridge();
    void stopProcessTree();
    void writeRequest();

    int m_acceptTimeoutMs = 30000;
    QString m_activeRequestId;
    QString m_activeTurnId;
    QString m_bridgeProgram;
    QTimer m_deadline;
#ifdef Q_OS_WIN
    void *m_job = nullptr;
#endif
    QPointer<ChatModel> m_model;
    QString m_pendingRequestId;
    QProcess *m_process = nullptr;
    // The bridge bounds each startup step itself; this only catches a hung bridge.
    int m_readyTimeoutMs = 300000;
    quint64 m_requestCounter = 0;
    QByteArray m_requestLine;
    int m_retireTimeoutMs = 10000;
    State m_state = State::Idle;
    QByteArray m_stderrTail;
};

} // namespace dot

#endif
