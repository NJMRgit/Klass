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

#pragma once
#include "KwinCompat.h"

// kwineffects
#include "effect/effect.h"
#include "effect/effectwindow.h"
#include "input_event_spy.h"
#include "../common/NiriSwipe.h"
#include "../common/AnimConfig.h"
#include "../config/KlassTestHooks.h"
#include "effect/timeline.h"

#include <QObject>
#include <QPointer>
#include <QString>

namespace KWin
{

/*
 * How it Works:
 *
 * This effect doesn't change the current desktop, only receives changes from the VirtualDesktopManager.
 * The only visually apparent inputs are desktopChanged() and desktopChanging().
 *
 * When responding to desktopChanging(), the draw position is only affected by what's received from there.
 * After desktopChanging() is done, or without desktopChanging() having been called at all, desktopChanged() is called.
 * The desktopChanged() function configures the m_startPos and m_endPos for the animation, and the duration.
 *
 * m_currentPosition and everything else not labeled "drawCoordinate" uses desktops as a unit.
 * Exmp: 1.2 means the desktop at index 1 shifted over by .2 desktops.
 * All coords must be positive.
 *
 * For the wrapping effect, the render loop has to handle desktop coordinates larger than the total grid's width.
 * 1. It uses modulus to keep the desktop coords in the range [0, gridWidth].
 * 2. It will draw the desktop at index 0 at index gridWidth if it has to.
 * I will not draw any thing farther outside the range than that.
 *
 * I've put an explanation of all the important private vars down at the bottom.
 *
 * Good luck :)
 */

class DesktopSwitchEffect;
// the trace of the desktops' position for the tests (debugPositionTrace)
inline bool g_switchTraceOn = false;
inline QStringList g_switchTrace;

class DesktopSwitchScreen
{
public:
    DesktopSwitchScreen(DesktopSwitchEffect *parent, LogicalOutput *screen);
    ~DesktopSwitchScreen();
    void prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL);
    void paintScreen();
    void postPaintScreen();

    KLASS_PAINT_RET paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceGeometry, WindowPaintData &data);

    bool isActive() const;
    void desktopChanged(VirtualDesktop *old, VirtualDesktop *current, EffectWindow *with);
    void desktopChanging(VirtualDesktop *old, QPointF desktopOffset, EffectWindow *with);
    void desktopChangingCancelled();
    void windowAdded(EffectWindow *w);
    void windowDeleted(EffectWindow *w);
    void finishedSwitching();
    QPointF visualPosition() const;
    LogicalOutput *output() const { return m_screen; }
    // niri's workspace switch swipe: follow the fingers, then spring to a row with the release velocity
    void niriGesture(double row);
    void startNiriAnimation(double fromRow, int toRow, double velocity);
    // the current desktop was removed: slide to the desktop that takes its place, after the grid has its new layout
    void startRemovalAnimation(const QPointF &fromPos, VirtualDesktop *current, EffectWindow *with);
    // the grid changed shape (a desktop was added, removed or the rows set): the animation goes on to the desktop's new place
    void desktopLayoutChanged(VirtualDesktop *current);

private:
    QPoint getDrawCoords(QPointF pos, LogicalOutput *screen);
    bool isTranslated(const EffectWindow *w) const;
    bool willBePainted(const EffectWindow *w) const;
    bool shouldElevate(const EffectWindow *w) const;
    QPointF moveInsideDesktopGrid(QPointF p);
    QPointF constrainToDrawableRange(QPointF p);
    QPointF forcePositivePosition(QPointF p) const;
    void optimizePath();

    void startAnimation(const QPointF &oldPos, const QPointF &velocity, VirtualDesktop *current, EffectWindow *movingWindow = nullptr, bool gesture = false);
    void prepareSwitching();

private:
    enum class State {
        Inactive,
        ActiveAnimation,
        ActiveGesture,
    };

    State m_state = State::Inactive;

    // used when the desktop isn't desktopChanging(); desktops as a unit
    QPointF m_startPos;
    QPointF m_endPos;

    QPointF m_gesturePos;
    // the running animation (workspace-switch, whatever its kind), desktops as a unit; time is real seconds since it began
    NiriAnim::Anim m_animX;
    NiriAnim::Anim m_animY;
    double m_animElapsed = 0.0;
    bool m_animGesture = false; // the fingers drive the animation: it runs the same with the animations on or off
    // the speed (desktops per second of real time) of what is on screen now, for an animation that takes over
    QPointF animVelocity() const;
    NiriAnim::Anim makeAnim(double from, double to, double realVelocity) const;
    QPointF m_gestureBase;

    EffectWindow *m_movingWindow = nullptr;
    AnimationClock m_clock;

    struct
    {
        QPointF position;
        bool wrap;
        QList<VirtualDesktop *> visibleDesktops;
    } m_paintCtx;

    struct WindowData
    {
        EffectWindowVisibleRef visibilityRef;
    };

    QList<EffectWindow *> m_elevatedWindows;
    QHash<EffectWindow *, WindowData> m_windowData;
    DesktopSwitchEffect *m_parent;
    LogicalOutput *m_screen;
};

class DesktopSwitchEffect : public Effect, public InputEventSpy
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.klass.DesktopSwitch")
    Q_PROPERTY(int horizontalGap READ horizontalGap)
    Q_PROPERTY(int verticalGap READ verticalGap)
    Q_PROPERTY(bool slideBackground READ slideBackground)

public:
    DesktopSwitchEffect();
    ~DesktopSwitchEffect() override;

    void reconfigure(ReconfigureFlags) override;

    void prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL) override;
    KLASS_PAINT_RET paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen) override;
    void postPaintScreen() override;

    void prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL) override;
    KLASS_PAINT_RET paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceGeometry, WindowPaintData &data) override;

    bool isActive() const override;
    int requestedEffectChainPosition() const override;

    static bool supported();

    // niri's three-finger vertical swipe from the raw touchpad events: 300 units per desktop, a rubber band at the ends, a spring on release
    void swipeGestureBegin(PointerSwipeGestureBeginEvent *event) override;
    void swipeGestureUpdate(PointerSwipeGestureUpdateEvent *event) override;
    void swipeGestureEnd(PointerSwipeGestureEndEvent *event) override;
    void swipeGestureCancelled(PointerSwipeGestureCancelEvent *event) override;
    void pointerButton(PointerButtonEvent *event) override;
    void pointerMotion(PointerMotionEvent *event) override;

    int horizontalGap() const;
    int verticalGap() const;
    bool slideBackground() const;

public Q_SLOTS:
    // tools/test-mode.sh: the animation setting this effect has loaded (a kwinrc key such as animWindowOpen), and its time factor
    Q_SCRIPTABLE QString debugAnim(const QString &key) { return KlassTestHooks::enabled() ? NiriAnim::debugAnim(key) : QString(); }
    Q_SCRIPTABLE double debugTimeFactor() { return KlassTestHooks::enabled() ? NiriAnim::timeFactor() : 0.0; }
    // debug interface (nested KWin has no touchpad): debugGesture, debugRelease and debugPosition drive the gesture by hand
    Q_SCRIPTABLE void debugGesture(double x, double y);
    Q_SCRIPTABLE void debugRelease();
    Q_SCRIPTABLE QString debugPosition();
    // the vertical position of the desktops at every painted frame, [ms, row] (the tests of the gesture release)
    Q_SCRIPTABLE QString debugPositionTrace(bool start)
    {
        if (!KlassTestHooks::enabled()) {
            return QStringLiteral("[]");
        }
        if (start) {
            g_switchTrace.clear();
            g_switchTraceOn = true;
            return QStringLiteral("[]");
        }
        g_switchTraceOn = false;
        return QLatin1Char('[') + g_switchTrace.join(QLatin1Char(',')) + QLatin1Char(']');
    }


private Q_SLOTS:
    void desktopChanged(VirtualDesktop *old, VirtualDesktop *current, EffectWindow *with, LogicalOutput *output);
    void desktopChanging(VirtualDesktop *old, QPointF desktopOffset, EffectWindow *with, LogicalOutput *output);
    void desktopChangingCancelled();
    void desktopRemoved(VirtualDesktop *desktop);
    void windowAdded(EffectWindow *w);
    void windowDeleted(EffectWindow *w);

private:
    friend class DesktopSwitchScreen;
    void finishedSwitching(bool releaseFullScreen = true);
    void animSettingsChanged();
    bool eventFilter(QObject *watched, QEvent *event) override;
    DesktopSwitchScreen *getDesktopSwitchScreen(LogicalOutput *screen);
    void swipeFinish(std::chrono::microseconds time);
    void swipeApplyRelease();
    void swipeUpdateScreen(double row);
    void scheduleSwipeRelease(int delayMs);
    void cancelSwipe();

    QPointer<QObject> m_swipeObject;
    bool m_swipeActive = false;

    enum class SwipePhase { Idle, Pending, Vertical, Other };
    SwipePhase m_swipePhase = SwipePhase::Idle;
    int m_swipeFingers = 3;
    QPointF m_swipeCumulative;
    NiriSwipe::WorkspaceGesture m_swipeGesture;
    int m_swipeCenter = 0;
    QPointer<LogicalOutput> m_swipeOutput; // the screen the vertical gesture acts on
    bool m_swipeNatural = false;
    NiriSwipe::WorkspaceGesture::Release m_swipeRelease{};
    bool m_swipeReleasePending = false;
    quint64 m_swipeReleaseGeneration = 0;
    KConfigWatcher::Ptr m_animWatch;
    bool m_swipePointer = false;

private:
    int m_hGap;
    int m_vGap;
    bool m_slideBackground;

    bool m_switchingActivity = false;
    QHash<LogicalOutput *, DesktopSwitchScreen> m_slideEffectScreens;
    // KWin drops a removed desktop from the list and changes the current desktop before laying the grid out anew, then
    // says desktopRemoved: the change of desktop is held until then so the animation ends where the desktop lands
    struct PendingRemoval
    {
        VirtualDesktop *old = nullptr;
        VirtualDesktop *current = nullptr;
        QPointF oldPos;
        QPointF oldCurrentPos;
        EffectWindow *with = nullptr;
    };
    QHash<LogicalOutput *, PendingRemoval> m_pendingRemovals;
};

inline int DesktopSwitchEffect::horizontalGap() const
{
    return m_hGap;
}

inline int DesktopSwitchEffect::verticalGap() const
{
    return m_vGap;
}

inline bool DesktopSwitchEffect::slideBackground() const
{
    return m_slideBackground;
}

inline bool DesktopSwitchEffect::isActive() const
{
    return std::ranges::any_of(m_slideEffectScreens, &DesktopSwitchScreen::isActive);
}

inline bool DesktopSwitchScreen::isActive() const
{
    return m_state != State::Inactive;
}

inline int DesktopSwitchEffect::requestedEffectChainPosition() const
{
    return 50;
}

} // namespace KWin
