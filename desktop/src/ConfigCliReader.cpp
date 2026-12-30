#include "ConfigCliReader.h"

#include "Config.h"

#include <QDebug>
#include <QLatin1StringView>
#include <QStringList>
#include <QVariant>

namespace dot {

constexpr QLatin1StringView kPrefix("--dot-");

static std::optional<bool> parseBool(const QString &raw) {
    const QString value = raw.trimmed().toLower();
    if(value == QStringLiteral("1") || value == QStringLiteral("true") ||
       value == QStringLiteral("yes") || value == QStringLiteral("on"))
        return true;
    if(value == QStringLiteral("0") || value == QStringLiteral("false") ||
       value == QStringLiteral("no") || value == QStringLiteral("off"))
        return false;
    return std::nullopt;
}

static std::optional<QVariant> parseCliValue(ConfigType type, const QString &raw) {
    switch(type) {
        case ConfigType::Bool: {
            auto value = parseBool(raw);
            if(!value.has_value()) return std::nullopt;
            return QVariant(*value);
        }
        case ConfigType::Int: {
            bool ok = false;
            const qlonglong value = raw.toLongLong(&ok);
            if(!ok) return std::nullopt;
            return QVariant(value);
        }
        case ConfigType::Float: {
            bool ok = false;
            const double value = raw.toDouble(&ok);
            if(!ok) return std::nullopt;
            return QVariant(value);
        }
        case ConfigType::String:
            return QVariant(raw);
        case ConfigType::StringList: {
            const QStringList parts = raw.split(QLatin1Char(','), Qt::SkipEmptyParts);
            return QVariant(parts);
        }
    }
    return std::nullopt;
}

static void applyCliOption(const QString &arg, Config &config) {
    const QString body = arg.mid(kPrefix.size());
    const qsizetype separator = body.indexOf(QLatin1Char('='));
    QString name;
    std::optional<QString> rawValue;
    if(separator < 0) {
        name = body;
    } else {
        name = body.left(separator);
        rawValue = body.mid(separator + 1);
    }

    if(!config.has(name)) {
        qDebug() << "ConfigCliReader: unknown --dot option:" << arg;
        return;
    }

    const ConfigType type = config.type(name);
    QString effectiveValue;
    if(!rawValue.has_value()) {
        if(type != ConfigType::Bool) {
            qDebug() << "ConfigCliReader: option requires a value:" << arg;
            return;
        }
        effectiveValue = QStringLiteral("true");
    } else {
        effectiveValue = *rawValue;
    }

    const auto parsed = parseCliValue(type, effectiveValue);
    if(!parsed.has_value()) {
        qDebug() << "ConfigCliReader: malformed value for" << name << ":" << effectiveValue;
        return;
    }
    config.setFromCli(name, *parsed);
}

QStringList ConfigCliReader::extract(QStringList &args, Config &cfg) {
    QStringList forwarded;
    forwarded.reserve(args.size());

    for(const QString &arg: args) {
        if(!arg.startsWith(kPrefix)) {
            forwarded.push_back(arg);
            continue;
        }
        applyCliOption(arg, cfg);
    }

    args = forwarded;
    return args;
}

} // namespace dot
