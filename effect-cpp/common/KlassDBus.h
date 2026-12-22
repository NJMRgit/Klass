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
#include <QObject>
#include <QString>

namespace KlassDBus {

inline QHash<QString, QObject *> &owners()
{
    static QHash<QString, QObject *> map;
    return map;
}

inline bool registerObject(const QString &path, QObject *object)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.unregisterObject(path);
    const bool ok = bus.registerObject(path, object, QDBusConnection::ExportScriptableSlots);
    if (ok) {
        owners().insert(path, object);
    }
    return ok;
}

inline void unregisterObject(const QString &path, QObject *object)
{
    if (owners().value(path) == object) {
        owners().remove(path);
        QDBusConnection::sessionBus().unregisterObject(path);
    }
}

// differs between two instances of an effect: the time it was built, in milliseconds (fits an int)
inline int newGeneration()
{
    return int(QDateTime::currentMSecsSinceEpoch() & 0x3fffffff);
}

} // namespace KlassDBus
