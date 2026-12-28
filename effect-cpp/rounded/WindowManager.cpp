#include "WindowManager.h"
#include <algorithm>
#include <QDBusError>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtDBus/QDBusConnection>
#include <effect/effecthandler.h>
#include <effect/effectwindow.h>
#include <memory>
#include <ranges>
#include <window.h>
#include "Config.h"
#include "TileChecker.h"
#include "Window.h"

/**
 * @brief Pointer to the singleton instance of WindowManager.
 */
const ShapeCorners::WindowManager *ShapeCorners::WindowManager::self = nullptr;

namespace
{
bool s_serviceRegistered = false;
const ShapeCorners::WindowManager *s_dbusOwner = nullptr;
} // namespace

ShapeCorners::WindowManager::WindowManager()
{
    // Assign singleton instance
    self = this;

    // Coalesce tiled checks from geometry bursts and debounce them during live move/resize.
    m_tileCheckTimer.setSingleShot(true);
    connect(&m_tileCheckTimer, &QTimer::timeout, this, [this]() {
        m_tileCheckImmediate = false;
        m_tileCheckDebouncePending = false;
        WindowManager::checkTiled();
    });

    // Register D-Bus service and object for external communication
    registerDBus();

    // Desktop, activity and Show Desktop changes update the tiled state. Window activation does not change
    // tiling geometry, so it must not trigger a full scan (menus/minimized/desktop signals below handle the rest).
    connect(KWin::effects, &KWin::EffectsHandler::desktopChanged, this, &WindowManager::checkTiled);
    connect(KWin::effects, &KWin::EffectsHandler::currentActivityChanged, this, &WindowManager::checkTiled);
    connect(KWin::effects, &KWin::EffectsHandler::showingDesktopChanged, this, &WindowManager::checkTiled);

    // Add all currently stacked windows
    for (const auto &kwindow: KWin::effects->stackingOrder()) {
        addWindow(kwindow);
    }

    // Listen for window deletion events
    connect(KWin::effects, &KWin::EffectsHandler::windowDeleted, this, &WindowManager::windowRemoved);
}

ShapeCorners::WindowManager::~WindowManager()
{
    m_tileCheckTimer.stop();
    if (s_dbusOwner == this) {
        auto connection = QDBusConnection::sessionBus();
        if (connection.isConnected()) {
            connection.unregisterObject(QStringLiteral("/ShapeCornersEffect"));
            if (s_serviceRegistered) {
                if (!connection.unregisterService(QStringLiteral("org.kde.ShapeCorners"))) {
                    qWarning() << "ShapeCorners: failed to release D-Bus service:"
                               << connection.lastError().message();
                }
                s_serviceRegistered = false;
            }
        } else {
            s_serviceRegistered = false;
        }
        s_dbusOwner = nullptr;
    }
    if (self == this) {
        self = nullptr;
    }
}

const ShapeCorners::WindowManager *ShapeCorners::WindowManager::instance() { return self; }

ShapeCorners::Window *ShapeCorners::WindowManager::findWindow(const KWin::EffectWindow *kwindow) const
{
    const auto iterator = m_managed.find(kwindow);
    if (iterator != m_managed.end()) {
        return iterator->second.get();
    }
    return nullptr;
}

bool ShapeCorners::WindowManager::addWindow(KWin::EffectWindow *kwindow)
{
    // Don't treat docks as windows. They are needed for the maximized check only.
    if (kwindow->isDock()) {
#ifdef QT_DEBUG
        qInfo() << "ShapeCorners: menu added." << *kwindow;
#endif
        m_menuBars.push_back(kwindow);

        // Changes in menu bars can change the tiled and maximized state of all windows
        checkMaximized();
        checkTiled();
        return false;
    }

#ifdef QT_DEBUG
    qInfo() << "ShapeCorners: window added." << *kwindow;
#endif

    // Ignore windows without a valid class or caption
    if (kwindow->windowClass().trimmed().isEmpty() && kwindow->caption().trimmed().isEmpty()) {
#ifdef QT_DEBUG
        qWarning() << "ShapeCorners: window does not have a valid class name.";
#endif
        return false;
    }

    // Ignore hardcoded exceptions (KWin, lockscreen, etc.)
    const QSet hardExceptions{
            QStringLiteral("kwin"),         QStringLiteral("kwin_x11"),
            QStringLiteral("kwin_wayland"), QStringLiteral("kscreenlocker_greet"),
            QStringLiteral("ksmserver"),    QStringLiteral("krunner"),
            QStringLiteral("ksplashqml"),   QStringLiteral("ksmserver-logout-greeter"),
            // QStringLiteral("plasmashell")  Note: Don't add it to exceptions, it involves widget config windows.
    };
    const auto name = kwindow->windowClass().split(QChar::Space).first();
    if (hardExceptions.contains(name)) {
#ifdef QT_DEBUG
        qWarning() << "ShapeCorners: ignoring window explicitly.";
#endif
        return false;
    }

    // Create and add the managed window
    const auto &[iter, r] = m_managed.emplace(kwindow, std::make_unique<Window>(kwindow));
    if (!r) {
#ifdef QT_DEBUG
        qWarning() << "ShapeCorners: ignoring duplicate window.";
#endif
        return false;
    }

    // KWin reports geometry changes on each window.
    connect(kwindow, &KWin::EffectWindow::windowFrameGeometryChanged, this, &WindowManager::windowResized);
    connect(kwindow, &KWin::EffectWindow::windowStartUserMovedResized, this, [this](KWin::EffectWindow *window) {
        m_liveMoveResizeWindow = window;
    });
    connect(kwindow, &KWin::EffectWindow::windowFinishUserMovedResized, this, [this](KWin::EffectWindow *window) {
        if (window == m_liveMoveResizeWindow) {
            m_liveMoveResizeWindow = nullptr;
        }
        scheduleTiledCheck(true);
    });
    // KWin reports maximize state changes on each window.
    connect(kwindow, &KWin::EffectWindow::windowMaximizedStateChanged, this,
            &WindowManager::windowMaximizedStateChanged);
    // Minimizing and desktop membership changes update the tiled state.
    connect(kwindow, &KWin::EffectWindow::minimizedChanged, this, &WindowManager::checkTiled);
    connect(kwindow, &KWin::EffectWindow::windowDesktopsChanged, this, &WindowManager::checkTiled);

    // Update tiling and maximized state for the new window
    windowResized(kwindow, QRectF());
    return true;
}

void ShapeCorners::WindowManager::windowRemoved(KWin::EffectWindow *kwindow)
{
    if (kwindow == m_liveMoveResizeWindow) {
        m_liveMoveResizeWindow = nullptr;
    }
    bool affectsTiling = false;
    if (kwindow == nullptr) {
        qDebug() << "ShapeCorners: null window removed";
    } else if (const auto iterator = m_managed.find(kwindow); iterator != m_managed.end()) {
        m_managed.erase(iterator);
        affectsTiling = true;
        qDebug() << "ShapeCorners: window removed" << kwindow->windowClass();
    } else if (const auto iterator2 = std::ranges::find(m_menuBars, kwindow); iterator2 != m_menuBars.end()) {
        m_menuBars.erase(iterator2);
        affectsTiling = true;
        qDebug() << "ShapeCorners: menu removed" << kwindow->windowClass();

        // Changes in menu bars can change the maximized state of all windows
        checkMaximized();
    } else {
        qDebug() << "ShapeCorners: excluded window removed" << kwindow->windowClass();
    }

    // A window TileChecker never managed cannot change the tile state of other windows.
    if (affectsTiling) {
        checkTiled();
    }
}

QString ShapeCorners::WindowManager::get_window_titles() const
{
    QJsonArray array;
    for (const auto &window: m_managed | std::views::values) {
        const auto json = window->toJson();
        if (!array.contains(json)) {
            array.push_back(json);
        }
    }
    const auto doc = QJsonDocument(array).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(doc);
}

void ShapeCorners::WindowManager::registerDBus()
{
    auto connection = QDBusConnection::sessionBus();
    if (!connection.isConnected()) {
        qWarning() << "ShapeCorners: Cannot connect to the D-Bus session bus.";
        return;
    }
    bool newlyRegisteredService = false;
    if (!s_serviceRegistered) {
        if (!connection.registerService(QStringLiteral("org.kde.ShapeCorners"))) {
            qWarning() << "ShapeCorners: " << connection.lastError().message();
            return;
        }
        s_serviceRegistered = true;
        newlyRegisteredService = true;
    }
    // A reload can construct the new instance before the old one is destroyed: take the path over cleanly, but
    // only record ownership after registration succeeded.
    connection.unregisterObject(QStringLiteral("/ShapeCornersEffect"));
    if (!connection.registerObject(QStringLiteral("/ShapeCornersEffect"), this, QDBusConnection::ExportAllSlots)) {
        qWarning() << "ShapeCorners: " << connection.lastError().message();
        if (newlyRegisteredService) {
            connection.unregisterService(QStringLiteral("org.kde.ShapeCorners"));
            s_serviceRegistered = false;
        }
        return;
    }
    s_dbusOwner = this;
}

void ShapeCorners::WindowManager::checkTiled()
{
    TileChecker::clearTiles();

    // If both tile options are disabled, skip checking
    if (!Config::disableRoundTile() && !Config::disableOutlineTile()) {
        return;
    }

    TileChecker tileChecker;
    // Check tiling for each screen, excluding menu bars
    for (const auto &screen: KWin::effects->screens()) {

#if KWIN_EFFECT_API_VERSION >= 237
#if KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 90)
        const auto geometry = KWin::effects->clientArea(KWin::MaximizeArea, screen);
#else
        const auto geometry = KWin::effects->clientArea(KWin::MaximizeArea, screen, KWin::effects->currentDesktop());
#endif // KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 90)
#else
        const auto geometry = KWin::effects->clientArea(KWin::MaximizeArea, screen, KWin::effects->currentDesktop());
#endif // KWIN_EFFECT_API_VERSION >= 237

        tileChecker.checkTiles(geometry);
    }
}

void ShapeCorners::WindowManager::checkMaximized(KWin::EffectWindow *kwindow) const
{
    if (!kwindow) {
        return;
    }
    auto *const window = findWindow(kwindow);
    if (window == nullptr) {
        return;
    }
    const auto *nativeWindow = kwindow->window();
    if (!nativeWindow) {
        return;
    }

    // Return early for a window that KWin maximized.
    window->isMaximized = nativeWindow->maximizeMode() == KWin::MaximizeFull;
    if (window->isMaximized) {
#ifdef DEBUG_MAXIMIZED
        qInfo() << "ShapeCorners: window maximized by KWin" << kwindow->windowClass();
#endif
        return;
    }

    // Other windows count as maximized when they fill the maximize area.
    const auto frame   = kwindow->frameGeometry();
    const auto maxArea = KWin::effects->clientArea(KWin::MaximizeArea, kwindow);

    // KWin rounds window sizes by up to 0.5 + 1/scale px.
    const auto *screen = kwindow->screen();
    const qreal scale = screen ? screen->scale() : 1.0;
    const qreal tolerance = qMax(1.0, 0.5 + 1.0 / qMax(scale, 0.01));
    window->isMaximized   = (qAbs(frame.x() - maxArea.x()) <= tolerance) &&
                            (qAbs(frame.y() - maxArea.y()) <= tolerance) &&
                            (qAbs(frame.width() - maxArea.width()) <= tolerance) &&
                            (qAbs(frame.height() - maxArea.height()) <= tolerance);

#ifdef DEBUG_MAXIMIZED
    qDebug() << "ShapeCorners: maximize area" << maxArea << "window" << kwindow->frameGeometry();
    if (window->isMaximized) {
        qInfo() << "ShapeCorners: window maximized" << kwindow->windowClass();
    }
#endif
}

void ShapeCorners::WindowManager::windowResized(KWin::EffectWindow *kwindow, const QRectF &size)
{
    Q_UNUSED(size);
    if (!kwindow) {
        return;
    }

#ifdef DEBUG_MAXIMIZED
    qDebug() << "ShapeCorners: window resized" << kwindow->windowClass();
#endif
    checkMaximized(kwindow);
    // Interactive move/resize produces a geometry update per frame (also for neighbours that follow a live resize);
    // debounce those and run at most one bounded check instead of a full TileChecker pass for every frame.
    const bool liveMoveResize = m_liveMoveResizeWindow != nullptr || kwindow->isUserMove() || kwindow->isUserResize();
    scheduleTiledCheck(!liveMoveResize);
}

void ShapeCorners::WindowManager::scheduleTiledCheck(bool immediate)
{
    static constexpr int LiveResizeDebounceMs = 100;
    static constexpr int LiveResizeMaxWaitMs = 250;
    if (immediate) {
        if (!m_tileCheckImmediate || !m_tileCheckTimer.isActive()) {
            m_tileCheckImmediate = true;
            m_tileCheckDebouncePending = false;
            m_tileCheckTimer.start(0);
        }
        return;
    }
    if (m_tileCheckImmediate) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!m_tileCheckDebouncePending) {
        m_tileCheckDebouncePending = true;
        m_tileCheckPendingSince = now;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_tileCheckPendingSince).count();
    const auto remaining = std::max<long long>(0, LiveResizeMaxWaitMs - elapsed);
    const auto delay = static_cast<int>(std::min<long long>(LiveResizeDebounceMs, remaining));
    m_tileCheckTimer.start(delay);
}

void ShapeCorners::WindowManager::flushPendingTiledCheck()
{
    if (m_tileCheckTimer.isActive() && m_tileCheckImmediate) {
        m_tileCheckTimer.stop();
        m_tileCheckImmediate = false;
        m_tileCheckDebouncePending = false;
        checkTiled();
    }
}

void ShapeCorners::WindowManager::windowMaximizedStateChanged(KWin::EffectWindow *kwindow, bool horizontal,
                                                              bool vertical)
{
    Q_UNUSED(horizontal);
    Q_UNUSED(vertical);

#ifdef DEBUG_MAXIMIZED
    qDebug() << "ShapeCorners: maximized state changed" << kwindow->windowClass() << horizontal << vertical;
#endif
    windowResized(kwindow, QRectF());
}

void ShapeCorners::WindowManager::checkMaximized()
{
    for (const auto &window: m_managed | std::views::values) {
        checkMaximized(window->w);
    }
}
