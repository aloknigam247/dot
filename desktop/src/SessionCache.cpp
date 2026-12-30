#include "SessionCache.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace dot {

static QString cacheFilePath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("session.json"));
}

SessionCache SessionCache::load() {
    SessionCache cache;
    QFile file(cacheFilePath());
    if(!file.open(QIODevice::ReadOnly)) return cache;

    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if(!document.isObject()) return cache;

    const QJsonObject settings = document.object();
    cache.guifont = settings.value(QStringLiteral("guifont")).toString();
    cache.cols = settings.value(QStringLiteral("cols")).toInt(0);
    cache.rows = settings.value(QStringLiteral("rows")).toInt(0);
    return cache;
}

void SessionCache::save(const SessionCache &cache) {
    QJsonObject settings;
    settings[QStringLiteral("guifont")] = cache.guifont;
    settings[QStringLiteral("cols")] = cache.cols;
    settings[QStringLiteral("rows")] = cache.rows;

    QFile file(cacheFilePath());
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    file.write(QJsonDocument(settings).toJson(QJsonDocument::Compact));
}

} // namespace dot
