#include "ThemeStorage.h"

#include "KlassGlassConfig.h"
#include "KlassRoundedConfig.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>

#include <KConfigBase>
#include <KConfigGroup>
#include <KConfigSkeleton>
#include <kconfig_version.h>

namespace ThemeStorage
{
namespace
{
const char *kGlassGroup = "Effect-blurplus";
const char *kRoundedGroup = "Round-Corners";

// The selected mode's tint, outline and shadow colours belong to the theme
// script, which writes them itself right after applyEffectiveEffects(). Do not
// write the Appearance defaults' copies first: they may still hold another
// mode's colours, and reloading the effects in between flashes that theme
// before the selected one arrives.
bool modeOwnedColorKey(const QString &group, const QString &key)
{
    if (group == QLatin1String(kGlassGroup)) {
        return key == QLatin1String("TintColor");
    }
    if (group == QLatin1String(kRoundedGroup)) {
        return key == QLatin1String("ShadowColor")
            || key == QLatin1String("InactiveShadowColor")
            || key == QLatin1String("OutlineColor")
            || key == QLatin1String("InactiveOutlineColor")
            || key == QLatin1String("SecondOutlineColor")
            || key == QLatin1String("InactiveSecondOutlineColor");
    }
    return false;
}

void syncConfig(const KSharedConfig::Ptr &cfg)
{
    if (!cfg) {
        return;
    }
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    cfg->syncNow();
#else
    cfg->sync();
#endif
}

QString configHome()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    return xdg.isEmpty() ? QDir::homePath() + QStringLiteral("/.config") : xdg;
}

template<typename Config>
void ensureGroupDefaults(const QString &group)
{
    auto cfg = defaultsConfig();
    if (!cfg) {
        return;
    }
    cfg->reparseConfiguration();
    Config skeleton(cfg);
    skeleton.load();
    KConfigGroup configGroup(cfg, group);
    bool changed = false;
    for (KConfigSkeletonItem *item : skeleton.items()) {
        if (!configGroup.hasKey(item->key())) {
            configGroup.writeEntry(item->key(), item->property(), KConfigBase::Notify);
            changed = true;
        }
    }
    if (changed) {
        syncConfig(cfg);
    }
}

template<typename Config>
void loadEffectiveFromDefaults(Config &skeleton, const Config &defaultsSkeleton, const QJsonObject &overrides)
{
    for (KConfigSkeletonItem *item : skeleton.items()) {
        if (KConfigSkeletonItem *def = defaultsSkeleton.findItem(item->name())) {
            item->setProperty(def->property());
        }
    }
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        KConfigSkeletonItem *item = skeleton.findItem(it.key());
        if (!item) {
            continue;
        }
        applyOverrideValue(item, it.value());
    }
}

template<typename Config>
void applyGroupToKwin(const QString &group, const QString &mode, bool advanced)
{
    auto defaultsCfg = defaultsConfig();
    if (!defaultsCfg) {
        return;
    }
    defaultsCfg->reparseConfiguration();
    Config defaultsSkeleton(defaultsCfg);
    defaultsSkeleton.load();

    auto kwin = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    if (!kwin) {
        return;
    }
    kwin->reparseConfiguration();
    Config targetSkeleton(kwin);
    targetSkeleton.load();
    for (KConfigSkeletonItem *item : defaultsSkeleton.items()) {
        if (modeOwnedColorKey(group, item->name())) {
            continue;
        }
        if (KConfigSkeletonItem *target = targetSkeleton.findItem(item->name())) {
            target->setProperty(item->property());
        }
    }
    if (advanced && !mode.isEmpty()) {
        const QJsonObject overrides = modeGroupOverrides(mode, group);
        for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
            if (modeOwnedColorKey(group, it.key())) {
                continue;
            }
            KConfigSkeletonItem *target = targetSkeleton.findItem(it.key());
            if (!target) {
                continue;
            }
            applyOverrideValue(target, it.value());
        }
    }
    targetSkeleton.save();
    syncConfig(kwin);
}

QJsonObject modeEntry(const QJsonObject &root, const QString &mode)
{
    return root.value(mode).toObject();
}

QColor colorFromJson(const QJsonValue &value)
{
    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        if (array.size() < 3 || array.size() > 4) {
            return QColor();
        }
        int channels[4] = {0, 0, 0, 255};
        for (int i = 0; i < array.size(); ++i) {
            const QJsonValue entry = array.at(i);
            if (!entry.isDouble()) {
                return QColor();
            }
            const double d = entry.toDouble();
            if (!std::isfinite(d) || d < 0 || d > 255) {
                return QColor();
            }
            channels[i] = int(std::llround(d));
        }
        return QColor(channels[0], channels[1], channels[2], channels[3]);
    }
    if (!value.isString()) {
        return QColor();
    }
    const QString text = value.toString().trimmed();
    const QStringList parts = text.split(QLatin1Char(','));
    if (parts.size() >= 3) {
        bool ok1 = false, ok2 = false, ok3 = false;
        const int r = std::clamp(parts[0].trimmed().toInt(&ok1), 0, 255);
        const int g = std::clamp(parts[1].trimmed().toInt(&ok2), 0, 255);
        const int b = std::clamp(parts[2].trimmed().toInt(&ok3), 0, 255);
        if (ok1 && ok2 && ok3) {
            int alpha = 255;
            if (parts.size() >= 4) {
                bool ok4 = false;
                const int a = parts[3].trimmed().toInt(&ok4);
                if (ok4) {
                    alpha = std::clamp(a, 0, 255);
                }
            }
            return QColor(r, g, b, alpha);
        }
        return QColor();
    }
    const QColor parsed(text);
    return parsed.isValid() ? parsed : QColor();
}

QString previewFilesStamp()
{
    const QFileInfo defaultsInfo(configHome() + QStringLiteral("/klass-theme-defaults"));
    const QFileInfo overridesInfo(overridesPath());
    const bool defaultsExist = defaultsInfo.exists();
    const bool overridesExist = overridesInfo.exists();
    return QStringLiteral("%1:%2:%3:%4")
        .arg(defaultsExist ? defaultsInfo.lastModified().toMSecsSinceEpoch() : 0)
        .arg(defaultsExist ? defaultsInfo.size() : 0)
        .arg(overridesExist ? overridesInfo.lastModified().toMSecsSinceEpoch() : 0)
        .arg(overridesExist ? overridesInfo.size() : 0);
}

} // namespace

KSharedConfig::Ptr defaultsConfig()
{
    auto cfg = KSharedConfig::openConfig(QStringLiteral("klass-theme-defaults"), KConfig::SimpleConfig);
    if (!cfg) {
        return cfg;
    }
    KConfigGroup marker(cfg, QStringLiteral("Klass"));
    if (!marker.readEntry(QStringLiteral("Seeded"), false)) {
        auto kwin = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
        if (kwin) {
            kwin->reparseConfiguration();
            for (const QString &group : {QString::fromLatin1(kGlassGroup), QString::fromLatin1(kRoundedGroup)}) {
                if (kwin->hasGroup(group)) {
                    KConfigGroup source(kwin, group);
                    KConfigGroup target(cfg, group);
                    source.copyTo(&target, KConfigBase::Notify);
                }
            }
        }
        marker.writeEntry(QStringLiteral("Seeded"), true, KConfigBase::Notify);
        syncConfig(cfg);
    }
    return cfg;
}

KSharedConfig::Ptr scratchConfig()
{
    static int counter = 0;
    // One private (0700) per-user temporary directory; removing it at exit cleans every scratch config.
    static QTemporaryDir scratchDir = [] {
        QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (base.isEmpty()) {
            base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/klass");
        }
        QDir().mkpath(base);
        return QTemporaryDir(base + QStringLiteral("/klass-theme-XXXXXX"));
    }();
    if (!scratchDir.isValid()) {
        return KSharedConfig::Ptr();
    }
    const QString path = scratchDir.filePath(QStringLiteral("scratch-%1.conf").arg(++counter));
    return KSharedConfig::openConfig(path, KConfig::SimpleConfig);
}

void ensureDefaults()
{
    ensureGroupDefaults<KlassSettings::GlassConfig>(QLatin1String(kGlassGroup));
    ensureGroupDefaults<KlassSettings::RoundedConfig>(QLatin1String(kRoundedGroup));
}

void sync(const KSharedConfig::Ptr &cfg)
{
    syncConfig(cfg);
}

QString overridesPath()
{
    return configHome() + QStringLiteral("/klass-theme-overrides.json");
}

QJsonObject loadOverrides()
{
    QFile file(overridesPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object() : QJsonObject();
}

void saveOverrides(const QJsonObject &root)
{
    const QString path = overridesPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.commit();
}

bool modeAdvanced(const QString &mode)
{
    if (mode.isEmpty()) {
        return false;
    }
    return modeEntry(loadOverrides(), mode).value(QStringLiteral("advanced")).toBool(false);
}

void setModeAdvanced(const QString &mode, bool advanced)
{
    if (mode.isEmpty()) {
        return;
    }
    QJsonObject root = loadOverrides();
    QJsonObject entry = root.value(mode).toObject();
    entry.insert(QStringLiteral("advanced"), advanced);
    root.insert(mode, entry);
    saveOverrides(root);
}

QJsonObject modeGroupOverrides(const QString &mode, const QString &group)
{
    if (mode.isEmpty()) {
        return {};
    }
    return modeEntry(loadOverrides(), mode).value(group).toObject();
}

void setModeGroupOverrides(const QString &mode, const QString &group, const QJsonObject &overrides)
{
    if (mode.isEmpty()) {
        return;
    }
    QJsonObject root = loadOverrides();
    QJsonObject entry = root.value(mode).toObject();
    if (overrides.isEmpty()) {
        entry.remove(group);
    } else {
        entry.insert(group, overrides);
    }
    root.insert(mode, entry);
    saveOverrides(root);
}

void removeMode(const QString &mode)
{
    if (mode.isEmpty()) {
        return;
    }
    QJsonObject root = loadOverrides();
    if (root.contains(mode)) {
        root.remove(mode);
        saveOverrides(root);
    }
}

QJsonValue variantToJson(const QVariant &value)
{
    if (!value.isValid()) {
        return QJsonValue();
    }
    switch (value.typeId()) {
    case QMetaType::Bool:
        return value.toBool();
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
        return double(value.toLongLong());
    case QMetaType::Double:
    case QMetaType::Float:
        return value.toDouble();
    case QMetaType::QColor: {
        const QColor color = value.value<QColor>();
        if (color.alpha() != 255) {
            return QStringLiteral("%1,%2,%3,%4").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
        }
        return QStringLiteral("%1,%2,%3").arg(color.red()).arg(color.green()).arg(color.blue());
    }
    case QMetaType::QStringList: {
        QJsonArray array;
        for (const QString &entry : value.toStringList()) {
            array.append(entry);
        }
        return array;
    }
    default:
        return value.toString();
    }
}

QVariant variantFromJson(const QJsonValue &value, const QVariant &prototype)
{
    const auto invalid = [] {
        return QVariant();
    };
    switch (prototype.typeId()) {
    case QMetaType::Bool:
        return value.isBool() ? QVariant(value.toBool()) : invalid();
    case QMetaType::Int: {
        if (!value.isDouble()) {
            return invalid();
        }
        const double d = value.toDouble();
        if (!std::isfinite(d) || d < double(INT_MIN) || d > double(INT_MAX)) {
            return invalid();
        }
        return int(std::llround(d));
    }
    case QMetaType::UInt: {
        if (!value.isDouble()) {
            return invalid();
        }
        const double d = value.toDouble();
        if (!std::isfinite(d) || d < 0.0 || d > double(UINT_MAX)) {
            return invalid();
        }
        return uint(std::llround(d));
    }
    case QMetaType::LongLong:
    case QMetaType::ULongLong: {
        if (!value.isDouble()) {
            return invalid();
        }
        const double d = value.toDouble();
        constexpr double limit = 9.0e18;
        const bool unsignedTarget = prototype.typeId() == QMetaType::ULongLong;
        if (!std::isfinite(d) || d < (unsignedTarget ? 0.0 : -limit) || d > limit) {
            return invalid();
        }
        return unsignedTarget ? QVariant::fromValue(qulonglong(std::llround(d))) : QVariant::fromValue(qlonglong(std::llround(d)));
    }
    case QMetaType::Double:
    case QMetaType::Float: {
        if (!value.isDouble()) {
            return invalid();
        }
        const double d = value.toDouble();
        if (!std::isfinite(d)) {
            return invalid();
        }
        return d;
    }
    case QMetaType::QColor: {
        const QColor color = colorFromJson(value);
        return color.isValid() ? QVariant(color) : invalid();
    }
    case QMetaType::QStringList: {
        QStringList list;
        if (value.isArray()) {
            for (const QJsonValue &entry : value.toArray()) {
                if (!entry.isString()) {
                    return invalid();
                }
                list << entry.toString();
            }
            return list;
        }
        if (value.isString()) {
            return value.toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
        }
        return invalid();
    }
    case QMetaType::QString:
        return value.isString() ? QVariant(value.toString()) : invalid();
    default:
        return value.toVariant();
    }
}

bool applyOverrideValue(KConfigSkeletonItem *item, const QJsonValue &value)
{
    if (!item) {
        return false;
    }
    const QVariant prototype = item->property();
    QVariant converted = variantFromJson(value, prototype);
    if (!converted.isValid()) {
        qWarning() << "klass theme overrides: ignoring invalid value for" << item->name();
        return false;
    }
    const auto numeric = [](int id) {
        return id == QMetaType::Int || id == QMetaType::UInt || id == QMetaType::LongLong || id == QMetaType::ULongLong
            || id == QMetaType::Double || id == QMetaType::Float;
    };
    if (numeric(converted.typeId())) {
        double v = converted.toDouble();
        if (!std::isfinite(v)) {
            qWarning() << "klass theme overrides: ignoring non-finite value for" << item->name();
            return false;
        }
        bool okMin = false;
        bool okMax = false;
        const double minValue = item->minValue().toDouble(&okMin);
        const double maxValue = item->maxValue().toDouble(&okMax);
        if (okMax && v > maxValue) {
            v = maxValue;
        }
        if (okMin && v < minValue) {
            v = minValue;
        }
        if (v != converted.toDouble()) {
            if (converted.typeId() == QMetaType::Int) {
                converted = int(std::llround(v));
            } else if (converted.typeId() == QMetaType::UInt) {
                converted = uint(std::llround(std::max(0.0, v)));
            } else if (converted.typeId() == QMetaType::ULongLong) {
                converted = QVariant::fromValue(qulonglong(std::llround(std::max(0.0, v))));
            } else if (converted.typeId() == QMetaType::LongLong) {
                converted = QVariant::fromValue(qlonglong(std::llround(v)));
            } else {
                converted = v;
            }
        }
    }
    if (converted.metaType() != prototype.metaType()) {
        if (!converted.canConvert(prototype.metaType()) || !converted.convert(prototype.metaType())) {
            qWarning() << "klass theme overrides: type mismatch for" << item->name();
            return false;
        }
    }
    item->setProperty(converted);
    return true;
}

bool variantsEqual(const QVariant &a, const QVariant &b)
{
    const bool aBool = a.typeId() == QMetaType::Bool;
    const bool bBool = b.typeId() == QMetaType::Bool;
    if (aBool != bBool) {
        return false;
    }
    if (aBool) {
        return a.toBool() == b.toBool();
    }
    const auto numeric = [](int id) {
        return id == QMetaType::Int || id == QMetaType::UInt || id == QMetaType::LongLong
            || id == QMetaType::ULongLong || id == QMetaType::Double || id == QMetaType::Float;
    };
    if (numeric(a.typeId()) && numeric(b.typeId())) {
        return std::abs(a.toDouble() - b.toDouble()) < 1e-9;
    }
    if (a.typeId() == QMetaType::QColor || b.typeId() == QMetaType::QColor) {
        return a.value<QColor>() == b.value<QColor>();
    }
    if (a.typeId() == QMetaType::QStringList || b.typeId() == QMetaType::QStringList) {
        return a.toStringList() == b.toStringList();
    }
    QVariant converted = a;
    if (converted.convert(QMetaType(b.typeId()))) {
        return converted == b;
    }
    return a.toString() == b.toString();
}

void applyEffectiveEffects(const QString &mode, bool advanced)
{
    ensureDefaults();
    applyGroupToKwin<KlassSettings::GlassConfig>(QLatin1String(kGlassGroup), mode, advanced);
    applyGroupToKwin<KlassSettings::RoundedConfig>(QLatin1String(kRoundedGroup), mode, advanced);
}

void applyEffectiveEffects(const QString &mode)
{
    applyEffectiveEffects(mode, modeAdvanced(mode));
}

PreviewValues previewValues(const QString &mode)
{
    return previewValuesForModes(QStringList{mode}).value(mode);
}

QHash<QString, PreviewValues> previewValuesForModes(const QStringList &modes)
{
    QHash<QString, PreviewValues> result;
    QStringList requested;
    requested.reserve(modes.size());
    for (const QString &mode : modes) {
        if (!requested.contains(mode)) {
            requested.append(mode);
        }
    }
    if (requested.isEmpty()) {
        return result;
    }

    static QString cacheStamp;
    static QHash<QString, PreviewValues> cache;
    QString stamp = previewFilesStamp();
    if (stamp != cacheStamp) {
        cacheStamp = stamp;
        cache.clear();
    }

    QStringList missing;
    for (const QString &mode : requested) {
        const auto cached = cache.constFind(mode);
        if (cached != cache.constEnd()) {
            result.insert(mode, cached.value());
        } else {
            missing.append(mode);
        }
    }
    if (missing.isEmpty()) {
        return result;
    }

    ensureDefaults();
    const QString afterEnsure = previewFilesStamp();
    if (afterEnsure != cacheStamp) {
        cacheStamp = afterEnsure;
        cache.clear();
        result.clear();
        missing = requested;
    }

    const QJsonObject overridesRoot = loadOverrides();
    auto defaultsCfg = defaultsConfig();
    if (defaultsCfg) {
        defaultsCfg->reparseConfiguration();
    }
    KlassSettings::GlassConfig glassDefaults(defaultsCfg);
    glassDefaults.load();
    KlassSettings::RoundedConfig roundedDefaults(defaultsCfg);
    roundedDefaults.load();
    // Scratch configs keep the effective skeletons from touching klass-theme-defaults in memory.
    auto glassConfig = scratchConfig();
    auto roundedConfig = scratchConfig();
    if (!glassConfig) {
        glassConfig = defaultsCfg;
    }
    if (!roundedConfig) {
        roundedConfig = defaultsCfg;
    }

    for (const QString &mode : missing) {
        const QJsonObject entry = modeEntry(overridesRoot, mode);
        const bool advanced = !mode.isEmpty() && entry.value(QStringLiteral("advanced")).toBool(false);
        const QJsonObject glassOverrides = advanced ? entry.value(QLatin1String(kGlassGroup)).toObject() : QJsonObject();
        const QJsonObject roundedOverrides = advanced ? entry.value(QLatin1String(kRoundedGroup)).toObject() : QJsonObject();

        PreviewValues values;
        {
            KlassSettings::GlassConfig glass(glassConfig);
            loadEffectiveFromDefaults(glass, glassDefaults, glassOverrides);
            const auto read = [&glass](const char *key) {
                KConfigSkeletonItem *item = glass.findItem(QLatin1String(key));
                return item ? item->property() : QVariant();
            };
            values.blurStrength = read("BlurStrength").toInt();
            values.noiseStrength = read("NoiseStrength").toInt();
            values.brightness = read("Brightness").toDouble();
            values.contrast = read("Contrast").toDouble();
            values.saturation = read("Saturation").toDouble();
        }
        {
            KlassSettings::RoundedConfig rounded(roundedConfig);
            loadEffectiveFromDefaults(rounded, roundedDefaults, roundedOverrides);
            const auto read = [&rounded](const char *key) {
                KConfigSkeletonItem *item = rounded.findItem(QLatin1String(key));
                return item ? item->property() : QVariant();
            };
            values.cornerRadius = read("Size").toDouble();
            values.outlineThickness = read("OutlineThickness").toDouble();
            values.secondOutlineThickness = read("SecondOutlineThickness").toDouble();
            values.outerOutlineThickness = read("OuterOutlineThickness").toDouble();
            values.outlineColor = read("OutlineColor").value<QColor>();
            values.secondOutlineColor = read("SecondOutlineColor").value<QColor>();
            values.outerOutlineColor = read("OuterOutlineColor").value<QColor>();
            values.outlineUsePalette = read("ActiveOutlineUsePalette").toBool();
            values.secondUsePalette = read("ActiveSecondOutlineUsePalette").toBool();
            values.outerUsePalette = read("ActiveOuterOutlineUsePalette").toBool();
            values.outlinePalette = read("ActiveOutlinePalette").toInt();
            values.secondPalette = read("ActiveSecondOutlinePalette").toInt();
            values.outerPalette = read("ActiveOuterOutlinePalette").toInt();
            values.outlineAlpha = read("ActiveOutlineAlpha").toInt();
            values.secondAlpha = read("ActiveSecondOutlineAlpha").toInt();
            values.outerAlpha = read("ActiveOuterOutlineAlpha").toInt();
        }
        cache.insert(mode, values);
        result.insert(mode, values);
    }
    return result;
}

} // namespace ThemeStorage
