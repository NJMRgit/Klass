/*
    Tells Kiri's effects that kwinrc changed. The settings page writes through KConfigLoader, which sends no kconfig change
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

namespace ReconfigureEffects
{

inline QStringList names()
{
    return {QStringLiteral("kiri_decorations"), QStringLiteral("kiri_motion"), QStringLiteral("kiri_swipe"), QStringLiteral("kiri_overview"),
            QStringLiteral("kiri_desktop_switch")};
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

// The theme colours Kiri shares with the rest of the desktop live in kwinrc groups owned by two
// *external* effects: [Effect-blurplus] (the blur plugin, installed as "glassfix" since it was
// renamed from "glass") and [Round-Corners] (ShapeCorners). Writing the config is not enough:
// without a reload the on-screen colours stay stale until KWin restarts. This is the same mismatch
// blsw hit when it called reconfigureEffect on the old "glass" name - that was a silent no-op.
// Keep the external effects in step with Kiri whenever a settings page applies shared colours.
inline QStringList activeEffects()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return {};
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
        // unload/load cycle that blsw uses. Only do it when the effect is actually running, so a
        // settings Apply cannot accidentally enable an effect the user disabled.
        call(QStringLiteral("unloadEffect"), QStringLiteral("kwin4_effect_shapecorners"));
        call(QStringLiteral("loadEffect"), QStringLiteral("kwin4_effect_shapecorners"));
    }
}

} // namespace ReconfigureEffects
