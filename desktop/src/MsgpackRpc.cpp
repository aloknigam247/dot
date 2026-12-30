#include "MsgpackRpc.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <QDebug>
#include <QMetaMethod>

namespace dot {

constexpr int kMsgTypeRequest = 0;
constexpr int kMsgTypeResponse = 1;
constexpr int kMsgTypeNotification = 2;
constexpr std::size_t kReadChunk = std::size_t{ 64 } * 1024;

// A listen_addr is TCP when it ends in `:<port>` and the host part carries no
// path separators (which would mark it as a pipe / filesystem socket instead).
static bool looksLikeTcpAddress(const QString &addr) {
    const qsizetype colon = addr.lastIndexOf(QLatin1Char(':'));
    if(colon <= 0 || colon == addr.size() - 1) return false;

    bool ok = false;
    addr.mid(colon + 1).toUShort(&ok);
    if(!ok) return false;

    const QStringView host = QStringView(addr).left(colon);
    return !host.contains(QLatin1Char('/')) && !host.contains(QLatin1Char('\\'));
}

QString canonicalizePipeAddress(const QString &addr) {
    // nvim reports the Windows pipe as `//./pipe/<name>`; QLocalSocket expects the
    // native `\\.\pipe\<name>`. Normalise both slash conventions of that prefix.
    static const QString kForward = QStringLiteral("//./pipe/");
    static const QString kNative = QStringLiteral("\\\\.\\pipe\\");
    if(addr.startsWith(kForward, Qt::CaseInsensitive)) {
        return kNative + addr.mid(kForward.size());
    }
    return addr;
}

MsgpackRpc::MsgpackRpc(QObject *parent) :
    QObject(parent), m_unpacker(nullptr, nullptr, kReadChunk) {
    qRegisterMetaType<dot::RpcRequest>();
}

// NOLINTNEXTLINE(bugprone-exception-escape): Qt/msgpack teardown does not throw in practice.
MsgpackRpc::~MsgpackRpc() {
    if(m_process && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(1000);
    } else if(isRunning()) {
        // Socket transport (post-restart): the embedded QProcess is gone, so kill()
        // can't reap the server. Ask it to quit so it doesn't linger orphaned.
        shutdownAndWait(1000);
    }
}

bool MsgpackRpc::startEmbeddedNvim(const QString &nvimExe, const QStringList &extraArgs) {
    m_startError.clear();
    if(m_process) {
        m_startError = QStringLiteral("Neovim process already exists");
        emit error(m_startError);
        return false;
    }

    m_process = std::make_unique<QProcess>(this);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    QStringList args;
    // Announce ourselves to init.vim *before* it is sourced so users can do
    // `if exists("g:dot")` at the top level — same pattern neovide uses with
    // its `--cmd "let g:neovide = v:true"`. The value v:true (not 1) matches
    // neovide so consumers can compare identically.
    args << QStringLiteral("--cmd") << QStringLiteral("let g:dot = v:true");
    args << QStringLiteral("--embed");
    args.append(extraArgs);

    connect(m_process.get(), &QProcess::readyReadStandardOutput, this,
            &MsgpackRpc::onReadyReadProcess);
    connect(m_process.get(), &QProcess::errorOccurred, this, &MsgpackRpc::onProcessError);
    connect(m_process.get(), QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            &MsgpackRpc::onProcessFinished);

    m_process->start(nvimExe, args);
    if(!m_process->waitForStarted(5000)) {
        m_startError = m_process->errorString();
        emit error(QStringLiteral("nvim failed to start: %1").arg(m_startError));
        m_process = nullptr;
        return false;
    }
    m_io = m_process.get();
    return true;
}

void MsgpackRpc::connectToAddress(const QString &listenAddr) {
    // Switching transports: no callback from the old channel is valid any more, and
    // the unpacker arena may hold a partial old-server frame.
    failAllPending(QStringLiteral("transport switched (restart)"));
    retireCurrentTransport();
    m_unpacker.reset();

    const quint64 gen = m_generation;
    if(looksLikeTcpAddress(listenAddr)) {
        m_tcpSocket = std::make_unique<QTcpSocket>(this);
        m_io = m_tcpSocket.get();
        QTcpSocket *sock = m_tcpSocket.get();

        connect(sock, &QIODevice::readyRead, this, [this, gen, sock] {
            if(gen == m_generation) feed(sock->readAll());
        });
        connect(sock, &QAbstractSocket::connected, this, [this, gen] {
            if(gen == m_generation) emit connected();
        });
        connect(sock, &QAbstractSocket::disconnected, this, [this, gen] {
            if(gen == m_generation) emit transportClosed();
        });
        connect(sock, &QAbstractSocket::errorOccurred, this,
                [this, gen, sock](QAbstractSocket::SocketError) {
            if(gen == m_generation) emit transportError(sock->errorString());
        });

        const qsizetype colon = listenAddr.lastIndexOf(QLatin1Char(':'));
        sock->connectToHost(listenAddr.left(colon), listenAddr.mid(colon + 1).toUShort());
    } else {
        m_localSocket = std::make_unique<QLocalSocket>(this);
        m_io = m_localSocket.get();
        QLocalSocket *sock = m_localSocket.get();

        connect(sock, &QIODevice::readyRead, this, [this, gen, sock] {
            if(gen == m_generation) feed(sock->readAll());
        });
        connect(sock, &QLocalSocket::connected, this, [this, gen] {
            if(gen == m_generation) emit connected();
        });
        connect(sock, &QLocalSocket::disconnected, this, [this, gen] {
            if(gen == m_generation) emit transportClosed();
        });
        connect(sock, &QLocalSocket::errorOccurred, this,
                [this, gen, sock](QLocalSocket::LocalSocketError) {
            if(gen == m_generation) emit transportError(sock->errorString());
        });

        sock->connectToServer(canonicalizePipeAddress(listenAddr));
    }
}

void MsgpackRpc::retireCurrentTransport() {
    // Bump the generation first so any already-queued signal from the outgoing
    // device is dropped by the gen-guarded lambdas. Detach from `this`, then defer
    // deletion — we may be inside the outgoing device's own finished/EOF slot.
    ++m_generation;
    m_incoming.clear();
    m_io = nullptr;

    if(m_process) {
        m_process->disconnect(this);
        m_process.release()->deleteLater();
    }
    if(m_localSocket) {
        m_localSocket->disconnect(this);
        m_localSocket.release()->deleteLater();
    }
    if(m_tcpSocket) {
        m_tcpSocket->disconnect(this);
        m_tcpSocket.release()->deleteLater();
    }
}

bool MsgpackRpc::isRunning() const {
    if(m_process) return m_process->state() == QProcess::Running;
    if(m_localSocket) return m_localSocket->state() == QLocalSocket::ConnectedState;
    if(m_tcpSocket) return m_tcpSocket->state() == QAbstractSocket::ConnectedState;
    return false;
}

void MsgpackRpc::shutdownAndWait(int timeoutMs) {
    if(!isRunning()) return;
    notify(QStringLiteral("nvim_command"), [](msgpack::packer<msgpack::sbuffer> &pk) {
        pk.pack_array(1);
        pk.pack(std::string("qa!"));
    });
    if(m_io) m_io->waitForBytesWritten(timeoutMs);
    if(m_localSocket) m_localSocket->waitForDisconnected(timeoutMs);
    else if(m_tcpSocket) m_tcpSocket->waitForDisconnected(timeoutMs);
    else if(m_process) m_process->waitForFinished(timeoutMs);
}

void MsgpackRpc::request(const QString &method, const PackFn &packArgs, const RpcCallback &cb) {
    if(!isRunning()) {
        if(cb) cb(std::unexpected(RpcError{ -1, QStringLiteral("nvim not running") }));
        return;
    }

    const uint32_t messageId = m_nextMsgId++;
    if(cb) m_pending.insert(messageId, cb);

    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(&buffer);
    packer.pack_array(4);
    packer.pack(kMsgTypeRequest);
    packer.pack(messageId);
    packer.pack(method.toStdString());
    if(packArgs) packArgs(packer);
    else packer.pack_array(0);
    writeMessage(buffer);
}

void MsgpackRpc::notify(const QString &method, const PackFn &packArgs) {
    if(!isRunning()) return;

    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(&buffer);
    packer.pack_array(3);
    packer.pack(kMsgTypeNotification);
    packer.pack(method.toStdString());
    if(packArgs) packArgs(packer);
    else packer.pack_array(0);
    writeMessage(buffer);
}

bool MsgpackRpc::reply(const RpcReplyToken &token, const PackFn &packResult) {
    return queueReply(token, packResult, nullptr);
}

bool MsgpackRpc::replyError(const RpcReplyToken &token, const RpcError &error) {
    return queueReply(token, {}, &error);
}

bool MsgpackRpc::queueReply(const RpcReplyToken &token, const PackFn &packResult,
                            const RpcError *error) {
    if(token.generation != m_generation || !isRunning()) return false;

    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(&buffer);
    packer.pack_array(4);
    packer.pack(kMsgTypeResponse);
    packer.pack(token.id);
    if(error) {
        packer.pack_array(2);
        packer.pack(error->code);
        packer.pack(error->message.toStdString());
        packer.pack_nil();
    } else {
        packer.pack_nil();
        if(packResult) packResult(packer);
        else packer.pack_nil();
    }

    if(token.generation != m_generation || !isRunning()) return false;
    auto *const pending = std::ranges::find(m_incoming, token, &PendingReply::token);
    if(pending == m_incoming.end() || !pending->bytes.isEmpty()) {
        emit this->error(QStringLiteral("Unknown or already-replied RPC request"));
        return false;
    }
    pending->bytes = QByteArray(buffer.data(), static_cast<qsizetype>(buffer.size()));

    // Complete nested calls before returning an already-finished parent.
    while(!m_incoming.isEmpty() && !m_incoming.last().bytes.isEmpty()) {
        if(token.generation != m_generation || !isRunning()) return false;
        const QByteArray bytes = std::move(m_incoming.last().bytes);
        m_incoming.removeLast();
        if(!m_io || m_io->write(bytes) != bytes.size()) {
            emit this->error(QStringLiteral("Could not write the RPC reply"));
            return false;
        }
    }
    return true;
}

void MsgpackRpc::writeMessage(const msgpack::sbuffer &buf) {
    if(m_io) m_io->write(buf.data(), static_cast<qint64>(buf.size()));
}

void MsgpackRpc::failAllPending(const QString &message) {
    QHash<uint32_t, RpcCallback> pending = std::move(m_pending);
    m_pending.clear();
    for(auto it = pending.begin(); it != pending.end(); ++it) {
        if(it.value()) it.value()(std::unexpected(RpcError{ -1, message }));
    }
}

void MsgpackRpc::onReadyReadProcess() {
    if(m_process) feed(m_process->readAllStandardOutput());
}

void MsgpackRpc::feed(const QByteArray &data) {
    if(data.isEmpty()) return;

    m_unpacker.reserve_buffer(data.size());
    std::memcpy(m_unpacker.buffer(), data.constData(), data.size());
    m_unpacker.buffer_consumed(data.size());

    msgpack::object_handle handle;
    while(m_unpacker.next(handle)) {
        auto shared = std::make_shared<msgpack::object_handle>(std::move(handle));
        dispatchUnpacked(std::move(shared));
    }
}

void MsgpackRpc::dispatchUnpacked(ObjectHandlePtr handle) {
    const msgpack::object &root = handle->get();
    if(root.type != msgpack::type::ARRAY || root.via.array.size < 2) {
        emit error(QStringLiteral("malformed msgpack message"));
        return;
    }

    const auto &fields = root.via.array;
    if(fields.ptr[0].type != msgpack::type::POSITIVE_INTEGER ||
       fields.ptr[0].via.u64 > kMsgTypeNotification) {
        emit error(QStringLiteral("invalid msgpack message type"));
        return;
    }
    const int type = static_cast<int>(fields.ptr[0].via.u64);

    if(type == kMsgTypeRequest) {
        if(fields.size != 4 || fields.ptr[1].type != msgpack::type::POSITIVE_INTEGER ||
           fields.ptr[1].via.u64 > std::numeric_limits<quint32>::max() ||
           fields.ptr[2].type != msgpack::type::STR || fields.ptr[3].type != msgpack::type::ARRAY) {
            emit error(QStringLiteral("malformed msgpack request"));
            return;
        }

        const RpcReplyToken token{
            m_generation,
            static_cast<quint32>(fields.ptr[1].via.u64),
            m_nextReplySerial++,
        };
        const RpcRequest request{
            std::move(handle),
            QString::fromUtf8(fields.ptr[2].via.str.ptr, fields.ptr[2].via.str.size),
            token,
        };
        m_incoming.append(PendingReply{ {}, token });

        if(isSignalConnected(QMetaMethod::fromSignal(&MsgpackRpc::requestReceived))) {
            emit requestReceived(request);
        } else {
            replyError(
                token,
                RpcError{ -1, QStringLiteral("Unsupported RPC method: %1").arg(request.method) });
        }
        return;
    }

    if(type == kMsgTypeResponse && fields.size == 4) {
        const uint32_t messageId = fields.ptr[1].as<uint32_t>();
        const auto it = m_pending.find(messageId);
        if(it == m_pending.end()) return;

        const RpcCallback callback = it.value();
        m_pending.erase(it);

        const msgpack::object &errorValue = fields.ptr[2];
        if(!errorValue.is_nil()) {
            RpcError failure;
            if(errorValue.type == msgpack::type::ARRAY && errorValue.via.array.size >= 2) {
                failure.code = errorValue.via.array.ptr[0].as<int64_t>();
                failure.message =
                    QString::fromStdString(errorValue.via.array.ptr[1].as<std::string>());
            } else {
                failure.message = QStringLiteral("rpc error");
            }
            if(callback) callback(std::unexpected(std::move(failure)));
            return;
        }

        // Receiver consumes the result; whole message handle shares the same zone,
        // so passing it keeps fields.ptr[3] alive.
        if(callback) callback(handle);
        return;
    }

    if(type == kMsgTypeNotification && fields.size == 3) {
        QString method = QString::fromStdString(fields.ptr[1].as<std::string>());
        // The handle keeps the msgpack arena alive; Notification::params()
        // extracts the params object lazily on demand.
        emit notification(Notification{ std::move(method), std::move(handle) });
        return;
    }
}

void MsgpackRpc::onProcessError(QProcess::ProcessError err) {
    Q_UNUSED(err);
    if(!m_process) return;
    const QString message = m_process->errorString();
    if(m_process->state() == QProcess::NotRunning) m_startError = message;
    emit error(QStringLiteral("QProcess error: %1").arg(message));
}

void MsgpackRpc::onProcessFinished(int /*exitCode*/, QProcess::ExitStatus /*status*/) {
    // The embedded process channel closed. NvimConnector decides whether this is a
    // real quit (propagate disconnected) or a :restart handoff (reconnect to a
    // socket) — so we only report the low-level transport close here.
    emit transportClosed();
}

} // namespace dot
