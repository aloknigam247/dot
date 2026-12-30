#include "HighlightTable.h"

#include <algorithm>
#include <string_view>
#include <QDebug>

namespace dot {

static constexpr std::array<std::string_view, 3> kRequiredNames{ "NormalFloat", "Pmenu", "Visual" };

static QColor fromRgb24(int rgb) {
    if(rgb < 0) return {};
    return QColor::fromRgb(static_cast<QRgb>(rgb));
}

static int findKey(const msgpack::object &mapObj, const char *key) {
    if(mapObj.type != msgpack::type::MAP) return -1;

    const auto &entries = mapObj.via.map;
    for(uint32_t i = 0; i < entries.size; ++i) {
        if(entries.ptr[i].key.type == msgpack::type::STR) {
            const auto &keyBytes = entries.ptr[i].key.via.str;
            if(keyBytes.size == std::strlen(key) &&
               std::memcmp(keyBytes.ptr, key, keyBytes.size) == 0) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

static bool getBool(const msgpack::object &mapObj, const char *key) {
    const int index = findKey(mapObj, key);
    if(index < 0) return false;

    const auto &value = mapObj.via.map.ptr[index].val;
    return value.type == msgpack::type::BOOLEAN && value.via.boolean;
}

static int getInt(const msgpack::object &mapObj, const char *key, int fallback = -1) {
    const int index = findKey(mapObj, key);
    if(index < 0) return fallback;

    const auto &value = mapObj.via.map.ptr[index].val;
    if(value.type == msgpack::type::POSITIVE_INTEGER) return static_cast<int>(value.via.u64);
    if(value.type == msgpack::type::NEGATIVE_INTEGER) return static_cast<int>(value.via.i64);
    return fallback;
}

// Returns the STR value at `key` if present, or an empty QString.
static QString getString(const msgpack::object &mapObj, const char *key) {
    const int index = findKey(mapObj, key);
    if(index < 0) return {};

    const auto &value = mapObj.via.map.ptr[index].val;
    if(value.type != msgpack::type::STR) return {};
    const auto &text = value.via.str;
    return QString::fromUtf8(text.ptr, static_cast<int>(text.size));
}

// ext_hlstate gives us an `info` array of dicts describing how the resolved
// attribute was composed (kind/ui_name/hi_name). Collect every named entry
// (preferring `ui_name`, falling back to `hi_name`).
static QStringList namesFromInfo(const msgpack::object &info) {
    QStringList names;
    if(info.type != msgpack::type::ARRAY) return names;

    const auto &entries = info.via.array;
    names.reserve(static_cast<int>(entries.size));
    for(uint32_t i = 0; i < entries.size; ++i) {
        const auto &entry = entries.ptr[i];
        if(entry.type != msgpack::type::MAP) continue;

        QString name = getString(entry, "ui_name");
        if(name.isEmpty()) name = getString(entry, "hi_name");
        if(name.isEmpty()) continue;
        names.push_back(name);
    }
    return names;
}

HighlightTable::HighlightTable(QObject *parent) : QObject(parent) {}

void HighlightTable::setDefaultColors(int rgbFg, int rgbBg, int rgbSp) {
    m_defaultFg = fromRgb24(rgbFg);
    m_defaultBg = fromRgb24(rgbBg);
    m_defaultSp = fromRgb24(rgbSp);
    emit changed();
}

void HighlightTable::defineAttr(int id, const msgpack::object &rgbAttr,
                                const msgpack::object *info) {
    HlAttr attributes;
    const int fg = getInt(rgbAttr, "foreground");
    const int bg = getInt(rgbAttr, "background");
    const int sp = getInt(rgbAttr, "special");
    if(fg >= 0) attributes.fg = fromRgb24(fg);
    if(bg >= 0) attributes.bg = fromRgb24(bg);
    if(sp >= 0) attributes.sp = fromRgb24(sp);

    attributes.bold = getBool(rgbAttr, "bold");
    attributes.italic = getBool(rgbAttr, "italic");
    attributes.underline = getBool(rgbAttr, "underline");
    attributes.undercurl = getBool(rgbAttr, "undercurl");
    attributes.strikethrough = getBool(rgbAttr, "strikethrough");
    attributes.reverse = getBool(rgbAttr, "reverse");
    attributes.blend = getInt(rgbAttr, "blend", 0);

    if(info) attributes.names = namesFromInfo(*info);
    attributes.isRounded = std::ranges::any_of(
        attributes.names, [this](const QString &n) { return m_roundedHighlights.contains(n); });
    m_attrs[id] = attributes;

    if(info && info->type == msgpack::type::ARRAY) {
        const auto &entries = info->via.array;
        for(uint32_t i = 0; i < entries.size; ++i) {
            for(const char *key: { "hi_name", "ui_name" }) {
                const int keyIndex = findKey(entries.ptr[i], key);
                if(keyIndex < 0) continue;
                const auto &value = entries.ptr[i].via.map.ptr[keyIndex].val;
                if(value.type != msgpack::type::STR) continue;

                const std::string_view name(value.via.str.ptr, value.via.str.size);
                for(size_t role = 0; role < kRequiredNames.size(); ++role) {
                    if(name == kRequiredNames.at(role)) m_requiredAttrIds.at(role) = id;
                }
            }
        }
    }

    emit changed();
}

void HighlightTable::clear() {
    m_attrs.clear();
    m_defaultBg = QColor();
    m_defaultFg = QColor();
    m_defaultSp = QColor();
    m_requiredAttrIds.fill(std::nullopt);
    emit changed();
}

bool HighlightTable::contains(int id) const { return id == 0 || m_attrs.contains(id); }

std::optional<int> HighlightTable::requiredAttrId(RequiredHighlight role) const {
    return m_requiredAttrIds.at(static_cast<size_t>(role));
}

void HighlightTable::setHighlightGroup(const QString &name, int id) {
    if(id < 0) {
        qWarning("Invalid hl_group_set: highlight id must be non-negative");
        return;
    }
    for(size_t role = 0; role < kRequiredNames.size(); ++role) {
        const auto expected = kRequiredNames.at(role);
        if(name != QLatin1StringView(expected.data(), static_cast<qsizetype>(expected.size())))
            continue;
        if(m_requiredAttrIds.at(role) == id) return;
        m_requiredAttrIds.at(role) = id;
        emit changed();
        return;
    }
}

void HighlightTable::setRoundedHighlights(const QStringList &names) {
    QSet<QString> next(names.cbegin(), names.cend());
    if(next == m_roundedHighlights) return;
    m_roundedHighlights = std::move(next);

    for(auto &entry: m_attrs) {
        HlAttr &attributes = entry.second;
        attributes.isRounded = std::ranges::any_of(attributes.names, [this](const QString &name) {
            return m_roundedHighlights.contains(name);
        });
    }
    emit changed();
}

HlAttr HighlightTable::attr(int id) const {
    const auto it = m_attrs.find(id);
    if(it == m_attrs.end()) return {};
    return it->second;
}

static QVariantMap toAttributeMap(const HlAttr &attributes) {
    QVariantMap map{
        { QStringLiteral("bold"), attributes.bold },
        { QStringLiteral("italic"), attributes.italic },
        { QStringLiteral("reverse"), attributes.reverse },
        { QStringLiteral("strikethrough"), attributes.strikethrough },
        { QStringLiteral("undercurl"), attributes.undercurl },
        { QStringLiteral("underline"), attributes.underline },
    };
    if(attributes.bg.isValid()) map.insert(QStringLiteral("background"), attributes.bg);
    if(attributes.fg.isValid()) map.insert(QStringLiteral("foreground"), attributes.fg);
    return map;
}

QVariantMap HighlightTable::attributeMap(int attrId) const { return toAttributeMap(attr(attrId)); }

QVariantMap HighlightTable::groupAttributeMap(const msgpack::object &definition) {
    HlAttr attributes;
    attributes.bg = fromRgb24(getInt(definition, "bg"));
    attributes.fg = fromRgb24(getInt(definition, "fg"));
    attributes.bold = getBool(definition, "bold");
    attributes.italic = getBool(definition, "italic");
    attributes.reverse = getBool(definition, "reverse");
    attributes.strikethrough = getBool(definition, "strikethrough");
    attributes.undercurl = getBool(definition, "undercurl");
    attributes.underline = getBool(definition, "underline");
    return toAttributeMap(attributes);
}

bool HighlightTable::isRounded(int id) const {
    const auto it = m_attrs.find(id);
    if(it == m_attrs.end()) return false;
    return it->second.isRounded;
}

HlAttr HighlightTable::resolved(int id) const {
    HlAttr attributes = attr(id);
    if(!attributes.fg.isValid()) attributes.fg = m_defaultFg;
    if(!attributes.bg.isValid()) attributes.bg = m_defaultBg;
    if(!attributes.sp.isValid()) attributes.sp = m_defaultSp;
    if(attributes.reverse) std::swap(attributes.fg, attributes.bg);
    return attributes;
}

} // namespace dot
