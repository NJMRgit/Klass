/*
    Tells Klass's effects that kwinrc changed. The settings page writes through KConfigLoader, which sends no kconfig change
    notification, so the effects' KConfigWatchers never fire; KWin's own pages do the same call (Effects.reconfigureEffect),
    which runs Effect::reconfigure on the effect.

    All calls are asynchronous: the settings GUI can apply a theme while KWin is busy reloading effects or
    compiling shaders, and a blocking QDBus call here froze the whole settings window until KWin replied.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>

namespace ReconfigureEffects
{

namespace detail
{

inline QDBusMessage effectMessage(const QString &method, const QString &effect)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
                                                           QStringLiteral("org.kde.kwin.Effects"), method);
    message << effect;
    return message;
}

// Send calls in order without blocking: the reply to one call triggers the
// next, so unloadEffect completes before loadEffect starts.
inline void sendCallSequence(const QDBusConnection &bus, const QList<QPair<QString, QString>> &calls, int index = 0)
{
    if (!bus.isConnected() || index >= calls.size()) {
        return;
    }
    const QPair<QString, QString> &call = calls.at(index);
    const QDBusMessage message = effectMessage(call.first, call.second);
    if (index + 1 >= calls.size()) {
        bus.asyncCall(message);
        return;
    }
    const QDBusPendingCall pending = bus.asyncCall(message);
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        return;
    }
    auto *watcher = new QDBusPendingCallWatcher(pending, app);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                     [bus, calls, index](QDBusPendingCallWatcher *self) {
                         self->deleteLater();
                         sendCallSequence(bus, calls, index + 1);
                     });
}

// Read KWin's active effect list asynchronously (property on current KWin,
// method on older builds), then invoke done. Never waits on the UI thread.
inline void withActiveEffects(const QDBusConnection &bus, std::function<void(const QStringList &)> done)
{
    if (!bus.isConnected()) {
        done({});
        return;
    }
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        done({});
        return;
    }
    QDBusMessage propertyCall = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    propertyCall << QStringLiteral("org.kde.kwin.Effects") << QStringLiteral("activeEffects");
    const QDBusPendingCall pending = bus.asyncCall(propertyCall);
    auto *watcher = new QDBusPendingCallWatcher(pending, app);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                     [bus, done](QDBusPendingCallWatcher *self) {
                         self->deleteLater();
                         const QDBusMessage reply = self->reply();
                         QStringList effects;
                         if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
                             const QVariant value = reply.arguments().constFirst();
                             const QVariant inner = value.canConvert<QDBusVariant>()
                                 ? value.value<QDBusVariant>().variant()
                                 : value;
                             effects = inner.toStringList();
                         }
                         if (!effects.isEmpty()) {
                             done(effects);
                             return;
                         }
                         QDBusMessage message = QDBusMessage::createMethodCall(
                             QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
                             QStringLiteral("org.kde.kwin.Effects"), QStringLiteral("activeEffects"));
                         const QDBusPendingCall fallback = bus.asyncCall(message);
                         QCoreApplication *app2 = QCoreApplication::instance();
                         if (!app2) {
                             done({});
                             return;
                         }
                         auto *fallbackWatcher = new QDBusPendingCallWatcher(fallback, app2);
                         QObject::connect(fallbackWatcher, &QDBusPendingCallWatcher::finished, fallbackWatcher,
                                          [done](QDBusPendingCallWatcher *self2) {
                                              self2->deleteLater();
                                              const QDBusPendingReply<QStringList> reply2 = *self2;
                                              done(reply2.isValid() ? reply2.value() : QStringList{});
                                          });
                     });
}

} // namespace detail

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
inline void sendExternal()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    detail::withActiveEffects(bus, [bus](const QStringList &active) {
        QList<QPair<QString, QString>> calls;
        if (active.contains(QStringLiteral("glassfix"))) {
            calls.append({QStringLiteral("reconfigureEffect"), QStringLiteral("glassfix")});
        }
        if (active.contains(QStringLiteral("kwin4_effect_shapecorners"))) {
            // ShapeCorners does not pick up new colours from reconfigureEffect alone; it needs the
            // unload/load cycle that klass uses. Only do it when the effect is actually running, so a
            // settings Apply cannot accidentally enable an effect the user disabled.
            calls.append({QStringLiteral("unloadEffect"), QStringLiteral("kwin4_effect_shapecorners")});
            calls.append({QStringLiteral("loadEffect"), QStringLiteral("kwin4_effect_shapecorners")});
        }
        detail::sendCallSequence(bus, calls);
    });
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
    detail::withActiveEffects(bus, [bus, glassEnabled, roundedEnabled](const QStringList &active) {
        QList<QPair<QString, QString>> calls;
        if (glassEnabled) {
            if (active.contains(QStringLiteral("glassfix"))) {
                calls.append({QStringLiteral("reconfigureEffect"), QStringLiteral("glassfix")});
            } else {
                calls.append({QStringLiteral("loadEffect"), QStringLiteral("glassfix")});
            }
        } else if (active.contains(QStringLiteral("glassfix"))) {
            calls.append({QStringLiteral("unloadEffect"), QStringLiteral("glassfix")});
        }

        const QString shapeCorners = QStringLiteral("kwin4_effect_shapecorners");
        if (roundedEnabled) {
            if (active.contains(shapeCorners)) {
                calls.append({QStringLiteral("unloadEffect"), shapeCorners});
                calls.append({QStringLiteral("loadEffect"), shapeCorners});
            } else {
                calls.append({QStringLiteral("loadEffect"), shapeCorners});
            }
        } else if (active.contains(shapeCorners)) {
            calls.append({QStringLiteral("unloadEffect"), shapeCorners});
        }
        detail::sendCallSequence(bus, calls);
    });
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
    detail::withActiveEffects(bus, [bus, glassEnabled, roundedEnabled](const QStringList &active) {
        QList<QPair<QString, QString>> calls;
        if (!glassEnabled && active.contains(QStringLiteral("glassfix"))) {
            calls.append({QStringLiteral("unloadEffect"), QStringLiteral("glassfix")});
        }
        const QString shapeCorners = QStringLiteral("kwin4_effect_shapecorners");
        if (!roundedEnabled && active.contains(shapeCorners)) {
            calls.append({QStringLiteral("unloadEffect"), shapeCorners});
        }
        detail::sendCallSequence(bus, calls);
    });
}

} // namespace ReconfigureEffects
