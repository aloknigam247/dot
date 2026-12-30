#include "ModeInfo.h"

#include <utility>
#include <QDebug>

namespace dot {

static QString mapStringValue(const msgpack::object &map, const char *key) {
    if(map.type != msgpack::type::MAP) return {};

    const auto &entries = map.via.map;
    for(uint32_t i = 0; i < entries.size; ++i) {
        if(entries.ptr[i].key.type != msgpack::type::STR) continue;
        const auto &keyBytes = entries.ptr[i].key.via.str;
        if(keyBytes.size != std::strlen(key) || std::memcmp(keyBytes.ptr, key, keyBytes.size) != 0)
            continue;
        const auto &value = entries.ptr[i].val;
        if(value.type == msgpack::type::STR)
            return QString::fromUtf8(value.via.str.ptr, value.via.str.size);
        return {};
    }
    return {};
}

static int mapIntValue(const msgpack::object &map, const char *key, int fallback = 0) {
    if(map.type != msgpack::type::MAP) return fallback;

    const auto &entries = map.via.map;
    for(uint32_t i = 0; i < entries.size; ++i) {
        if(entries.ptr[i].key.type != msgpack::type::STR) continue;
        const auto &keyBytes = entries.ptr[i].key.via.str;
        if(keyBytes.size != std::strlen(key) || std::memcmp(keyBytes.ptr, key, keyBytes.size) != 0)
            continue;
        const auto &value = entries.ptr[i].val;
        if(value.type == msgpack::type::POSITIVE_INTEGER && std::in_range<int>(value.via.u64))
            return static_cast<int>(value.via.u64);
        if(value.type == msgpack::type::NEGATIVE_INTEGER && std::in_range<int>(value.via.i64))
            return static_cast<int>(value.via.i64);
        return fallback;
    }
    return fallback;
}

static CursorShape parseShape(const QString &shape) {
    if(shape == QStringLiteral("horizontal")) return CursorShape::Horizontal;
    if(shape == QStringLiteral("vertical")) return CursorShape::Vertical;
    return CursorShape::Block;
}

ModeInfo::ModeInfo(QObject *parent) : QObject(parent) {}

void ModeInfo::setModes(const msgpack::object &info, bool cursorStyleEnabled) {
    const bool styleChanged = m_cursorStyleEnabled != cursorStyleEnabled;
    m_cursorStyleEnabled = cursorStyleEnabled;
    m_modes.clear();

    if(info.type != msgpack::type::ARRAY) {
        qWarning("Invalid mode_info_set: mode_info must be an array");
    } else {
        const auto &entries = info.via.array;
        m_modes.reserve(entries.size);

        for(uint32_t i = 0; i < entries.size; ++i) {
            ModeDescriptor descriptor;
            const auto &entry = entries.ptr[i];
            const int attrId = mapIntValue(entry, "attr_id", -1);

            descriptor.name = mapStringValue(entry, "name");
            descriptor.shortName = mapStringValue(entry, "short_name");
            descriptor.shape = parseShape(mapStringValue(entry, "cursor_shape"));
            descriptor.cellPercentage = mapIntValue(entry, "cell_percentage", 100);
            descriptor.blinkWait = mapIntValue(entry, "blinkwait", 0);
            descriptor.blinkOn = mapIntValue(entry, "blinkon", 0);
            descriptor.blinkOff = mapIntValue(entry, "blinkoff", 0);
            descriptor.attrId = attrId >= 0 ? attrId : 0;
            descriptor.highlightValid = attrId >= 0;
            descriptor.valid = entry.type == msgpack::type::MAP;
            m_modes.push_back(descriptor);
        }
    }

    const ModeDescriptor current = currentDescriptor();
    if(styleChanged || current != m_current) {
        m_current = current;
        emit currentChanged();
    }
}

ModeDescriptor ModeInfo::currentDescriptor() const {
    ModeDescriptor descriptor;
    if(m_currentIndex >= 0 && m_currentIndex < m_modes.size()) {
        descriptor = m_modes[m_currentIndex];
    }
    if(descriptor.name.isEmpty()) descriptor.name = m_currentName;
    return descriptor;
}

void ModeInfo::setCurrentMode(const QString &name, int idx) {
    m_currentIndex = idx;
    m_currentName = name;
    m_current = currentDescriptor();
    emit currentChanged();
}

void ModeInfo::reset() {
    m_modes.clear();
    m_current = ModeDescriptor{};
    m_cursorStyleEnabled = false;
    m_currentIndex = -1;
    m_currentName.clear();
    emit currentChanged();
}

} // namespace dot
