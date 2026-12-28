#pragma once
// The D-Bus object every klass_* effect offers to the Klass script (/KlassDecorations, /KlassOverview, ...).
//
// An effect that is unloaded and loaded again right away (a mode switch) has its new instance built before the old one is
// deleted. Registering then fails (the path is taken), or the old instance's destructor unregisters the path the new one
// holds, and the script talks to nothing while the effect still shows as loaded. So: a registration first removes what
// stands on the path, and a destructor removes the path only when it still belongs to it.
// generation() lets the script see that it is talking to a new instance that knows nothing yet.
#include <QDBusConnection>
#include <QDateTime>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>
#include <QPointer>
#include <QString>
#include <atomic>

namespace KlassDBus {

// The bookkeeping is accessed from the compositor's main thread (and potentially from D-Bus/worker threads during
// teardown), so guard the owner map with a mutex. Owners are QPointers: a destroyed effect cannot leave a dangling
// owner behind if its destructor was skipped or raced.
inline QMutex &mutex()
{
    static QMutex m;
    return m;
}

inline QHash<QString, QPointer<QObject>> &owners()
{
    static QHash<QString, QPointer<QObject>> map;
    return map;
}

inline bool registerObject(const QString &path, QObject *object)
{
    QMutexLocker locker(&mutex());
    QDBusConnection bus = QDBusConnection::sessionBus();
    // Replacing an existing path is intentional: a new instance may be built before the old one is destroyed.
    owners().remove(path);
    bus.unregisterObject(path);
    const bool ok = bus.registerObject(path, object, QDBusConnection::ExportScriptableSlots);
    if (ok) {
        owners().insert(path, QPointer<QObject>(object));
    } else {
        // Never leave a stale owner behind after a failed registration.
        owners().remove(path);
    }
    return ok;
}

inline void unregisterObject(const QString &path, QObject *object)
{
    QMutexLocker locker(&mutex());
    auto it = owners().find(path);
    if (it != owners().end() && it.value().data() == object) {
        owners().erase(it);
        QDBusConnection::sessionBus().unregisterObject(path);
    }
}

// differs between two instances of an effect: the time it was built in milliseconds combined with a monotonic
// process-local counter so two instances built in the same millisecond do not collide (fits a positive int).
inline int newGeneration()
{
    static std::atomic<quint64> counter{0};
    const quint64 ms = static_cast<quint64>(QDateTime::currentMSecsSinceEpoch());
    const quint64 sequence = counter.fetch_add(1, std::memory_order_relaxed);
    return static_cast<int>((ms * 1024ULL + sequence) & 0x3fffffffULL);
}

} // namespace KlassDBus
