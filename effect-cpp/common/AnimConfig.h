/*
    niri's `animations` block, as Klass's settings keep it ([Script-klass] in kwinrc, see src/lib/config/definition.ts):
    animationsOff, animationsSlowdown and one animation* text per animation (the format is in NiriAnim.h, Spec).
    Every effect plugin loads them into its own copy of NiriAnim::config() and reloads when kwinrc changes.
    License: GPL-3.0-or-later.
*/
#pragma once

#include "GestureBinds.h"
#include "NiriAnim.h"
#include "SettingsBackup.h"

#include <KConfigGroup>
#include <KConfigWatcher>
#include <KSharedConfig>

#include <QDebug>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QObject>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <effect/effecthandler.h>

#include <algorithm>
#include <exception>
#include <functional>
#include <vector>

namespace NiriAnim
{

// the touchpad gesture binds (kwinrc gestureBinds, see GestureBinds.h), loaded with the animations
inline KlassGestures::Settings &gestures()
{
    static KlassGestures::Settings settings;
    return settings;
}

namespace detail
{

inline void loadNow()
{
    auto file = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    file->reparseConfiguration();
    SettingsBackup::syncLater(); // off the compositor thread: it can write (and fsync) a file
    const KConfigGroup g = file->group(QStringLiteral("Script-klass"));
    static const Config defaults;
    Config &c = config();
    auto spec = [&g](const char *key, const Spec &fallback) {
        return Spec::parse(g.readEntry(key, QString()).toStdString(), fallback);
    };
    c.off = g.readEntry("animationsOff", false);
    c.motionEnhancements = g.readEntry("motionEnhancements", false);
    c.gestureScroll = g.readEntry("gestureScroll", true);
    c.gestureDesktopSwitch = g.readEntry("gestureDesktopSwitch", true);
    c.gestureOverview = g.readEntry("gestureOverview", true);
    c.desktopSwitchSlideWallpaper = g.readEntry("desktopSwitchSlideWallpaper", true);
    {
        KlassGestures::Settings parsed = KlassGestures::parse(KlassGestures::migrate(g.readEntry("gestureBinds", KlassGestures::defaultBinds()),
                                                                                    c.gestureScroll, c.gestureDesktopSwitch, c.gestureOverview));
        parsed.threshold = std::max(1, g.readEntry("gestureDiscreteThreshold", 100));
        for (const QString &error : std::as_const(parsed.errors)) {
            qWarning("klass gestureBinds: skipped %s", qPrintable(error));
        }
        gestures() = parsed;
    }
    c.slowdown = finiteClamp(g.readEntry("animationsSlowdown", 1.0), 0.0, 1000.0, 1.0);
    c.windowOpen = spec("animWindowOpen", defaults.windowOpen);
    c.windowClose = spec("animWindowClose", defaults.windowClose);
    c.overlayOpen = spec("animOverlayOpen", defaults.overlayOpen);
    c.overlayClose = spec("animOverlayClose", defaults.overlayClose);
    c.overlayMovement = spec("animOverlayMovement", defaults.overlayMovement);
    c.overlayResize = spec("animOverlayResize", defaults.overlayResize);
    c.overlayFadeOnly = g.readEntry("overlayFadeOnly", true);
    c.popupGrowFromPointer = g.readEntry("popupGrowFromPointer", false);
    c.horizontalViewMovement = spec("animHorizontalViewMovement", defaults.horizontalViewMovement);
    c.windowMovement = spec("animWindowMovement", defaults.windowMovement);
    c.windowResize = spec("animWindowResize", defaults.windowResize);
    c.workspaceSwitch = spec("animWorkspaceSwitch", defaults.workspaceSwitch);
    c.overviewOpenClose = spec("animOverviewOpenClose", defaults.overviewOpenClose);
    c.rebuild();
}

// what kwinrc looked like at the last load (modification time and size), and who wants to hear about a reload
struct Reloads
{
    struct Listener
    {
        QPointer<QObject> owner;
        std::function<void()> run;
    };
    std::vector<Listener> listeners;
    qint64 stamp = -1;
    bool busy = false;
    bool pending = false;
};
inline Reloads &reloads()
{
    static Reloads r;
    return r;
}
inline qint64 kwinrcStamp()
{
    const QFileInfo info(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kwinrc"));
    return info.exists() ? info.lastModified().toMSecsSinceEpoch() * 4099 + info.size() : 0;
}

} // namespace detail

inline void refresh();

// The one place the settings are read: loads them again now, and tells every effect (see watch()) so that what it derived
// from them (clock speeds, caches) is made again. Effects call this from reconfigure() (the settings page sends it, see
// ReconfigureEffects.h) and the kconfig watcher calls it; refresh() calls it when kwinrc changed behind everyone's back.
inline void reload()
{
    detail::Reloads &r = detail::reloads();
    if (r.busy) {
        // A listener or a signal handler asked for another reload while one is running: run it once the current pass
        // (including all listeners) is done instead of silently dropping the change.
        r.pending = true;
        return;
    }
    r.busy = true;
    struct BusyReset
    {
        detail::Reloads &r;
        ~BusyReset() { r.busy = false; }
    } reset{r};
    int passes = 0;
    do {
        r.pending = false;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
        try {
            detail::loadNow();
            r.stamp = detail::kwinrcStamp();
        } catch (const std::exception &e) {
            qWarning() << "NiriAnim: failed to load animation settings:" << e.what();
        } catch (...) {
            qWarning() << "NiriAnim: failed to load animation settings";
        }
#else
        detail::loadNow();
        r.stamp = detail::kwinrcStamp();
#endif
        // Copy QPointers and callbacks; recheck every owner immediately before calling, because an earlier listener may
        // destroy a later listener's owner. A destroyed owner's QPointer is nulled by QObject, so it is never called.
        const auto listeners = r.listeners;
        for (const auto &l : listeners) {
            if (l.owner.isNull() || !l.run) {
                continue;
            }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
            try {
                l.run();
            } catch (const std::exception &e) {
                qWarning() << "NiriAnim: animation listener failed:" << e.what();
            } catch (...) {
                qWarning() << "NiriAnim: animation listener failed";
            }
#else
            l.run();
#endif
        }
        if (r.pending && ++passes >= 8) {
            qWarning() << "NiriAnim: too many queued animation reloads; dropping the pending reload";
            r.pending = false;
        }
    } while (r.pending);
}

// reloads when kwinrc changed since the last load; run by the timer of startPolling(), never from the paint path
inline void refresh()
{
    detail::Reloads &r = detail::reloads();
    if (r.busy) {
        r.pending = true;
        return;
    }
    if (r.stamp < 0 || detail::kwinrcStamp() != r.stamp) {
        reload();
    }
}

// The safety net for a change of kwinrc that no notification and no reconfigure announced (kwriteconfig6, an editor): an
// inotify watch on the file and its folder (KConfig replaces the file, so the watch on the file itself is made again each time),
// with a stat of the file 20 ms after the last event, plus one stat every 2 s in case an event is missed. All from the event
// loop; config() itself does no file access, it is called many times per window per frame. The objects belong to `parent`.
inline void startPolling(QObject *parent)
{
    const QString file = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kwinrc");
    auto *watcher = new QFileSystemWatcher(parent);
    auto *later = new QTimer(parent);
    later->setSingleShot(true);
    later->setInterval(20);
    QObject::connect(later, &QTimer::timeout, later, [watcher, file] {
        if (!watcher->files().contains(file) && QFileInfo::exists(file)) {
            watcher->addPath(file);
        }
        refresh();
    });
    auto changed = [later] { later->start(); };
    QObject::connect(watcher, &QFileSystemWatcher::fileChanged, later, changed);
    QObject::connect(watcher, &QFileSystemWatcher::directoryChanged, later, changed);
    watcher->addPath(QFileInfo(file).absolutePath());
    if (QFileInfo::exists(file)) {
        watcher->addPath(file);
    }
    auto *slow = new QTimer(parent);
    slow->setInterval(2000);
    QObject::connect(slow, &QTimer::timeout, slow, [] { refresh(); });
    slow->start();
}

// Loads the settings now and again whenever they change (by a kconfig notification, a reconfigure, or kwinrc changing on disk);
// `changed` runs after every reload, to make again what the effect derived from the settings. Keep the result alive.
inline KConfigWatcher::Ptr watch(QObject *parent, std::function<void()> changed = {})
{
    detail::Reloads &r = detail::reloads();
    if (changed) {
        r.listeners.push_back({parent, changed});
        QObject::connect(parent, &QObject::destroyed, [](QObject *gone) {
            auto &l = detail::reloads().listeners;
            l.erase(std::remove_if(l.begin(), l.end(), [gone](const detail::Reloads::Listener &x) {
                return x.owner.isNull() || x.owner.data() == gone;
            }), l.end());
        });
    }
    reload();
    startPolling(parent);
    KConfigWatcher::Ptr watcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kwinrc")));
    QObject::connect(watcher.data(), &KConfigWatcher::configChanged, parent, [](const KConfigGroup &group) {
        if (group.name() == QLatin1String("Script-klass")) {
            reload();
        }
    });
    return watcher;
}

// the divisor of time for every animation: KWin's own animation speed times niri's slowdown; 0 when animations are off
inline double timeFactor()
{
    const double factor = KWin::effects->animationTimeFactor();
    const double scale = config().timeScale();
    return (!std::isfinite(factor) || !std::isfinite(scale) || factor <= 0 || scale <= 0) ? 0.0 : factor / scale;
}

// The divisor of time for what the fingers drive (the release, snap and deceleration after a touchpad gesture): niri's slowdown
// only. Neither the animations-off switch nor KWin's animation speed (AnimationDurationFactor) touches it, so a gesture feels
// the same with the animations on or off; the keyboard's animations keep honouring both (timeFactor()).
inline double gestureTimeFactor()
{
    return config().gestureFactor();
}

} // namespace NiriAnim

namespace NiriAnim
{
// for the debug D-Bus of every effect (tools/test-mode.sh): the setting this effect has loaded for an animation key, as text
inline QString debugAnim(const QString &key)
{
    return QString::fromStdString(config().describe(key.toStdString()));
}
} // namespace NiriAnim
