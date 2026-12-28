/*
    niri's Mod+middle-button drag (input/spatial_movement_grab.rs), the part that two effects share. License: GPL-3.0-or-later.

    Mod is the modifier of Plasma's window actions ([MouseBindings] CommandAllKey, Meta unless the user changed it), the same
    one that makes Mod+left drag move a window. A drag that goes horizontally scrolls the view (klass_swipe), one that goes
    vertically switches the workspace (klass_desktop_switch); the axis is chosen after 8 px of travel, like niri.
*/
#pragma once

#include <KConfigGroup>
#include <KSharedConfig>

#include <QRegularExpression>
#include <QString>
#include <Qt>

#include <effect/effecthandler.h>

namespace PointerGrab
{

// niri: "Threshold copied from GTK 4."
static constexpr double AxisLockDistance = 8.0;

// Everything mayStart()/clickCommand() need, read from kwinrc in one reparse. The input path used to reparse the
// file three times per middle click (modifier, enabled, pointerBinds); callers should read this once per event.
struct Settings
{
    Qt::KeyboardModifier modifier = Qt::MetaModifier;
    bool enabled = true;
    QString pointerBinds;
    QString clickCommand = QStringLiteral("toggle raise and lower");
};

inline Settings readSettings()
{
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    const KConfigGroup mouse = config->group(QStringLiteral("MouseBindings"));
    const KConfigGroup script = config->group(QStringLiteral("Script-klass"));
    Settings settings;
    const QString name = mouse.readEntry("CommandAllKey", QStringLiteral("Meta"));
    settings.modifier = name == QLatin1String("Alt") ? Qt::AltModifier : Qt::MetaModifier;
    settings.enabled = script.readEntry("middleDragScroll", true);
    settings.pointerBinds = script.readEntry("pointerBinds", QString());
    settings.clickCommand = mouse.readEntry("CommandAll2", QStringLiteral("Toggle raise and lower")).toLower();
    return settings;
}

inline Qt::KeyboardModifier modifier()
{
    return readSettings().modifier;
}

// niri checks the binds first: a MouseMiddle bind (Klass's `pointerBinds` setting) for exactly the modifiers held wins over
// the drag, as KWin matches pointer shortcuts on the exact modifiers (Meta+Shift+MouseMiddle leaves Meta+middle to the drag)
inline bool middleIsBound(const QString &binds, Qt::KeyboardModifiers held)
{
    held &= Qt::MetaModifier | Qt::AltModifier | Qt::ControlModifier | Qt::ShiftModifier;
    for (const QString &entry : binds.split(QRegularExpression(QStringLiteral("[;\r\n]")), Qt::SkipEmptyParts)) {
        const int equals = entry.indexOf(QLatin1Char('='));
        if (equals < 0 || entry.mid(equals + 1).section(QLatin1Char('@'), 0, 0).trimmed().isEmpty()) {
            continue;
        }
        QStringList keys = entry.left(equals).trimmed().split(QLatin1Char('+'));
        if (keys.takeLast().trimmed() != QLatin1String("MouseMiddle")) {
            continue;
        }
        Qt::KeyboardModifiers modifiers;
        bool valid = true;
        for (QString key : std::as_const(keys)) {
            key = key.trimmed();
            if (key == QLatin1String("Meta")) {
                modifiers |= Qt::MetaModifier;
            } else if (key == QLatin1String("Alt")) {
                modifiers |= Qt::AltModifier;
            } else if (key == QLatin1String("Ctrl")) {
                modifiers |= Qt::ControlModifier;
            } else if (key == QLatin1String("Shift")) {
                modifiers |= Qt::ShiftModifier;
            } else {
                valid = false; // registerPointerBinds skips such an entry, so it takes nothing from the drag
            }
        }
        if (valid && modifiers == held) {
            return true;
        }
    }
    return false;
}

inline bool middleIsBound(Qt::KeyboardModifiers held)
{
    const Settings settings = readSettings();
    return middleIsBound(settings.pointerBinds, held);
}

// Klass's `middleDragScroll` setting (kwinrc [Script-klass], default on): off gives Mod+middle back to Plasma's window actions
inline bool enabled()
{
    return readSettings().enabled;
}

// Klass's `touchscreenGestures` setting (kwinrc [Script-klass], default off: niri has no touchscreen swipes of its own):
// the touchpad gesture binds (3 or 4 fingers) also work on a touchscreen
inline bool touchscreenGestures()
{
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    return config->group(QStringLiteral("Script-klass")).readEntry("touchscreenGestures", false);
}

// the name of what Plasma does on Mod+middle click ([MouseBindings] CommandAll2)
inline QString clickCommand()
{
    return readSettings().clickCommand;
}

// niri starts it when no grab is going (a window being moved or resized is one) and the overview, the screenshot UI and
// the lock screen are not up
inline bool mayStart(Qt::KeyboardModifiers modifiers)
{
    // every middle click asks: the settings file is read only when Meta or Alt is held (the modifier is one of them),
    // and then parsed once for all three lookups below.
    if (!(modifiers & (Qt::MetaModifier | Qt::AltModifier))) {
        return false;
    }
    const Settings settings = readSettings();
    if (!modifiers.testFlag(settings.modifier) || KWin::effects->isScreenLocked() || !settings.enabled) {
        return false;
    }
    if (KWin::effects->hasActiveFullScreenEffect()) {
        const KWin::Effect *active = KWin::effects->activeFullScreenEffect();
        if (active && QString::fromLatin1(active->metaObject()->className()).contains(QLatin1String("Overview"))) {
            return false;
        }
    }
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        if (w->isUserMove() || w->isUserResize()) {
            return false;
        }
    }
    return !middleIsBound(settings.pointerBinds, modifiers);
}

} // namespace PointerGrab
