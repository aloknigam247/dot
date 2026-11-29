#undef main

#include "Config.h"

#include <cstdio>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>

int dotTestMain(int argc, char **argv);

static void observeStartupConfig() {
    auto *timer = new QTimer(QCoreApplication::instance());
    QObject::connect(timer, &QTimer::timeout, timer, [timer] {
        for(auto *window: QGuiApplication::topLevelWindows()) {
            const auto *context = QQmlEngine::contextForObject(window);
            if(!context) continue;
            auto *config =
                context->contextProperty(QStringLiteral("$config")).value<dot::Config *>();
            if(!config) qFatal("Missing entrypoint configuration");
            if(config->has(QStringLiteral("ext_cmdline")))
                qFatal("ext_cmdline is still registered");
            if(config->value(QStringLiteral("rounded_highlights")).toStringList() !=
               QStringList{ QStringLiteral("DotEntrypointSmoke") }) {
                continue;
            }
            QFile ready(qEnvironmentVariable("DOT_TEST_CONFIG"));
            if(!ready.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
                qFatal("Could not signal applied config: %s", qPrintable(ready.errorString()));
            }
            timer->stop();
            return;
        }
    });
    timer->start(50);
}
Q_COREAPP_STARTUP_FUNCTION(observeStartupConfig)

static void reportIdentityAndCleanCache() {
    if(!QStandardPaths::isTestModeEnabled()) {
        qFatal("The entrypoint driver must use test paths");
    }
    const QString cachePath =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("session.json"));
    std::fprintf(stdout, "application=%s\norganization=%s\n",
                 qPrintable(QCoreApplication::applicationName()),
                 qPrintable(QCoreApplication::organizationName()));
    if(QFile::exists(cachePath) && !QFile::remove(cachePath)) {
        qFatal("Could not remove the isolated test cache");
    }
}

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    qAddPostRoutine(reportIdentityAndCleanCache);
    return dotTestMain(argc, argv);
}
