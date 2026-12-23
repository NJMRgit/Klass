/*
    Tells Klass's effects that kwinrc changed. The settings page writes through KConfigLoader, which sends no kconfig change
    notification, so the effects' KConfigWatchers never fire; KWin's own pages do the same call (Effects.reconfigureEffect),
    which runs Effect::reconfigure on the effect.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusReply>
#include <QString>
#include <QStringList>
#include <QVariant>

namespace ReconfigureEffects
{

inline QStringList names()
{
    return {QStringLiteral("klass_decorations"), QStringLiteral("klass_motion"), QStringLiteral("klass_swipe"), QStringLiteral("klass_overview"),
            QStringLiteral("klass_desktop_switch")};
}

inline void send()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    for (const QString &name : names()) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"), QStringLiteral("org.kde.kwin.Effects"),
                                                              QStringLiteral("reconfigureEffect"));
        message << name;
        bus.asyncCall(message);
    }
}

// The theme colours Klass shares with the rest of the desktop live in kwinrc groups owned by two
// *external* effects: [Effect-blurplus] (the blur plugin, installed as "glassfix" since it was
// renamed from "glass") and [Round-Corners] (ShapeCorners). Writing the config is not enough:
// without a reload the on-screen colours stay stale until KWin restarts. This is the same mismatch
// klass hit when it called reconfigureEffect on the old "glass" name - that was a silent no-op.
// Keep the external effects in step with Klass whenever a settings page applies shared colours.
inline QStringList activeEffects()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return {};
    }
    // activeEffects is a D-Bus property on current KWin; older builds exposed it as a method.
    QDBusMessage propertyCall = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    propertyCall << QStringLiteral("org.kde.kwin.Effects") << QStringLiteral("activeEffects");
    const QDBusMessage propertyReply = bus.call(propertyCall, QDBus::Block);
    if (propertyReply.type() == QDBusMessage::ReplyMessage && !propertyReply.arguments().isEmpty()) {
        const QVariant value = propertyReply.arguments().constFirst();
        const QVariant inner = value.canConvert<QDBusVariant>() ? value.value<QDBusVariant>().variant() : value;
        const QStringList effects = inner.toStringList();
        if (!effects.isEmpty()) {
            return effects;
        }
    }
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"), QStringLiteral("org.kde.kwin.Effects"),
                                                          QStringLiteral("activeEffects"));
    QDBusReply<QStringList> reply = bus.call(message);
    return reply.isValid() ? reply.value() : QStringList{};
}

inline void sendExternal()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    const QStringList active = activeEffects();
    auto call = [&bus](const QString &method, const QString &effect) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"), QStringLiteral("org.kde.kwin.Effects"),
                                                              method);
        message << effect;
        bus.call(message, QDBus::Block); // ordered: unload must finish before load
    };

    if (active.contains(QStringLiteral("glassfix"))) {
        call(QStringLiteral("reconfigureEffect"), QStringLiteral("glassfix"));
    }
    if (active.contains(QStringLiteral("kwin4_effect_shapecorners"))) {
        // ShapeCorners does not pick up new colours from reconfigureEffect alone; it needs the
        // unload/load cycle that klass uses. Only do it when the effect is actually running, so a
        // settings Apply cannot accidentally enable an effect the user disabled.
        call(QStringLiteral("unloadEffect"), QStringLiteral("kwin4_effect_shapecorners"));
        call(QStringLiteral("loadEffect"), QStringLiteral("kwin4_effect_shapecorners"));
    }
}

// Klass's Appearance tab owns the on/off switches for the two bundled effects. Apply writes their
// Plugins keys and then calls this: load a newly enabled effect, unload a disabled one, and tell
// running effects to reread kwinrc.
inline void syncExternal(bool glassEnabled, bool roundedEnabled)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    const QStringList active = activeEffects();
    auto call = [&bus](const QString &method, const QString &effect) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"), QStringLiteral("org.kde.kwin.Effects"),
                                                              method);
        message << effect;
        bus.call(message, QDBus::Block);
    };

    if (glassEnabled) {
        if (active.contains(QStringLiteral("glassfix"))) {
            call(QStringLiteral("reconfigureEffect"), QStringLiteral("glassfix"));
        } else {
            call(QStringLiteral("loadEffect"), QStringLiteral("glassfix"));
        }
    } else if (active.contains(QStringLiteral("glassfix"))) {
        call(QStringLiteral("unloadEffect"), QStringLiteral("glassfix"));
    }

    const QString shapeCorners = QStringLiteral("kwin4_effect_shapecorners");
    if (roundedEnabled) {
        if (active.contains(shapeCorners)) {
            call(QStringLiteral("unloadEffect"), shapeCorners);
            call(QStringLiteral("loadEffect"), shapeCorners);
        } else {
            call(QStringLiteral("loadEffect"), shapeCorners);
        }
    } else if (active.contains(shapeCorners)) {
        call(QStringLiteral("unloadEffect"), shapeCorners);
    }
}

// During a theme switch the theme script writes the new colours and reloads the active external
// effects itself. Only unload effects that the new mode turns off now, so they stop running
// before the script finishes; reloading an active effect here would flash the previous mode's
// colours and temporarily take ShapeCorners' mask off the native window shadow.
inline void syncExternalDisableOnly(bool glassEnabled, bool roundedEnabled)
{
    if (glassEnabled && roundedEnabled) {
        return;
    }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    const QStringList active = activeEffects();
    auto call = [&bus](const QString &method, const QString &effect) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"), QStringLiteral("org.kde.kwin.Effects"),
                                                              method);
        message << effect;
        bus.call(message, QDBus::Block);
    };
    if (!glassEnabled && active.contains(QStringLiteral("glassfix"))) {
        call(QStringLiteral("unloadEffect"), QStringLiteral("glassfix"));
    }
    const QString shapeCorners = QStringLiteral("kwin4_effect_shapecorners");
    if (!roundedEnabled && active.contains(shapeCorners)) {
        call(QStringLiteral("unloadEffect"), shapeCorners);
    }
}

} // namespace ReconfigureEffects
