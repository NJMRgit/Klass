#include "settings.h"
#include "blurconfig.h"

#include <QColor>
#include <algorithm>
#include <cmath>

namespace KWin
{
namespace
{
// kwinrc can be edited by hand: reject NaN/Infinity and clamp every numeric setting to a sane shader range.
float finiteClamped(double value, double lo, double hi, double fallback)
{
    if (!std::isfinite(value)) {
        value = fallback;
    }
    return static_cast<float>(std::clamp(value, lo, hi));
}

int clampedInt(int value, int lo, int hi)
{
    return std::clamp(value, lo, hi);
}

QString validColorOr(const QString &value, const QString &fallback)
{
    const QColor color(value);
    return color.isValid() ? color.name(QColor::HexArgb) : fallback;
}
} // namespace


QStringList parseWindowClasses(const QString &input)
{
    QStringList result;
    const auto blank = QStringLiteral("blank");
    for (const auto &line : input.split("\n", Qt::SkipEmptyParts)) {
        QString unescaped = "";
        bool consumed = false;
        for (qsizetype i = 0; i < line.size(); i++) {
            const auto character = line[i];
            if (character == QChar('$') && !consumed) {
                consumed = true;
                continue;
            }
            if (consumed) {
                const qsizetype skips = blank.size();
                if (line.mid(i, skips) == blank) {
                    consumed = false;
                    i += skips - 1;
                    continue;
                }
            }
            consumed = false;
            unescaped += character;
        }
        if (consumed) {
            unescaped += QChar('$');
        }
        result << unescaped;
    }
    return result;
}

void BlurSettings::read()
{
    BlurConfig::self()->read();

    general.blurStrength = clampedInt(BlurConfig::blurStrength(), 1, 15) - 1;
    general.noiseStrength = clampedInt(BlurConfig::noiseStrength(), 0, 64);
    general.decorationBlurStrength = clampedInt(BlurConfig::decorationBlurStrength(), 1, 15) - 1;
    general.decorationNoiseStrength = clampedInt(BlurConfig::decorationNoiseStrength(), 0, 64);
    general.dockBlurStrength = clampedInt(BlurConfig::dockBlurStrength(), 1, 15) - 1;
    general.dockNoiseStrength = clampedInt(BlurConfig::dockNoiseStrength(), 0, 64);
    general.brightness = finiteClamped(BlurConfig::brightness(), 0.0, 10.0, 1.0);
    general.saturation = finiteClamped(BlurConfig::saturation(), 0.0, 10.0, 1.0);
    general.contrast = finiteClamped(BlurConfig::contrast(), 0.0, 10.0, 1.0);
    general.oklabSaturation = BlurConfig::oklabSaturation();

    const auto finetuneScale = [](int finetune) {
        return 0.5f + std::clamp(finetune, 0, 10) * 0.13f;
    };
    general.blurRadius = finetuneScale(BlurConfig::blurFinetune());
    general.upsampleOffset = general.blurRadius;
    general.dockBlurRadius = finetuneScale(BlurConfig::dockBlurFinetune());
    general.dockUpsampleOffset = general.dockBlurRadius;
    general.saturationCompensation = BlurConfig::blurSaturationCompensation();

    general.tintColor = validColorOr(BlurConfig::tintColor(), QStringLiteral("#00000000"));
    general.useWindowPaletteTint = BlurConfig::useWindowPaletteTint();
    general.autoTintAlpha = BlurConfig::autoTintAlpha();
    const float autoTintAlphaMin = clampedInt(BlurConfig::autoTintAlphaMin(), 0, 100) / 100.0f;
    const float autoTintAlphaMax = clampedInt(BlurConfig::autoTintAlphaMax(), 0, 100) / 100.0f;
    general.autoTintAlphaMin = std::min(autoTintAlphaMin, autoTintAlphaMax);
    general.autoTintAlphaMax = std::max(autoTintAlphaMin, autoTintAlphaMax);
    general.glowColor = validColorOr(BlurConfig::glowColor(), QStringLiteral("#FFFFFFFF"));
    general.rimGlow = BlurConfig::rimGlow();
    general.glowOffset = clampedInt(BlurConfig::glowOffset(), -100, 100) / 100.0f;
    general.rimGlowColorMix = BlurConfig::rimGlowColorMix();
    general.rimSpecular = BlurConfig::rimSpecular();
    general.rimSpecularScale = clampedInt(BlurConfig::rimSpecularScale(), 0, 20) / 10.0f;
    general.rimWidth = clampedInt(BlurConfig::rimWidth(), 10, 40) / 10.0f;
    general.rimSpecularTopLeft = BlurConfig::rimSpecularTopLeft();
    general.rimSpecularTopRight = BlurConfig::rimSpecularTopRight();
    general.rimSpecularBottomLeft = BlurConfig::rimSpecularBottomLeft();
    general.rimSpecularBottomRight = BlurConfig::rimSpecularBottomRight();
    general.rimSpecularTopLeftColor = validColorOr(BlurConfig::rimSpecularTopLeftColor(), QStringLiteral("#FFFFFFFF"));
    general.rimSpecularTopRightColor = validColorOr(BlurConfig::rimSpecularTopRightColor(), QStringLiteral("#FFFFFFFF"));
    general.rimSpecularBottomLeftColor = validColorOr(BlurConfig::rimSpecularBottomLeftColor(), QStringLiteral("#FFFFFFFF"));
    general.rimSpecularBottomRightColor = validColorOr(BlurConfig::rimSpecularBottomRightColor(), QStringLiteral("#FFFFFFFF"));
    general.rimAdaptToRefraction = BlurConfig::rimAdaptToRefraction();
    general.rimAdaptMultiplier = clampedInt(BlurConfig::rimAdaptMultiplier(), 0, 20) / 10.0f;
    general.edgeLighting = BlurConfig::edgeLighting();
    general.edgeLightingDock = BlurConfig::edgeLightingDock();
    general.edgeLightingTooltip = BlurConfig::edgeLightingTooltip();
    general.excludeDocks = BlurConfig::excludeDocks();
    general.excludeDecorations = BlurConfig::excludeDecorations();
    general.excludeWidgets = BlurConfig::excludeWidgets();
    general.excludeTooltips = BlurConfig::excludeTooltips();
    general.excludeMenus = BlurConfig::excludeMenus();
    general.excludeOSD = BlurConfig::excludeOSD();

    forceBlur.windowClasses = parseWindowClasses(BlurConfig::windowClasses());
    forceBlur.windowClassMatchingMode = BlurConfig::blurMatching() ? WindowClassMatchingMode::Whitelist : WindowClassMatchingMode::Blacklist;
    forceBlur.decorWindowClasses = parseWindowClasses(BlurConfig::decorWindowClasses());
    forceBlur.decorWindowClassMatchingMode = !BlurConfig::blurDecorations() ? WindowClassMatchingMode::Whitelist : WindowClassMatchingMode::Blacklist;
    forceBlur.blurMenus = BlurConfig::blurMenus();
    forceBlur.blurDocks = BlurConfig::blurDocks();

    roundedCorners.windowTopRadius = finiteClamped(BlurConfig::topCornerRadius(), 0.0, 1000.0, 0.0);
    roundedCorners.windowBottomRadius = finiteClamped(BlurConfig::bottomCornerRadius(), 0.0, 1000.0, 0.0);
    roundedCorners.menuRadius = finiteClamped(BlurConfig::menuCornerRadius(), 0.0, 1000.0, 0.0);
    roundedCorners.dockRadius = finiteClamped(BlurConfig::dockCornerRadius(), 0.0, 1000.0, 0.0);
    roundedCorners.useDeclaredCornerRadius = BlurConfig::useDeclaredCornerRadius();
    roundedCorners.ignoreContentBlurRegion = BlurConfig::ignoreContentBlurRegion();
    roundedCorners.roundMaximized = BlurConfig::roundCornersOfMaximizedWindows();
    roundedCorners.dynamicCorners = BlurConfig::dynamicCorners();
    roundedCorners.dynamicCornersExcludeWindows = BlurConfig::dynamicCornersExcludeWindows();
    roundedCorners.dynamicCornersExcludeDocks = BlurConfig::dynamicCornersExcludeDocks();
    roundedCorners.dynamicCornersExcludeTooltips = BlurConfig::dynamicCornersExcludeTooltips();
    roundedCorners.dynamicCornersExcludeMenus = BlurConfig::dynamicCornersExcludeMenus();

    refraction.edgeSizePixels = finiteClamped(BlurConfig::refractionEdgeSize(), 0.0, 100.0, 20.0) * 10.0f;
    refraction.refractionStrength = finiteClamped(BlurConfig::refractionStrength(), 0.0, 20.0, 0.0) / 20.0f;
    refraction.refractionNormalPow = finiteClamped(BlurConfig::refractionNormalPow(), 2.0, 22.0, 2.0) / 2.0f;
    refraction.refractionRGBFringing = finiteClamped(BlurConfig::refractionRGBFringing(), 0.0, 20.0, 0.0) / 20.0f;
    refraction.refractionOffsetStrength = finiteClamped(BlurConfig::refractionOffsetStrength(), 0.0, 20.0, 8.0) / 2.0f;
    refraction.refractionBevelIntensity = clampedInt(BlurConfig::refractionBevelIntensity(), 0, 20) / 10.0f;
    refraction.physicallyBased = BlurConfig::physicallyBasedRefraction();
    refraction.bodyRefraction = BlurConfig::bodyRefraction();
    refraction.bodyRefractionReach = static_cast<float>(clampedInt(BlurConfig::bodyRefractionReach(), 0, 80));
    refraction.bodyRefractionStrength = clampedInt(BlurConfig::bodyRefractionStrength(), 0, 100) / 100.0f;
    refraction.excludeWindows = BlurConfig::refractionExcludeWindows();
    refraction.excludeWidgets = BlurConfig::refractionExcludeWidgets();
    refraction.excludeDocks = BlurConfig::refractionExcludeDocks();
    refraction.excludeMenus = BlurConfig::refractionExcludeMenus();
    refraction.excludeTooltips = BlurConfig::refractionExcludeTooltips();
    refraction.excludeOSD = BlurConfig::refractionExcludeOSD();
}

}
