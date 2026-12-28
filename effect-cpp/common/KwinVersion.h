// The effects read private KWin fields through header offsets, so one built for another KWin than the running one can
// corrupt memory (a KWin package update installs new effects while the old KWin still runs, issue 153). Every plugin's
// supported() asks klassKwinMatches(): KWin then refuses to create the effect (loadEffect returns false).
// KLASS_KWIN_BUILT is the KWin_VERSION cmake found at build time (KWin's PROJECT_VERSION), the running KWin sets the same as its
// application version (kwin_wayland --version). Strict: bugfix releases can move the offsets too.
#pragma once
#include <QCoreApplication>
#include <QDebug>
#include <QString>

inline bool klassVersionMatches(const QString &running, const QString &built)
{
    // an unknown running version (not set) cannot be checked: do not disable Klass for it
    return running.trimmed().isEmpty() || running.trimmed() == built.trimmed();
}

#ifndef KLASS_KWIN_BUILT
#error "KLASS_KWIN_BUILT must be defined to the KWin version the effect is built against"
#endif

namespace klass_kwin_version_detail
{
constexpr bool nonEmpty(const char *value)
{
    return value != nullptr && value[0] != '\0';
}
static_assert(nonEmpty(KLASS_KWIN_BUILT),
              "KLASS_KWIN_BUILT must be set to the KWin version the effect is built against");
} // namespace klass_kwin_version_detail

inline bool klassKwinMatches()
{
    static const bool ok = [] {
        const QString running = QCoreApplication::applicationVersion().trimmed();
        const QString built = QStringLiteral(KLASS_KWIN_BUILT).trimmed();
        // KWin did not report its version: keep the intentional fail-open behaviour, but make it visible in the log.
        if (running.isEmpty()) {
            qWarning("klass: running KWin version is unknown (applicationVersion is empty); "
                     "skipping the KWin version check for built version %s",
                     qPrintable(built));
            return true;
        }
        const bool match = klassVersionMatches(running, built);
        if (!match) {
            qWarning("klass: effect built for KWin %s, KWin %s is running: not loading it (log out and in)",
                     qPrintable(built), qPrintable(running));
        }
        return match;
    }();
    return ok;
}
