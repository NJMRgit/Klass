/*
    Klass motion. See MotionEffect.h. License: GPL-3.0-or-later.
*/

#include <QRegularExpression>
#include <utility>
#include "MotionEffect.h"

#include <core/output.h>
#include <effect/effecthandler.h>
#include <window.h>
#include <scene/scene.h>
#include <scene/surfaceitem.h>
#include <scene/windowitem.h>
#include <effect/effectwindow.h>

#include <QDynamicPropertyChangeEvent>
#include <QDateTime>
#include <QLoggingCategory>
#include <QPointer>
#include <QTimer>
#include "KlassDBus.h"
#include "MixRole.h"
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
constexpr int CaptureRole = 0x4B495249;
constexpr double ResizeThreshold = 10;
constexpr double SettleAfterUserResize = 0.3;
constexpr double SettleAfterOpen = 0.05;
// the picture saved at a request (the old buffer is still attached then) is kept this long for the rest of the same relayout, and this long for a client that is slow to commit the new size
constexpr double SnapshotFresh = 0.15;
constexpr double SnapshotWait = 2.0;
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
    if (m_mixTexture) {
        KWin::effects->makeOpenGLContextCurrent();
        m_mixFramebuffer.reset();
        m_mixTexture.reset();
    }
    KlassDBus::unregisterObject(QStringLiteral("/KlassMotion"), this);
    disconnect(KWin::effects, nullptr, this, nullptr);
    QHash<KWin::EffectWindow *, WindowState> windows = std::exchange(m_windows, {});
    for (auto it = windows.begin(); it != windows.end(); ++it) {
        if (it->snapshot) {
            unredirect(it.key());
        }
        it->itemEffect.reset();
        // a window still opening or closing would keep the roles pointing at this (deleted) effect, and Plasma's own
        // open/close effects would skip it
        if (it.key()->data(KWin::WindowAddedGrabRole).value<void *>() == this) {
            it.key()->setData(KWin::WindowAddedGrabRole, QVariant());
        }
        if (it.key()->data(KWin::WindowClosedGrabRole).value<void *>() == this) {
            it.key()->setData(KWin::WindowClosedGrabRole, QVariant());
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
            if (!s.gestureAnim) {
                stopWindow(w, s);
            }
            if (s.openStart >= 0) {
                s.openStart = -1;
                w->setData(KWin::WindowAddedGrabRole, QVariant());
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
            if (s.moving && !s.gestureAnim) {
                s.speed = speed;
                rebase(s.moveStart);
            }
            if (s.resizing && !s.gestureAnim) {
                s.speed = speed;
                rebase(s.resizeStart);
            }
            rebase(s.openStart);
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
        if (it->closeSpring || ((it->moving || it->resizing) && it->gestureAnim)) {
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

// a window entirely off every screen needs no snapshot or animation
static bool coversScreen(const KWin::EffectWindow *w)
{
    const auto *output = w->screen();
    return !output || (w->frameGeometry().width() >= output->geometry().width() - 0.5 && w->frameGeometry().height() >= output->geometry().height() - 0.5);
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

bool Effect::animatable(KWin::EffectWindow *w) const
{
    if (!w->isManaged() || w->isPopupWindow() || w->isLockScreen() || w->isOutline()) {
        return false;
    }
    if (w->caption().startsWith(QLatin1String("klass-ring-"))) {
        return false;
    }
    if (w->isOnScreenDisplay() || w->isNotification() || w->isCriticalNotification()) {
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
    connect(w, &KWin::EffectWindow::windowFrameGeometryAboutToChange, this, &Effect::onAboutToChange);
    connect(w, &KWin::EffectWindow::windowFrameGeometryChanged, this, &Effect::onGeometryChanged);
    connect(w, &KWin::EffectWindow::windowStartUserMovedResized, this, [this](KWin::EffectWindow *w) {
        if (auto it = m_windows.find(w); it != m_windows.end()) {
            stopWindow(w, *it);
        }
        if (w->isUserResize()) {
            m_resizedWindow = w;
        }
    });
    connect(w, &KWin::EffectWindow::windowFinishUserMovedResized, this, [this](KWin::EffectWindow *w) {
        if (w == m_resizedWindow) {
            m_resizedWindow = nullptr;
            m_userResizeEnd = now();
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
    s.resizing = false;
    s.resizeFadeFrom = 0.0;
    if (s.snapshot) {
        unredirect(w);
        s.snapshot = false;
    }
}

void Effect::takeSnapshot(KWin::EffectWindow *w, WindowState &s)
{
    if (s.snapshot) {
        unredirect(w);
    }
    m_capturing = true;
    w->setData(CaptureRole, true);
    redirect(w);
    w->setData(CaptureRole, QVariant());
    m_capturing = false;
    s.snapshot = true;
    s.snapshotSince = now();
}

// Klass asked for a new geometry. Resizes no longer snapshot the old picture for a cross-fade: the old and new contents
// blended into double images ("ghosting") on every resize, most visibly with underdamped springs. The live window is
// scaled with the resize spring instead (the same path layer-shell windows always took), so only the current contents show.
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
    // with the animations off the window is still held until Klass has placed it, so that it is never painted at its own size and place; it just appears then
    if (!animatable(w) || !w->isVisible()) {
        return;
    }
    if (KWin::effects->activeFullScreenEffect() && !switchUp()) {
        // an overlay opened under the overview (for instance gsr-ui right after leaving it): it is not part of the overview's
        // desktops (the script leaves it out of the layout), so keep it held and start its own open animation when the overview ends
        if (overlayWindow(w) && !w->data(KWin::WindowAddedGrabRole).value<void *>()) {
            WindowState &s = m_windows[w];
            s.openHold = true;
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
    const QPointer<KWin::EffectWindow> guard(w);
    QTimer::singleShot(OpenAskWaitMs, this, [this, guard] {
        auto it = guard ? m_windows.find(guard) : m_windows.end();
        if (it != m_windows.end() && it->openHold && !it->openAsked) {
            releaseOpen(guard, *it);
        }
    });
    QTimer::singleShot(OpenCommitWaitMs, this, [this, guard] {
        auto it = guard ? m_windows.find(guard) : m_windows.end();
        if (it != m_windows.end() && it->openHold) {
            releaseOpen(guard, *it);
        }
    });
}

void Effect::releaseOpen(KWin::EffectWindow *w, WindowState &s)
{
    s.openHold = false;
    s.lateCommit = s.openAsked;
    static const bool openTrace = qEnvironmentVariableIsSet("KLASS_OPEN_TRACE");
    if (openTrace) {
        qCWarning(KLASS_MOTION).nospace() << "TRACE open-release " << w->windowClass() << " frame=" << w->frameGeometry();
    }
    const bool overlay = overlayWindow(w);
    if (m_speed <= 0 || (overlay ? NiriAnim::overlayOpenAnim() : NiriAnim::openAnim()).isOff()) {
        if (s.closeStart < 0) {
            s.itemEffect.reset();
        }
        w->setData(KWin::WindowAddedGrabRole, QVariant());
        KWin::effects->addRepaintFull();
        return;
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
    s.openStart = -1;
    s.openHold = false;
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
    const double k = s.moveAnim.value((t - s.moveStart) * s.speed);
    return s.moveFrom * k - QPointF(0, s.parkLift);
}

QSizeF Effect::paintedSize(const WindowState &s, const KWin::RectF &frame, double t) const
{
    if (!s.resizing) {
        return frame.size();
    }
    const double p = s.resizeAnim.value((t - s.resizeStart) * s.speed);
    return QSizeF(std::max(1.0, s.sizeFrom.width() + (frame.width() - s.sizeFrom.width()) * p),
                  std::max(1.0, s.sizeFrom.height() + (frame.height() - s.sizeFrom.height()) * p));
}

// like niri's interactive resize, the sizes still to be committed after the pointer is let go are not animated
bool Effect::resizeSettling(double t) const
{
    return m_userResizeEnd >= 0 && t - m_userResizeEnd < SettleAfterUserResize;
}

bool Effect::anyUserResize() const
{
    for (auto it = m_windows.cbegin(); it != m_windows.cend(); ++it) {
        if (it.key()->isUserResize()) {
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

    // what a gesture has just changed (the window it moved or closed, the columns closing up) moves on the gestures' clock: the same with the animations on or off
    const bool gestureMove = gestureRelayout();
    if ((m_speed <= 0 && !gestureMove) || !animatable(w) || !w->isVisible() || !onShownDesktop(w) || w->isMinimized() || w->isUserMove() || w->isUserResize()
        || (w->isX11Client() && w->isFullScreen() && coversScreen(w))
        || (!s.moving && !s.resizing && offScreen(old) && offScreen(frame))
        || overviewOpen() || anyUserResize()
        || s.closeStart >= 0 || t - s.created < SettleAfterOpen || old.isEmpty() || frame.isEmpty()) {
        stopWindow(w, s);
        return;
    }

    qCDebug(KLASS_MOTION) << "geometry" << w->caption() << old << "->" << frame << "snapshot" << s.snapshot;
    const QPointF offset = moveOffset(s, t);
    // the speeds of what is on screen now, per second of animation time, so that the new animations go on at them
    const QPointF moveSpeed = s.moving ? s.moveFrom * s.moveAnim.velocity((t - s.moveStart) * s.speed) : QPointF();
    const QSizeF sizeSpeed = s.resizing ? QSizeF((old.size().width() - s.sizeFrom.width()) * s.resizeAnim.velocity((t - s.resizeStart) * s.speed),
                                                 (old.size().height() - s.sizeFrom.height()) * s.resizeAnim.velocity((t - s.resizeStart) * s.speed))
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
    if (parkMove) {
        if (parked(frame)) {
            s.parkLift = -newOffset.y();
            newOffset.setY(0);
        } else if (!lifted) {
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
        s.speed = gestureMove ? gestureSpeed() : m_speed;
        s.gestureAnim = gestureMove;
        s.viewMove = horizontalOnly;
        s.moveAnim = moveAnim;
        s.moveFrom = newOffset;
        s.moveStart = t;
    } else {
        s.moving = false;
        s.parkLift = 0;
    }

    const double change = std::max(std::fabs(frame.width() - visualSize.width()), std::fabs(frame.height() - visualSize.height()));
    const NiriAnim::Spec &resizeSpec = overlay ? NiriAnim::config().overlayResize : NiriAnim::config().windowResize;
    // The resize animates the live window scaled from its current painted size to the new one: no old-picture snapshot and
    // no cross-fade (that double image was the ghosting). Every window resizes this way now, not only layer-shell ones.
    if (resizeSettling(t)) {
        s.resizing = false;
        s.resizeFadeFrom = 0.0;
        if (s.snapshot) {
            unredirect(w);
            s.snapshot = false;
        }
    } else if (change > ResizeThreshold && !(overlay ? NiriAnim::overlayResizeSpring() : NiriAnim::resizeSpring()).isOff()) {
        s.resizeFadeFrom = 0.0;
        const double dw = frame.width() - visualSize.width(), dh = frame.height() - visualSize.height();
        const double span = dw * dw + dh * dh;
        const double resizeV = span > 0 ? (sizeSpeed.width() * dw + sizeSpeed.height() * dh) / span : 0.0;
        s.resizeAnim = resizeSpec.makeOnClock(0.0, 1.0, resizeV, gestureMove ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor());
        s.resizing = true;
        s.speed = gestureMove ? gestureSpeed() : m_speed;
        s.gestureAnim = gestureMove;
        s.sizeFrom = visualSize;
        s.resizeStart = t;
    } else if (change > ResizeThreshold) {
        // no picture of the old size: the new contents appear at once at the new size
        s.resizing = false;
        s.resizeFadeFrom = 0.0;
        if (s.snapshot) {
            unredirect(w);
            s.snapshot = false;
        }
    } else if (!s.resizing && s.snapshot && t - s.snapshotSince >= SnapshotFresh) {
        unredirect(w);
        s.snapshot = false;
        s.resizeFadeFrom = 0.0;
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
        for (const WindowState &s : std::as_const(m_windows)) {
            if (s.moving || s.resizing || s.openHold || s.openStart >= 0 || s.closeStart >= 0) {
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
    if (inFamily(w)) {
        data.setTransformed();
        data.setTranslucent();
    }
    if (it != m_windows.constEnd() && (it->moving || it->resizing || it->openHold || it->openStart >= 0 || it->closeStart >= 0)) {
        data.setTransformed();
        data.setTranslucent();
    }
    KWin::CrossFadeEffect::prePaintWindow(view, w, data KLASS_PT_ARG);
}

// The offsets are applied here, not in drawWindow, so that blur effects (which blur in drawWindow) see where the window is painted
KLASS_PAINT_RET Effect::paintWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data)
{
    auto it = m_windows.find(w);
    if (m_capturing || it == m_windows.end()) {
        return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    const WindowState &s = *it;
    if (s.openHold) {
        KLASS_RET(true);
    }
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

    // window-open: scale (progress / 2 + 0.5) and fade in, 150 ms ease-out-expo; window-close: scale ((1 - progress) / 5 + 0.8) and fade out, 150 ms ease-out-quad
    // overlays with overlayFadeOnly fade over the whole animation and never scale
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
    if (zoom != 1) {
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
    double fade = 1.0;
    if (s.snapshot && s.resizing) {
        const double v = s.resizeAnim.clampedValue((t - s.resizeStart) * s.speed);
        fade = s.resizeFadeFrom + (1.0 - s.resizeFadeFrom) * v;
    }
    data.setCrossFadeProgress(fade);
    return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
}

// does the client declare (nearly) all of its frame opaque? Then the window covers what is behind it fully
static bool declaresOpaque(KWin::EffectWindow *w)
{
    const KWin::RectF frame = w->frameGeometry();
    double area = 0;
    if (const KWin::WindowItem *item = w->windowItem(); item && item->surfaceItem()) {
        for (const auto &r : item->surfaceItem()->opaque().rects()) {
            area += double(r.width()) * double(r.height());
        }
    }
    const double total = frame.width() * frame.height();
    return total > 0 && area >= total * 0.999;
}

// The old picture of the window, drawn into a texture of its own at the window's present size and place (laid out like the
// offscreen texture klass_decorations makes of the live window), for the shader that mixes the two
KWin::GLTexture *Effect::oldPicture(KWin::EffectWindow *w, int mask)
{
    const double scale = w->screen() ? w->screen()->scale() : 1.0;
    const KWin::RectF logical = KWin::snapToPixels(w->expandedGeometry(), scale);
    const QSize size = (QSizeF(logical.width(), logical.height()) * scale).toSize();
    if (size.isEmpty()) {
        return nullptr;
    }
    if (!m_mixTexture || m_mixTexture->size() != size) {
        m_mixFramebuffer.reset();
        m_mixTexture = KWin::GLTexture::allocate(GL_RGBA8, size);
        if (!m_mixTexture) {
            return nullptr;
        }
        m_mixTexture->setFilter(GL_LINEAR);
        m_mixFramebuffer = std::make_unique<KWin::GLFramebuffer>(m_mixTexture.get());
        if (!m_mixFramebuffer->valid()) {
            m_mixFramebuffer.reset();
            m_mixTexture.reset();
            return nullptr;
        }
    }
    KWin::RenderTarget target(m_mixFramebuffer.get());
    KWin::RenderViewport viewport(logical, scale, target, QPoint());
    KWin::GLFramebuffer::pushFramebuffer(m_mixFramebuffer.get());
    glClearColor(0.0, 0.0, 0.0, 0.0);
    glClear(GL_COLOR_BUFFER_BIT);
    KWin::WindowPaintData old;
    old.setOpacity(1.0);
    old.setCrossFadeProgress(0.0); // only the old picture is drawn
    const bool ok = KLASS_CALL(KWin::CrossFadeEffect::drawWindow(target, viewport, w, mask, KWin::Region::infinite(), old));
    KWin::GLFramebuffer::popFramebuffer();
    return ok ? m_mixTexture.get() : nullptr;
}

KLASS_PAINT_RET Effect::drawWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data)
{
    const auto it = m_windows.constFind(w);
    const double p = data.crossFadeProgress();
    if (m_capturing || it == m_windows.constEnd() || !it->snapshot || !(p > 0.0 && p < 1.0) || !KWin::effects->property("klassCornerMix").value<QObject *>()
        || (data.opacity() >= 0.999 && declaresOpaque(w))) {
        return KWin::CrossFadeEffect::drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    // KWin's cross-fade paints the new window whole and the old picture over it: for a translucent window two layers add up to
    // far more cover than the window has (dark, nearly opaque, the text twice). Here the old picture goes to a texture and
    // klass_decorations mixes it into the live window's pixels in its shader, one quad, so the cover stays the window's own alpha.
    KlassMix::Info info;
    info.old = oldPicture(w, mask);
    info.progress = p;
    if (!info.old) {
        return KWin::CrossFadeEffect::drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    w->setData(KlassMix::Role, QVariant::fromValue(static_cast<void *>(&info)));
    KWin::WindowPaintData fresh = data;
    fresh.setCrossFadeProgress(1.0); // the old picture is not painted again on top
    const bool ok = KLASS_CALL(KWin::CrossFadeEffect::drawWindow(renderTarget, viewport, w, mask, deviceRegion, fresh));
    w->setData(KlassMix::Role, QVariant());
    KLASS_RET(ok);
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
        if (s.moving && (t - s.moveStart) * s.speed >= s.moveAnim.duration()) {
            s.moving = false;
            again = true;
        }
        if (s.resizing && (t - s.resizeStart) * s.speed >= s.resizeAnim.duration()) {
            s.resizing = false;
            s.resizeFadeFrom = 0.0;
            again = true;
            if (s.snapshot) {
                unredirect(w);
                s.snapshot = false;
            }
        }
        if (!s.resizing && s.snapshot && t - s.snapshotSince > SnapshotWait) {
            unredirect(w);
            s.snapshot = false;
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
        again = again || s.moving || s.resizing || s.openStart >= 0 || s.closeStart >= 0;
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
    m_frames << QStringLiteral("[%1,\"%2\",%3,%4,%5,\"%6\"]").arg(t, 0, 'f', 4).arg(QLatin1Char(phase)).arg(zoom, 0, 'f', 5).arg(opacity, 0, 'f', 5).arg(x, 0, 'f', 2).arg(w->caption().left(24).replace(QLatin1Char('"'), QLatin1Char('\'')));
}

QString Effect::debugFrames(bool start)
{
    if (start) {
        recording = true;
        m_frames.clear();
        return QStringLiteral("[]");
    }
    const QString out = QLatin1Char('[') + m_frames.join(QLatin1Char(',')) + QLatin1Char(']');
    m_frames.clear();
    return out;
}

} // namespace KlassMotion
