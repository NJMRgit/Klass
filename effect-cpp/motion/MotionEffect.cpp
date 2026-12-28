/*
    Klass motion. See MotionEffect.h. License: GPL-3.0-or-later.
*/

#include <QRegularExpression>
#include <utility>
#include "MotionEffect.h"
#include "KlassPark.h"
#include "KlassFullScreen.h"

#include <core/output.h>
#include <effect/effecthandler.h>
#include <window.h>
#include <scene/scene.h>
#include <scene/surfaceitem.h>
#include <scene/windowitem.h>
#include <effect/effectwindow.h>
#include <window.h>

#include <QDynamicPropertyChangeEvent>
#include <QDateTime>
#include <QLoggingCategory>
#include <QPointer>
#include <QTimer>
#include "KlassDBus.h"
#include "KlassRoles.h"
#include <core/pixelgrid.h>
#include <opengl/gltexture.h>
#include <opengl/glutils.h>
#include <core/renderviewport.h>
#include <core/rendertarget.h>

Q_LOGGING_CATEGORY(KLASS_MOTION, "klass.motion", QtWarningMsg)

namespace KlassMotion
{

namespace
{
constexpr double ResizeThreshold = 10;
constexpr double SettleAfterUserResize = 0.3;
constexpr double SettleAfterOpen = 0.05;
// a new window is not painted until Klass has placed it (the client commits its size a while after the request); it waits this long for Klass's request, and this long for the commit
constexpr int OpenAskWaitMs = 20;
// a client that is slow to paint the size Klass asked for (Electron: most of a second) must not show at the place KWin gave the window and then animate from there, so its first picture is held that long
constexpr int OpenCommitWaitMs = 1500;
constexpr double LateCommitMax = 10.0;
// SDL on X11 unmaps and maps a window when a game goes full-screen: a full-screen or just opened X11 window keeps its last picture this long before it closes, and a window of the same process mapped meanwhile replaces it
constexpr double RemapHold = 0.3;
constexpr double RemapRecent = 2.0;
// a committed gesture close waits this long for the window to close before the window comes back
constexpr double CommitWait = 0.45;
} // namespace

static bool overviewUp()
{
    const KWin::Effect *e = KWin::effects->activeFullScreenEffect();
    return e && QByteArrayView(e->metaObject()->className()) == QByteArrayView("KWin::OverviewEffect");
}

// The overview is open/opening and its tiles animate layout changes. Once it starts closing the real windows must animate
// again: a change during the close is shown by the scene and then carried on by klass_motion at the hand-over (or the
// overview waits for it, see motionBusy() in OverviewEffect).
static bool overviewOpen()
{
    const KWin::Effect *e = KWin::effects->activeFullScreenEffect();
    if (!e || QByteArrayView(e->metaObject()->className()) != QByteArrayView("KWin::OverviewEffect")) {
        return false;
    }
    const QVariant expanded = e->property("expanded");
    return !expanded.isValid() || expanded.toBool();
}

// the desktop switch slides the desktops; windows animate on top of it, as in niri where the workspace switch and the window animations run together
static bool switchUp()
{
    const KWin::Effect *e = KWin::effects->activeFullScreenEffect();
    return e && QByteArrayView(e->metaObject()->className()) == QByteArrayView("KWin::DesktopSwitchEffect");
}

// the windows of the desktop that is being left are still on screen
static bool onShownDesktop(const KWin::EffectWindow *w)
{
    return w->isOnCurrentDesktop() || switchUp();
}

Effect::Effect()
{
    m_animWatch = NiriAnim::watch(this, [this] { animSettingsChanged(); });
    KlassDBus::registerObject(QStringLiteral("/KlassMotion"), this);
    KWin::effects->setProperty("klassMotionObject", QVariant::fromValue<QObject *>(this));
    connect(KWin::effects, &KWin::EffectsHandler::windowAdded, this, &Effect::onAdded);
    connect(KWin::effects, &KWin::EffectsHandler::windowClosed, this, &Effect::onClosed);
    // an overlay that opened under the overview is held until the overview hands the screen back, then its own fade runs
    connect(KWin::effects, &KWin::EffectsHandler::activeFullScreenEffectChanged, this, [this]() {
        if (KWin::effects->activeFullScreenEffect() && !switchUp()) {
            bool anyGrow = false;
            for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
                if (it->popupGrow) {
                    cancelPopupGrow(it.key(), *it);
                    anyGrow = true;
                }
            }
            if (anyGrow) {
                KWin::effects->addRepaintFull();
            }
            return;
        }
        bool any = false;
        for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
            WindowState &s = it.value();
            if (!s.openDeferred) {
                continue;
            }
            s.openDeferred = false;
            if (!s.openHold) {
                continue;
            }
            if (s.openWaitVisible) {
                // An overlay waiting for its first visible frame starts from paintWindow (and then from frame 0);
                // only ask for that frame now.
                any = true;
                continue;
            }
            releaseOpen(it.key(), s);
            s.lateCommit = false;
            any = true;
        }
        if (any) {
            KWin::effects->addRepaintFull();
        }
    });
    connect(KWin::effects, &KWin::EffectsHandler::windowDeleted, this, [this](KWin::EffectWindow *w) {
        m_windows.remove(w);
        if (w == m_preview.window) {
            stopPreview();
        }
        if (w == m_resizedWindow) {
            m_resizedWindow = nullptr;
            const double t = now();
            for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
                if (it->resizeTouched) {
                    it->resizeTouched = false;
                    it->userResizeEnd = t;
                }
            }
        }
    });
    // a full-screen effect (the overview) takes over: it is told where each animated window is painted now
    KWin::effects->installEventFilter(this);
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        manage(w);
    }
}

Effect::~Effect()
{
    // a reload builds the new instance before this one is deleted
    if (KWin::effects->property("klassMotionObject").value<QObject *>() == this) {
        KWin::effects->setProperty("klassMotionObject", QVariant());
    }
    KlassDBus::unregisterObject(QStringLiteral("/KlassMotion"), this);
    disconnect(KWin::effects, nullptr, this, nullptr);
    QHash<KWin::EffectWindow *, WindowState> windows = std::exchange(m_windows, {});
    for (auto it = windows.begin(); it != windows.end(); ++it) {
        it->itemEffect.reset();
        // a window still opening or closing would keep the roles pointing at this (deleted) effect, and Plasma's own
        // open/close effects would skip it
        if (it.key()->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
            it.key()->setData(KWin::WindowAddedGrabRole, QVariant());
        }
        if (it.key()->data(KWin::WindowClosedGrabRole).value<void *>() == this) {
            it.key()->setData(KWin::WindowClosedGrabRole, QVariant());
        }
        if (it->popupOwnBlur) {
            it.key()->setData(KWin::WindowForceBlurRole, QVariant());
        }
    }
    windows.clear();
}

bool Effect::supported()
{
    return KWin::effects->isOpenGLCompositing() && KWin::effects->animationsSupported();
}

void Effect::reconfigure(ReconfigureFlags)
{
    NiriAnim::reload(); // runs animSettingsChanged()
}

// Every reload of the settings (the one place, see AnimConfig.h) comes here: the animations that are running go on at the same
// point of their own time when the speed changes, and end at once when the animations are turned off
void Effect::animSettingsChanged()
{
    const double factor = NiriAnim::timeFactor();
    const double speed = factor > 0 ? 1.0 / factor : 0;
    qCDebug(KLASS_MOTION) << "animation time factor" << factor;
    const double old = m_speed;
    m_speed = speed;
    bool stoppedGrow = false;
    if (speed <= 0 || !NiriAnim::config().popupGrowFromPointer) {
        for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
            if (it->popupGrow) {
                cancelPopupGrow(it.key(), *it);
                stoppedGrow = true;
            }
        }
    }
    if (stoppedGrow) {
        KWin::effects->addRepaintFull();
    }
    if (speed == old) {
        return;
    }
    const double t = now();
    if (speed <= 0) {
        // nothing runs without time: every window is at its place, a closing one is gone, an opening one is there.
        // (A close that goes on from a gesture's preview is the fingers' own and runs on: see gestureSpeed())
        // letting go of a closed window can delete it at once, and its entry with it (windowDeleted): not while iterating
        QList<KWin::EffectWindowDeletedRef> released;
        for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
            WindowState &s = it.value();
            KWin::EffectWindow *w = it.key();
            // only the movement and resize on the effect's own clock stop; a gesture's move or resize keeps its own clock
            if (s.moving && !s.moveGesture) {
                s.moving = false;
                s.moveGesture = false;
                s.parkLift = 0;
            }
            if (s.resizing && !s.resizeGesture) {
                s.resizing = false;
                s.resizeGesture = false;
            }
            if (s.openStart >= 0) {
                s.openStart = -1;
                w->setData(KWin::WindowAddedGrabRole, QVariant());
            }
            if (s.popupClosing) {
                finishPopupClose(w, s);
                if (s.deletedRef) {
                    released.append(*s.deletedRef);
                    s.deletedRef.reset();
                }
            }
            if (s.closeStart >= 0 && !s.closeSpring) {
                s.closeStart = -1;
                s.closeSpring.reset();
                s.zoomCenter.reset();
                w->setData(KWin::WindowClosedGrabRole, QVariant());
                if (s.deletedRef) {
                    released.append(*s.deletedRef);
                    s.deletedRef.reset();
                }
            }
            if (s.openStart < 0 && s.closeStart < 0 && !s.openHold) {
                s.itemEffect.reset();
            }
        }
        released.clear();
    } else if (old > 0) {
        // the same time into the animation as before: start * old = start' * new
        const double k = old / speed;
        auto rebase = [t, k](double &start) {
            if (start >= 0) {
                start = t - (t - start) * k;
            }
        };
        for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
            WindowState &s = it.value();
            if (s.moving && !s.moveGesture) {
                s.moveSpeed = speed;
                rebase(s.moveStart);
            }
            if (s.resizing && !s.resizeGesture) {
                s.resizeSpeed = speed;
                rebase(s.resizeStart);
            }
            rebase(s.openStart);
            if (s.popupGrow) {
                rebase(s.popupGrowStart);
            }
            if (s.popupClosing) {
                rebase(s.popupCloseStart);
            }
            if (!s.closeSpring) {
                rebase(s.closeStart);
            }
        }
    }
    KWin::effects->addRepaintFull();
}

double Effect::now() const
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
}

bool Effect::isActive() const
{
    if (m_speed > 0 || m_preview.state != PreviewState::Off) {
        return true;
    }
    // animations off: still painting while a new window is held until Klass has placed it, or a close goes on from a gesture
    for (auto it = m_windows.constBegin(); it != m_windows.constEnd(); ++it) {
        if (it->closeSpring || (it->moving && it->moveGesture) || (it->resizing && it->resizeGesture)) {
            return true;
        }
    }
    for (auto it = m_windows.constBegin(); it != m_windows.constEnd(); ++it) {
        if (it->openHold) {
            return true;
        }
    }
    return false;
}

int Effect::requestedEffectChainPosition() const
{
    return 98;
}

bool Effect::blocksDirectScanout() const
{
    return false;
}

// a window entirely off every screen needs no animation
static bool coversScreen(const KWin::EffectWindow *w, const KWin::RectF &frame)
{
    const auto *output = w->screen();
    return !output || (frame.width() >= output->geometry().width() - 0.5 && frame.height() >= output->geometry().height() - 0.5);
}

static bool coversScreen(const KWin::EffectWindow *w)
{
    return coversScreen(w, w->frameGeometry());
}

static bool offScreen(const KWin::RectF &frame)
{
    const KWin::Rect screens = KWin::effects->virtualScreenGeometry();
    return frame.right() <= screens.left() || frame.left() >= screens.right() + 1 || frame.bottom() <= screens.top() || frame.top() >= screens.bottom() + 1;
}

// Klass parks the columns that are out of view below all screens when there is more than one (Desktop.updateParking)
static bool parked(const KWin::RectF &frame)
{
    // y + height: KWin 6.8's Rect::bottom() is that already, 6.7's QRect::bottom() is one less
    const auto screens = KWin::effects->virtualScreenGeometry();
    return frame.top() >= screens.y() + screens.height();
}

// Layer-shell surfaces (scope dialog/utility/normal, e.g. GPU Screen Recorder's full-screen UI) are overlay windows. KWin
// gives them their scope's window type, so the meta object is the reliable sign that they are layer-shell rather than a
// regular app dialog.
static bool layerShellWindow(const KWin::EffectWindow *w)
{
    if (!w) {
        return false;
    }
    const KWin::Window *window = w->window();
    return window && QByteArrayView(window->metaObject()->className()) == QByteArrayView("KWin::LayerShellV1Window");
}

// overlays are layer-shell surfaces and borderless full-screen keep-above windows (GPU Screen Recorder's UI can also run
// through XWayland) that are not Plasma shell UI: panels, wallpapers, KRunner, notifications and OSDs keep their own
// animations
static bool overlayWindow(const KWin::EffectWindow *w)
{
    if (!w || w->isDock() || w->isDesktop() || w->isNotification() || w->isCriticalNotification() || w->isOnScreenDisplay()
        || w->isPopupWindow() || w->isSpecialWindow()) {
        return false;
    }
    const QString windowClass = w->windowClass();
    static const QRegularExpression shell(QStringLiteral("^(ksmserver|ksmserver-logout-greeter|ksplashqml|org\\.kde\\.ksplashqml|krunner|org\\.kde\\.krunner|plasmashell|org\\.kde\\.plasmashell|kscreenlocker_greet|org\\.kde\\.kscreenlocker_greet)\\b"));
    if (shell.match(windowClass).hasMatch()) {
        return false;
    }
    return layerShellWindow(w) || (w->isFullScreen() && w->keepAbove() && !w->hasDecoration());
}

// A full-screen game is left untouched at rest so KWin can scan it out directly. Overlays are not games and keep
// their own open/close/movement/resize animations.
static bool fullScreenGame(const KWin::EffectWindow *w)
{
    return KlassFullScreen::active(w) && !overlayWindow(w);
}

// a window with an animation that must still be painted transformed, even if it is full screen now
static bool motionActive(const WindowState &s)
{
    return s.moving || s.resizing || s.openHold || s.openStart >= 0 || s.closeStart >= 0 || s.popupGrow || s.popupClosing;
}

// Context menus, submenus and Plasma flyouts get the optional pointer-origin grow. Tooltips, combo-box lists, drag
// icons, input-method and notification surfaces are not menus and keep their own animations.
static bool popupLayerPlane(const KWin::EffectWindow *w);
static bool popupGrowCandidate(const KWin::EffectWindow *w)
{
    if (!w || w->isLockScreen() || w->isTooltip() || w->isComboBox() || w->isDNDIcon()
        || w->isInputMethod() || w->isNotification() || w->isCriticalNotification() || w->isOnScreenDisplay()) {
        return false;
    }
    // Plasma's panel flyouts and widget popups are layer-shell surfaces with no semantic menu window type. They are
    // popup planes anchored to the panel/widget, not full-screen overlay tools, so give them the same pointer-anchored
    // opening/closing instead of the generic overlay fade.
    return w->isPopupMenu() || w->isDropdownMenu() || w->isAppletPopup() || w->isPopupWindow() || popupLayerPlane(w);
}

// A panel flyout/widget popup drawn as a plain layer-shell plane (no menu/popup window type). Its translucent glass
// backing is clipped to the window frame by KWin, so its opening spring must not scale past 100% like a context menu.
static bool popupLayerPlane(const KWin::EffectWindow *w)
{
    // Only Plasma's own layer-shell planes (panel/widget flyouts). Other layer-shell clients such as KRunner are
    // normal windows with their own placement and animation; they must not inherit the pointer-anchored popup grow.
    const QString windowClass = w->windowClass();
    if (!windowClass.startsWith(QLatin1String("plasmashell")) && !windowClass.startsWith(QLatin1String("org.kde.plasmashell"))) {
        return false;
    }
    return layerShellWindow(w) && !w->isFullScreen() && !coversScreen(w);
}

// Panel flyouts arrive either as plain layer-shell planes or as Plasma applet popup toplevels. Both have a blurred,
// translucent frame that KWin clips to the untransformed window rect; never overshoot them past 100% scale.
static bool popupNoScaleOvershoot(const KWin::EffectWindow *w)
{
    return w->isAppletPopup() || popupLayerPlane(w);
}

// The popup opening: scale and opacity start together, but keep their own timing. The fade is quick while the
// pointer-anchored spring grows over its longer settle (with a small overshoot at the end).
static double popupOpenZoom(const WindowState &s, double t, double speed)
{
    const double elapsed = (t - s.popupGrowStart) * speed;
    return std::max(0.01, s.popupGrowAnim.value(elapsed));
}

static double popupOpenOpacity(const WindowState &s, double t, double speed)
{
    const double elapsed = (t - s.popupGrowStart) * speed;
    if (elapsed >= NiriAnim::popupFadeSeconds) {
        return 1.0;
    }
    return NiriAnim::easeOutQuad(std::clamp(elapsed / NiriAnim::popupFadeSeconds, 0.0, 1.0));
}

bool Effect::animatable(KWin::EffectWindow *w) const
{
    if (!w->isManaged() || w->isPopupWindow() || w->isLockScreen() || w->isOutline()) {
        return false;
    }
    if (w->caption().startsWith(QLatin1String("klass-ring-"))) {
        return false;
    }
    if (w->isOnScreenDisplay() || w->isNotification() || w->isCriticalNotification() || w->window()->isInternal()) {
        return false;
    }
    const QString windowClass = w->windowClass();
    // the logout/shutdown screen and the splash fade themselves, and Spectacle's full-screen capture overlay must appear at once
    // (its normal window, with a title bar, animates like any app)
    static const QRegularExpression session(QStringLiteral("^(ksmserver|ksmserver-logout-greeter|ksplashqml|org\\.kde\\.ksplashqml)\\b"));
    if (session.match(windowClass).hasMatch()) {
        return false;
    }
    if (windowClass.contains(QLatin1String("spectacle"), Qt::CaseInsensitive) && (w->isFullScreen() || !w->hasDecoration() || coversScreen(w))) {
        return false;
    }
    if (windowClass == QLatin1String("plasmashell plasmashell") || windowClass == QLatin1String("plasmashell org.kde.plasmashell")) {
        return w->hasDecoration();
    }
    if (overlayWindow(w)) {
        return !w->isSpecialWindow();
    }
    if (w->isSpecialWindow()) {
        return false;
    }
    return w->isNormalWindow() || w->isDialog();
}

void Effect::manage(KWin::EffectWindow *w)
{
    if (m_windows.contains(w)) {
        return;
    }
    WindowState &s = m_windows[w];
    s.created = now();
    s.fullScreenGame = fullScreenGame(w);
    connect(w, &KWin::EffectWindow::windowFrameGeometryAboutToChange, this, &Effect::onAboutToChange);
    connect(w, &KWin::EffectWindow::windowFrameGeometryChanged, this, &Effect::onGeometryChanged);
    connect(w, &KWin::EffectWindow::windowHiddenChanged, this, [this](KWin::EffectWindow *changed) { onVisibilityChanged(changed); });
    connect(w, &KWin::EffectWindow::windowHiddenChanged, this, [this](KWin::EffectWindow *changed) { onVisibilityChanged(changed); });
    connect(w, &KWin::EffectWindow::windowStartUserMovedResized, this, [this](KWin::EffectWindow *w) {
        auto it = m_windows.find(w);
        if (it != m_windows.end()) {
            stopWindow(w, *it);
        }
        if (w->isUserResize()) {
            m_resizedWindow = w;
            for (auto state = m_windows.begin(); state != m_windows.end(); ++state) {
                state->resizeTouched = false;
            }
            if (it != m_windows.end()) {
                it->resizeTouched = true;
            }
        }
    });
    connect(w, &KWin::EffectWindow::windowFinishUserMovedResized, this, [this](KWin::EffectWindow *w) {
        if (w == m_resizedWindow) {
            m_resizedWindow = nullptr;
            const double t = now();
            for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
                if (it->resizeTouched) {
                    it->resizeTouched = false;
                    it->userResizeEnd = t;
                }
            }
        }
    });
}

bool Effect::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == KWin::effects && event->type() == QEvent::DynamicPropertyChange
        && static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "klassOverviewOpening" && KWin::effects->property("klassOverviewOpening").toBool()) {
        const double t = now();
        QVariantMap rects;
        for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
            WindowState &s = it.value();
            if (s.moving || s.resizing) {
                const KWin::RectF frame = it.key()->frameGeometry();
                const QPointF offset = moveOffset(s, t);
                const QSizeF size = paintedSize(s, frame, t);
                rects.insert(it.key()->internalId().toString(), QRectF(frame.x() + offset.x(), frame.y() + offset.y(), size.width(), size.height()));
            }
            if (s.popupGrow) {
                cancelPopupGrow(it.key(), s);
            }
            stopWindow(it.key(), s);
        }
        if (!rects.isEmpty()) {
            KWin::effects->setProperty("klassMotionRects", rects);
        }
        KWin::effects->addRepaintFull();
    }
    return false;
}

void Effect::stopWindow(KWin::EffectWindow *w, WindowState &s)
{
    if (s.moving || s.resizing) {
        qCDebug(KLASS_MOTION) << "stop" << w->caption() << "moving" << s.moving << "resizing" << s.resizing << "swipe" << KWin::effects->property("klassSwipeVisual").toBool();
    }
    if (s.moving || s.resizing) {
        KWin::effects->addRepaintFull();
    }
    s.moving = false;
    s.moveGesture = false;
    s.resizing = false;
    s.resizeGesture = false;
    s.axisMove = false;
    s.axisResize = false;
}

// Klass asked for a new geometry. A new window that is held until placed records that Klass asked for a geometry.
void Effect::onAboutToChange(KWin::EffectWindow *w)
{
    if (KWin::effects->property("klassSwipeVisual").toBool() && !KWin::effects->property("klassSwipeSettling").toBool()) {
        return;
    }
    auto it = m_windows.find(w);
    if (it != m_windows.end() && it->openHold) {
        it->openAsked = true;
    }
}

void Effect::onAdded(KWin::EffectWindow *w)
{
    manage(w);
    const double t = now();
    KWin::EffectWindow *old = nullptr;
    for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
        const WindowState &o = it.value();
        if (it.key() != w && o.closeStart > t && o.pid > 0 && o.pid == w->pid() && o.windowClass == w->windowClass()) {
            old = it.key();
            break;
        }
    }
    if (old) {
        WindowState &o = m_windows[old];
        o.closeStart = -1;
        o.itemEffect.reset();
        old->setData(KWin::WindowClosedGrabRole, QVariant());
        o.deletedRef.reset();
        KWin::effects->addRepaintFull();
        return;
    }
    // a window that opens already full-screen (a game) is left alone from its first frame, so it stays on the direct
    // scanout path; an existing window entering full screen is animated by onGeometryChanged
    if (fullScreenGame(w)) {
        return;
    }
    // with the animations off the window is still held until Klass has placed it, so that it is never painted at its own size and place; it just appears then
    const bool overlay = overlayWindow(w);
    if (popupGrowCandidate(w)) {
        WindowState &s = m_windows[w];
        const bool grow = NiriAnim::config().popupGrowFromPointer;
        if (w->isVisible()) {
            s.popupShown = true;
            if (grow) {
                startPopupGrow(w, s);
            }
        }
        if (grow) {
            return;
        }
    }
    if (!animatable(w) || (!w->isVisible() && !overlay)) {
        return;
    }
    if (KWin::effects->activeFullScreenEffect() && !switchUp()) {
        // an overlay opened under the overview (for instance gsr-ui right after leaving it): it is not part of the overview's
        // desktops (the script leaves it out of the layout), so keep it held and start its own open animation when the overview ends
        if (overlay && !w->data(KWin::WindowAddedGrabRole).value<void *>()) {
            WindowState &s = m_windows[w];
            s.openHold = true;
            s.openWaitVisible = true;
            s.openAsked = false;
            s.openDeferred = true;
            s.itemEffect = std::make_shared<KWin::ItemEffect>(w->windowItem());
            w->setData(KWin::WindowAddedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
        }
        return;
    }
    if (w->data(KWin::WindowAddedGrabRole).value<void *>()) {
        return;
    }
    WindowState &s = m_windows[w];
    s.openHold = true;
    s.openAsked = false;
    s.itemEffect = std::make_shared<KWin::ItemEffect>(w->windowItem());
    w->setData(KWin::WindowAddedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    static const bool openTrace = qEnvironmentVariableIsSet("KLASS_OPEN_TRACE");
    if (openTrace) {
        qCWarning(KLASS_MOTION).nospace() << "TRACE open-hold " << w->windowClass() << " frame=" << w->frameGeometry();
    }
    if (overlay) {
        // Layer-shell overlays are not placed by Klass. They may be added before their surface is shown, and some are
        // reused by hiding and showing them again. Do not run their open clock on a timer: hold them until paintWindow
        // is about to paint their first visible frame, then start from frame 0 of the configured animation.
        s.openWaitVisible = true;
        return;
    }
    const QPointer<KWin::EffectWindow> guard(w);
    QTimer::singleShot(OpenAskWaitMs, this, [this, guard] {
        auto it = guard ? m_windows.find(guard) : m_windows.end();
        if (it != m_windows.end() && it->openHold && !it->openWaitVisible && !it->openAsked) {
            releaseOpen(guard, *it);
        }
    });
    QTimer::singleShot(OpenCommitWaitMs, this, [this, guard] {
        auto it = guard ? m_windows.find(guard) : m_windows.end();
        if (it != m_windows.end() && it->openHold && !it->openWaitVisible) {
            releaseOpen(guard, *it);
        }
    });
}

void Effect::onVisibilityChanged(KWin::EffectWindow *w)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }
    WindowState &s = *it;
    const bool menu = popupGrowCandidate(w);
    const bool grow = menu && NiriAnim::config().popupGrowFromPointer;
    if (!w->isVisible()) {
        if (menu) {
            s.popupShown = false;
            if (s.popupGrow) {
                cancelPopupGrow(w, s);
                KWin::effects->addRepaintFull();
            }
            if (grow) {
                return;
            }
        }
        // A hidden overlay can be shown again later. Its opening is replayed then; a clock still running from the
        // first showing must not leak into the next one.
        if (overlayWindow(w) && s.openStart >= 0) {
            s.openStart = -1;
            s.openFadeOnly = false;
            if (s.closeStart < 0) {
                s.itemEffect.reset();
                if (w->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
                    w->setData(KWin::WindowAddedGrabRole, QVariant());
                }
                KWin::effects->addRepaintFull();
            }
        }
        return;
    }
    if (menu) {
        if (!s.popupShown) {
            s.popupShown = true;
            if (grow) {
                startPopupGrow(w, s);
            }
        }
        if (grow) {
            return;
        }
    }
    if (!overlayWindow(w) || s.closeStart >= 0 || s.openStart >= 0 || (s.openHold && s.openWaitVisible)) {
        return;
    }
    // Hold the overlay until paintWindow paints its first visible frame; the configured opening then starts at frame
    // 0 instead of running on a timer while the surface is still being set up. Under a full-screen effect it waits
    // for that effect to finish first (activeFullScreenEffectChanged clears openDeferred).
    s.openDeferred = KWin::effects->activeFullScreenEffect() && !switchUp();
    s.openHold = true;
    s.openWaitVisible = true;
    s.openAsked = false;
    if (!s.itemEffect) {
        s.itemEffect = std::make_shared<KWin::ItemEffect>(w->windowItem());
    }
    if (w->data(KWin::WindowAddedGrabRole).value<void *>() != this) {
        w->setData(KWin::WindowAddedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    }
    KWin::effects->addRepaintFull();
}

void Effect::startPopupGrow(KWin::EffectWindow *w, WindowState &s)
{
    if (!NiriAnim::config().popupGrowFromPointer || m_speed <= 0 || w->isDeleted() || !w->isVisible()) {
        return;
    }
    if (KWin::effects->activeFullScreenEffect()) {
        return;
    }
    const KWin::RectF frame = w->frameGeometry();
    QPointF origin = KWin::effects->cursorPos();
    if (!frame.isEmpty()) {
        origin.setX(std::clamp(origin.x(), frame.x(), frame.x() + frame.width()));
        origin.setY(std::clamp(origin.y(), frame.y(), frame.y() + frame.height()));
    }
    s.popupGrowOrigin = origin;
    // Smaller menus start farther from full size so the growth around the pointer is felt just as clearly as on a
    // big tray flyout.
    s.popupStartScale = NiriAnim::popupGrowScaleFor(frame.width(), frame.height());
    s.popupNoOvershoot = popupNoScaleOvershoot(w);
    s.popupGrowStart = now();
    s.popupGrowAnim = NiriAnim::popupGrowSpring(s.popupStartScale);
    s.popupGrow = true;
    s.popupClosing = false;
    // Take over the opening from KWin's popup fade: the two-step fade-in + grow is this effect's animation now. The
    // role change also cancels a fading-popups animation that started just before this handler ran.
    if (w->data(KWin::WindowAddedGrabRole).value<void *>() != this) {
        w->setData(KWin::WindowAddedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    }
    // Scaling makes the blur effect drop the backdrop unless blur is forced. Only the blur role: forcing contrast as
    // well made Plasma's tray flyouts flash solid highlight/black rectangles during their first scaled frames.
    if (!w->data(KWin::WindowForceBlurRole).toBool()) {
        w->setData(KWin::WindowForceBlurRole, QVariant(true));
        s.popupOwnBlur = true;
    }
    if (!w->data(KlassRoles::PopupBlurOpaque).toBool()) {
        w->setData(KlassRoles::PopupBlurOpaque, QVariant(true));
    }
    KWin::effects->addRepaintFull();
}

void Effect::startPopupClose(KWin::EffectWindow *w, WindowState &s)
{
    if (m_speed <= 0 || !w->isVisible() || w->skipsCloseAnimation()) {
        return;
    }
    const double t = now();
    double fromZoom = 1.0;
    double fromOpacity = 1.0;
    if (s.popupGrow) {
        fromZoom = popupOpenZoom(s, t, m_speed);
        fromOpacity = popupOpenOpacity(s, t, m_speed);
    } else {
        // The option was enabled after this popup opened: derive the same anchor/size from the pointer now.
        const KWin::RectF frame = w->frameGeometry();
        QPointF origin = KWin::effects->cursorPos();
        if (!frame.isEmpty()) {
            origin.setX(std::clamp(origin.x(), frame.x(), frame.x() + frame.width()));
            origin.setY(std::clamp(origin.y(), frame.y(), frame.y() + frame.height()));
        }
        s.popupGrowOrigin = origin;
        s.popupStartScale = NiriAnim::popupGrowScaleFor(frame.width(), frame.height());
        s.popupNoOvershoot = popupNoScaleOvershoot(w);
    }
    if (s.popupGrow) {
        cancelPopupGrow(w, s);
    }
    if (s.openStart >= 0) {
        s.openStart = -1;
        if (w->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
            w->setData(KWin::WindowAddedGrabRole, QVariant());
        }
        if (s.closeStart < 0) {
            s.itemEffect.reset();
        }
    }
    s.openHold = false;
    s.openWaitVisible = false;
    s.popupShown = false;
    s.popupClosing = true;
    s.popupCloseStart = t;
    s.popupCloseFromScale = fromZoom;
    s.popupCloseFromOpacity = fromOpacity;
    s.popupCloseAnim = NiriAnim::Spring(fromZoom, s.popupStartScale, 0.0, NiriAnim::popupCloseDamping, NiriAnim::popupCloseStiffness, NiriAnim::popupGrowEpsilon);
    s.deletedRef.emplace(w);
    if (w->data(KWin::WindowClosedGrabRole).value<void *>() != this) {
        w->setData(KWin::WindowClosedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    }
    if (!w->data(KWin::WindowForceBlurRole).toBool()) {
        w->setData(KWin::WindowForceBlurRole, QVariant(true));
        s.popupOwnBlur = true;
    }
    KWin::effects->addRepaintFull();
}

void Effect::cancelPopupGrow(KWin::EffectWindow *w, WindowState &s)
{
    if (!s.popupGrow) {
        return;
    }
    s.popupGrow = false;
    s.popupGrowAnim = NiriAnim::Spring();
    if (w->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
        w->setData(KWin::WindowAddedGrabRole, QVariant());
    }
    if (w->data(KlassRoles::PopupBlurOpaque).toBool()) {
        w->setData(KlassRoles::PopupBlurOpaque, QVariant());
    }
    if (s.popupOwnBlur && !s.popupClosing) {
        w->setData(KWin::WindowForceBlurRole, QVariant());
        s.popupOwnBlur = false;
    }
}

void Effect::finishPopupClose(KWin::EffectWindow *w, WindowState &s)
{
    if (!s.popupClosing) {
        return;
    }
    s.popupClosing = false;
    s.popupCloseAnim = NiriAnim::Spring();
    if (w->data(KWin::WindowClosedGrabRole).value<void *>() == this) {
        w->setData(KWin::WindowClosedGrabRole, QVariant());
    }
    if (s.popupOwnBlur) {
        w->setData(KWin::WindowForceBlurRole, QVariant());
        s.popupOwnBlur = false;
    }
}

void Effect::releaseOpen(KWin::EffectWindow *w, WindowState &s)
{
    const bool overlay = overlayWindow(w);
    if (overlay && !w->isVisible()) {
        // The overlay exists but has not been shown yet. Keep waiting for its first visible frame; starting now would
        // spend the whole fade before there is anything on screen.
        s.openHold = true;
        s.openWaitVisible = true;
        return;
    }
    s.openHold = false;
    s.openWaitVisible = false;
    s.lateCommit = s.openAsked;
    static const bool openTrace = qEnvironmentVariableIsSet("KLASS_OPEN_TRACE");
    if (openTrace) {
        qCWarning(KLASS_MOTION).nospace() << "TRACE open-release " << w->windowClass() << " frame=" << w->frameGeometry();
    }
    if (m_speed <= 0 || (overlay ? NiriAnim::overlayOpenAnim() : NiriAnim::openAnim()).isOff()) {
        if (s.closeStart < 0) {
            s.itemEffect.reset();
        }
        if (w->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
            w->setData(KWin::WindowAddedGrabRole, QVariant());
        }
        KWin::effects->addRepaintFull();
        return;
    }
    if (!s.itemEffect) {
        s.itemEffect = std::make_shared<KWin::ItemEffect>(w->windowItem());
    }
    if (w->data(KWin::WindowAddedGrabRole).value<void *>() != this) {
        w->setData(KWin::WindowAddedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    }
    s.openAnim = overlay ? NiriAnim::overlayOpenAnim() : NiriAnim::openAnim();
    s.openFadeOnly = overlay && NiriAnim::config().overlayFadeOnly;
    s.openStart = now();
    KWin::effects->addRepaintFull();
}

void Effect::onClosed(KWin::EffectWindow *w)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }
    WindowState &s = *it;
    if (popupGrowCandidate(w) && NiriAnim::config().popupGrowFromPointer && m_speed > 0 && w->isVisible()
        && !w->skipsCloseAnimation() && !KWin::effects->activeFullScreenEffect() && !s.popupClosing) {
        // Reverse of the menu opening: shrink back from the pointer, then fade out at the small size. This owns the
        // close instead of KWin's plain fading-popups fade.
        startPopupClose(w, s);
        return;
    }
    s.popupShown = false;
    if (s.popupGrow) {
        cancelPopupGrow(w, s);
    }
    const bool wasOpening = s.openHold || s.openStart >= 0;
    s.openStart = -1;
    s.openHold = false;
    s.openWaitVisible = false;
    if (s.openDeferred) {
        s.openDeferred = false;
        s.openAsked = false;
        if (s.itemEffect) {
            s.itemEffect.reset();
        }
        w->setData(KWin::WindowAddedGrabRole, QVariant());
        stopWindow(w, s);
        KWin::effects->addRepaintFull();
        return;
    }
    const bool overlay = overlayWindow(w);
    // under the overview the window is held as well: its tile plays the close animation and still needs the window's picture
    if ((m_speed <= 0 && !(inFamily(w) && m_preview.state == PreviewState::Commit)) || (overlay ? NiriAnim::overlayCloseAnim() : NiriAnim::closeAnim()).isOff() || !animatable(w) || !w->isVisible() || w->skipsCloseAnimation() || (KWin::effects->activeFullScreenEffect() && !overviewUp() && !switchUp())
        || w->data(KWin::WindowClosedGrabRole).value<void *>()) {
        stopWindow(w, s);
        s.itemEffect.reset();
        if (wasOpening && w->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
            w->setData(KWin::WindowAddedGrabRole, QVariant());
        }
        KWin::effects->addRepaintFull();
        return;
    }
    s.deletedRef.emplace(w);
    s.closeAnim = overlay ? NiriAnim::overlayCloseAnim() : NiriAnim::closeAnim();
    s.closeFadeOnly = overlay && NiriAnim::config().overlayFadeOnly;
    s.closeStart = now();
    if (inFamily(w)) {
        // the window (or a dialog of it) closes after a gesture's preview: the close goes on from where the preview is (value
        // and velocity), about the same centre
        const double t = s.closeStart;
        if (m_preview.state == PreviewState::Commit) {
            s.closeSpring = m_preview.spring;
            s.closeStart = m_preview.since;
        } else {
            const double v = previewValue(t), velocity = m_preview.state == PreviewState::Cancel ? previewVelocity(t) : 0.0;
            s.closeSpring = NiriAnim::gestureSpring(overlay ? NiriAnim::config().overlayClose : NiriAnim::config().windowClose, v, 1.0, std::max(velocity, 0.0));
            s.closeStart = t;
        }
        if (w != m_preview.window) {
            s.zoomCenter = m_preview.center;
        }
        if (w == m_preview.window) {
            m_preview.closing = true;
            m_preview.state = PreviewState::Commit; // keeps painting the family on this spring
            m_preview.spring = *s.closeSpring;
            m_preview.since = s.closeStart;
        }
    }
    if (!s.itemEffect) {
        s.itemEffect = std::make_shared<KWin::ItemEffect>(w->windowItem());
    }
    w->setData(KWin::WindowClosedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    KWin::effects->addRepaintFull();
}

QPointF Effect::moveOffset(const WindowState &s, double t) const
{
    if (!s.moving) {
        return QPointF();
    }
    const double tau = (t - s.moveStart) * s.moveSpeed;
    const QPointF k = s.axisMove ? QPointF(s.moveAxisX.value(tau), s.moveAxisY.value(tau))
                                    : QPointF(s.moveAnim.value(tau), s.moveAnim.value(tau));
    return QPointF(s.moveFrom.x() * k.x(), s.moveFrom.y() * k.y()) - QPointF(s.parkShiftX, s.parkLift);
}

QSizeF Effect::paintedSize(const WindowState &s, const KWin::RectF &frame, double t) const
{
    if (!s.resizing) {
        return frame.size();
    }
    const double tau = (t - s.resizeStart) * s.resizeSpeed;
    const QPointF p = s.axisResize ? QPointF(s.resizeAxisX.value(tau), s.resizeAxisY.value(tau))
                                      : QPointF(s.resizeAnim.value(tau), s.resizeAnim.value(tau));
    return QSizeF(std::max(1.0, s.sizeFrom.width() + (frame.width() - s.sizeFrom.width()) * p.x()),
                  std::max(1.0, s.sizeFrom.height() + (frame.height() - s.sizeFrom.height()) * p.y()));
}

double Effect::moveDuration(const WindowState &s) const
{
    if (s.axisMove) {
        return std::max(s.moveAxisX.duration(), s.moveAxisY.duration());
    }
    return s.moveAnim.duration();
}

double Effect::resizeDuration(const WindowState &s) const
{
    if (s.axisResize) {
        return std::max(s.resizeAxisX.duration(), s.resizeAxisY.duration());
    }
    return s.resizeAnim.duration();
}

// like niri's interactive resize, the sizes still to be committed after the pointer is let go are not animated
bool Effect::resizeSettling(const WindowState &s, double t) const
{
    return s.userResizeEnd >= 0 && t - s.userResizeEnd < SettleAfterUserResize;
}

bool Effect::anyUserResize(const KWin::EffectWindow *w) const
{
    for (auto it = m_windows.cbegin(); it != m_windows.cend(); ++it) {
        const KWin::EffectWindow *other = it.key();
        if (other != w && other->isUserResize() && other->screen() == w->screen()
            && other->isOnCurrentDesktop() == w->isOnCurrentDesktop()) {
            return true;
        }
    }
    return false;
}

void Effect::onGeometryChanged(KWin::EffectWindow *w, const KWin::RectF &old)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }
    WindowState &s = *it;
    const double t = now();
    const KWin::RectF frame = w->frameGeometry();
    // A full-screen game's steady geometry changes are left untouched (parking and column moves are painted by
    // decorations); entering or leaving full screen is a transition and animates like any other window. While a transition
    // is running, s.moving/s.resizing keep further geometry commits animating; once at rest, the next change is dropped.
    const bool fullScreen = fullScreenGame(w);
    if (fullScreen) {
        if (!motionActive(s) && (s.fullScreenGame || coversScreen(w, old))) {
            stopWindow(w, s);
            return;
        }
        s.fullScreenGame = true;
    } else {
        s.fullScreenGame = false;
    }
    if (s.lateCommit) {
        // a client very slow to paint the size Klass asked for (Electron at its start): the window was shown at the place KWin gave
        // it, and the geometry arriving now is where Klass put it, so it is not animated from there
        s.lateCommit = false;
        if (t - s.created < LateCommitMax) {
            stopWindow(w, s);
            return;
        }
    }
    if (s.openHold) {
        // the placement of a new window: it opens there, it does not move there
        if (s.openDeferred) {
            s.openAsked = false;
            return;
        }
        if (s.openWaitVisible && overlayWindow(w)) {
            // overlay setup geometry: wait for its first visible frame, which starts the opening from frame 0
            return;
        }
        releaseOpen(w, s);
        s.lateCommit = false;
        return;
    }
    // klass_swipe paints the scrolling view. A change of size or height (a neighbour in a stacked column closed, a width
    // changed) is still animated here, with the sideways part left to the swipe; a window that only moves with the view
    // keeps its animation.
    bool swipeOwnsX = false;
    if (KWin::effects->property("klassSwipeVisual").toBool()) {
        // parking and unparking is the swipe's too (parkLift)
        const bool sizeOrHeight = frame.size() != old.size() || (std::fabs(old.y() - frame.y()) >= 0.5 && !parked(old) && !parked(frame));
        if (sizeOrHeight) {
            swipeOwnsX = true;
        } else {
            if (frame.size() != old.size() || !(s.moving || s.resizing)) {
                stopWindow(w, s);
            }
            return;
        }
    }

    // a window that changes geometry while the user drags a resize edge belongs to that interactive resize: its sizes are
    // applied at once, and a late commit after the button is released is settled for this window only
    const bool inUserResize = w->isUserResize() || anyUserResize(w);
    if (inUserResize) {
        s.resizeTouched = true;
    }
    // what a gesture has just changed (the window it moved or closed, the columns closing up) moves on the gestures' clock: the same with the animations on or off
    const bool gestureMove = gestureRelayout();
    if ((m_speed <= 0 && !gestureMove) || !animatable(w) || !w->isVisible() || !onShownDesktop(w) || w->isMinimized() || w->isUserMove() || w->isUserResize()
        || (!s.moving && !s.resizing && offScreen(old) && offScreen(frame))
        || overviewOpen() || inUserResize
        || s.closeStart >= 0 || t - s.created < SettleAfterOpen || old.isEmpty() || frame.isEmpty()) {
        stopWindow(w, s);
        return;
    }

    qCDebug(KLASS_MOTION) << "geometry" << w->caption() << old << "->" << frame;
    const QPointF offset = moveOffset(s, t);
    // the speeds of what is on screen now, per second of animation time, so that the new animations go on at them
    const double moveTau = (t - s.moveStart) * s.moveSpeed;
    const QPointF moveSpeed = s.moving
        ? (s.axisMove ? QPointF(s.moveFrom.x() * s.moveAxisX.velocity(moveTau), s.moveFrom.y() * s.moveAxisY.velocity(moveTau))
                         : s.moveFrom * s.moveAnim.velocity(moveTau))
        : QPointF();
    const double resizeTau = (t - s.resizeStart) * s.resizeSpeed;
    const QPointF resizeRate = s.resizing
        ? (s.axisResize ? QPointF(s.resizeAxisX.velocity(resizeTau), s.resizeAxisY.velocity(resizeTau))
                           : QPointF(s.resizeAnim.velocity(resizeTau), s.resizeAnim.velocity(resizeTau)))
        : QPointF();
    const QSizeF sizeSpeed = s.resizing ? QSizeF((old.size().width() - s.sizeFrom.width()) * resizeRate.x(),
                                                 (old.size().height() - s.sizeFrom.height()) * resizeRate.y())
                                       : QSizeF();
    static const bool trace = qEnvironmentVariableIsSet("KLASS_MOTION_TRACE");
    if (trace) {
        qCWarning(KLASS_MOTION).nospace() << "TRACE retarget " << qint64(QDateTime::currentMSecsSinceEpoch()) << " " << w->caption() << " old=" << old << " new=" << frame
                                         << " moving=" << s.moving << " from=" << s.moveFrom << " offset=" << offset << " t=" << t << " moveStart=" << s.moveStart;
    }
    const QSizeF visualSize = s.resizing ? paintedSize(s, old, t) : old.size();

    QPointF newOffset = old.topLeft() - frame.topLeft() + offset;
    if (swipeOwnsX) {
        newOffset.setX(0);
    }
    // a move into or out of the parking place is the view moving: it only slides sideways. A column coming back is painted
    // at its height in view from the start; one leaving is painted at that height (parkLift) until the slide is over
    const bool lifted = s.moving && s.parkLift > 0;
    const bool parkMove = old.size() == frame.size() && (parked(frame) ? !parked(old) || lifted : parked(old));
    s.parkLift = 0;
    s.parkShiftX = 0;
    if (parkMove) {
        // the script also moves a parked window sideways (KlassPark.h): the slide goes to and comes from its place in the
        // strip. A lifted one is painted there already (offset has the old move taken off).
        if (parked(frame)) {
            s.parkShiftX = KlassPark::parkShift(frame).x();
            newOffset.rx() += s.parkShiftX;
            s.parkLift = -newOffset.y();
            newOffset.setY(0);
        } else if (!lifted) {
            newOffset.rx() -= KlassPark::parkShift(old).x();
            newOffset.setY(0);
        }
    }
    // a move that is only horizontal and keeps the size is the view moving: horizontal-view-movement; any other is window-movement
    const bool horizontalOnly = parkMove || (std::fabs(old.y() - frame.y()) < 0.5 && old.size() == frame.size());
    const bool overlay = overlayWindow(w);
    // (the offset shrinks from newOffset to 0 as a multiplier 1 -> 0: the speed handed on is the part of the old one along it)
    const double along = newOffset.x() * newOffset.x() + newOffset.y() * newOffset.y();
    const double moveV = along > 0 ? (moveSpeed.x() * newOffset.x() + moveSpeed.y() * newOffset.y()) / along : 0.0;
    const NiriAnim::Spec &moveSpec = horizontalOnly ? NiriAnim::config().horizontalViewMovement
        : (overlay ? NiriAnim::config().overlayMovement : NiriAnim::config().windowMovement);
    const NiriAnim::Anim moveAnim = moveSpec.makeOnClock(1.0, 0.0, moveV, gestureMove ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor());
    if ((std::fabs(newOffset.x()) >= 0.5 || std::fabs(newOffset.y()) >= 0.5) && !moveAnim.isOff()) {
        s.moving = true;
        s.moveSpeed = gestureMove ? gestureSpeed() : m_speed;
        s.moveGesture = gestureMove;
        s.viewMove = horizontalOnly;
        s.moveFrom = newOffset;
        s.moveStart = t;
        if (NiriAnim::config().motionEnhancements) {
            // Motion arcs on top of the user's configured spring/easing:
            // the vertical axis leads in 60% of the duration, except from a
            // side screen edge; returning along the same path swaps the
            // leading axis so the arc retraces itself.  The spring itself is
            // untouched, so its damping/springiness and smooth settle remain.
            const double dx = newOffset.x(), dy = newOffset.y();
            const bool both = std::fabs(dx) >= 0.5 && std::fabs(dy) >= 0.5;
            const double baseFactor = NiriAnim::motionDistanceTimeFactor(std::hypot(dx, dy));
            bool horizontalLeads = false;
            if (both) {
                const QRectF screen = w->screen() ? QRectF(w->screen()->geometry()) : QRectF();
                const bool fromSide = !screen.isEmpty()
                    && (old.x() <= screen.x() + 1.0 || old.x() + old.width() >= screen.x() + screen.width() - 1.0);
                const bool returning = s.hasLastMove && QPointF::dotProduct(newOffset, s.lastMoveDelta) < -0.5;
                horizontalLeads = fromSide != returning;
            }
            const double tfX = both ? baseFactor * (horizontalLeads ? NiriAnim::motionArcLeadingFraction : 1.0)
                                    : (std::fabs(dx) >= 0.5 ? baseFactor : 1.0);
            const double tfY = both ? baseFactor * (horizontalLeads ? 1.0 : NiriAnim::motionArcLeadingFraction)
                                    : (std::fabs(dy) >= 0.5 ? baseFactor : 1.0);
            // `make(from, to, v, T)` stretches the animation by T; the initial
            // velocity v is divided by T internally, so pass C * T to keep the
            // current pixel velocity C.
            auto moveAxis = [&](const NiriAnim::Spec &spec, double offsetComp, double velPx, double tf) {
                if (std::fabs(offsetComp) < 0.5) {
                    return NiriAnim::Anim::off(1.0, 1.0);
                }
                const double C = velPx / offsetComp;
                return spec.make(1.0, 0.0, C * tf, tf);
            };
            s.moveAxisX = moveAxis(moveSpec, dx, moveSpeed.x(), tfX);
            s.moveAxisY = moveAxis(moveSpec, dy, moveSpeed.y(), tfY);
            s.axisMove = true;
            if (std::fabs(dx) >= 0.5 || std::fabs(dy) >= 0.5) {
                s.lastMoveDelta = newOffset;
                s.hasLastMove = true;
            }
        } else {
            s.axisMove = false;
            s.moveAnim = moveAnim;
        }
    } else {
        s.moving = false;
        s.moveGesture = false;
        s.axisMove = false;
        s.parkLift = 0;
        s.parkShiftX = 0;
    }

    const double change = std::max(std::fabs(frame.width() - visualSize.width()), std::fabs(frame.height() - visualSize.height()));
    const NiriAnim::Spec &resizeSpec = overlay ? NiriAnim::config().overlayResize : NiriAnim::config().windowResize;
    // The resize animates the live window scaled from its current painted size to the new one (no old-picture cross-fade,
    // which showed double-image ghosting).
    if (resizeSettling(s, t)) {
        s.resizing = false;
        s.resizeGesture = false;
        s.axisResize = false;
    } else if (change > ResizeThreshold && !(overlay ? NiriAnim::overlayResizeSpring() : NiriAnim::resizeSpring()).isOff()) {
        const double dw = frame.width() - visualSize.width(), dh = frame.height() - visualSize.height();
        const double span = dw * dw + dh * dh;
        const double resizeV = span > 0 ? (sizeSpeed.width() * dw + sizeSpeed.height() * dh) / span : 0.0;
        s.resizeAnim = resizeSpec.makeOnClock(0.0, 1.0, resizeV, gestureMove ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor());
        s.resizing = true;
        s.resizeSpeed = gestureMove ? gestureSpeed() : m_speed;
        s.resizeGesture = gestureMove;
        s.sizeFrom = visualSize;
        s.resizeStart = t;
        if (NiriAnim::config().motionEnhancements && !s.resizeAnim.isOff()) {
            // Resize arcs: maximizing (growing) arrives vertically
            // first, restoring (shrinking) lets the sides lead, both at 60%,
            // using the user's own resize spring shape.
            const bool both = std::fabs(dw) >= 0.5 && std::fabs(dh) >= 0.5;
            const double baseFactor = NiriAnim::motionDistanceTimeFactor(std::hypot(dw, dh));
            const bool growth = frame.width() * frame.height() >= visualSize.width() * visualSize.height();
            const double tfX = both ? baseFactor * (growth ? 1.0 : NiriAnim::motionArcLeadingFraction)
                                    : (std::fabs(dw) >= 0.5 ? baseFactor : 1.0);
            const double tfY = both ? baseFactor * (growth ? NiriAnim::motionArcLeadingFraction : 1.0)
                                    : (std::fabs(dh) >= 0.5 ? baseFactor : 1.0);
            auto resizeAxis = [&](double delta, double vel, double tf) {
                if (std::fabs(delta) < 0.5) {
                    return NiriAnim::Anim::off(1.0, 1.0);
                }
                const double C = vel / delta;
                return resizeSpec.make(0.0, 1.0, C * tf, tf);
            };
            s.resizeAxisX = resizeAxis(dw, sizeSpeed.width(), tfX);
            s.resizeAxisY = resizeAxis(dh, sizeSpeed.height(), tfY);
            s.axisResize = true;
        } else {
            s.axisResize = false;
        }
    } else if (change > ResizeThreshold) {
        // no animation: the new contents appear at once at the new size
        s.resizing = false;
        s.resizeGesture = false;
        s.axisResize = false;
    }
    KWin::effects->addRepaintFull();
}

void Effect::prePaintScreen(KWin::ScreenPrePaintData &data KLASS_PT_DECL)
{
    // A screencast paints the scene again with a view of its own, on its own timer: the animations belong to the output's
    // frames, the screencast shows the time of the last of them (like klass_decorations does)
    m_screencastPass = data.view && !data.view->backendOutput();
    if (!m_screencastPass) {
        m_frameTime = now();
        if (m_preview.state == PreviewState::Drag && KWin::effects->activeFullScreenEffect()) {
            stopPreview();
        }
        if (m_preview.state == PreviewState::Commit && !m_preview.closing && m_frameTime - m_preview.since > CommitWait) {
            // the window did not close (an unsaved-changes dialog, say): it comes back
            startSpring(PreviewState::Cancel, 0.0, previewVelocity(m_frameTime), m_frameTime);
        }
        if (m_preview.state == PreviewState::Cancel && (m_frameTime - m_preview.since) * gestureSpeed() >= m_preview.spring.duration()) {
            stopPreview();
        }
    }
    if (m_preview.state != PreviewState::Off) {
        data.mask |= KWin::Effect::PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
        if (!m_screencastPass) {
            KWin::effects->addRepaintFull();
        }
    }
    if (!m_windows.isEmpty()) {
        for (auto it = m_windows.constBegin(); it != m_windows.constEnd(); ++it) {
            if (motionActive(it.value())) {
                data.mask |= KWin::Effect::PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
                break;
            }
        }
    }
    KWin::CrossFadeEffect::prePaintScreen(data KLASS_PT_ARG);
}

void Effect::prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *w, KWin::WindowPrePaintData &data KLASS_PT_DECL)
{
    const auto it = m_windows.constFind(w);
    // a full-screen window at rest goes through untouched for direct scanout; one that is still animating (entering or
    // leaving full screen, closing, or an overlay) is painted transformed until the animation ends
    if (fullScreenGame(w) && (it == m_windows.constEnd() || !motionActive(*it))) {
        KWin::effects->prePaintWindow(view, w, data KLASS_PT_ARG);
        return;
    }
    if (inFamily(w)) {
        data.setTransformed();
        data.setTranslucent();
    }
    if (it != m_windows.constEnd() && motionActive(*it)) {
        data.setTransformed();
        data.setTranslucent();
    }
    KWin::CrossFadeEffect::prePaintWindow(view, w, data KLASS_PT_ARG);
}

// The offsets are applied here, before other effects (such as blur) see where the window is painted
KLASS_PAINT_RET Effect::paintWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    // Decorations keeps a forced-blur set of its own and may clear the shared role when a Plasma flyout settles into
    // its special-window type mid-animation. Re-assert it for the popup we are transforming, right before Glass paints.
    if (it->popupGrow || it->popupClosing) {
        if (!w->data(KWin::WindowForceBlurRole).toBool()) {
            w->setData(KWin::WindowForceBlurRole, QVariant(true));
            it->popupOwnBlur = true;
        }
        if (it->popupGrow && !w->data(KlassRoles::PopupBlurOpaque).toBool()) {
            w->setData(KlassRoles::PopupBlurOpaque, QVariant(true));
        }
    }
    if (fullScreenGame(w) && !motionActive(*it)) {
        return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    if (it->openHold) {
        if (!it->openWaitVisible || !w->isVisible()) {
            KLASS_RET(true);
        }
        // Fallback for an overlay whose visibility change was not signalled before its first paint: start the configured
        // opening now, so this very frame is its first frame instead of appearing at full opacity or staying held.
        if (KWin::effects->activeFullScreenEffect() && !switchUp()) {
            KLASS_RET(true);
        }
        releaseOpen(w, *it);
        if (it->openHold) {
            KLASS_RET(true);
        }
    }
    const WindowState &s = *it;
    const double t = m_frameTime;
    const KWin::RectF frame = w->frameGeometry();
    if (frame.isEmpty()) {
        return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }

    const QPointF offset = moveOffset(s, t);
    const QSizeF size = paintedSize(s, frame, t);
    double x = frame.x() + offset.x();
    double y = frame.y() + offset.y();
    double width = size.width();
    double height = size.height();
    double opacity = 1;
    std::optional<QPointF> center; // a dialog of the window in a preview or close zooms about the window's centre

    // Original Klass open/close scale + the user's configured springs (this is
    // what gives KRunner its springy pop with the configured animWindowOpen).
    // Layer-shell overlays use their configured fade/scale behaviour.
    double zoom = 1;
    if (s.closeStart >= 0) {
        const double passed = (t - s.closeStart) * (s.closeSpring ? gestureSpeed() : m_speed);
        const double p = std::clamp(s.closeSpring ? s.closeSpring->value(passed) : s.closeAnim.clampedValue(passed), 0.0, 1.0);
        opacity = 1 - p;
        if (!s.closeFadeOnly) {
            zoom = std::max((1 - p) / 5 + 0.8, 0.0);
        }
        if (s.zoomCenter) {
            center = *s.zoomCenter;
        }
        if (recording) {
            record(w, t, 'x', zoom, opacity, x);
        }
    } else if (inFamily(w)) {
        const double p = std::clamp(previewValue(t), 0.0, 1.0);
        opacity = 1 - p;
        zoom = std::max((1 - p) / 5 + 0.8, 0.0);
        if (w != m_preview.window) {
            center = m_preview.center;
        }
        if (recording) {
            record(w, t, m_preview.state == PreviewState::Drag ? 'd' : (m_preview.state == PreviewState::Commit ? 'c' : 'k'), zoom, opacity, x);
        }
    } else if (s.openStart >= 0) {
        const double passed = (t - s.openStart) * m_speed;
        if (s.openFadeOnly) {
            opacity = std::clamp(s.openAnim.clampedValue(passed), 0.0, 1.0);
        } else {
            // niri fades in over the whole open animation, so a dark window over a bright wallpaper shows the wallpaper
            // through it for ~4 frames (a flash of its colour); the fade here is done after about one frame, the scale stays niri's
            opacity = std::clamp(s.openAnim.clampedValue(passed) * 2, 0.0, 1.0);
            zoom = std::max(s.openAnim.value(passed) / 2 + 0.5, 0.0);
        }
    }
    // Context menus and flyouts: two distinct steps on opening (quick fade at the small size, then spring grow from
    // the pointer) and the reverse on closing (spring shrink to the small size, then fade out there). While either
    // runs it owns the scale, so an overlay open scale is never applied a second time.
    double popupZoom = 1;
    double popupOpacity = 1;
    if (s.popupGrow && s.closeStart < 0 && !s.popupClosing && !inFamily(w)) {
        zoom = 1;
        center.reset();
        popupZoom = popupOpenZoom(s, t, m_speed);
        if (s.popupNoOvershoot) {
            popupZoom = std::min(popupZoom, 1.0);
        }
        popupOpacity = popupOpenOpacity(s, t, m_speed);
    } else if (s.popupClosing && s.closeStart < 0 && !inFamily(w)) {
        zoom = 1;
        center.reset();
        // One combined closing step: the spring shrinks the popup while its progress fades it out at the same time.
        const double elapsed = (t - s.popupCloseStart) * m_speed * NiriAnim::popupCloseSpeed;
        const double shrink = s.popupCloseAnim.duration();
        double progress = 1.0;
        if (shrink > 0) {
            popupZoom = std::max(0.01, s.popupCloseAnim.value(elapsed));
            const double span = s.popupCloseFromScale - s.popupStartScale;
            progress = span > 1e-6 ? std::clamp((s.popupCloseFromScale - popupZoom) / span, 0.0, 1.0)
                                   : std::clamp(elapsed / std::max(shrink, 1e-6), 0.0, 1.0);
        } else {
            popupZoom = s.popupStartScale;
            progress = std::clamp(elapsed / NiriAnim::popupFadeSeconds, 0.0, 1.0);
        }
        popupOpacity = s.popupCloseFromOpacity * (1.0 - progress);
    }
    if (popupZoom != 1) {
        const QPointF origin = s.popupGrowOrigin;
        x = origin.x() + (x - origin.x()) * popupZoom;
        y = origin.y() + (y - origin.y()) * popupZoom;
        width *= popupZoom;
        height *= popupZoom;
    } else if (zoom != 1) {
        if (center) {
            x = center->x() + (x - center->x()) * zoom;
            y = center->y() + (y - center->y()) * zoom;
        } else {
            x += width * (1 - zoom) / 2;
            y += height * (1 - zoom) / 2;
        }
        width *= zoom;
        height *= zoom;
    }
    opacity *= popupOpacity;

    {
        static const bool trace = qEnvironmentVariableIsSet("KLASS_MOTION_TRACE");
        if (trace && w->isNormalWindow()) {
            qCWarning(KLASS_MOTION).nospace() << "TRACE paint " << qint64(QDateTime::currentMSecsSinceEpoch()) << " " << w->caption() << " ft=" << t << " frame=" << frame << " off=" << offset
                                             << " size=" << size << " sizeFrom=" << s.sizeFrom << " rs=" << s.resizeStart << " ms=" << s.moveStart << " xs0=" << data.xScale() << " xt0=" << data.xTranslation()
                                             << " mv=" << s.moving << " rz=" << s.resizing;
        }
    }
    data.setXScale(data.xScale() * width / frame.width());
    data.setYScale(data.yScale() * height / frame.height());
    data.setXTranslation(data.xTranslation() + x - frame.x());
    data.setYTranslation(data.yTranslation() + y - frame.y());
    data.multiplyOpacity(opacity);
    return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
}

void Effect::postPaintScreen()
{
    if (m_screencastPass) {
        // the animations are advanced (and their repaints asked for) by the output's frames only
        KWin::CrossFadeEffect::postPaintScreen();
        return;
    }
    const double t = m_frameTime;
    bool again = false;
    for (auto it = m_windows.begin(); it != m_windows.end();) {
        WindowState &s = *it;
        KWin::EffectWindow *w = it.key();
        if (s.moving && (t - s.moveStart) * s.moveSpeed >= moveDuration(s)) {
            s.moving = false;
            s.axisMove = false;
            again = true;
        }
        if (s.resizing && (t - s.resizeStart) * s.resizeSpeed >= resizeDuration(s)) {
            s.resizing = false;
            s.axisResize = false;
            again = true;
        }
        if (s.openStart >= 0 && (t - s.openStart) * m_speed >= s.openAnim.duration()) {
            s.openStart = -1;
            if (s.closeStart < 0) {
                s.itemEffect.reset();
            }
            w->setData(KWin::WindowAddedGrabRole, QVariant());
            again = true;
        }
        const double popupOpenDuration = std::max(s.popupGrowAnim.duration(), NiriAnim::popupFadeSeconds);
        if (s.popupGrow && (m_speed <= 0 || (t - s.popupGrowStart) * m_speed >= popupOpenDuration)) {
            cancelPopupGrow(w, s);
            again = true;
        }
        const double popupCloseDuration = s.popupCloseAnim.duration() > 0 ? s.popupCloseAnim.duration() : NiriAnim::popupFadeSeconds;
        if (s.popupClosing && (m_speed <= 0 || (t - s.popupCloseStart) * m_speed * NiriAnim::popupCloseSpeed >= popupCloseDuration)) {
            finishPopupClose(w, s);
            s.deletedRef.reset();
            again = true;
            break;
        }
        if (s.closeStart >= 0 && (t - s.closeStart) * (s.closeSpring ? gestureSpeed() : m_speed) >= (s.closeSpring ? s.closeSpring->duration() : s.closeAnim.duration())) {
            s.closeStart = -1;
            s.closeSpring.reset();
            s.zoomCenter.reset();
            if (w == m_preview.window) {
                m_preview = Preview();
            }
            s.itemEffect.reset();
            w->setData(KWin::WindowClosedGrabRole, QVariant());
            s.deletedRef.reset();
            again = true;
            break;
        }
        again = again || s.moving || s.resizing || s.openStart >= 0 || s.closeStart >= 0 || s.popupGrow || s.popupClosing;
        ++it;
    }
    if (again) {
        KWin::effects->addRepaintFull();
    }
    KWin::CrossFadeEffect::postPaintScreen();
}

// ---- gesture preview of window-close
bool Effect::previewBegin()
{
    KWin::EffectWindow *w = KWin::effects->activeWindow();
    if (!w || (overlayWindow(w) ? NiriAnim::overlayCloseAnim() : NiriAnim::closeAnim()).isOff() || !animatable(w) || !w->isVisible() || w->isFullScreen() || !m_windows.contains(w)) {
        return false;
    }
    stopPreview();
    m_preview = Preview();
    m_preview.state = PreviewState::Drag;
    m_preview.window = w;
    m_preview.center = w->frameGeometry().center();
    m_preview.family = {w};
    for (KWin::EffectWindow *other : KWin::effects->stackingOrder()) {
        int depth = 0;
        for (KWin::EffectWindow *up = other->transientFor(); up && depth < 8; up = up->transientFor(), depth++) {
            if (up == w) {
                if (m_windows.contains(other) && animatable(other)) {
                    m_preview.family.append(other);
                }
                break;
            }
        }
    }
    m_recordWindow = w;
    KWin::effects->addRepaintFull();
    return true;
}

void Effect::previewSet(double v)
{
    if (m_preview.state == PreviewState::Drag) {
        m_preview.target = std::clamp(v, 0.0, 1.0);
        m_preview.value = m_preview.target;
        KWin::effects->addRepaintFull();
    }
}

void Effect::startSpring(PreviewState state, double to, double velocity, double t)
{
    const double from = previewValue(t);
    // the commit is the close animation, the way back is the window movement, both as the user has set them
    const bool overlay = overlayWindow(m_preview.window);
    const NiriAnim::Spec &spec = state == PreviewState::Commit
        ? (overlay ? NiriAnim::config().overlayClose : NiriAnim::config().windowClose)
        : (overlay ? NiriAnim::config().overlayMovement : NiriAnim::config().windowMovement);
    m_preview.spring = NiriAnim::gestureSpring(spec, from, to, velocity);
    m_preview.since = t;
    m_preview.state = state;
}

void Effect::previewRelease(bool commit, double velocity)
{
    if (m_preview.state != PreviewState::Drag) {
        return;
    }
    // finger speed in progress per second; the clock of a spring runs at the animation speed
    startSpring(commit ? PreviewState::Commit : PreviewState::Cancel, commit ? 1.0 : 0.0, velocity / gestureSpeed(), now());
    KWin::effects->addRepaintFull();
}

double Effect::previewValue(double t) const
{
    switch (m_preview.state) {
    case PreviewState::Drag:
        return m_preview.value;
    case PreviewState::Commit:
    case PreviewState::Cancel:
        return std::clamp(m_preview.spring.value((t - m_preview.since) * gestureSpeed()), 0.0, 1.0);
    default:
        return 0.0;
    }
}

double Effect::previewVelocity(double t) const
{
    constexpr double e = 0.002;
    const double a = std::max(t - m_preview.since - e, 0.0), b = t - m_preview.since + e;
    return (m_preview.spring.value(b * gestureSpeed()) - m_preview.spring.value(a * gestureSpeed())) / (b - a);
}

void Effect::stopPreview()
{
    m_preview = Preview();
    KWin::effects->addRepaintFull();
}

void Effect::record(KWin::EffectWindow *w, double t, char phase, double zoom, double opacity, double x)
{
    static constexpr int MaxRecordedFrames = 20000;
    if (m_frames.size() >= MaxRecordedFrames) {
        return;
    }
    m_frames << QStringLiteral("[%1,\"%2\",%3,%4,%5,\"%6\"]").arg(t, 0, 'f', 4).arg(QLatin1Char(phase)).arg(zoom, 0, 'f', 5).arg(opacity, 0, 'f', 5).arg(x, 0, 'f', 2).arg(w->caption().left(24).replace(QLatin1Char('"'), QLatin1Char('\'')));
}

QString Effect::debugFrames(bool start)
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    if (start) {
        recording = true;
        m_frames.clear();
        return QStringLiteral("[]");
    }
    recording = false;
    const QString out = QLatin1Char('[') + m_frames.join(QLatin1Char(',')) + QLatin1Char(']');
    m_frames.clear();
    return out;
}

} // namespace KlassMotion
