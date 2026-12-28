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
#include <kconfig_version.h>

#include <QCoreApplication>
#include <QDir>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QStandardPaths>
#include <QThreadPool>

#include <cstdio>

namespace SettingsBackup
{

inline QString path()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/klass-settings-backup");
}

namespace detail
{
// All plugins/processes write the same backup file. QLockFile is a cross-process lock (the plugins are separate
// shared objects in the compositor), and the atomic write below ensures readers never see a partial file.
class BackupLock
{
public:
    explicit BackupLock(const QString &target)
        : m_lock(target + QStringLiteral(".lock"))
    {
        m_lock.setStaleLockTime(10000);
        m_locked = m_lock.tryLock(5000);
        if (!m_locked) {
            qWarning() << "SettingsBackup: could not lock" << m_lock.fileName() << m_lock.error();
        }
    }
    ~BackupLock() { if (m_locked) m_lock.unlock(); }
    [[nodiscard]] bool locked() const { return m_locked; }

private:
    QLockFile m_lock;
    bool m_locked = false;
};

inline bool syncConfig(KConfig &config)
{
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    return config.syncNow();
#else
    return config.sync();
#endif
}

inline bool syncFromLocked(const KConfig &rc)
{
    const QMap<QString, QString> now = rc.group(QStringLiteral("Script-klass")).entryMap();
    if (now.isEmpty()) {
        return false;
    }
    KConfig backup(path(), KConfig::SimpleConfig);
    if (backup.group(QStringLiteral("Script-klass")).entryMap() == now) {
        return false;
    }

    const QString file = path();
    const QString tmp = file + QStringLiteral(".tmp");
    QFile::remove(tmp);
    {
        KConfig staged(tmp, KConfig::SimpleConfig);
        staged.deleteGroup(QStringLiteral("Script-klass"));
        KConfigGroup out = staged.group(QStringLiteral("Script-klass"));
        for (auto it = now.cbegin(); it != now.cend(); ++it) {
            out.writeEntry(it.key(), it.value());
        }
        if (!syncConfig(staged)) {
            qWarning() << "SettingsBackup: failed to write" << tmp;
            staged.deleteGroup(QStringLiteral("Script-klass"));
            syncConfig(staged);
            QFile::remove(tmp);
            return false;
        }
    }
    const QByteArray from = QFile::encodeName(tmp);
    const QByteArray to = QFile::encodeName(file);
    if (std::rename(from.constData(), to.constData()) != 0) {
        qWarning() << "SettingsBackup: failed to replace" << file;
        QFile::remove(tmp);
        return false;
    }
    return true;
}
} // namespace detail

// copies the group to the backup when it has keys and differs from the backup
inline void syncFrom(const KConfig &rc)
{
    detail::BackupLock lock(path());
    if (!lock.locked()) {
        return;
    }
    detail::syncFromLocked(rc);
}

inline void sync()
{
    detail::BackupLock lock(path());
    if (!lock.locked()) {
        return;
    }
    auto rc = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    rc->reparseConfiguration();
    detail::syncFromLocked(*rc);
}

// the same on a worker thread, from a config object of its own (the shared one belongs to the compositor thread): for the
// effects, whose reloads run while the compositor paints. The pool is one thread per plugin and waits for its job when the
// plugin unloads; the file lock serializes plugins and processes.
inline void syncLater()
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    pool.start([] { syncFrom(KConfig(QStringLiteral("kwinrc"), KConfig::SimpleConfig)); });
}

inline void clear()
{
    detail::BackupLock lock(path());
    if (!lock.locked()) {
        return;
    }
    if (!QFile::remove(path()) && QFileInfo::exists(path())) {
        qWarning() << "SettingsBackup: failed to remove" << path();
    }
}

} // namespace SettingsBackup
