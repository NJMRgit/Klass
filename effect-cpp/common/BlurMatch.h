/*
    Klass: finds out whether a blur effect will blur a window. License: GPL-3.0-or-later.

    True when the app asked for blur, or Better Blur DX is set to force blur for the window's class (the same match as its
    window_manager.cpp, read from its kwinrc group).
*/
#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <algorithm>
#include <cmath>
#include <QList>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <KConfigGroup>
#include <KSharedConfig>
#include <effect/effecthandler.h>
#include <effect/effectwindow.h>
#include <QFileInfo>
#include <QStandardPaths>
#include <window.h>
#if __has_include(<wayland/surface.h>)
#include <wayland/surface.h>
#define KLASS_SURFACE_BLUR 1
#endif

namespace KWin
{

class BlurMatch
{
public:
    // the blur effect the user has loaded: stock KWin blur, Better Blur DX or Glass (a fork of blur with force blur and
    // refraction; it keeps its settings in the blurplus group). Empty when none is loaded.
    static QString loadedEffect()
    {
        if (effects->isEffectLoaded(QStringLiteral("blur"))) {
            return QStringLiteral("blur");
        }
        if (effects->isEffectLoaded(QStringLiteral("better_blur_dx"))) {
            return QStringLiteral("better_blur_dx");
        }
        if (effects->isEffectLoaded(QStringLiteral("glass"))) {
            return QStringLiteral("glass");
        }
        if (effects->isEffectLoaded(QStringLiteral("glassfix"))) {
            return QStringLiteral("glassfix");
        }
        if (effects->isEffectLoaded(QStringLiteral("glasspatched"))) {
            return QStringLiteral("glasspatched");
        }
        return QString();
    }
    static QString configGroup(const QString &effect)
    {
        if (effect == QLatin1String("better_blur_dx")) {
            return QStringLiteral("Effect-better-blur-dx");
        }
        if (effect == QLatin1String("glass") || effect == QLatin1String("glassfix") || effect == QLatin1String("glasspatched")) {
            return QStringLiteral("Effect-blurplus");
        }
        return QStringLiteral("Effect-blur");
    }
    static bool anyBlurEffect()
    {
        return !loadedEffect().isEmpty();
    }

    // KWin's blur settings turned into its passes the way its BlurEffect::reconfigure does (plugins/blur/blur.cpp): the
    // dual Kawase iterations (1 to 4) and offset for the strength, the saturation (1 = unchanged) and the noise strength.
    // KWin's defaults: strength 15, noise 5, saturation 150. Better Blur DX is the same blur with its own settings group
    struct Passes
    {
        int iterations = 4;
        double offset = 8;
        // Glass's BlurFinetune scales every Kawase offset (down, up and the final onscreen pass); stock blur uses 1
        double radiusScale = 1.0;
        double saturation = 1.5;
        int noise = 5;
        // Glass uses the 9-tap /16 kernel for both the down and upsample passes; stock blur uses 5-tap /8 and 8-tap /12
        bool glassKernel = false;
        // Glass's colour grading: oklab saturation when enabled, otherwise the RGB saturation matrix, then contrast and brightness
        double brightness = 1.0;
        double contrast = 1.0;
        bool oklabSaturation = false;
        // luminance-weighted saturation boost applied by the last upsample pass, 1 when off
        double saturationCompensation = 1.0;
        // Glass's tint, edge lighting and glass rim/refraction parameters
        QColor tint = QColor(0, 0, 0, 0);
        bool autoTintAlpha = false;
        double autoTintAlphaMin = 0.0;
        double autoTintAlphaMax = 1.0;
        bool edgeLighting = false;
        double edgeSize = 0.0; // device pixels, as the glass uniform
        double refractionNormalPow = 1.0;
        double refractionStrength = 0.0;
        double refractionRGBFringing = 0.0;
        double refractionBevelIntensity = 1.0;
        bool physicallyBasedRefraction = false;
        bool edgeLightingDock = false;
        bool edgeLightingTooltip = false;
        bool rimGlow = false;
        double glowOffset = 0.0;
        bool rimGlowColorMix = false;
        QColor glowColor = QColor(Qt::white);
        bool rimSpecular = false;
        double rimSpecularScale = 1.0;
        double rimWidth = 1.9;
        bool rimSpecularTopLeft = false;
        bool rimSpecularTopRight = true;
        bool rimSpecularBottomLeft = true;
        bool rimSpecularBottomRight = false;
        QColor rimSpecularTopLeftColor = QColor(Qt::white);
        QColor rimSpecularTopRightColor = QColor(Qt::white);
        QColor rimSpecularBottomLeftColor = QColor(Qt::white);
        QColor rimSpecularBottomRightColor = QColor(Qt::white);
        bool rimAdaptToRefraction = false;
        double rimAdaptMultiplier = 1.0;
    };
    static Passes passes(bool decoration)
    {
        // Overview/decoration queries ask for both the content and decoration passes on every paint. Cache the parsed
        // settings for both variants; poll kwinrc's mutation stamp at most every 2 s (and immediately when the loaded
        // blur effect changes), exactly like blurs() does for its class cache. Never reparseConfiguration() per frame.
        struct Cache
        {
            QMutex mutex;
            QElapsedTimer timer;
            qint64 stamp = -1;
            QString effect;
            QString group;
            bool loaded = false;
            Passes content;
            Passes decoration;
        };
        static Cache cache;
        QMutexLocker locker(&cache.mutex);
        const QString effect = loadedEffect();
        const QString group = configGroup(effect);
        const bool effectChanged = !cache.loaded || effect != cache.effect || group != cache.group;
        const bool pollDue = !cache.loaded || !cache.timer.isValid() || cache.timer.elapsed() > 2000;
        if (pollDue || effectChanged) {
            if (effectChanged || !cache.loaded) {
                cache.timer.start();
            } else {
                cache.timer.restart();
            }
            const QFileInfo info(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                                 + QStringLiteral("/kwinrc"));
            const qint64 stamp = info.exists() ? info.lastModified().toMSecsSinceEpoch() * 4099 + info.size() : 0;
            if (effectChanged || stamp != cache.stamp) {
                cache.effect = effect;
                cache.group = group;
                cache.stamp = stamp;
                cache.loaded = true;
                const auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"), KConfig::NoGlobals);
                config->reparseConfiguration();
                const KConfigGroup cfgGroup = config->group(group);
                cache.content = readPasses(cfgGroup, effect, false);
                cache.decoration = readPasses(cfgGroup, effect, true);
            }
        }
        return decoration ? cache.decoration : cache.content;
    }

    // Whether the client asked for blur behind its content (a surface blur region), rather than the blur
    // effect force-blurring the window's decorations. Glass renders such windows with its content blur settings.
    static bool contentBlurRequested(EffectWindow *w)
    {
        if (!w) {
            return false;
        }
#ifdef KLASS_SURFACE_BLUR
#ifdef KLASS_KWIN_66
        // 6.6: the surface has a blur object while the client asks for blur (an empty region means all of it)
        if (const auto *surface = w->surface(); surface && surface->blur()) {
            return true;
        }
#else
        if (const auto *surface = w->surface(); surface && !surface->blurRegion().isEmpty()) {
            return true;
        }
#endif
#endif
        return false;
    }

    bool usesContentBlur(EffectWindow *w) const
    {
        if (!w) {
            return false;
        }
        const QString effect = loadedEffect();
        const bool glass = effect == QLatin1String("glass") || effect == QLatin1String("glassfix") || effect == QLatin1String("glasspatched");
        return glass && contentBlurRequested(w);
    }

    bool blurs(EffectWindow *w)
    {
        const QString effect = loadedEffect();
        if (effect.isEmpty()) {
            return false;
        }
        const bool forceMatch = effect == QLatin1String("better_blur_dx") || effect == QLatin1String("glass") || effect == QLatin1String("glassfix") || effect == QLatin1String("glasspatched");
        if (contentBlurRequested(w)) {
            return true;
        }
        if (!forceMatch || !w->window()) {
            return false;
        }
        const QString groupName = configGroup(effect);
        // kwinrc is looked at every 2 s at most, and read again only when it changed: the file is not touched while the
        // overview animates (parsing it on the compositor thread, from a disk a compile is busy with, took many frames)
        if (!m_read.isValid() || m_read.elapsed() > 2000) {
            m_read.start();
            const QFileInfo info(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kwinrc"));
            const qint64 stamp = info.exists() ? info.lastModified().toMSecsSinceEpoch() * 4099 + info.size() : 0;
            if (m_loaded && stamp == m_stamp && groupName == m_group) {
                return m_force && matchesWindow(w);
            }
            m_stamp = stamp;
            m_loaded = true;
            m_group = groupName;
            const auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"), KConfig::NoGlobals);
            config->reparseConfiguration();
            const KConfigGroup group = config->group(groupName);
            m_classes.clear();
            m_patterns.clear();
            for (const QString &line : group.readEntry("WindowClasses", QString()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                if (line.length() >= 2 && line.startsWith(QLatin1Char('/')) && line.endsWith(QLatin1Char('/'))) {
                    const QRegularExpression regex(line.sliced(1, line.length() - 2));
                    if (regex.isValid()) {
                        m_patterns.append(regex);
                    }
                } else {
                    m_classes.append(line == QLatin1String("$blank") ? QString() : line);
                }
            }
            if (effect == QLatin1String("glass") || effect == QLatin1String("glassfix") || effect == QLatin1String("glasspatched")) {
                // Glass has two force-blur modes, like its settings page: only the listed classes, or all but them
                const bool matching = group.readEntry("BlurMatching", false);
                const bool nonMatching = group.readEntry("BlurNonMatching", false);
                m_force = matching || nonMatching;
                m_whitelist = matching;
            } else {
                m_force = true;
                m_whitelist = group.readEntry("BlurMatching", true);
            }
        }
        return m_force && matchesWindow(w);
    }

private:
    static Passes readPasses(const KConfigGroup &group, const QString &effect, bool decoration)
    {
        const bool glass = effect == QLatin1String("glass") || effect == QLatin1String("glassfix") || effect == QLatin1String("glasspatched");
        // Glass uses its content blur settings for windows with a client content-blur region and its
        // decoration blur settings for the rest (forced blur over the window/decorations), e.g. Dolphin
        // asks for blur behind its view and sidebar while ordinary windows are only force-blurred.
        const char *strengthKey = (glass && decoration) ? "DecorationBlurStrength" : "BlurStrength";
        const int strength = std::clamp(group.readEntry(strengthKey, glass ? 6 : 15), 1, 15);
        // {minOffset, maxOffset} per downsample iteration; the 15 strength steps are spread over them by their offset range
        static const float offsets[4][2] = {{1.0, 2.0}, {2.0, 3.0}, {2.0, 5.0}, {3.0, 8.0}};
        float offsetSum = 0;
        for (const auto &o : offsets) {
            offsetSum += o[1] - o[0];
        }
        int remaining = 15;
        int step = 0;
        Passes result;
        for (int i = 0; i < 4; i++) {
            int count = std::ceil((offsets[i][1] - offsets[i][0]) / offsetSum * 15);
            remaining -= count;
            if (remaining < 0) {
                count += remaining;
            }
            for (int j = 1; j <= count; j++) {
                if (++step == strength) {
                    result.iterations = i + 1;
                    result.offset = offsets[i][0] + (offsets[i][1] - offsets[i][0]) / count * j;
                }
            }
        }
        if (glass) {
            // same math as kwin-effects-glass settings.cpp
            const double finetune = std::clamp(group.readEntry("BlurFinetune", 3), 0, 10);
            result.radiusScale = 0.5 + finetune * 0.13;
            result.saturation = group.readEntry("Saturation", 1.0);
            result.noise = std::max(0, group.readEntry(decoration ? "DecorationNoiseStrength" : "NoiseStrength", 0));
            result.brightness = group.readEntry("Brightness", 1.0);
            result.contrast = group.readEntry("Contrast", 1.0);
            result.oklabSaturation = group.readEntry("OklabSaturation", false);
            const bool compensation = group.readEntry("BlurSaturationCompensation", true);
            result.saturationCompensation = compensation ? (1.18 + 0.13 * result.radiusScale) : 1.0;
            const QString tint = group.readEntry("TintColor", QStringLiteral("#00000000"));
            result.tint = QColor(tint);
            if (!result.tint.isValid()) {
                result.tint = QColor(0, 0, 0, 0);
            }
            result.autoTintAlpha = group.readEntry("AutoTintAlpha", false);
            result.autoTintAlphaMin = std::clamp(group.readEntry("AutoTintAlphaMin", 0), 0, 100) / 100.0;
            result.autoTintAlphaMax = std::clamp(group.readEntry("AutoTintAlphaMax", 100), 0, 100) / 100.0;
            if (result.autoTintAlphaMin > result.autoTintAlphaMax) {
                std::swap(result.autoTintAlphaMin, result.autoTintAlphaMax);
            }
            result.edgeLighting = group.readEntry("EdgeLighting", false);
            result.edgeLightingDock = group.readEntry("EdgeLightingDock", false);
            result.edgeLightingTooltip = group.readEntry("EdgeLightingTooltip", false);
            result.edgeSize = group.readEntry("RefractionEdgeSize", 20.0) * 10.0;
            result.refractionNormalPow = group.readEntry("RefractionNormalPow", 2.0) / 2.0;
            result.refractionStrength = group.readEntry("RefractionStrength", 0.0) / 20.0;
            result.refractionRGBFringing = group.readEntry("RefractionRGBFringing", 0.0) / 20.0;
            result.refractionBevelIntensity = group.readEntry("RefractionBevelIntensity", 10) / 10.0;
            result.physicallyBasedRefraction = group.readEntry("PhysicallyBasedRefraction", false);
            result.rimGlow = group.readEntry("RimGlow", false);
            result.glowOffset = std::clamp(group.readEntry("GlowOffset", 0), -100, 100) / 100.0;
            result.rimGlowColorMix = group.readEntry("RimGlowColorMix", false);
            const QColor glow = group.readEntry("GlowColor", QStringLiteral("#FFFFFFFF"));
            result.glowColor = glow.isValid() ? glow : QColor(Qt::white);
            result.rimSpecular = group.readEntry("RimSpecular", false);
            result.rimSpecularScale = std::clamp(group.readEntry("RimSpecularScale", 10), 0, 20) / 10.0;
            result.rimWidth = std::clamp(group.readEntry("RimWidth", 19), 10, 40) / 10.0;
            result.rimSpecularTopLeft = group.readEntry("RimSpecularTopLeft", false);
            result.rimSpecularTopRight = group.readEntry("RimSpecularTopRight", true);
            result.rimSpecularBottomLeft = group.readEntry("RimSpecularBottomLeft", true);
            result.rimSpecularBottomRight = group.readEntry("RimSpecularBottomRight", false);
            const auto parseColor = [&](const char *key, const QColor &fallback) {
                const QColor c(group.readEntry(key, fallback.name(QColor::HexArgb)));
                return c.isValid() ? c : fallback;
            };
            result.rimSpecularTopLeftColor = parseColor("RimSpecularTopLeftColor", QColor(Qt::white));
            result.rimSpecularTopRightColor = parseColor("RimSpecularTopRightColor", QColor(Qt::white));
            result.rimSpecularBottomLeftColor = parseColor("RimSpecularBottomLeftColor", QColor(Qt::white));
            result.rimSpecularBottomRightColor = parseColor("RimSpecularBottomRightColor", QColor(Qt::white));
            result.rimAdaptToRefraction = group.readEntry("RimAdaptToRefraction", false);
            result.rimAdaptMultiplier = std::clamp(group.readEntry("RimAdaptMultiplier", 2), 0, 20) / 10.0;
            result.glassKernel = true;
        } else {
            result.saturation = std::max(0, group.readEntry("Saturation", 150)) / 100.0;
            result.noise = std::max(0, group.readEntry("NoiseStrength", 5));
        }
        return result;
    }

    bool matchesWindow(EffectWindow *w) const
    {
        const Window *window = w ? w->window() : nullptr;
        if (!window) {
            return false;
        }
        const QString resourceClass = window->resourceClass();
        const QString resourceName = window->resourceName();
        bool matches = m_classes.contains(resourceClass) || m_classes.contains(resourceName);
        for (const QRegularExpression &regex : std::as_const(m_patterns)) {
            matches = matches || regex.match(resourceClass).hasMatch() || regex.match(resourceName).hasMatch();
        }
        return matches == m_whitelist;
    }

    qint64 m_stamp = 0;
    bool m_loaded = false;
    bool m_force = true;
    QString m_group;
    QElapsedTimer m_read;
    QStringList m_classes;
    QList<QRegularExpression> m_patterns;
    bool m_whitelist = true;
};

} // namespace KWin
