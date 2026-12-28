/*
    Tells Klass's effects that kwinrc changed. The settings page writes through KConfigLoader, which sends no kconfig change
    notification, so the effects' KConfigWatchers never fire; KWin's own pages do the same call (Effects.reconfigureEffect),
    which runs Effect::reconfigure on the effect.

    All calls are asynchronous: the settings GUI can apply a theme while KWin is busy reloading effects or
    compiling shaders, and a blocking QDBus call here froze the whole settings window until KWin replied.
    Mutations are serialized through one queue; a newer sync request drops older queued/looked-up sequences, and
    failed replies are logged instead of silently continuing.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDebug>
#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <utility>

namespace ReconfigureEffects
{

namespace detail
{

using Completion = std::function<void(bool ok, const QString &error)>;

struct Call
{
    QString method;
    QString effect;
};

struct Sequence
{
    quint64 id = 0;
    QString family;
    quint64 generation = 0;
    bool dropIfStale = false;
    bool stopOnError = true;
    QList<Call> calls;
    Completion done;
};

struct State
{
    QList<Sequence> queue;
    bool running = false;
    quint64 nextId = 1;
    QHash<QString, quint64> generations;
};

inline State &state()
{
    static State s;
    return s;
}

inline quint64 bumpGeneration(const QString &family)
{
    State &st = state();
    const quint64 next = st.generations.value(family, 0) + 1;
    st.generations.insert(family, next);
    return next;
}

inline QDBusMessage effectMessage(const QString &method, const QString &effect)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
                                                           QStringLiteral("org.kde.kwin.Effects"), method);
    message << effect;
    return message;
}

inline void runNext();
inline void executeCall(const Sequence &sequence, int index, const QString &firstError);

inline void finishSequence(const Sequence &sequence, bool ok, const QString &error)
{
    State &st = state();
    st.running = false;
    if (sequence.done) {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
        try {
            sequence.done(ok, error);
        } catch (...) {
            qWarning() << "ReconfigureEffects: completion callback failed";
        }
#else
        sequence.done(ok, error);
#endif
    }
    runNext();
}

inline void executeCall(const Sequence &sequence, int index, const QString &firstError)
{
    if (index >= sequence.calls.size()) {
        finishSequence(sequence, firstError.isEmpty(), firstError);
        return;
    }
    QDBusConnection bus = QDBusConnection::sessionBus();
    QCoreApplication *app = QCoreApplication::instance();
    if (!bus.isConnected() || !app) {
        const QString error = QStringLiteral("%1 %2: D-Bus session bus is not available")
                                  .arg(sequence.calls.at(index).method, sequence.calls.at(index).effect);
        qWarning().noquote() << "ReconfigureEffects:" << error;
        finishSequence(sequence, false, error);
        return;
    }
    const Call call = sequence.calls.at(index);
    const QDBusMessage message = effectMessage(call.method, call.effect);
    const QDBusPendingCall pending = bus.asyncCall(message);
    auto *watcher = new QDBusPendingCallWatcher(pending, app);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                     [sequence, index, firstError](QDBusPendingCallWatcher *self) {
                         self->deleteLater();
                         const QDBusMessage reply = self->reply();
                         if (reply.type() == QDBusMessage::ErrorMessage) {
                             const QString error = QStringLiteral("%1 %2: %3")
                                                       .arg(sequence.calls.at(index).method,
                                                            sequence.calls.at(index).effect,
                                                            reply.errorMessage());
                             qWarning().noquote() << "ReconfigureEffects:" << error;
                             if (sequence.stopOnError) {
                                 finishSequence(sequence, false, error);
                                 return;
                             }
                             const QString nextError = firstError.isEmpty() ? error : firstError;
                             if (index + 1 >= sequence.calls.size()) {
                                 finishSequence(sequence, false, nextError);
                             } else {
                                 executeCall(sequence, index + 1, nextError);
                             }
                             return;
                         }
                         if (index + 1 >= sequence.calls.size()) {
                             finishSequence(sequence, firstError.isEmpty(), firstError);
                         } else {
                             executeCall(sequence, index + 1, firstError);
                         }
                     });
}

inline void runNext()
{
    State &st = state();
    if (st.running) {
        return;
    }
    while (!st.queue.isEmpty()) {
        Sequence sequence = st.queue.takeFirst();
        if (sequence.dropIfStale && sequence.generation != st.generations.value(sequence.family)) {
            // A newer request superseded this one before it started; skip it rather than toggling stale state.
            if (sequence.done) {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
                try {
                    sequence.done(false, QStringLiteral("superseded"));
                } catch (...) {
                }
#else
                sequence.done(false, QStringLiteral("superseded"));
#endif
            }
            continue;
        }
        st.running = true;
        if (sequence.calls.isEmpty()) {
            finishSequence(sequence, true, QString());
            return;
        }
        executeCall(sequence, 0, QString());
        return;
    }
}

inline void enqueueSequence(const QString &family, quint64 generation, bool dropIfStale, bool stopOnError,
                            QList<Call> calls, Completion done = {})
{
    State &st = state();
    if (dropIfStale && generation != st.generations.value(family)) {
        if (done) {
            done(false, QStringLiteral("superseded"));
        }
        return;
    }
    Sequence sequence;
    sequence.id = st.nextId++;
    sequence.family = family;
    sequence.generation = generation;
    sequence.dropIfStale = dropIfStale;
    sequence.stopOnError = stopOnError;
    sequence.calls = std::move(calls);
    sequence.done = std::move(done);
    st.queue.append(std::move(sequence));
    runNext();
}

// Send calls in order without blocking: the reply to one call triggers the
// next, so unloadEffect completes before loadEffect starts.
inline void sendCallSequence(const QDBusConnection &bus, const QList<QPair<QString, QString>> &calls, int index = 0)
{
    if (!bus.isConnected() || index >= calls.size()) {
        return;
    }
    QList<Call> converted;
    for (int i = index; i < calls.size(); ++i) {
        converted.append(Call{calls.at(i).first, calls.at(i).second});
    }
    enqueueSequence(QString(), 0, false, true, std::move(converted));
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
                         if (reply.type() == QDBusMessage::ErrorMessage) {
                             qWarning().noquote() << "ReconfigureEffects: activeEffects property query failed:"
                                                  << reply.errorMessage();
                         }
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
                                              const QDBusMessage reply2Message = self2->reply();
                                              if (reply2Message.type() == QDBusMessage::ErrorMessage) {
                                                  qWarning().noquote() << "ReconfigureEffects: activeEffects query failed:"
                                                                       << reply2Message.errorMessage();
                                              }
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

// Send an ordered list of effect D-Bus mutations (e.g. reconfigure, unload, load) through the serialized queue.
// The optional completion runs once the sequence finishes; errors are also logged to the journal.
inline void sendCalls(const QList<QPair<QString, QString>> &calls, detail::Completion done = {})
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        const QString error = QStringLiteral("D-Bus session bus is not available");
        qWarning().noquote() << "ReconfigureEffects:" << error;
        if (done) {
            done(false, error);
        }
        return;
    }
    QList<detail::Call> converted;
    converted.reserve(calls.size());
    for (const auto &call : calls) {
        converted.append(detail::Call{call.first, call.second});
    }
    detail::enqueueSequence(QString(), 0, false, true, std::move(converted), std::move(done));
}

inline void send()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    const QString family = QStringLiteral("send");
    const quint64 generation = detail::bumpGeneration(family);
    QList<detail::Call> calls;
    for (const QString &name : names()) {
        calls.append(detail::Call{QStringLiteral("reconfigureEffect"), name});
    }
    // A single effect failing to reconfigure must not stop the others; errors are still logged/reported.
    detail::enqueueSequence(family, generation, true, false, std::move(calls));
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
    const QString family = QStringLiteral("sendExternal");
    const quint64 generation = detail::bumpGeneration(family);
    detail::withActiveEffects(bus, [generation](const QStringList &active) {
        if (detail::state().generations.value(QStringLiteral("sendExternal")) != generation) {
            return; // a newer request superseded this lookup
        }
        QList<detail::Call> calls;
        if (active.contains(QStringLiteral("glassfix"))) {
            calls.append(detail::Call{QStringLiteral("reconfigureEffect"), QStringLiteral("glassfix")});
        }
        if (active.contains(QStringLiteral("kwin4_effect_shapecorners"))) {
            // ShapeCorners does not pick up new colours from reconfigureEffect alone; it needs the
            // unload/load cycle that klass uses. Only do it when the effect is actually running, so a
            // settings Apply cannot accidentally enable an effect the user disabled.
            calls.append(detail::Call{QStringLiteral("unloadEffect"), QStringLiteral("kwin4_effect_shapecorners")});
            calls.append(detail::Call{QStringLiteral("loadEffect"), QStringLiteral("kwin4_effect_shapecorners")});
        }
        if (!calls.isEmpty()) {
            detail::enqueueSequence(QStringLiteral("sendExternal"), generation, true, true, std::move(calls));
        }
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
    const QString family = QStringLiteral("syncExternal");
    const quint64 generation = detail::bumpGeneration(family);
    detail::withActiveEffects(bus, [glassEnabled, roundedEnabled, generation](const QStringList &active) {
        if (detail::state().generations.value(QStringLiteral("syncExternal")) != generation) {
            return; // a newer sync request superseded this lookup
        }
        QList<detail::Call> calls;
        if (glassEnabled) {
            if (active.contains(QStringLiteral("glassfix"))) {
                calls.append(detail::Call{QStringLiteral("reconfigureEffect"), QStringLiteral("glassfix")});
            } else {
                calls.append(detail::Call{QStringLiteral("loadEffect"), QStringLiteral("glassfix")});
            }
        } else if (active.contains(QStringLiteral("glassfix"))) {
            calls.append(detail::Call{QStringLiteral("unloadEffect"), QStringLiteral("glassfix")});
        }

        const QString shapeCorners = QStringLiteral("kwin4_effect_shapecorners");
        if (roundedEnabled) {
            if (active.contains(shapeCorners)) {
                calls.append(detail::Call{QStringLiteral("unloadEffect"), shapeCorners});
                calls.append(detail::Call{QStringLiteral("loadEffect"), shapeCorners});
            } else {
                calls.append(detail::Call{QStringLiteral("loadEffect"), shapeCorners});
            }
        } else if (active.contains(shapeCorners)) {
            calls.append(detail::Call{QStringLiteral("unloadEffect"), shapeCorners});
        }
        if (!calls.isEmpty()) {
            detail::enqueueSequence(QStringLiteral("syncExternal"), generation, true, true, std::move(calls));
        }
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
    const QString family = QStringLiteral("syncExternal");
    const quint64 generation = detail::bumpGeneration(family);
    detail::withActiveEffects(bus, [glassEnabled, roundedEnabled, generation](const QStringList &active) {
        if (detail::state().generations.value(QStringLiteral("syncExternal")) != generation) {
            return;
        }
        QList<detail::Call> calls;
        if (!glassEnabled && active.contains(QStringLiteral("glassfix"))) {
            calls.append(detail::Call{QStringLiteral("unloadEffect"), QStringLiteral("glassfix")});
        }
        const QString shapeCorners = QStringLiteral("kwin4_effect_shapecorners");
        if (!roundedEnabled && active.contains(shapeCorners)) {
            calls.append(detail::Call{QStringLiteral("unloadEffect"), shapeCorners});
        }
        if (!calls.isEmpty()) {
            detail::enqueueSequence(QStringLiteral("syncExternal"), generation, true, true, std::move(calls));
        }
    });
}

} // namespace ReconfigureEffects
