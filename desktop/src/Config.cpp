#include "Config.h"

#include <QDebug>

namespace dot {

Config::Config(QObject *parent) : QObject(parent) {}

void Config::registerOption(const QString &name, ConfigType type, QVariant defaultValue) {
    if(m_entries.contains(name)) {
        qWarning() << "Config::registerOption: option already registered:" << name;
        return;
    }

    Entry entry;
    entry.type = type;
    entry.defaultValue = std::move(defaultValue);
    m_entries[name] = std::move(entry);
}

bool Config::has(const QString &name) const { return m_entries.contains(name); }

QVariant Config::value(const QString &name) const {
    const auto it = m_entries.find(name);
    if(it == m_entries.end()) return {};
    return resolve(*it);
}

QStringList Config::registeredNames() const {
    QStringList names = m_entries.keys();
    names.sort();
    return names;
}

ConfigType Config::type(const QString &name) const {
    const auto it = m_entries.find(name);
    if(it == m_entries.end()) return ConfigType::String;
    return it->type;
}

QVariant Config::resolve(const Entry &entry) {
    if(entry.cli.has_value()) return *entry.cli;
    if(entry.gGlobal.has_value()) return *entry.gGlobal;
    return entry.defaultValue;
}

void Config::notifyIfChanged(const QString &name, Entry &entry, const QVariant &before) {
    const QVariant after = resolve(entry);
    if(after != before) { emit changed(name); }
    Q_UNUSED(entry);
}

void Config::setFromDefault(const QString &name, QVariant value) {
    const auto it = m_entries.find(name);
    if(it == m_entries.end()) return;

    const QVariant before = resolve(*it);
    it->defaultValue = std::move(value);
    notifyIfChanged(name, *it, before);
}

void Config::setFromGGlobal(const QString &name, QVariant value) {
    const auto it = m_entries.find(name);
    if(it == m_entries.end()) return;

    const QVariant before = resolve(*it);
    it->gGlobal = std::move(value);
    notifyIfChanged(name, *it, before);
}

void Config::setFromCli(const QString &name, QVariant value) {
    const auto it = m_entries.find(name);
    if(it == m_entries.end()) return;

    const QVariant before = resolve(*it);
    it->cli = std::move(value);
    notifyIfChanged(name, *it, before);
}

void Config::replaceGGlobals(const QHash<QString, QVariant> &snapshot) {
    QStringList changedNames;
    const QStringList names = registeredNames();
    // Direct replacements must also invalidate any outstanding asynchronous snapshot.
    ++m_gGlobalReadGeneration;

    changedNames.reserve(names.size());
    for(const QString &name: names) {
        auto &entry = m_entries[name];
        const QVariant before = resolve(entry);
        const auto value = snapshot.constFind(name);
        if(value == snapshot.cend()) entry.gGlobal.reset();
        else entry.gGlobal = *value;
        if(resolve(entry) != before) changedNames.append(name);
    }

    for(const QString &name: changedNames) emit changed(name);
}

} // namespace dot
