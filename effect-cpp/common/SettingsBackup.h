/*
    Klass's own copy of its settings ([Script-klass] in kwinrc) in ~/.config/klass-settings-backup (KConfig format).
    System Settings > KWin Scripts deletes the whole group when a script of that name is removed (also the one from the
    KDE Store); install.sh puts the backup back when kwinrc has no Klass settings at all.
    An empty group never replaces the backup. A deliberate reset in the settings page calls clear().
    License: GPL-3.0-or-later.
*/
#pragma once

#include <KConfig>
#include <KConfigGroup>
#include <KSharedConfig>

#include <QFile>
#include <QStandardPaths>
#include <QThreadPool>

namespace SettingsBackup
{

inline QString path()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/klass-settings-backup");
}

// copies the group to the backup when it has keys and differs from the backup
inline void syncFrom(const KConfig &rc)
{
    const QMap<QString, QString> now = rc.group(QStringLiteral("Script-klass")).entryMap();
    if (now.isEmpty()) {
        return;
    }
    KConfig backup(path(), KConfig::SimpleConfig);
    if (backup.group(QStringLiteral("Script-klass")).entryMap() == now) {
        return;
    }
    backup.deleteGroup(QStringLiteral("Script-klass"));
    KConfigGroup out = backup.group(QStringLiteral("Script-klass"));
    for (auto it = now.cbegin(); it != now.cend(); ++it) {
        out.writeEntry(it.key(), it.value());
    }
    backup.sync();
}

inline void sync()
{
    auto rc = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    rc->reparseConfiguration();
    syncFrom(*rc);
}

// the same on a worker thread, from a config object of its own (the shared one belongs to the compositor thread): for the
// effects, whose reloads run while the compositor paints. The pool is one thread per plugin and waits for its job when the
// plugin unloads.
inline void syncLater()
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    pool.start([] { syncFrom(KConfig(QStringLiteral("kwinrc"), KConfig::SimpleConfig)); });
}

inline void clear()
{
    QFile::remove(path());
}

} // namespace SettingsBackup
