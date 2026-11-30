#include "ChatBackend.h"

#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace dot {

ChatBackend::ChatBackend(QObject *parent) : QObject(parent) {
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if(m_state == State::Failed) {
            stopProcessTree();
        } else {
            failConnection(
                m_state == State::Starting
                    ? tr("Bridge startup timed out after %1 ms; the prompt was not sent.")
                          .arg(m_deadline.interval())
                    : tr("Bridge acceptance timed out after %1 ms; delivery is uncertain.")
                          .arg(m_deadline.interval()));
        }
    });
}

ChatBackend::~ChatBackend() {
    m_deadline.stop();
    if(!m_process) return;
    m_process->disconnect(this);
    m_process->closeWriteChannel();
    if(m_process->state() != QProcess::NotRunning) m_process->waitForFinished(500);
    stopProcessTree();
    if(m_process->state() != QProcess::NotRunning) m_process->waitForFinished(500);
}

void ChatBackend::setModel(ChatModel *model) {
    if(m_model == model) return;
    if(m_model) disconnect(m_model, &QObject::destroyed, this, nullptr);
    m_model = model;
    if(m_model) connect(m_model, &QObject::destroyed, this, &ChatBackend::modelChanged);
    emit modelChanged();
}

bool ChatBackend::send(const QString &prompt) {
    if(prompt.isEmpty()) return false;
    if(!m_model) {
        qWarning("ChatBackend: cannot send without a transcript model");
        return false;
    }
    if(m_state != State::Idle && m_state != State::Ready) {
        appendRow(m_state == State::Failed
                      ? tr("dot: Bridge connection is closed; restart dot to send again.")
                      : tr("dot: A send or turn is already in progress; restart dot if it never "
                           "ends."));
        return false;
    }

    m_pendingRequestId = QString::number(++m_requestCounter);
    m_requestLine = QJsonDocument(QJsonObject{
                                      { QStringLiteral("prompt"), prompt },
                                      { QStringLiteral("request_id"), m_pendingRequestId },
                                      { QStringLiteral("type"), QStringLiteral("send") },
                                  })
                        .toJson(QJsonDocument::Compact) +
                    '\n';
    if(m_state == State::Idle) {
        m_state = State::Starting;
        m_process = new QProcess(this);
        QTimer::singleShot(0, this, &ChatBackend::startBridge);
    } else {
        m_state = State::AwaitingAcceptance;
        QTimer::singleShot(0, this, &ChatBackend::writeRequest);
    }
    return true;
}

void ChatBackend::appendRow(const QString &text) {
    if(m_model) m_model->appendBlock(QStringLiteral("system"), text);
    else qWarning().noquote() << "ChatBackend: no transcript model:" << text;
}

void ChatBackend::clearActiveTurn() {
    m_activeRequestId.clear();
    m_activeTurnId.clear();
}

void ChatBackend::closeJob() {
#ifdef Q_OS_WIN
    if(!m_job) return;
    if(!CloseHandle(m_job)) qWarning() << "ChatBackend: CloseHandle(job) failed:" << GetLastError();
    m_job = nullptr;
#endif
}

void ChatBackend::consume(const BridgeRecord &record) {
    appendRow(record.rowText);
    const auto pending =
        m_state == State::AwaitingAcceptance && record.requestId == m_pendingRequestId;
    const auto starting = m_state == State::Starting;
    const auto mismatch = [this] {
        failConnection(tr("Bridge reply does not match the pending request or active turn."));
    };
    const auto unexpected = [this] {
        failConnection(tr("Bridge record arrived out of sequence."));
    };
    switch(record.kind) {
        case BridgeRecord::Kind::CancelReply:
            unexpected();
            break;
        case BridgeRecord::Kind::Error:
            failConnection(starting ? tr("Bridge startup failed.")
                                    : tr("Bridge reported a fatal error."));
            break;
        case BridgeRecord::Kind::IncompatibleReady:
            if(starting) failConnection(tr("Unsupported or missing bridge protocol version."));
            else unexpected();
            break;
        case BridgeRecord::Kind::Item:
            if(starting) unexpected();
            break;
        case BridgeRecord::Kind::Malformed:
            failConnection(tr("Malformed bridge output."));
            break;
        case BridgeRecord::Kind::Other:
            break;
        case BridgeRecord::Kind::Ready:
            if(starting) {
                m_state = State::AwaitingAcceptance;
                writeRequest();
            } else {
                unexpected();
            }
            break;
        case BridgeRecord::Kind::SendAccepted:
            if(pending) {
                m_state = State::Active;
                m_activeRequestId = record.requestId;
                m_activeTurnId = record.turnId;
                settlePending(true);
            } else {
                mismatch();
            }
            break;
        case BridgeRecord::Kind::SendRejected:
            if(pending) failConnection(tr("Bridge cannot accept more prompts."));
            else mismatch();
            break;
        case BridgeRecord::Kind::TurnEnded:
            if(record.requestId == m_activeRequestId && record.turnId == m_activeTurnId) {
                m_state = State::Ready;
                clearActiveTurn();
            } else {
                mismatch();
            }
            break;
    }
}

void ChatBackend::drainStderr() {
    m_stderrTail.append(m_process->readAllStandardError());
    if(m_stderrTail.size() > 4096) m_stderrTail.remove(0, m_stderrTail.size() - 4096);
}

void ChatBackend::drainStdout() {
    while(m_state != State::Failed && m_process->canReadLine())
        consume(BridgeRecord::parse(m_process->readLine().chopped(1)));
    if(m_state == State::Failed) m_process->readAllStandardOutput();
}

void ChatBackend::failConnection(const QString &reason) {
    if(m_state == State::Failed) return;
    m_state = State::Failed;
    m_deadline.stop();
    drainStderr();
    auto tail = QString::fromUtf8(m_stderrTail);
    while(!tail.isEmpty() && tail.back().isSpace()) tail.chop(1);
    appendRow(QStringLiteral("dot: ") + reason +
              (tail.isEmpty() ? QString() : QStringLiteral("\n") + tail));
    settlePending(false);
    clearActiveTurn();
    if(m_process->state() != QProcess::NotRunning) {
        m_process->closeWriteChannel();
        m_deadline.start(m_retireTimeoutMs);
    } else {
        closeJob();
    }
}

void ChatBackend::settlePending(bool accepted) {
    if(m_pendingRequestId.isEmpty()) return;
    m_deadline.stop();
    m_pendingRequestId.clear();
    m_requestLine.clear();
    if(accepted) emit sendAccepted();
    else emit sendFailed();
}

void ChatBackend::startBridge() {
    connect(m_process, &QProcess::readyReadStandardError, this, &ChatBackend::drainStderr);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &ChatBackend::drainStdout);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        // finished drains both channels before reporting a crashed process.
        if(error != QProcess::Crashed)
            failConnection(tr("Bridge process error: %1").arg(m_process->errorString()));
    });
    connect(m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus) {
        drainStdout();
        drainStderr();
        const auto partial = m_process->readAllStandardOutput();
        if(!partial.isEmpty()) appendRow(QString::fromUtf8(partial));
        failConnection((partial.isEmpty() ? tr("Bridge exited with code %1.")
                                          : tr("Bridge exited with code %1 mid-record."))
                           .arg(exitCode));
        m_deadline.stop();
        closeJob();
    });
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    m_process->setProgram(m_bridgeProgram.isEmpty()
                              ? QDir(QCoreApplication::applicationDirPath())
                                    .filePath(
#ifdef Q_OS_WIN
                                        QStringLiteral("dot_copilot_bridge.exe"))
#else
                                        QStringLiteral("dot_copilot_bridge"))
#endif
                              : m_bridgeProgram);

#ifdef Q_OS_WIN
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    SIZE_T size = 0;
    STARTUPINFOEXW startup{};
    m_job = CreateJobObjectW(nullptr, nullptr);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!m_job || !SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits,
                                          sizeof(limits))) {
        // no-cover:start - Windows API failure cannot be induced safely.
        failConnection(tr("Cannot create bridge process job: %1.").arg(GetLastError()));
        return;
        // no-cover:end
    }
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if(size == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        // no-cover:start - Windows API failure cannot be induced safely.
        failConnection(tr("Cannot size bridge process attributes: %1.").arg(GetLastError()));
        return;
        // no-cover:end
    }
    std::vector<std::byte> storage(size);
    // The Windows API exposes a variable-sized opaque attribute list.
    void *buffer = storage.data();
    auto *attributes = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer);
    if(!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        // no-cover:start - Windows API failure cannot be induced safely.
        failConnection(tr("Cannot initialize bridge process attributes: %1.").arg(GetLastError()));
        return;
        // no-cover:end
    }
    if(!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                  static_cast<void *>(&m_job), sizeof(m_job), nullptr, nullptr)) {
        // no-cover:start - Windows API failure cannot be induced safely.
        const auto error = GetLastError();
        DeleteProcThreadAttributeList(attributes);
        failConnection(tr("Cannot assign bridge process job: %1.").arg(error));
        return;
        // no-cover:end
    }
    m_process->setCreateProcessArgumentsModifier(
        [&startup, attributes](QProcess::CreateProcessArguments *args) {
        startup.StartupInfo = *args->startupInfo;
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = attributes;
        args->startupInfo = &startup.StartupInfo;
        args->flags |= EXTENDED_STARTUPINFO_PRESENT;
    });
#endif
    m_deadline.start(m_readyTimeoutMs);
    m_process->start();
#ifdef Q_OS_WIN
    m_process->setCreateProcessArgumentsModifier({});
    DeleteProcThreadAttributeList(attributes);
#endif
}

void ChatBackend::stopProcessTree() {
    closeJob();
#ifndef Q_OS_WIN
    if(m_process->state() != QProcess::NotRunning) m_process->kill();
#endif
}

void ChatBackend::writeRequest() {
    if(m_state != State::AwaitingAcceptance) return;
    m_deadline.stop();
    const auto line = std::exchange(m_requestLine, {});
    if(m_process->write(line) != line.size()) {
        failConnection(tr("Cannot write prompt to the bridge; delivery is uncertain."));
        return;
    }
    m_deadline.start(m_acceptTimeoutMs);
}

} // namespace dot
