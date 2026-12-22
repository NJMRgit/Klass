/*
    Shared theme colours: the one place that derives a palette and publishes it to every
    effect that paints on the desktop.

    The theme script used to write [Effect-blurplus] (Glass) and [Round-Corners] (ShapeCorners)
    from a shell script, one kwriteconfig6 call at a time, and Klass knew nothing about it.
    That is why colours drifted apart: Klass's own effects read [Script-klass]/kdeglobals,
    while the external effects were reconfigured from a different tool, and the old "glass"
    effect name made the Glass reconfigure a silent no-op.

    This helper owns the *shared* part: from one accent colour it derives the Glass tint and
    the outline/shadow colours, writes them to their original kwinrc groups (the locations
    users' configs already use), then asks ReconfigureEffects to refresh all effects in step.
    It is used by Klass's settings page and by anything else in Klass that changes the theme.

    License: GPL-3.0-or-later.
*/
#pragma once

#include <QColor>
#include <QRgb>
#include <QString>

#include <KConfigGroup>
#include <KSharedConfig>

#include "ReconfigureEffects.h"

namespace SharedTheme
{

// The per-mode fields klass stores. The shell script remains the persistence format
// (see ThemePanel): these are just the values that end up in the shared kwinrc groups.
struct Colors
{
    QRgb tint = 0;           // #AARRGGBB, as Glass expects (KlassColor's #RRGGBBAA is the reverse)
    QColor outlineActive;
    QColor outlineInactive;
    QColor shadowActive;
    QColor shadowInactive;
};

inline QString rgbList(const QColor &c)
{
    return QStringLiteral("%1,%2,%3").arg(c.red()).arg(c.green()).arg(c.blue());
}

// Theme script _apply_generated_colors(): boost HLS saturation and tame lightness for the active
// colour, then desaturate/darken it for the inactive pair. Kept identical so a theme made in
// Klass looks the same as one made with klass.
inline Colors derive(QRgb accent, int tintAlpha = 0x50)
{
    float h = 0, s = 0, l = 0;
    QColor(accent).toHsl().getHslF(&h, &s, &l);

    auto fromHls = [](qreal hh, qreal ll, qreal ss) {
        return QColor::fromHslF(hh, ss, ll); // Qt is HSL (h,s,l); colorsys is HLS (h,l,s)
    };

    const qreal activeS = qMin(s * 2.5, 1.0);
    const qreal activeL = qMin(l * (l < 0.5 ? 2.0 : 1.0), 0.75);
    const QColor active = fromHls(h, activeL, activeS);
    const QColor inactive = fromHls(h, activeL * 0.85, activeS * 0.5);

    Colors out;
    out.tint = qRgba(active.red(), active.green(), active.blue(), tintAlpha);
    out.outlineActive = active;
    out.outlineInactive = inactive;
    out.shadowActive = active;
    out.shadowInactive = inactive;
    return out;
}

// Write the shared colours to the same groups and keys klass used, in one KConfig sync.
// Returns false only when there was nothing to write.
inline bool write(const Colors &c)
{
    auto rc = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    if (!rc) {
        return false;
    }
    KConfigGroup blur(rc, QStringLiteral("Effect-blurplus"));
    KConfigGroup corners(rc, QStringLiteral("Round-Corners"));

    // Glass stores TintColor as #AARRGGBB (alpha first). Notify makes KConfigWatcher listeners reload live.
    blur.writeEntry(QStringLiteral("TintColor"), QStringLiteral("#%1").arg(c.tint, 8, 16, QLatin1Char('0')), KConfigBase::Notify);

    // ShapeCorners stores these as "r,g,b" strings; both outline layers follow the accent.
    corners.writeEntry(QStringLiteral("OutlineColor"), rgbList(c.outlineActive), KConfigBase::Notify);
    corners.writeEntry(QStringLiteral("SecondOutlineColor"), rgbList(c.outlineActive), KConfigBase::Notify);
    corners.writeEntry(QStringLiteral("InactiveOutlineColor"), rgbList(c.outlineInactive), KConfigBase::Notify);
    corners.writeEntry(QStringLiteral("InactiveSecondOutlineColor"), rgbList(c.outlineInactive), KConfigBase::Notify);
    corners.writeEntry(QStringLiteral("ShadowColor"), rgbList(c.shadowActive), KConfigBase::Notify);
    corners.writeEntry(QStringLiteral("InactiveShadowColor"), rgbList(c.shadowInactive), KConfigBase::Notify);

    rc->sync();
    return true;
}

// Publish: write, then refresh every effect that consumes these keys. Calling the reload
// *after* sync is what makes the colours change on screen in the same Apply instead of at
// the next KWin restart.
inline void apply(const Colors &c)
{
    if (write(c)) {
        ReconfigureEffects::sendExternal();
        ReconfigureEffects::send();
    }
}

} // namespace SharedTheme
