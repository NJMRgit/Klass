/*
    Klass theme defaults and per-mode effect overrides.

    The Appearance tab's Glass and Outlines panels edit the defaults, stored in
    klass-theme-defaults. A theme mode can enable Advanced and then keeps only the
    entries it changed from those defaults in klass-theme-overrides.json. The merge
    helper (C++ here, tools/theme-effective.py for CLI and scheduled switches)
    writes the defaults with the mode's overrides on top into kwinrc when a mode
    is applied.

    License: GPL-3.0-or-later.
*/
#pragma once

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <KSharedConfig>

class KConfigSkeletonItem;

namespace ThemeStorage
{

struct PreviewValues
{
    int blurStrength = 6;
    int noiseStrength = 0;
    double brightness = 1.0;
    double contrast = 1.0;
    double saturation = 1.0;

    double cornerRadius = 20.0;
    double outlineThickness = 1.0;
    double secondOutlineThickness = 0.0;
    double outerOutlineThickness = 0.0;
    QColor outlineColor;
    QColor secondOutlineColor;
    QColor outerOutlineColor;
    bool outlineUsePalette = false;
    bool secondUsePalette = false;
    bool outerUsePalette = false;
    int outlinePalette = 12;
    int secondPalette = 12;
    int outerPalette = 12;
    int outlineAlpha = 255;
    int secondAlpha = 85;
    int outerAlpha = 255;
};

KSharedConfig::Ptr defaultsConfig();
KSharedConfig::Ptr scratchConfig();
void ensureDefaults();
void sync(const KSharedConfig::Ptr &cfg);

QString overridesPath();
QJsonObject loadOverrides();
void saveOverrides(const QJsonObject &root);
bool modeAdvanced(const QString &mode);
void setModeAdvanced(const QString &mode, bool advanced);
QJsonObject modeGroupOverrides(const QString &mode, const QString &group);
void setModeGroupOverrides(const QString &mode, const QString &group, const QJsonObject &overrides);
void removeMode(const QString &mode);

QJsonValue variantToJson(const QVariant &value);
QVariant variantFromJson(const QJsonValue &value, const QVariant &prototype);
bool variantsEqual(const QVariant &a, const QVariant &b);
// Validates a JSON override against the KConfig item's type and min/max range and applies it if valid.
bool applyOverrideValue(KConfigSkeletonItem *item, const QJsonValue &value);

void applyEffectiveEffects(const QString &mode, bool advanced);
void applyEffectiveEffects(const QString &mode);
PreviewValues previewValues(const QString &mode);
QHash<QString, PreviewValues> previewValuesForModes(const QStringList &modes);

} // namespace ThemeStorage
