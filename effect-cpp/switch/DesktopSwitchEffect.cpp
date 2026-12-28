/*
    Klass desktop switch: a vertical desktop switching animation that follows the touchpad swipe 1:1,
    settles fast when the fingers lift, and never blocks: a new swipe or switch retargets from where the
    desktops are on screen right now.

    This is a fork of KWin's Slide effect (src/plugins/slide):
    SPDX-FileCopyrightText: 2007 Lubos Lunak <l.lunak@kde.org>
    SPDX-FileCopyrightText: 2008 Lucas Murray <lmurray@undefinedfire.com>
    SPDX-FileCopyrightText: 2018 Vlad Zahorodnii <vlad.zahorodnii@kde.org>
    Changes for Klass: no config, no gaps, a stiffer critically damped spring, gestures that continue from the
    animation in progress, and a debug D-Bus interface. License: GPL-3.0-or-later (GPL-2.0-or-later upstream).
*/

// own
#include "DesktopSwitchEffect.h"
#include "KlassFullScreen.h"
#include "PerScreen.h"
#include "../common/PointerGrab.h"
#include <QCoreApplication>
#include "../common/AnimConfig.h"
#include "core/output.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"

// KConfigSkeleton

#include "KlassDBus.h"
#include <QDBusConnection>
#include <QDynamicPropertyChangeEvent>
#include <QTimer>

#include "input.h"
#include "input_event.h"
#include "../common/TouchpadConfig.h"

#include <QLoggingCategory>
#include <chrono>
#include <cmath>

Q_LOGGING_CATEGORY(KLASS_SWITCH, "klass.switch", QtWarningMsg)

// niri never wraps around: with KWin's wrap setting the rubber band would show the first desktop below the last
static bool rollOverDesktops()
{
    return false;
}

namespace KWin
{

DesktopSwitchScreen::DesktopSwitchScreen(DesktopSwitchEffect *parent, LogicalOutput *screen)
    : m_parent(parent)
    , m_screen(screen)
{
}

DesktopSwitchEffect::DesktopSwitchEffect()
{
    reconfigure(ReconfigureAll);
    KlassDBus::registerObject(QStringLiteral("/KlassDesktopSwitch"), this);
    input()->installInputEventSpy(this);

#ifdef KLASS_KWIN_66
    // 6.6 switches every screen at once and does not say which screen
    connect(effects, &EffectsHandler::desktopChanged, this, [this](VirtualDesktop *old, VirtualDesktop *current, EffectWindow *with) {
        for (LogicalOutput *screen : effects->screens()) {
            desktopChanged(old, current, with, screen);
        }
    });
    connect(effects, &EffectsHandler::desktopChanging, this, [this](VirtualDesktop *old, QPointF offset, EffectWindow *with) {
        for (LogicalOutput *screen : effects->screens()) {
            desktopChanging(old, offset, with, screen);
        }
    });
#else
    connect(effects, &EffectsHandler::desktopChanged,
            this, &DesktopSwitchEffect::desktopChanged);
    connect(effects, &EffectsHandler::desktopChanging,
            this, &DesktopSwitchEffect::desktopChanging);
#endif
    connect(effects, QOverload<>::of(&EffectsHandler::desktopChangingCancelled),
            this, &DesktopSwitchEffect::desktopChangingCancelled);
    connect(effects, &EffectsHandler::windowAdded,
            this, &DesktopSwitchEffect::windowAdded);
    connect(effects, &EffectsHandler::windowDeleted,
            this, &DesktopSwitchEffect::windowDeleted);
    effects->installEventFilter(this);
    connect(effects, &EffectsHandler::desktopAdded,
            this, [this]() { finishedSwitching(); });
    connect(effects, &EffectsHandler::desktopRemoved,
            this, &DesktopSwitchEffect::desktopRemoved);
    connect(effects, &EffectsHandler::desktopGridSizeChanged, this, [this](const QSize &) {
        for (auto it = m_slideEffectScreens.begin(); it != m_slideEffectScreens.end(); ++it) {
            if (it.value().isActive()) {
                VirtualDesktop *current = it.key() ? klassCurrentDesktop(it.key()) : nullptr;
                if (current) {
                    it.value().desktopLayoutChanged(current);
                } else {
                    it.value().finishedSwitching();
                }
            }
        }
    });
    connect(effects, &EffectsHandler::screenAdded,
            this, &DesktopSwitchEffect::finishedSwitching);
    connect(effects, &EffectsHandler::screenRemoved, this, [this](LogicalOutput *screen) {
        m_slideEffectScreens.remove(screen);
        finishedSwitching();
    });
    connect(effects, &EffectsHandler::currentActivityAboutToChange, this, [this]() {
        m_switchingActivity = true;
    });
    connect(effects, &EffectsHandler::currentActivityChanged, this, [this]() {
        m_switchingActivity = false;
    });
    m_animWatch = NiriAnim::watch(this, [this] {
        animSettingsChanged();
    });
}

DesktopSwitchEffect::~DesktopSwitchEffect()
{
    input()->uninstallInputEventSpy(this);
    KlassDBus::unregisterObject(QStringLiteral("/KlassDesktopSwitch"), this);
    finishedSwitching();
}

DesktopSwitchScreen::~DesktopSwitchScreen()
{
    finishedSwitching();
}

bool DesktopSwitchEffect::supported()
{
    return effects->animationsSupported();
}

void DesktopSwitchEffect::reconfigure(ReconfigureFlags)
{
    NiriAnim::reload();
}

void DesktopSwitchEffect::animSettingsChanged()
{
    m_hGap = 0;
    m_vGap = 0;
    m_slideBackground = NiriAnim::config().desktopSwitchSlideWallpaper;
    effects->addRepaintFull();
}

inline Region buildClipRegion(const QPoint &pos, int w, int h)
{
    const QSize screenSize = effects->virtualScreenSize();
    Region r = Rect(pos, screenSize);
    if (rollOverDesktops()) {
        r += (r & Rect(-w, 0, w, h)).translated(w, 0); // W
        r += (r & Rect(w, 0, w, h)).translated(-w, 0); // E

        r += (r & Rect(0, -h, w, h)).translated(0, h); // N
        r += (r & Rect(0, h, w, h)).translated(0, -h); // S

        r += (r & Rect(-w, -h, w, h)).translated(w, h); // NW
        r += (r & Rect(w, -h, w, h)).translated(-w, h); // NE
        r += (r & Rect(w, h, w, h)).translated(-w, -h); // SE
        r += (r & Rect(-w, h, w, h)).translated(w, -h); // SW
    }
    return r;
}

void DesktopSwitchEffect::prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL)
{
    if (!m_swipeObject) {
        m_swipeObject = effects->property("klassSwipeObject").value<QObject *>();
    }
    m_swipeActive = false;
    if (m_swipeObject) {
        bool active = false;
        if (QMetaObject::invokeMethod(m_swipeObject.data(), "isActive", Qt::DirectConnection, Q_RETURN_ARG(bool, active))) {
            m_swipeActive = active;
        }
    }
    if (data.screen) {
        if (DesktopSwitchScreen *slideScreen = getDesktopSwitchScreen(data.screen)) {
            slideScreen->prePaintScreen(data KLASS_PT_ARG);
        }
    }

    effects->prePaintScreen(data KLASS_PT_ARG);
}

void DesktopSwitchScreen::prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL)
{
    if (m_state == State::Inactive) {
        return;
    }
    const QList<VirtualDesktop *> desktops = effects->desktops();
    const int w = effects->desktopGridWidth();
    const int h = effects->desktopGridHeight();

    switch (m_state) {
    case State::Inactive:
        Q_UNREACHABLE();

    case State::ActiveAnimation: {
        const std::chrono::nanoseconds timeDelta = KLASS_TICK(m_clock, data);

        m_animElapsed += timeDelta.count() / 1e9;
        m_paintCtx.position = visualPosition();
        if (g_switchTraceOn) {
            g_switchTrace << QStringLiteral("[%1,%2]").arg(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()).arg(m_paintCtx.position.y(), 0, 'f', 4);
        }
        break;
    }
    case State::ActiveGesture:
        m_paintCtx.position = m_gesturePos;
        if (g_switchTraceOn) {
            g_switchTrace << QStringLiteral("[%1,%2]").arg(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()).arg(m_paintCtx.position.y(), 0, 'f', 4);
        }
        break;
    }

    // Clipping
    m_paintCtx.visibleDesktops.clear();
    m_paintCtx.visibleDesktops.reserve(4); // 4 - maximum number of visible desktops
    for (VirtualDesktop *desktop : desktops) {
        bool includedX = false, includedY = false;
        const QPoint coords = effects->desktopGridCoords(desktop);
        if (coords.x() % w == (int)(m_paintCtx.position.x()) % w) {
            includedX = true;
        } else if (coords.x() % w == ((int)(m_paintCtx.position.x()) + 1) % w) {
            includedX = true;
        }
        if (coords.y() % h == (int)(m_paintCtx.position.y()) % h) {
            includedY = true;
        } else if (coords.y() % h == ((int)(m_paintCtx.position.y()) + 1) % h) {
            includedY = true;
        }

        if (includedX && includedY) {
            m_paintCtx.visibleDesktops << desktop;
        }
    }

    data.mask |= Effect::PAINT_SCREEN_TRANSFORMED;
}

KLASS_PAINT_RET DesktopSwitchEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    if (DesktopSwitchScreen *slideScreen = getDesktopSwitchScreen(screen)) {
        slideScreen->paintScreen();
    }
    return effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
}

void DesktopSwitchScreen::paintScreen()
{
    m_paintCtx.wrap = rollOverDesktops();
}

QPoint DesktopSwitchScreen::getDrawCoords(QPointF pos, LogicalOutput *screen)
{
    QPoint c = QPoint();
    c.setX(pos.x() * (screen->geometry().width() + m_parent->horizontalGap()));
    c.setY(pos.y() * (screen->geometry().height() + m_parent->verticalGap()));
    return c;
}

/**
 * Decide whether given window @p w should be transformed/translated.
 * @returns @c true if given window @p w should be transformed, otherwise @c false
 */
bool DesktopSwitchScreen::isTranslated(const EffectWindow *w) const
{
    if (m_state == State::Inactive) {
        return false;
    }
    if (w->isOnAllDesktops()) {
        if (w->isDesktop()) {
            return m_parent->slideBackground();
        }
        return false;
    } else if (w == m_movingWindow) {
        return false;
    }
    return true;
}

/**
 * Will a window be painted during this frame?
 */
bool DesktopSwitchScreen::willBePainted(const EffectWindow *w) const
{
    if (m_state == State::Inactive) {
        return true;
    }
    if (w->isOnAllDesktops()) {
        return true;
    }
    if (w == m_movingWindow) {
        return true;
    }
    for (VirtualDesktop *desktop : std::as_const(m_paintCtx.visibleDesktops)) {
        if (w->isOnDesktop(desktop)) {
            return true;
        }
    }
    return false;
}

void DesktopSwitchEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL)
{
    // a full-screen window (a game) on a screen that is not switching stays untouched
    const DesktopSwitchScreen *slideScreen = getDesktopSwitchScreen(w->screen());
    if (!KlassFullScreen::active(w) || (slideScreen && slideScreen->isActive())) {
        data.setTransformed();
    }
    effects->prePaintWindow(view, w, data KLASS_PT_ARG);
}

KLASS_PAINT_RET DesktopSwitchEffect::paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceGeometry, WindowPaintData &data)
{
    if (DesktopSwitchScreen *slideScreen = getDesktopSwitchScreen(w->screen())) {
        return slideScreen->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    } else {
        return effects->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    }
}

KLASS_PAINT_RET DesktopSwitchScreen::paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceGeometry, WindowPaintData &data)
{
    if (m_state == State::Inactive) {
        return effects->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    }
    bool carried = false;
    if (m_parent->m_swipeActive && m_parent->m_swipeObject) {
        // a window the fingers carry (touchpad window drag) stays under them: it is not slid with the desktops
        QMetaObject::invokeMethod(m_parent->m_swipeObject.data(), "carries", Qt::DirectConnection, Q_RETURN_ARG(bool, carried), Q_ARG(QObject *, w));
    }
    if (carried && !w->isOnAllDesktops()) {
        // painted under the fingers even when it is on neither desktop of the slide
        return effects->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    }

    if (!willBePainted(w)) {
        KLASS_RET(true);
    }

    if (!isTranslated(w)) {
        return effects->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    }

    if (carried) {
        return effects->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    }

    const int gridWidth = effects->desktopGridWidth();
    const int gridHeight = effects->desktopGridHeight();

    QPointF drawPosition = m_paintCtx.wrap ? constrainToDrawableRange(forcePositivePosition(m_paintCtx.position)) : m_paintCtx.position;

    // If we're wrapping, draw the desktop in the second position.
    const bool wrappingX = m_paintCtx.wrap && drawPosition.x() > gridWidth - 1;
    const bool wrappingY = m_paintCtx.wrap && drawPosition.y() > gridHeight - 1;

    // Paint for this screen view only: the render target and viewport belong to m_screen, so translating for other
    // outputs would mix another monitor's geometry into the current frame.
    LogicalOutput *screen = m_screen;
    if (!screen) {
        return effects->paintWindow(renderTarget, viewport, w, mask, deviceGeometry, data);
    }

    for (VirtualDesktop *desktop : std::as_const(m_paintCtx.visibleDesktops)) {
        if (!w->isOnDesktop(desktop)) {
            continue;
        }
        QPointF desktopTranslation = QPointF(effects->desktopGridCoords(desktop)) - drawPosition;
        // Decide if that first desktop should be drawn at 0 or the higher position used for wrapping.
        if (effects->desktopGridCoords(desktop).x() == 0 && wrappingX) {
            desktopTranslation = QPointF(desktopTranslation.x() + gridWidth, desktopTranslation.y());
        }
        if (effects->desktopGridCoords(desktop).y() == 0 && wrappingY) {
            desktopTranslation = QPointF(desktopTranslation.x(), desktopTranslation.y() + gridHeight);
        }

        const QPoint drawTranslation = getDrawCoords(desktopTranslation, screen);
        const Rect screenArea = screen->geometry();
        const Rect logicalDamage = screenArea.translated(drawTranslation).intersected(screenArea);
        if (logicalDamage.isEmpty()) {
            continue;
        }
        data += drawTranslation;
        const bool ok = KLASS_CALL(effects->paintWindow(
            renderTarget, viewport, w, mask,
            // Only paint the region that intersects the current screen and desktop.
            deviceGeometry.intersected(viewport.mapToDeviceCoordinatesAligned(logicalDamage)),
            data));
        data += QPoint(-drawTranslation.x(), -drawTranslation.y());
        if (!ok) {
            KLASS_RET(false);
        }
    }
    KLASS_RET(true);
}

void DesktopSwitchEffect::postPaintScreen()
{
    bool allInactive = true;
    for (DesktopSwitchScreen &slideScreen : m_slideEffectScreens) {
        slideScreen.postPaintScreen();
        if (slideScreen.isActive()) {
            allInactive = false;
        }
    }
    if (allInactive) {
        finishedSwitching();
    }

    effects->addRepaintFull();
    effects->postPaintScreen();
}

void DesktopSwitchScreen::postPaintScreen()
{
    if (m_state == State::ActiveAnimation && m_animX.isDone(m_animElapsed) && m_animY.isDone(m_animElapsed)) {
        finishedSwitching();
    }
}

/*
 * Negative desktop positions aren't allowed.
 */
QPointF DesktopSwitchScreen::forcePositivePosition(QPointF p) const
{
    if (p.x() < 0) {
        p.setX(p.x() + std::ceil(-p.x() / effects->desktopGridWidth()) * effects->desktopGridWidth());
    }
    if (p.y() < 0) {
        p.setY(p.y() + std::ceil(-p.y() / effects->desktopGridHeight()) * effects->desktopGridHeight());
    }
    return p;
}

bool DesktopSwitchScreen::shouldElevate(const EffectWindow *w) const
{
    // Static docks(i.e. this effect doesn't slide docks) should be elevated
    // so they can properly animate themselves when an user enters or leaves
    // a virtual desktop with a window in fullscreen mode.
    return w->isDock();
}

/*
 * This function is called when the desktop changes.
 * Called AFTER the gesture is released.
 * Sets up animation to round off to the new current desktop.
 */
void DesktopSwitchScreen::startAnimation(const QPointF &oldPos, const QPointF &velocity, VirtualDesktop *current, EffectWindow *movingWindow, bool gesture)
{
    if (!current) {
        finishedSwitching();
        return;
    }
    if (m_state == State::Inactive) {
        prepareSwitching();
    }

    m_state = State::ActiveAnimation;
    m_movingWindow = movingWindow;

    m_startPos = oldPos;
    m_endPos = effects->desktopGridCoords(current);
    if (rollOverDesktops()) {
        optimizePath();
    }

    // niri's workspace-switch, whatever the setting is (spring, easing, off), carrying on at the speed of the animation it interrupts
    m_animGesture = gesture;
    m_animX = makeAnim(m_startPos.x(), m_endPos.x(), velocity.x());
    m_animY = makeAnim(m_startPos.y(), m_endPos.y(), velocity.y());
    m_animElapsed = 0.0;
    m_clock.reset();

    effects->addRepaint(m_screen->geometry());
}

NiriAnim::Anim DesktopSwitchScreen::makeAnim(double from, double to, double realVelocity) const
{
    // this effect's clock is real time: the animation is stretched by the time factor, and no time at all is immediate
    // (what the fingers drive, a gesture's release, ignores the animations-off switch and KWin's animation speed)
    const double factor = m_animGesture ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor();
    const NiriAnim::Spec &spec = NiriAnim::config().workspaceSwitch;
    if (factor <= 0 || from == to) {
        return NiriAnim::Anim::off(to, to);
    }
    return spec.make(from, to, realVelocity * factor, factor);
}

QPointF DesktopSwitchScreen::animVelocity() const
{
    if (m_state != State::ActiveAnimation) {
        return QPointF();
    }
    return QPointF(m_animX.velocity(m_animElapsed), m_animY.velocity(m_animElapsed));
}

QPointF DesktopSwitchScreen::visualPosition() const
{
    switch (m_state) {
    case State::ActiveAnimation: {
        return QPointF(m_animX.value(m_animElapsed), m_animY.value(m_animElapsed));
    }
    case State::ActiveGesture:
        return m_gesturePos;
    default: {
        VirtualDesktop *current = m_screen ? klassCurrentDesktop(m_screen) : nullptr;
        return current ? QPointF(effects->desktopGridCoords(current)) : QPointF();
    }
    }
}

void DesktopSwitchScreen::prepareSwitching()
{
    const auto windows = effects->stackingOrder();
    m_windowData.reserve(windows.count());

    for (EffectWindow *w : windows) {
        if (w->screen() != m_screen) {
            continue;
        }
        m_windowData[w] = WindowData{
            .visibilityRef = EffectWindowVisibleRef(w, EffectWindow::PAINT_DISABLED_BY_DESKTOP),
        };

        if (shouldElevate(w)) {
            effects->setElevatedWindow(w, true);
            m_elevatedWindows << w;
        }
    }
}

// the overview opens: it zooms out from where the desktops are now, and the animation ends like in niri
bool DesktopSwitchEffect::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == effects && event->type() == QEvent::DynamicPropertyChange
        && static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "klassOverviewOpening" && effects->property("klassOverviewOpening").toBool() && isActive()) {
        // the first animating screen, and (per-screen desktops) every one by output name
        QVariantMap visuals;
        bool first = true;
        for (const DesktopSwitchScreen &screen : std::as_const(m_slideEffectScreens)) {
            if (screen.isActive()) {
                const QPointF p = screen.visualPosition();
                const double index = p.y() * effects->desktopGridWidth() + p.x();
                if (first) {
                    effects->setProperty("klassSwitchVisual", index);
                    first = false;
                }
                visuals.insert(screen.output()->name(), index);
            }
        }
        effects->setProperty("klassSwitchVisuals", visuals);
        finishedSwitching(true);
        effects->addRepaintFull();
    }
    return false;
}

void DesktopSwitchEffect::finishedSwitching(bool releaseFullScreen)
{
    for (DesktopSwitchScreen &slideScreen : m_slideEffectScreens) {
        slideScreen.finishedSwitching();
    }
    m_slideEffectScreens.clear();
    m_pendingRemovals.clear();
    const QList<EffectWindow *> windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        w->setData(WindowForceBackgroundContrastRole, QVariant());
        w->setData(WindowForceBlurRole, QVariant());
    }
    if (releaseFullScreen && effects->activeFullScreenEffect() == this) {
        effects->setActiveFullScreenEffect(nullptr);
    }
}

void DesktopSwitchScreen::finishedSwitching()
{
    if (m_state == State::Inactive) {
        return;
    }

    for (EffectWindow *w : std::as_const(m_elevatedWindows)) {
        effects->setElevatedWindow(w, false);
    }
    m_elevatedWindows.clear();

    m_windowData.clear();
    m_movingWindow = nullptr;
    m_state = State::Inactive;
}

void DesktopSwitchEffect::desktopChanged(VirtualDesktop *old, VirtualDesktop *current, EffectWindow *with, LogicalOutput *screen)
{
    if (!screen || !current) {
        return;
    }
    if (m_swipePhase == SwipePhase::Pending || m_swipePhase == SwipePhase::Vertical) {
        if (m_swipeReleasePending) {
            const quint64 generation = m_swipeReleaseGeneration;
            QTimer::singleShot(0, this, [this, generation] {
                if (generation == m_swipeReleaseGeneration) {
                    swipeApplyRelease();
                }
            });
        }
        return;
    }
    if (m_switchingActivity || (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this)) {
        return;
    }
    // KWin takes a removed desktop out of its list before it changes the current desktop and lays the grid out again.
    // Remember this change and start the animation in desktopRemoved(), once the grid has its new coordinates.
    if (old && current && !effects->desktops().contains(old) && effects->desktops().contains(current)) {
        PendingRemoval pending;
        pending.old = old;
        pending.current = current;
        pending.oldPos = effects->desktopGridCoords(old);
        pending.oldCurrentPos = effects->desktopGridCoords(current);
        pending.with = with;
        m_pendingRemovals.insert(screen, pending);
        return;
    }
    if (!isActive()) {
        const QList<EffectWindow *> windows = effects->stackingOrder();
        for (EffectWindow *w : windows) {
            w->setData(WindowForceBackgroundContrastRole, QVariant(true));
            w->setData(WindowForceBlurRole, QVariant(true));
        }
    }

    auto slideScreenResult = m_slideEffectScreens.tryEmplace(screen, this, screen);
    slideScreenResult.iterator->desktopChanged(old, current, with);
    effects->setActiveFullScreenEffect(this);
}

void DesktopSwitchEffect::desktopRemoved(VirtualDesktop *desktop)
{
    bool started = false;
    for (auto it = m_pendingRemovals.begin(); it != m_pendingRemovals.end();) {
        if (it->old != desktop) {
            ++it;
            continue;
        }
        const PendingRemoval pending = it.value();
        LogicalOutput *output = it.key();
        it = m_pendingRemovals.erase(it);
        if (!pending.current || !effects->desktops().contains(pending.current)
            || (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this)) {
            continue;
        }
        if (!isActive()) {
            const QList<EffectWindow *> windows = effects->stackingOrder();
            for (EffectWindow *w : windows) {
                w->setData(WindowForceBackgroundContrastRole, QVariant(true));
                w->setData(WindowForceBlurRole, QVariant(true));
            }
        }
        const QPointF newPos = effects->desktopGridCoords(pending.current);
        const QPointF moved = pending.oldCurrentPos - newPos;
        // the desktop that takes the removed one's place moved up/down the grid: it slides from its old place. When the
        // previous desktop stays in its row (the last desktop was removed), the view slides from the old desktop's row.
        const QPointF fromPos = moved != QPointF(0, 0) ? newPos - moved : pending.oldPos;
        auto slideScreenResult = m_slideEffectScreens.tryEmplace(output, this, output);
        slideScreenResult.iterator->startRemovalAnimation(fromPos, pending.current, pending.with);
        effects->setActiveFullScreenEffect(this);
        started = true;
    }
    if (!started && m_pendingRemovals.isEmpty()) {
        finishedSwitching();
    }
}

void DesktopSwitchScreen::startRemovalAnimation(const QPointF &fromPos, VirtualDesktop *current, EffectWindow *with)
{
    startAnimation(fromPos, QPointF(), current, with, false);
}

void DesktopSwitchScreen::desktopLayoutChanged(VirtualDesktop *current)
{
    if (m_state != State::ActiveAnimation) {
        return;
    }
    // a new desktop changes the grid's shape (its rows are set to the desktop count after the switch begins): keep the
    // animation going from where it is now to the current desktop's place in the new grid
    startAnimation(visualPosition(), animVelocity(), current, m_movingWindow, m_animGesture);
}

void DesktopSwitchScreen::desktopChanged(VirtualDesktop *old, VirtualDesktop *current, EffectWindow *with)
{
    if (!current) {
        return;
    }
    QPointF previousPos;
    QPointF velocity;
    const bool gesture = m_state == State::ActiveGesture || (m_state == State::ActiveAnimation && m_animGesture);
    switch (m_state) {
    case State::Inactive:
        previousPos = old ? effects->desktopGridCoords(old) : effects->desktopGridCoords(current);
        break;

    case State::ActiveAnimation: {
        previousPos = visualPosition();
        velocity = animVelocity();
        break;
    }

    case State::ActiveGesture:
        previousPos = m_gesturePos;
        break;
    }

    startAnimation(previousPos, velocity, current, with, gesture);
}

void DesktopSwitchEffect::desktopChanging(VirtualDesktop *old, QPointF desktopOffset, EffectWindow *with, LogicalOutput *output)
{
    if (!output || !old) {
        return;
    }
    if (m_swipePhase == SwipePhase::Pending || m_swipePhase == SwipePhase::Vertical) {
        return;
    }
    if (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this) {
        return;
    }
    if (!isActive()) {
        const QList<EffectWindow *> windows = effects->stackingOrder();
        for (EffectWindow *w : windows) {
            w->setData(WindowForceBackgroundContrastRole, QVariant(true));
            w->setData(WindowForceBlurRole, QVariant(true));
        }
    }

    auto slideScreenResult = m_slideEffectScreens.tryEmplace(output, this, output);
    slideScreenResult.iterator->desktopChanging(old, desktopOffset, with);
    effects->setActiveFullScreenEffect(this);
}

void DesktopSwitchScreen::desktopChanging(VirtualDesktop *old, QPointF desktopOffset, EffectWindow *with)
{
    if (m_state == State::Inactive) {
        prepareSwitching();
    }

    // fingers coming down during an animation carry on from where the desktops are now
    QPoint gridPos = effects->desktopGridCoords(old);
    if (m_state == State::ActiveAnimation) {
        m_gestureBase = visualPosition() - QPointF(gridPos);
    } else if (m_state == State::Inactive) {
        m_gestureBase = QPointF();
    }
    m_state = State::ActiveGesture;
    m_movingWindow = with;

    m_gesturePos.setX(gridPos.x() + desktopOffset.x() + m_gestureBase.x());
    m_gesturePos.setY(gridPos.y() + desktopOffset.y() + m_gestureBase.y());

    if (rollOverDesktops()) {
        m_gesturePos = forcePositivePosition(m_gesturePos);
    } else {
        m_gesturePos = moveInsideDesktopGrid(m_gesturePos);
    }

    effects->addRepaint(m_screen->geometry());
}

void DesktopSwitchEffect::debugGesture(double x, double y)
{
    if (!KlassTestHooks::enabled()) {
        return;
    }
    LogicalOutput *output = effects->activeScreen();
    if (!output) {
        return;
    }
    VirtualDesktop *current = klassCurrentDesktop(output);
    if (!current) {
        return;
    }
    desktopChanging(current, QPointF(x, y), nullptr, output);
}

void DesktopSwitchEffect::debugRelease()
{
    if (!KlassTestHooks::enabled()) {
        return;
    }
    desktopChangingCancelled();
}

QString DesktopSwitchEffect::debugPosition()
{
    if (!KlassTestHooks::enabled()) {
        return QStringLiteral("disabled");
    }
    DesktopSwitchScreen *s = getDesktopSwitchScreen(effects->activeScreen());
    if (!s || !s->isActive()) {
        return QStringLiteral("idle");
    }
    const QPointF p = s->visualPosition();
    return QStringLiteral("%1 %2").arg(p.x(), 0, 'f', 3).arg(p.y(), 0, 'f', 3);
}

void DesktopSwitchEffect::desktopChangingCancelled()
{
    if (m_swipePhase == SwipePhase::Pending || m_swipePhase == SwipePhase::Vertical) {
        if (m_swipeReleasePending) {
            const quint64 generation = m_swipeReleaseGeneration;
            QTimer::singleShot(0, this, [this, generation] {
                if (generation == m_swipeReleaseGeneration) {
                    swipeApplyRelease();
                }
            });
        }
        return;
    }
    // If the fingers have been lifted and the current desktop didn't change, start animation
    // to move back to the original virtual desktop.
    if (effects->activeFullScreenEffect() == this) {
        for (DesktopSwitchScreen &slideScreen : m_slideEffectScreens) {
            slideScreen.desktopChangingCancelled();
        }
    }
}

void DesktopSwitchScreen::desktopChangingCancelled()
{
    // only a gesture of ours can be cancelled: KWin sends the cancel at the end of every desktop swipe, also those it ignored
    if (m_state == State::ActiveGesture) {
        VirtualDesktop *current = m_screen ? klassCurrentDesktop(m_screen) : nullptr;
        if (current) {
            startAnimation(m_gesturePos, QPointF(), current, nullptr, true);
        } else {
            finishedSwitching();
        }
    }
}

QPointF DesktopSwitchScreen::moveInsideDesktopGrid(QPointF p)
{
    if (p.x() < 0) {
        p.setX(0);
    }
    if (p.y() < 0) {
        p.setY(0);
    }
    if (p.x() > effects->desktopGridWidth() - 1) {
        p.setX(effects->desktopGridWidth() - 1);
    }
    if (p.y() > effects->desktopGridHeight() - 1) {
        p.setY(effects->desktopGridHeight() - 1);
    }
    return p;
}

void DesktopSwitchEffect::windowAdded(EffectWindow *w)
{
    if (DesktopSwitchScreen *slideScreen = getDesktopSwitchScreen(w->screen())) {
        slideScreen->windowAdded(w);
    }
    if (isActive()) {
        w->setData(WindowForceBackgroundContrastRole, QVariant(true));
        w->setData(WindowForceBlurRole, QVariant(true));
    }
}

void DesktopSwitchScreen::windowAdded(EffectWindow *w)
{
    if (m_state == State::Inactive) {
        return;
    }
    if (shouldElevate(w)) {
        effects->setElevatedWindow(w, true);
        m_elevatedWindows << w;
    }

    m_windowData[w] = WindowData{
        .visibilityRef = EffectWindowVisibleRef(w, EffectWindow::PAINT_DISABLED_BY_DESKTOP),
    };
}

void DesktopSwitchEffect::windowDeleted(EffectWindow *w)
{
    // It's necessary to delete it in all screens, because the window may have changed screens since it was added. This
    // happens e.g. with the desktop change OSD
    // window if the slide effect is triggered on both screens consecutively: the window is added on the first screen and
    // deleted on the second screen.
    for (DesktopSwitchScreen &slideScreen : m_slideEffectScreens) {
        slideScreen.windowDeleted(w);
    }
}

void DesktopSwitchScreen::windowDeleted(EffectWindow *w)
{
    if (m_state == State::Inactive) {
        return;
    }
    if (w == m_movingWindow) {
        m_movingWindow = nullptr;
    }
    m_elevatedWindows.removeAll(w);
    m_windowData.remove(w);
}

/*
 * Find the fastest path between two desktops.
 * This function decides when it's better to wrap around the grid or not.
 * Only call if wrapping is enabled.
 */
void DesktopSwitchScreen::optimizePath()
{
    int w = effects->desktopGridWidth();
    int h = effects->desktopGridHeight();

    // Keep coordinates as low as possible
    if (m_startPos.x() >= w && m_endPos.x() >= w) {
        m_startPos.setX(fmod(m_startPos.x(), w));
        m_endPos.setX(fmod(m_endPos.x(), w));
    }
    if (m_startPos.y() >= h && m_endPos.y() >= h) {
        m_startPos.setY(fmod(m_startPos.y(), h));
        m_endPos.setY(fmod(m_endPos.y(), h));
    }

    // Is there is a shorter possible route?
    // If the x distance to be traveled is more than half the grid width, it's faster to wrap.
    // To avoid negative coordinates, take the lower coordinate and raise.
    if (std::abs((m_startPos.x() - m_endPos.x())) > w / 2.0) {
        if (m_startPos.x() < m_endPos.x()) {
            while (m_startPos.x() < m_endPos.x()) {
                m_startPos.setX(m_startPos.x() + w);
            }
        } else {
            while (m_endPos.x() < m_startPos.x()) {
                m_endPos.setX(m_endPos.x() + w);
            }
        }
        // Keep coordinates as low as possible
        if (m_startPos.x() >= w && m_endPos.x() >= w) {
            m_startPos.setX(fmod(m_startPos.x(), w));
            m_endPos.setX(fmod(m_endPos.x(), w));
        }
    }

    // Same for y
    if (std::abs((m_endPos.y() - m_startPos.y())) > (double)h / (double)2) {
        if (m_startPos.y() < m_endPos.y()) {
            while (m_startPos.y() < m_endPos.y()) {
                m_startPos.setY(m_startPos.y() + h);
            }
        } else {
            while (m_endPos.y() < m_startPos.y()) {
                m_endPos.setY(m_endPos.y() + h);
            }
        }
        // Keep coordinates as low as possible
        if (m_startPos.y() >= h && m_endPos.y() >= h) {
            m_startPos.setY(fmod(m_startPos.y(), h));
            m_endPos.setY(fmod(m_endPos.y(), h));
        }
    }
}

/*
 * Takes the point and uses modulus to keep draw position within [0, desktopGridWidth]
 * The render loop will draw the first desktop (0) after the last one (at position desktopGridWidth) for the wrap animation.
 * This function finds the true fastest path, regardless of which direction the animation is already going;
 * I was a little upset about this limitation until I realized that MacOS can't even wrap desktops :)
 */
QPointF DesktopSwitchScreen::constrainToDrawableRange(QPointF p)
{
    p.setX(fmod(p.x(), effects->desktopGridWidth()));
    p.setY(fmod(p.y(), effects->desktopGridHeight()));
    return p;
}

void DesktopSwitchScreen::niriGesture(double row)
{
    VirtualDesktop *current = m_screen ? klassCurrentDesktop(m_screen) : nullptr;
    if (!current) {
        return;
    }
    if (m_state == State::Inactive) {
        prepareSwitching();
    }
    m_state = State::ActiveGesture;
    m_movingWindow = nullptr;
    m_gesturePos = QPointF(effects->desktopGridCoords(current).x(), row);
    effects->addRepaint(m_screen->geometry());
}

void DesktopSwitchScreen::startNiriAnimation(double fromRow, int toRow, double velocity)
{
    VirtualDesktop *current = m_screen ? klassCurrentDesktop(m_screen) : nullptr;
    if (!current) {
        return;
    }
    if (m_state == State::Inactive) {
        prepareSwitching();
    }
    // the animation speed setting and niri's slowdown scale time; `velocity` is per second of niri's time
    const double factor = NiriAnim::gestureTimeFactor();
    m_animGesture = true;
    const NiriAnim::Spec &spec = NiriAnim::config().workspaceSwitch;
    const double x = effects->desktopGridCoords(current).x();
    m_animX = NiriAnim::Anim::off(x, x);
    m_animY = factor <= 0 || fromRow == toRow ? NiriAnim::Anim::off(toRow, toRow) : spec.make(fromRow, toRow, velocity, factor);
    m_animElapsed = 0.0;
    m_state = State::ActiveAnimation;
    m_movingWindow = nullptr;
    m_clock.reset();
    effects->addRepaint(m_screen->geometry());
}


static constexpr double AxisLockDistance = 16.0;

void DesktopSwitchEffect::swipeGestureBegin(PointerSwipeGestureBeginEvent *event)
{
    if (m_swipeReleasePending) {
        swipeApplyRelease();
    }
    m_swipeCumulative = QPointF();
    m_swipePointer = false;
    if (KlassGestures::swallowsGesture(event->fingerCount)) {
        m_swipePhase = SwipePhase::Idle; // the rest of a touch that just ended a gesture of ours
        return;
    }
    const TouchpadConfig config = TouchpadConfig::read();
    m_swipeNatural = config.natural;
    const bool column = effects->desktopGridWidth() == 1 && effects->desktopGridHeight() > 1;
    // no bind (the gestureBinds setting, or switched off): the gesture is left to KWin and other tools
    const bool wanted = KlassGestures::hasKind(NiriAnim::gestures().binds, event->fingerCount, KlassGestures::Kind::DesktopSwitch);
    m_swipeFingers = event->fingerCount;
    m_swipePhase = (column && wanted) ? SwipePhase::Pending : SwipePhase::Idle;
}

void DesktopSwitchEffect::swipeGestureUpdate(PointerSwipeGestureUpdateEvent *event)
{
    if (m_swipePhase == SwipePhase::Idle || m_swipePhase == SwipePhase::Other) {
        return;
    }
    const double ms = event->time.count() / 1000.0;
    const double ux = event->delta.x();
    const double uy = event->delta.y();
    if (m_swipePhase == SwipePhase::Pending) {
        m_swipeCumulative += QPointF(ux, uy);
        if (m_swipeCumulative.x() * m_swipeCumulative.x() + m_swipeCumulative.y() * m_swipeCumulative.y() < AxisLockDistance * AxisLockDistance) {
            return;
        }
        if (std::abs(m_swipeCumulative.x()) > std::abs(m_swipeCumulative.y())) {
            m_swipePhase = SwipePhase::Other;
            return;
        }
        // a bind of this direction that is not the desktop switch (with the modifiers held, "Meta+3+SwipeUp=focus-up") takes
        // the swipe instead, and so does nothing when the desktop switch wants modifiers that are not held; klass_swipe leaves the modifiers of this swipe in this property
        const KlassGestures::Bind *taken = KlassGestures::find(NiriAnim::gestures().binds, m_swipeFingers,
                                                             Qt::KeyboardModifiers(QCoreApplication::instance()->property("klassGestureMods").toInt()), false, m_swipeCumulative.y() > 0);
        if (!taken || taken->kind != KlassGestures::Kind::DesktopSwitch) {
            m_swipePhase = SwipePhase::Other;
            return;
        }
        m_swipeOutput = PerScreen::gestureOutput();
        LogicalOutput *output = m_swipeOutput;
        VirtualDesktop *currentDesktop = output ? klassCurrentDesktop(output) : nullptr;
        if (!output || !currentDesktop) {
            cancelSwipe();
            return;
        }
        m_swipePhase = SwipePhase::Vertical;
        const int row = effects->desktopGridCoords(currentDesktop).y();
        double current = row;
        if (DesktopSwitchScreen *screen = getDesktopSwitchScreen(output); screen && screen->isActive()) {
            current = screen->visualPosition().y();
        }
        m_swipeCenter = row;
        m_swipeGesture.begin(row, current, effects->desktopGridHeight());
    }
    const double idx = m_swipeGesture.update(m_swipeNatural ? -uy : uy, ms);
    swipeUpdateScreen(idx);
}

// ---- niri's Mod+middle drag (SpatialMovementGrab): the vertical part, see ../common/PointerGrab.h

void DesktopSwitchEffect::pointerButton(PointerButtonEvent *event)
{
    if (event->button != Qt::MiddleButton) {
        return;
    }
    if (event->state == PointerButtonState::Pressed) {
        if (m_swipePointer || !PointerGrab::mayStart(event->modifiers)) {
            return;
        }
        if (m_swipeReleasePending) {
            swipeApplyRelease();
        }
        const bool column = effects->desktopGridWidth() == 1 && effects->desktopGridHeight() > 1;
        m_swipeCumulative = QPointF();
        m_swipeNatural = false;
        m_swipeFingers = 0;
        m_swipePointer = true;
        m_swipePhase = column ? SwipePhase::Pending : SwipePhase::Idle;
    } else if (event->state == PointerButtonState::Released && event->button == Qt::MiddleButton) {
        // middle button release ends our gesture even when another button is still held
        if (m_swipePointer) {
            m_swipePointer = false;
            swipeFinish(event->timestamp);
        }
    }
}

void DesktopSwitchEffect::pointerMotion(PointerMotionEvent *event)
{
    if (!m_swipePointer || m_swipePhase == SwipePhase::Idle || m_swipePhase == SwipePhase::Other) {
        return;
    }
    const double ms = event->timestamp.count() / 1000.0;
    const QPointF delta = event->delta;
    if (m_swipePhase == SwipePhase::Pending) {
        m_swipeCumulative += delta;
        if (m_swipeCumulative.x() * m_swipeCumulative.x() + m_swipeCumulative.y() * m_swipeCumulative.y() < PointerGrab::AxisLockDistance * PointerGrab::AxisLockDistance) {
            return;
        }
        if (std::abs(m_swipeCumulative.x()) > std::abs(m_swipeCumulative.y())) {
            m_swipePhase = SwipePhase::Other;
            return;
        }
        m_swipeOutput = PerScreen::gestureOutput();
        LogicalOutput *output = m_swipeOutput;
        VirtualDesktop *currentDesktop = output ? klassCurrentDesktop(output) : nullptr;
        if (!output || !currentDesktop) {
            cancelSwipe();
            return;
        }
        m_swipePhase = SwipePhase::Vertical;
        const int row = effects->desktopGridCoords(currentDesktop).y();
        double current = row;
        if (DesktopSwitchScreen *screen = getDesktopSwitchScreen(output); screen && screen->isActive()) {
            current = screen->visualPosition().y();
        }
        m_swipeCenter = row;
        m_swipeGesture.begin(row, current, effects->desktopGridHeight(), output->geometry().height());
        swipeUpdateScreen(m_swipeGesture.update(-m_swipeCumulative.y(), ms));
        return;
    }
    swipeUpdateScreen(m_swipeGesture.update(-delta.y(), ms));
}

void DesktopSwitchEffect::swipeUpdateScreen(double row)
{
    LogicalOutput *output = m_swipeOutput ? m_swipeOutput.data() : effects->activeScreen();
    if (!output) {
        cancelSwipe();
        return;
    }
    if (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this) {
        return;
    }
    if (!isActive()) {
        const QList<EffectWindow *> windows = effects->stackingOrder();
        for (EffectWindow *w : windows) {
            w->setData(WindowForceBackgroundContrastRole, QVariant(true));
            w->setData(WindowForceBlurRole, QVariant(true));
        }
    }
    auto result = m_slideEffectScreens.tryEmplace(output, this, output);
    result.iterator->niriGesture(row);
    effects->setActiveFullScreenEffect(this);
}

void DesktopSwitchEffect::swipeGestureEnd(PointerSwipeGestureEndEvent *event)
{
    swipeFinish(event->time);
}

void DesktopSwitchEffect::swipeGestureCancelled(PointerSwipeGestureCancelEvent *event)
{
    swipeFinish(event->time);
}

void DesktopSwitchEffect::cancelSwipe()
{
    m_swipePointer = false;
    m_swipeReleasePending = false;
    ++m_swipeReleaseGeneration;
    m_swipePhase = SwipePhase::Idle;
    m_swipeCumulative = QPointF();
    m_swipeOutput.clear();
}

void DesktopSwitchEffect::scheduleSwipeRelease(int delayMs)
{
    const quint64 generation = ++m_swipeReleaseGeneration;
    m_swipeReleasePending = true;
    QTimer::singleShot(delayMs, this, [this, generation] {
        if (m_swipeReleasePending && generation == m_swipeReleaseGeneration) {
            swipeApplyRelease();
        }
    });
}

void DesktopSwitchEffect::swipeFinish(std::chrono::microseconds time)
{
    const SwipePhase phase = m_swipePhase;
    if (phase != SwipePhase::Pending && phase != SwipePhase::Vertical) {
        m_swipePointer = false;
        m_swipePhase = SwipePhase::Idle;
        return;
    }
    if (phase == SwipePhase::Pending) {
        m_swipePointer = false;
        m_swipePhase = SwipePhase::Idle;
        return;
    }
    LogicalOutput *output = m_swipeOutput ? m_swipeOutput.data() : effects->activeScreen();
    VirtualDesktop *currentDesktop = output ? klassCurrentDesktop(output) : nullptr;
    if (!output || !currentDesktop) {
        cancelSwipe();
        return;
    }
    m_swipePointer = false;
    KlassGestures::markGestureEnd(m_swipeFingers);
    m_swipeRelease = m_swipeGesture.end(time.count() / 1000.0);
    qCDebug(KLASS_SWITCH) << "swipe end: niri picks row" << m_swipeRelease.target << "from" << m_swipeRelease.from << "current desktop" << effects->desktopGridCoords(currentDesktop).y();
    // KWin's own release handling runs after the spies; the desktop niri picks is then put right, animating from where the desktops are now
    scheduleSwipeRelease(60);
}

void DesktopSwitchEffect::swipeApplyRelease()
{
    if (!m_swipeReleasePending) {
        return;
    }
    m_swipeReleasePending = false;
    ++m_swipeReleaseGeneration;
    m_swipePhase = SwipePhase::Idle;
    m_swipePointer = false;
    const auto release = m_swipeRelease;
    LogicalOutput *output = m_swipeOutput ? m_swipeOutput.data() : effects->activeScreen();
    VirtualDesktop *currentDesktop = output ? klassCurrentDesktop(output) : nullptr;
    if (!output || !currentDesktop) {
        cancelSwipe();
        return;
    }
    VirtualDesktop *target = effects->desktopAtCoords(QPoint(0, release.target));
    qCDebug(KLASS_SWITCH) << "apply release: target row" << release.target << "current row" << effects->desktopGridCoords(currentDesktop).y();
    if (target && currentDesktop != target) {
        klassSetCurrentDesktop(target, output);
    }
    if (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this) {
        return;
    }
    auto result = m_slideEffectScreens.tryEmplace(output, this, output);
    result.iterator->startNiriAnimation(release.from, release.target, release.velocity);
    effects->setActiveFullScreenEffect(this);
}

DesktopSwitchScreen *DesktopSwitchEffect::getDesktopSwitchScreen(LogicalOutput *screen)
{
    auto it = m_slideEffectScreens.find(screen);
    if (it == m_slideEffectScreens.end()) {
        return nullptr;
    }
    return &(*it);
}

} // namespace KWin

#include "moc_DesktopSwitchEffect.cpp"
