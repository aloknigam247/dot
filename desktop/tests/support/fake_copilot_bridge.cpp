#include <cstdio>
#include <cstdlib>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QThread>

#ifdef Q_OS_WIN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if(app.arguments().contains(QStringLiteral("--wait"))) {
        for(;;) QThread::sleep(1);
    }
#ifdef Q_OS_WIN
    if(_setmode(_fileno(stdin), _O_BINARY) == -1 || _setmode(_fileno(stdout), _O_BINARY) == -1 ||
       _setmode(_fileno(stderr), _O_BINARY) == -1)
        return 2;
#endif
    QByteArray buffered;
    QStringList requestIds;
    const QDir bundle(QCoreApplication::applicationDirPath());
    QFile script(qEnvironmentVariable("DOT_FAKE_BRIDGE_SCRIPT",
                                      bundle.filePath(QStringLiteral("script.json"))));
    QFile log(
        qEnvironmentVariable("DOT_FAKE_BRIDGE_LOG", bundle.filePath(QStringLiteral("log.jsonl"))));
    if(!script.open(QIODevice::ReadOnly) || !log.open(QIODevice::WriteOnly | QIODevice::Append)) {
        qCritical("fake bridge: cannot open script or log");
        return 2;
    }
    const auto document = QJsonDocument::fromJson(script.readAll());
    if(!document.isArray()) {
        qCritical("fake bridge: script must be an array");
        return 2;
    }
    const auto record = [&log](const QJsonObject &entry) {
        const auto bytes = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
        if(log.write(bytes) != bytes.size() || !log.flush())
            qFatal("fake bridge: cannot write log");
    };
    const auto expand = [&requestIds](QString text) {
        for(qsizetype i = 0; i < requestIds.size(); ++i) {
            text.replace(QStringLiteral("{request_id_%1}").arg(i + 1), requestIds[i]);
        }
        return text.toUtf8();
    };
    const auto flush = [&buffered] {
        if(std::fwrite(buffered.constData(), 1, static_cast<size_t>(buffered.size()), stdout) !=
               static_cast<size_t>(buffered.size()) ||
           std::fflush(stdout) != 0) {
            qFatal("fake bridge: cannot write stdout");
        }
        buffered.clear();
    };
    const auto readLine = [] {
        QByteArray line;
        for(int c = std::getchar(); c != EOF; c = std::getchar()) {
            line.append(static_cast<char>(c));
            if(c == '\n') break;
        }
        if(std::ferror(stdin)) qFatal("fake bridge: stdin read failed");
        return line;
    };
    record({ { QStringLiteral("cwd"), QDir::currentPath() },
             { QStringLiteral("pid"), QCoreApplication::applicationPid() } });
    QProcess child;
    for(const auto &value: document.array()) {
        const auto command = value.toObject();
        const auto operation = command.value(QStringLiteral("op")).toString();
        if(operation == QStringLiteral("buffer")) {
            buffered.append(expand(command.value(QStringLiteral("text")).toString()));
        } else if(operation == QStringLiteral("crash")) {
#ifdef Q_OS_WIN
            TerminateProcess(GetCurrentProcess(), 0xC0000005);
#endif
            std::abort();
        } else if(operation == QStringLiteral("drain")) {
            qint64 count = 0;
            for(auto line = readLine(); !line.isEmpty(); line = readLine()) count += line.size();
            record({ { QStringLiteral("eof_bytes"), count } });
        } else if(operation == QStringLiteral("exit")) {
            return command.value(QStringLiteral("code")).toInt();
        } else if(operation == QStringLiteral("flush")) {
            flush();
        } else if(operation == QStringLiteral("gate")) {
            QElapsedTimer elapsed;
            elapsed.start();
            const auto path = QFileInfo(script).absoluteDir().filePath(
                command.value(QStringLiteral("path")).toString());
            while(!QFile::exists(path)) {
                if(elapsed.elapsed() > 30000) qFatal("fake bridge: gate timed out");
                QThread::msleep(5);
            }
        } else if(operation == QStringLiteral("line")) {
            buffered.append(expand(command.value(QStringLiteral("text")).toString())).append('\n');
        } else if(operation == QStringLiteral("mark")) {
            record({ { QStringLiteral("marker"), command.value(QStringLiteral("text")) } });
        } else if(operation == QStringLiteral("probe")) {
#ifdef Q_OS_WIN
            DWORD available = 0;
            if(!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &available,
                              nullptr)) {
                qFatal("fake bridge: PeekNamedPipe failed: %lu", GetLastError());
            }
            record({ { QStringLiteral("available"), static_cast<qint64>(available) } });
#else
            qFatal("fake bridge: stdin probe requires Windows");
#endif
        } else if(operation == QStringLiteral("read")) {
            const auto line = readLine();
            const auto request = QJsonDocument::fromJson(line).object();
            const auto requestId = request.value(QStringLiteral("request_id")).toString();
            if(requestId.isEmpty() || !line.endsWith('\n'))
                qFatal("fake bridge: missing request line");
            requestIds.append(requestId);
            record({ { QStringLiteral("request"), request } });
        } else if(operation == QStringLiteral("sleep")) {
            QThread::msleep(
                static_cast<unsigned long>(command.value(QStringLiteral("ms")).toInt()));
        } else if(operation == QStringLiteral("spawn")) {
            child.setProgram(QCoreApplication::applicationFilePath());
            child.setArguments({ QStringLiteral("--wait") });
            child.start();
            if(!child.waitForStarted(3000)) qFatal("fake bridge: child start failed");
            record({ { QStringLiteral("child_pid"), child.processId() } });
        } else if(operation == QStringLiteral("stderr")) {
            const auto bytes = expand(command.value(QStringLiteral("text")).toString()) + '\n';
            if(std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stderr) !=
                   static_cast<size_t>(bytes.size()) ||
               std::fflush(stderr) != 0) {
                qFatal("fake bridge: cannot write stderr");
            }
        } else {
            qFatal("fake bridge: unknown script operation");
        }
    }
    return 0;
}
