/*
    Klass touchpad swipe. License: GPL-3.0-or-later.
*/
#include "SwipeEffect.h"
#include "KlassPark.h"

#include "input.h"
#include "input_event.h"
#include "pointer_input.h"
#include "touch_input.h"
#include "../common/NiriSwipe.h"
#include "../common/TouchpadConfig.h"
#include "../common/PointerGrab.h"
#include "../common/ModifierOnly.h"
#include "../common/AnimConfig.h"
#include "../common/PlasmaAccent.h"
#include <core/rendertarget.h>
#include <core/renderviewport.h>
#include <opengl/glshader.h>
#include <opengl/glshadermanager.h>
#include <opengl/glvertexbuffer.h>
#include <QMetaObject>
#include <QCoreApplication>
#include <KConfigGroup>
#include <KSharedConfig>

#include <effect/effecthandler.h>
#include <effect/effectwindow.h>

#include "KlassDBus.h"
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDateTime>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QUuid>

#include <algorithm>
#include <limits>
#include <cmath>

Q_LOGGING_CATEGORY(KLASS_SWIPE, "klass.swipe", QtWarningMsg)

namespace KWin
{

// niri: "Threshold copied from GNOME Shell."
static constexpr double AxisLockDistance = 16.0;
// cap the debug frame recording so a forgotten debugVisual(true) cannot grow memory without bound
static constexpr int MaxRecordedFrames = 20000;
// klass_decorations paints a parked full-screen X11 window (see its setParkedPositions) somewhere else than its real
// place and
// publishes the offset as window data; the swipe moves the window from where it is painted
static constexpr int ParkedOffsetRole = 0x4B495250;
static double paintedX(const EffectWindow *w)
{
    const QVariant offset = w->data(ParkedOffsetRole);
    return w->frameGeometry().x() + (offset.isValid() ? offset.toPointF().x() : 0.0);
}
// The script moves a column it parks below the screens sideways too, to keep it below its own output (KlassPark.h). Where
// the window is in the strip is what the view scrolls and what the layout moves; where it is painted from stays its frame.
static double frameStripX(const EffectWindow *w)
{
    return w->frameGeometry().x() - KlassPark::parkShift(w->frameGeometry()).x();
}
static double stripX(const EffectWindow *w)
{
    return paintedX(w) - KlassPark::parkShift(w->frameGeometry()).x();
}
// the release has to arrive from the script within this, or the picture is dropped
static constexpr double HeldTimeout = 0.5;
// a swipe is painted from the lock with what the last begin said; when the script's own begin has not come within this,
// the script does not take the swipe (it is not running, or does not scroll this desktop) and the windows go back
static constexpr double BridgeTimeout = 0.4;
// how long a window takes to glide from where it was painted to where it belongs when that changes at once (the
// script's begin arrives with other windows or another scale, or the swipe is given up)
static constexpr double CatchUpSeconds = 0.2;
// the time a window takes to glide to where it belongs: scaled like the gestures' animations (not by the animations-off switch)
static double catchUpTime()
{
    return CatchUpSeconds * NiriAnim::gestureTimeFactor();
}

// the windows' moves in the next moments are the gesture's (klass_motion plays them on the gestures' clock, whatever the
// animation settings say): the property holds the time they last count until, in ms since the epoch
void SwipeEffect::markGestureRelayout()
{
    effects->setProperty("klassGestureUntil", qint64(QDateTime::currentMSecsSinceEpoch() + 1500));
}

static QString plainId(const QString &id)
{
    QString s = id;
    s.remove(QLatin1Char('{')).remove(QLatin1Char('}'));
    return s.toLower();
}

// the middle button of a drag does not reach the windows or KWin's own window actions (Meta+middle raises and lowers)
class SwipeEffect::PointerFilter : public InputEventFilter
{
public:
    explicit PointerFilter(SwipeEffect *effect)
        : InputEventFilter(InputFilterOrder::Effects)
        , m_effect(effect)
    {
    }
    bool pointerButton(PointerButtonEvent *event) override
    {
        return m_effect->consumesPointerButton(event);
    }

private:
    SwipeEffect *m_effect;
};

// Touchscreen: KWin has no swipe events for it, only the touch points. Three or more fingers that land together and then
// move are turned into the same swipe events a touchpad gives (the travel of their centre in pixels), so the script, the
// overview and the desktop switch need to know nothing about it. Off by default (niri has no such gesture).
class SwipeEffect::TouchFilter : public InputEventFilter
{
public:
    explicit TouchFilter(SwipeEffect *effect)
        : InputEventFilter(InputFilterOrder::TabBox)
        , m_effect(effect)
    {
    }
    bool touchDown(TouchDownEvent *event) override
    {
        return m_effect->touchDown(event->id, event->pos, event->time);
    }
    bool touchMotion(TouchMotionEvent *event) override
    {
        return m_effect->touchMotion(event->id, event->pos, event->time);
    }
    bool touchUp(TouchUpEvent *event) override
    {
        return m_effect->touchUp(event->id, event->time);
    }
    bool touchCancel() override
    {
        return m_effect->touchCancel(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()));
    }
    bool touchFrame() override
    {
        return m_effect->m_touch == Touch::Swiping || m_effect->m_touch == Touch::Drained;
    }

private:
    SwipeEffect *m_effect;
};

// The swipes of the discrete binds (klass_swipe runs those itself): KWin's own gesture on the same fingers must not also
// fire, so the filter sits before KWin's GlobalShortcut filter (TabBox is the weight just below it) and consumes them.
// The direction is not known at the start: the filter holds the swipe back (the effect's spy part counts 16 units, like
// niri) and then either consumes it or replays what it held to the filters behind it, so a swipe of another direction,
// or of a finger count without a discrete bind, reaches KWin and the script's gesture handlers as if nothing had been
// in between. Finger counts without a discrete bind are never held.
class SwipeEffect::GestureFilter : public InputEventFilter
{
public:
    explicit GestureFilter(SwipeEffect *effect)
        : InputEventFilter(InputFilterOrder::TabBox)
        , m_effect(effect)
    {
    }
    bool swipeGestureBegin(PointerSwipeGestureBeginEvent *event) override
    {
        return m_effect->filterSwipe(0, QPointF(), event->time, event->fingerCount);
    }
    bool swipeGestureUpdate(PointerSwipeGestureUpdateEvent *event) override
    {
        return m_effect->filterSwipe(1, event->delta, event->time, 0);
    }
    bool swipeGestureEnd(PointerSwipeGestureEndEvent *event) override
    {
        return m_effect->filterSwipe(2, QPointF(), event->time, 0);
    }
    bool swipeGestureCancelled(PointerSwipeGestureCancelEvent *event) override
    {
        return m_effect->filterSwipe(3, QPointF(), event->time, 0);
    }
    bool pinchGestureBegin(PointerPinchGestureBeginEvent *event) override
    {
        return m_effect->filterPinch(0, 1.0, 0.0, QPointF(), event->time, event->fingerCount);
    }
    bool pinchGestureUpdate(PointerPinchGestureUpdateEvent *event) override
    {
        return m_effect->filterPinch(1, event->scale, event->angleDelta, event->delta, event->time, 0);
    }
    bool pinchGestureEnd(PointerPinchGestureEndEvent *event) override
    {
        return m_effect->filterPinch(2, 1.0, 0.0, QPointF(), event->time, 0);
    }
    bool pinchGestureCancelled(PointerPinchGestureCancelEvent *event) override
    {
        return m_effect->filterPinch(3, 1.0, 0.0, QPointF(), event->time, 0);
    }

private:
    SwipeEffect *m_effect;
};

bool SwipeEffect::filterSwipe(int kind, const QPointF &delta, std::chrono::microseconds time, int fingers)
{
    if (m_replaying) {
        return false;
    }
    bool consumed = false;
    const KlassGestures::Settings &binds = NiriAnim::gestures();
    if (kind != 0 && m_swipeSwallowed) {
        // the rest of a touch that already ended a gesture of ours: nothing of it runs, nothing of it reaches KWin
        m_swipeSwallowed = kind < 2;
        m_dbgConsumed.append(true);
        return true;
    }
    if (kind == 0) {
        m_hold = Hold::None;
        m_held.clear();
        m_swipeSwallowed = KlassGestures::swallowsGesture(fingers);
        if (m_swipeSwallowed) {
            m_dbgConsumed.append(true);
            return true;
        }
        if (KlassGestures::hasDiscrete(binds.binds, fingers, m_mods)) {
            m_hold = Hold::Holding;
            m_heldFingers = fingers;
            m_heldTime = time;
            consumed = true;
        }
    } else if (kind == 1) {
        if (m_hold == Hold::Holding) {
            consumed = true;
            m_held.append({delta, time});
            if (m_phase == Phase::Horizontal || m_phase == Phase::Vertical) {
                if (m_action == Action::Discrete) {
                    m_hold = Hold::Consuming;
                    m_held.clear();
                } else {
                    m_hold = Hold::Passing;
                    replayHeld();
                }
            }
        } else if (m_hold == Hold::Consuming) {
            consumed = true;
        }
    } else {
        if (m_hold == Hold::Holding) {
            replayHeld(); // the swipe ended before its axis was known: KWin gets all of it, the end is not ours
        } else if (m_hold == Hold::Consuming) {
            consumed = true;
        }
        m_hold = Hold::None;
        m_held.clear();
    }
    m_dbgConsumed.append(consumed);
    return consumed;
}

// A pinch of a finger count with a pinch bind is held back until its direction is known (the scale has left 1 by a
// little: the spy part below decides), then consumed when that direction has a bind and replayed to KWin when it has not.
// A two-finger pinch has no bind (the parser wants 3 to 5 fingers), so it is never held.
bool SwipeEffect::filterPinch(int kind, double scale, double angle, const QPointF &delta, std::chrono::microseconds time, int fingers)
{
    if (m_replaying) {
        return false;
    }
    bool consumed = false;
    if (kind != 0 && m_pinchSwallowed) {
        m_pinchSwallowed = kind < 2;
        m_dbgConsumed.append(true);
        return true;
    }
    if (kind == 0) {
        m_pinchHold = Hold::None;
        m_heldPinch.clear();
        m_pinchSwallowed = KlassGestures::swallowsGesture(fingers);
        if (m_pinchSwallowed) {
            m_dbgConsumed.append(true);
            return true;
        }
        if (KlassGestures::hasPinch(NiriAnim::gestures().binds, fingers, m_mods)) {
            m_pinchHold = Hold::Holding;
            m_heldFingers = fingers;
            m_heldTime = time;
            consumed = true;
        }
    } else if (kind == 1) {
        if (m_pinchHold == Hold::Holding) {
            consumed = true;
            m_heldPinch.append({scale, angle, delta, time});
            if (m_pinchPhase == PinchPhase::Locked) {
                m_pinchHold = Hold::Consuming;
                m_heldPinch.clear();
            } else if (m_pinchPhase == PinchPhase::Unbound) {
                m_pinchHold = Hold::Passing;
                replayHeldPinch();
            }
        } else if (m_pinchHold == Hold::Consuming) {
            consumed = true;
        }
    } else {
        if (m_pinchHold == Hold::Holding) {
            replayHeldPinch();
        } else if (m_pinchHold == Hold::Consuming) {
            consumed = true;
        }
        m_pinchHold = Hold::None;
        m_heldPinch.clear();
    }
    m_dbgConsumed.append(consumed);
    return consumed;
}

void SwipeEffect::replayHeldPinch()
{
    m_replaying = true;
    PointerPinchGestureBeginEvent begin{.fingerCount = m_heldFingers, .time = m_heldTime};
    input()->processFilters(&InputEventFilter::pinchGestureBegin, &begin);
    for (const HeldPinch &held : std::as_const(m_heldPinch)) {
        PointerPinchGestureUpdateEvent update{.scale = held.scale, .angleDelta = held.angle, .delta = held.delta, .time = held.time};
        input()->processFilters(&InputEventFilter::pinchGestureUpdate, &update);
    }
    m_replaying = false;
    m_heldPinch.clear();
}

// the pinch's progress starts to count once the scale is this far from 1 (the direction is known then)
static constexpr double PinchLock = 0.03;

void SwipeEffect::pinchGestureBegin(PointerPinchGestureBeginEvent *event)
{
    // a gesture done while Meta is held must not open the launcher when Meta is let go (KWin only cancels that for keys and buttons)
    KlassModifierOnly::cancel();
    if (KlassGestures::swallowsGesture(event->fingerCount)) {
        m_pinchPhase = PinchPhase::Idle;
        m_pinchBind.reset();
        return;
    }
    m_mods = currentMods();
    if (m_heldButton != Qt::NoButton) {
        m_heldUsed = true;
    }
    m_pinchBind.reset();
    m_pinchScale = 1.0;
    m_pinchFingers = event->fingerCount;
    m_pinchPhase = KlassGestures::hasPinch(NiriAnim::gestures().binds, event->fingerCount, m_mods) ? PinchPhase::Pending : PinchPhase::Idle;
}

void SwipeEffect::pinchGestureUpdate(PointerPinchGestureUpdateEvent *event)
{
    m_pinchScale = event->scale;
    if (m_pinchPhase == PinchPhase::Pending && std::abs(event->scale - 1.0) >= PinchLock) {
        const bool in = event->scale < 1.0;
        const KlassGestures::Bind *bind = KlassGestures::findPinch(NiriAnim::gestures().binds, m_pinchFingers, m_mods, in);
        if (bind) {
            m_pinchBind = *bind;
            m_pinchPhase = PinchPhase::Locked;
            m_live.pinch = true;
            m_bind = *bind;
            m_dbgEvents = 0;
            if (!bind->immediate) {
                liveStart(*bind);
            } else {
                m_nextAt = NiriAnim::gestures().threshold;
            }
        } else {
            m_pinchPhase = PinchPhase::Unbound;
        }
    }
    if (m_pinchPhase == PinchPhase::Locked && m_pinchBind) {
        const double p = KlassGestures::pinchProgress(m_pinchBind->trigger == KlassGestures::Trigger::PinchIn, event->scale, NiriAnim::gestures().threshold);
        m_dbgEvents++;
        if (!m_pinchBind->immediate) {
            liveUpdate(p, event->time);
        } else {
            m_travel = p * NiriAnim::gestures().threshold;
            m_bind = m_pinchBind;
            discreteStep(event->time);
        }
    }
}

void SwipeEffect::pinchGestureEnd(PointerPinchGestureEndEvent *event)
{
    KlassModifierOnly::cancel();
    if (m_pinchPhase == PinchPhase::Locked) {
        KlassGestures::markGestureEnd(m_pinchFingers);
    }
    if (m_pinchPhase == PinchPhase::Locked && m_pinchBind && !m_pinchBind->immediate) {
        liveEnd(false, event->time);
    }
    m_pinchPhase = PinchPhase::Idle;
    m_pinchBind.reset();
    m_live.pinch = false;
}

void SwipeEffect::pinchGestureCancelled(PointerPinchGestureCancelEvent *event)
{
    if (m_pinchPhase == PinchPhase::Locked) {
        KlassGestures::markGestureEnd(m_pinchFingers);
    }
    if (m_pinchPhase == PinchPhase::Locked && m_pinchBind && !m_pinchBind->immediate) {
        liveEnd(true, event->time);
    }
    m_pinchPhase = PinchPhase::Idle;
    m_pinchBind.reset();
    m_live.pinch = false;
}

void SwipeEffect::replayHeld()
{
    m_replaying = true;
    PointerSwipeGestureBeginEvent begin{.fingerCount = m_heldFingers, .time = m_heldTime};
    input()->processFilters(&InputEventFilter::swipeGestureBegin, &begin);
    for (const Held &held : std::as_const(m_held)) {
        PointerSwipeGestureUpdateEvent update{.delta = held.delta, .time = held.time};
        input()->processFilters(&InputEventFilter::swipeGestureUpdate, &update);
    }
    m_replaying = false;
    m_held.clear();
}

SwipeEffect::SwipeEffect()
{
    KlassDBus::registerObject(QStringLiteral("/KlassSwipe"), this);
    // klass_overview asks where the picture is (viewState) so that its strip moves with the very same motion
    effects->setProperty("klassSwipeObject", QVariant::fromValue<QObject *>(this));
    m_animWatch = NiriAnim::watch(this, [this] { animSettingsChanged(); });
    input()->installInputEventSpy(this);
    m_filter = std::make_unique<PointerFilter>(this);
    input()->installInputEventFilter(m_filter.get());
    m_gestureFilter = std::make_unique<GestureFilter>(this);
    input()->installInputEventFilter(m_gestureFilter.get());
    m_touchFilter = std::make_unique<TouchFilter>(this);
    input()->installInputEventFilter(m_touchFilter.get());
    // m_g0 is keyed by window pointer and scrolls() reads the window behind each key: a deleted window must go at once, a
    // dangling key would be dereferenced by the next begin call, before any frame prunes it. A closed window that is still
    // painted (its close animation) is not deleted yet and stays in m_g0 until it is
    connect(effects, &EffectsHandler::windowDeleted, this, [this](EffectWindow *w) {
        m_tile.offsets.remove(w);
        m_catch.remove(w);
        m_glide.remove(w);
        m_seen.remove(w);
        m_g0.remove(w);
    });
}

// a cubic Hermite from where the window is painted, at the speed it moves, to where the layout wants it at rest: a new
// target while it still glides carries the speed on (no hitch), like niri's springs
double SwipeEffect::glideValue(EffectWindow *w) const
{
    const auto it = m_glide.constFind(w);
    if (it == m_glide.constEnd()) {
        return 0.0;
    }
    const double p = it->since < 0.0 ? 0.0 : std::clamp((m_frameTime - it->since) / catchUpTime(), 0.0, 1.0);
    const double h00 = 2 * p * p * p - 3 * p * p + 1, h10 = p * p * p - 2 * p * p + p, h01 = -2 * p * p * p + 3 * p * p;
    return h00 * it->from + h10 * catchUpTime() * it->v0 + h01 * it->to;
}

double SwipeEffect::glideVelocity(EffectWindow *w) const
{
    const auto it = m_glide.constFind(w);
    if (it == m_glide.constEnd() || it->since < 0.0) {
        return 0.0;
    }
    const double p = std::clamp((m_frameTime - it->since) / catchUpTime(), 0.0, 1.0);
    const double d00 = 6 * p * p - 6 * p, d10 = 3 * p * p - 4 * p + 1, d01 = -6 * p * p + 6 * p;
    return (d00 * it->from + d10 * catchUpTime() * it->v0 + d01 * it->to) / catchUpTime();
}

bool SwipeEffect::glidesActive() const
{
    for (auto it = m_glide.cbegin(); it != m_glide.cend(); ++it) {
        if (it->since < 0.0 || m_frameTime - it->since < catchUpTime()) {
            return true;
        }
    }
    return false;
}

// While the view settles the script does not move the windows any more: they only move when the layout changes (a window
// closed or opened, a column moved). Where the settle ends for a window is where it was at the release (g0) plus the
// settle's travel; where the layout now wants it is its frame. The difference is eased in, from where it is painted now.
void SwipeEffect::checkRelayout()
{
    if (m_visual != Visual::Settle || !m_began) {
        return;
    }
    const double finalShift = m_sEnd - (m_springTo - m_springFrom);
    for (auto it = m_seen.begin(); it != m_seen.end(); ++it) {
        EffectWindow *w = it.key();
        const double x = frameStripX(w);
        if (std::abs(x - it.value()) < 0.01) {
            continue;
        }
        it.value() = x;
        if (!m_g0.contains(w) || !scrolls(w)) {
            continue;
        }
        const double wanted = x - (m_g0.value(w) + finalShift);
        const double now = glideValue(w);
        const double speed = glideVelocity(w);
        if (std::abs(wanted - now) < 0.5 && !m_glide.contains(w)) {
            continue; // the script's own move to where the settle ends
        }
        Glide g;
        g.from = now;
        g.v0 = speed;
        g.to = wanted;
        g.since = m_frameTime;
        m_glide.insert(w, g);
    }
}

SwipeEffect::~SwipeEffect()
{
    // a reload builds the new instance before this one is deleted: only clear the published state if it is still ours
    if (effects->property("klassSwipeObject").value<QObject *>() == this) {
        if (m_visual != Visual::Off || m_settlingFlag) {
            effects->setProperty("klassSwipeVisual", false);
            effects->setProperty("klassSwipeSettling", false);
            effects->addRepaintFull();
        }
        effects->setProperty("klassSwipeObject", QVariant());
    }
    input()->uninstallInputEventSpy(this);
    input()->uninstallInputEventFilter(m_filter.get());
    input()->uninstallInputEventFilter(m_gestureFilter.get());
    input()->uninstallInputEventFilter(m_touchFilter.get());
    if (m_touch == Touch::Swiping) {
        touchSwipe(3, QPointF(), std::chrono::microseconds(0)); // do not leave the strip or overview mid-gesture
    }
    KlassDBus::unregisterObject(QStringLiteral("/KlassSwipe"), this);
}

void SwipeEffect::reconfigure(ReconfigureFlags)
{
    NiriAnim::reload(); // niri's `animations` block; runs animSettingsChanged()
}

// every reload of the settings comes here (see AnimConfig.h): a preview that is running goes on at the same point of its own
// time when the speed changes
void SwipeEffect::animSettingsChanged()
{
    const double speed = NiriAnim::clockSpeed(NiriAnim::gestureTimeFactor());
    const double old = m_speed;
    m_speed = speed;
    if (speed != old) {
        const double t = nowSeconds();
        const double k = old / speed;
        auto rebase = [t, k](double &since) { since = t - (t - since) * k; };
        if (m_tile.state == Tile::State::Commit || m_tile.state == Tile::State::Cancel) {
            rebase(m_tile.since);
        }
        if (m_drag.state == DragVis::State::Release) {
            rebase(m_drag.since);
        }
    }
    effects->addRepaintFull();
}

bool SwipeEffect::supported()
{
    return true;
}

void SwipeEffect::swipeGestureBegin(PointerSwipeGestureBeginEvent *event)
{
    KlassModifierOnly::cancel();
    if (KlassGestures::swallowsGesture(event->fingerCount)) {
        // the rest of a touch that just ended a gesture of ours (a finger lifted early, libinput cancelled the swipe and
        // began another with the fingers left): not a gesture of its own; the filter consumes it. The swipe that was just
        // cancelled keeps its end for the script (it is not polled yet: cancel and begin come in one go), with the action it
        // had: without it a window drag was never released and the view of a scroll stayed where the fingers left it
        stashPrevious();
        m_queue.clear();
        m_ended = false;
        m_phase = Phase::Idle;
        m_action = Action::None;
        return;
    }
    stashPrevious();
    m_queue.clear();
    m_ended = false;
    m_pointerSwipe = false;
    m_touchGesture = m_touchSending;
    m_cumulative = QPointF();
    const TouchpadConfig config = TouchpadConfig::read();
    m_natural = m_touchGesture || config.natural;
    m_mods = currentMods();
    if (m_heldButton != Qt::NoButton) {
        m_heldUsed = true;
    }
    // the other klass effects (the desktop switch) read the modifiers of this swipe from here
    QCoreApplication::instance()->setProperty("klassGestureMods", int(m_mods));
    m_action = Action::None;
    m_bind.reset();
    m_dbgEvents = 0;
    // a finger count without a bind is left alone (the script registers no handler for it either)
    const QList<KlassGestures::Bind> &binds = NiriAnim::gestures().binds;
    const bool wanted = KlassGestures::hasKind(binds, event->fingerCount, KlassGestures::Kind::ViewScroll)
        || KlassGestures::hasKind(binds, event->fingerCount, KlassGestures::Kind::Overview)
        || KlassGestures::hasKind(binds, event->fingerCount, KlassGestures::Kind::WindowDrag)
        || KlassGestures::hasDiscrete(binds, event->fingerCount, m_mods);
    if (wanted) {
        m_fingers = event->fingerCount;
        m_phase = Phase::Pending;
        m_id++;
    } else {
        m_phase = Phase::Idle;
    }
}

// the swipe's axis is known: which bind takes it
void SwipeEffect::lockAction(bool horizontal, bool positive)
{
    using namespace KlassGestures;
    m_action = Action::None;
    m_bind.reset();
    const Bind *bind = find(NiriAnim::gestures().binds, m_fingers, m_mods, horizontal, positive);
    if (!bind) {
        return;
    }
    if (bind->kind == Kind::ViewScroll && horizontal) {
        m_action = Action::Scroll;
        lockVisual();
    } else if (bind->kind == Kind::Overview && !horizontal) {
        m_action = Action::Overview;
    } else if (bind->kind == Kind::WindowDrag) {
        m_action = Action::Drag;
        startDrag();
    } else if (bind->kind == Kind::Discrete) {
        m_action = Action::Discrete;
        m_bind = *bind;
        m_axisH = horizontal;
        m_dirSign = positive ? 1.0 : -1.0;
        m_nextAt = NiriAnim::gestures().threshold;
        m_travel = (horizontal ? m_cumulative.x() : m_cumulative.y()) * m_dirSign;
        if (!bind->immediate) {
            m_live.pinch = false;
            liveStart(*bind);
        }
    }
    // desktop-switch: klass_desktop_switch and the script's handlers take it
}

void SwipeEffect::discreteStep(std::chrono::microseconds time)
{
    if (m_bind && !m_bind->immediate) {
        liveUpdate(m_travel / NiriAnim::gestures().threshold, time);
        return;
    }
    m_dbgEvents++;
    while (m_bind && m_travel >= m_nextAt) {
        runDiscrete(m_bind->action);
        if (m_bind->step <= 0) {
            m_nextAt = std::numeric_limits<double>::infinity();
            break;
        }
        m_nextAt += m_bind->step;
    }
}

// ---- cancellable discrete actions (see Live in the header)

// Where letting go commits: past the threshold (p >= 1), or a quick flick toward it (the finger's speed, projected a
// little way ahead like niri's velocity projection, gets there). A cancelled gesture never commits.
static constexpr double ProjectSeconds = 0.12;
static constexpr double FlickMinProgress = 0.3;
// close-window: the threshold is where the close animation is this far along (0..1); beyond it the window gives a little more
static constexpr double CloseAtThreshold = 0.6;
static constexpr double LeanPixels = 26.0;
static constexpr double ZoneFade = 0.32;
static constexpr double LiftScale = 0.035; // a carried window is painted 3.5 % smaller, as if lifted off the desktop
static constexpr double HintScale = 0.03;  // the window of any other action on the window (maximize, full-screen, widths...) is lifted by this much at full progress
static constexpr double ZoneFillAlpha = 0.30;
static constexpr double ZoneLineAlpha = 1.0;
static constexpr double BumpPixels = 28.0; // a slide with nothing to slide to only bumps this far

QObject *SwipeEffect::motion() const
{
    return effects->property("klassMotionObject").value<QObject *>();
}

// the close animation's progress for the gesture's p, with a rubber band beyond the threshold (the slope is continuous there)
double SwipeEffect::closeVisual(double p, double *slope)
{
    p = std::max(p, 0.0);
    if (p <= 1.0) {
        if (slope) {
            *slope = CloseAtThreshold;
        }
        return CloseAtThreshold * p;
    }
    const double k = CloseAtThreshold / (1.0 - CloseAtThreshold);
    const double e = std::exp(-k * (p - 1.0));
    if (slope) {
        *slope = CloseAtThreshold * e;
    }
    return CloseAtThreshold + (1.0 - CloseAtThreshold) * (1.0 - e);
}

static double rubber(double p, double *slope = nullptr)
{
    p = std::max(p, 0.0);
    if (p <= 1.0) {
        if (slope) {
            *slope = 1.0;
        }
        return p;
    }
    const double e = std::exp(-(p - 1.0) / 0.3);
    if (slope) {
        *slope = e;
    }
    return 1.0 + 0.3 * (1.0 - e);
}

static double smooth01(double x)
{
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

double SwipeEffect::liveVelocity(std::chrono::microseconds releaseTime) const
{
    if (m_live.samples.size() < 2) {
        return 0.0;
    }
    const auto &first = m_live.samples.first();
    const auto &last = m_live.samples.last();
    // the fingers stopped moving at the last sample: the time between it and the release counts as no motion, so a
    // pause before lifting the fingers does not keep a stale flick speed
    const double dt = releaseTime.count() / 1e6 - first.first;
    return dt > 0.005 ? (last.second - first.second) / dt : 0.0;
}

// the window and its dialogs
static QList<QPointer<EffectWindow>> familyOf(EffectWindow *main)
{
    QList<QPointer<EffectWindow>> family{main};
    for (EffectWindow *other : effects->stackingOrder()) {
        int depth = 0;
        for (EffectWindow *up = other->transientFor(); up && depth < 8; up = up->transientFor(), depth++) {
            if (up == main) {
                family.append(other);
                break;
            }
        }
    }
    return family;
}

// the windows a focus or column-move preview moves, and how far each goes when the preview is at 1: the view slides by the
// distance to the next column (focus), or the column and its neighbour swap places (column-move)
void SwipeEffect::slideOffsets(EffectWindow *active, bool right, bool moveColumn)
{
    m_tile.offsets.clear();
    const double sign = right ? 1.0 : -1.0;
    const QRectF a = QRectF(active->frameGeometry());
    QList<EffectWindow *> row;
    EffectWindow *neighbour = nullptr;
    double best = 1e18;
    for (EffectWindow *w : effects->stackingOrder()) {
        if (!w->isNormalWindow() || !w->isOnCurrentDesktop() || w->isMinimized() || !w->isVisible() || w->isDeleted() || w->screen() != active->screen()) {
            continue;
        }
        row.append(w);
        const QRectF r = QRectF(w->frameGeometry());
        const double dx = (r.center().x() - a.center().x()) * sign;
        const bool overlapsRows = r.bottom() > a.top() && r.top() < a.bottom();
        if (w != active && std::abs(r.x() - a.x()) > 4.0 && dx > 0 && overlapsRows && dx < best) {
            best = dx;
            neighbour = w;
        }
    }
    if (!neighbour) {
        // nothing there: the view or column only bumps against the end
        for (EffectWindow *w : row) {
            if (!moveColumn || std::abs(QRectF(w->frameGeometry()).x() - a.x()) <= 4.0) {
                m_tile.offsets.insert(w, QPointF(sign * BumpPixels * (moveColumn ? 1.0 : -1.0), 0));
            }
        }
        return;
    }
    const QRectF n = QRectF(neighbour->frameGeometry());
    if (!moveColumn) {
        const double step = std::abs(n.x() - a.x());
        for (EffectWindow *w : row) {
            m_tile.offsets.insert(w, QPointF(-sign * step, 0));
        }
        return;
    }
    const double gap = std::max(0.0, sign > 0 ? n.left() - a.right() : a.left() - n.right());
    for (EffectWindow *w : row) {
        const QRectF r = QRectF(w->frameGeometry());
        if (std::abs(r.x() - a.x()) <= 4.0) {
            m_tile.offsets.insert(w, QPointF(sign * (n.width() + gap), 0)); // the active column goes past its neighbour
        } else if (std::abs(r.x() - n.x()) <= 4.0) {
            m_tile.offsets.insert(w, QPointF(-sign * (a.width() + gap), 0)); // and the neighbour takes its place
        }
    }
}

// consume or expel (left, right) and move up and down: where the window and the windows it passes go, at 1
void SwipeEffect::placeOffsets(EffectWindow *active, const QString &action)
{
    m_tile.offsets.clear();
    const QRectF a = QRectF(active->frameGeometry());
    QList<EffectWindow *> row;
    for (EffectWindow *w : effects->stackingOrder()) {
        if (w->isNormalWindow() && w->isOnCurrentDesktop() && !w->isMinimized() && w->isVisible() && !w->isDeleted() && w->screen() == active->screen()) {
            row.append(w);
        }
    }
    auto sameColumn = [&](const QRectF &r) { return std::abs(r.x() - a.x()) <= 4.0; };
    if (action.startsWith(QLatin1String("window-move-"))) {
        const double sign = action.endsWith(QLatin1String("down")) ? 1.0 : -1.0;
        EffectWindow *neighbour = nullptr;
        double best = 1e18;
        for (EffectWindow *w : row) {
            const QRectF r = QRectF(w->frameGeometry());
            const double dy = (r.center().y() - a.center().y()) * sign;
            if (w != active && sameColumn(r) && dy > 0 && dy < best) {
                best = dy;
                neighbour = w;
            }
        }
        if (!neighbour) {
            m_tile.offsets.insert(active, QPointF(0, sign * BumpPixels));
            return;
        }
        const QRectF n = QRectF(neighbour->frameGeometry());
        const double gap = std::max(0.0, sign > 0 ? n.top() - a.bottom() : a.top() - n.bottom());
        m_tile.offsets.insert(active, QPointF(0, sign * (n.height() + gap)));
        m_tile.offsets.insert(neighbour, QPointF(0, -sign * (a.height() + gap)));
        return;
    }
    const double sign = action.endsWith(QLatin1String("right")) ? 1.0 : -1.0;
    bool stacked = false;
    EffectWindow *neighbour = nullptr;
    double best = 1e18;
    for (EffectWindow *w : row) {
        const QRectF r = QRectF(w->frameGeometry());
        if (w != active && sameColumn(r)) {
            stacked = true;
        }
        const double dx = (r.center().x() - a.center().x()) * sign;
        if (w != active && !sameColumn(r) && dx > 0 && dx < best) {
            best = dx;
            neighbour = w;
        }
    }
    if (stacked) {
        // expelled: out into a column of its own beside the stack
        m_tile.offsets.insert(active, QPointF(sign * (a.width() * 0.55), 0));
    } else if (neighbour) {
        // consumed into the next column: it slides over to it
        const QRectF n = QRectF(neighbour->frameGeometry());
        m_tile.offsets.insert(active, QPointF(n.x() - a.x(), a.height() * 0.2));
    } else {
        m_tile.offsets.insert(active, QPointF(sign * BumpPixels, 0));
    }
}

// Klass's window corner radius (kwinrc [Script-klass] cornerRadius), logical px
static double klassCornerRadius()
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    return config->group(QStringLiteral("Script-klass")).readEntry("cornerRadius", 0.0);
}

void SwipeEffect::liveStart(const KlassGestures::Bind &bind)
{
    m_live.on = true;
    m_live.p = 0.0;
    m_live.samples.clear();
    m_live.preview = Preview::None;
    m_live.window = nullptr;
    EffectWindow *active = effects->activeWindow();
    // under the overview (or another full-screen effect) the windows are not painted where they are, and with the
    // animations off or on, the gesture looks the same
    if (effects->activeFullScreenEffect()) {
        return;
    }
    m_speed = NiriAnim::clockSpeed(NiriAnim::gestureTimeFactor());
    const QString &action = bind.action;
    const bool usable = active && (active->isNormalWindow() || active->isDialog()) && !active->isDesktop() && !active->isFullScreen();
    if (action == QLatin1String("window-close")) {
        QObject *m = motion();
        bool ok = false;
        if (m && QMetaObject::invokeMethod(m, "previewBegin", Qt::DirectConnection, Q_RETURN_ARG(bool, ok)) && ok) {
            m_live.preview = Preview::Close;
        }
        return;
    }
    if (!usable) {
        return;
    }
    m_tile = Tile();
    m_tile.state = Tile::State::Drag;
    m_tile.action = action;
    m_tile.window = active;
    m_tile.family = familyOf(active);
    m_tile.since = nowSeconds();
    m_accent = PlasmaAccent::load();
    m_radius = klassCornerRadius();
    m_live.window = active;
    if (action.startsWith(QLatin1String("window-tile-"))) {
        m_tile.kind = Preview::Tile;
        m_tile.spec = &NiriAnim::config().windowMovement;
    } else if (action == QLatin1String("window-consume-or-expel-left") || action == QLatin1String("window-consume-or-expel-right")
               || action == QLatin1String("window-move-up") || action == QLatin1String("window-move-down")) {
        // placing the window: it slides toward its slot and the script shows the insert hint there
        m_tile.kind = Preview::Slide;
        m_tile.spec = &NiriAnim::config().windowMovement;
        placeOffsets(active, action);
        m_hintShown = action == QLatin1String("window-consume-or-expel-left") ? QStringLiteral("gesture-hint-consume-left")
            : action == QLatin1String("window-consume-or-expel-right")        ? QStringLiteral("gesture-hint-consume-right")
            : action == QLatin1String("window-move-up")                       ? QStringLiteral("gesture-hint-move-up")
                                                                              : QStringLiteral("gesture-hint-move-down");
        invokeShortcut(m_hintShown);
    } else if (action == QLatin1String("focus-left") || action == QLatin1String("focus-right") || action == QLatin1String("column-move-left")
               || action == QLatin1String("column-move-right")) {
        m_tile.kind = Preview::Slide;
        slideOffsets(active, action.endsWith(QLatin1String("right")), action.startsWith(QLatin1String("column-move")));
        m_tile.spec = action.startsWith(QLatin1String("column-move")) ? &NiriAnim::config().windowMovement : &NiriAnim::config().horizontalViewMovement;
    } else if (action == QLatin1String("window-toggle-floating")) {
        // the window lifts off a little under the fingers, as in the touchpad drag; no outline
        m_tile.kind = Preview::Lift;
        m_tile.spec = &NiriAnim::config().windowMovement;
    } else if (action.startsWith(QLatin1String("window-")) || action.startsWith(QLatin1String("column-")) || action.startsWith(QLatin1String("cycle-preset-"))) {
        // any other action on the window or its column (maximize, full-screen, tabbed, widths, heights, centring): the window
        // lifts a little, gentler than for floating
        m_tile.kind = Preview::Lift;
        m_tile.liftScale = HintScale;
        m_tile.spec = &NiriAnim::config().windowMovement;
    } else {
        // an action that is not about the window (desktop-next, ...): nothing to show, it runs on release
        m_tile = Tile();
        m_live.window = nullptr;
        return;
    }
    m_live.preview = m_tile.kind;
    effects->addRepaintFull();
}

void SwipeEffect::liveUpdate(double p, std::chrono::microseconds time)
{
    if (!m_live.on) {
        return;
    }
    m_live.p = p;
    const double t = time.count() / 1e6;
    m_live.samples.append({t, p});
    while (m_live.samples.size() > 2 && t - m_live.samples.first().first > 0.1) {
        m_live.samples.removeFirst();
    }
    if (m_live.preview == Preview::Close) {
        if (QObject *m = motion()) {
            QMetaObject::invokeMethod(m, "previewSet", Qt::DirectConnection, Q_ARG(double, closeVisual(p)));
        }
    } else if (m_live.preview != Preview::None && m_tile.state == Tile::State::Drag) {
        m_tile.value = rubber(p);
        effects->addRepaintFull();
    }
}

void SwipeEffect::liveEnd(bool cancelled, std::chrono::microseconds time)
{
    markGestureRelayout();
    if (!m_live.on) {
        return;
    }
    const double velocity = liveVelocity(time);
    const double p = m_live.p;
    // a preview that was dropped meanwhile (the overview or a desktop switch took over, the window went) is a cancel
    bool aborted = false;
    if (m_live.preview == Preview::Close) {
        bool active = false;
        QObject *m = motion();
        aborted = !(m && QMetaObject::invokeMethod(m, "previewActive", Qt::DirectConnection, Q_RETURN_ARG(bool, active)) && active);
    } else if (m_live.preview != Preview::None) {
        aborted = m_tile.state != Tile::State::Drag || !m_tile.window || effects->activeWindow() != m_live.window;
    }
    // Gesture completion: past 25% of the way, or when a flick
    // could cover the whole remaining way in one second.  The niri rule stays
    // available with motionEnhancements=false.
    const bool commit = !cancelled && !aborted && (NiriAnim::config().motionEnhancements
        ? (p >= NiriAnim::motionGestureCommitFraction
           || (velocity > 0.0 && velocity * NiriAnim::motionGestureFlickSeconds >= 1.0 - std::min(p, 1.0)))
        : (p >= 1.0 || (p >= FlickMinProgress && velocity > 0.0 && p + velocity * ProjectSeconds >= 1.0)));
    m_dbgDecision = commit ? QStringLiteral("commit") : QStringLiteral("cancel");
    if (m_live.preview == Preview::Close) {
        if (!aborted) {
            double slope = 0.0;
            closeVisual(p, &slope);
            QMetaObject::invokeMethod(motion(), "previewRelease", Qt::DirectConnection, Q_ARG(bool, commit), Q_ARG(double, velocity * slope));
        }
    } else if (m_live.preview != Preview::None && !aborted) {
        double slope = 1.0;
        const double value = rubber(p, &slope);
        const double v = velocity * slope;
        // the springs are the user's own settings (window-movement, or horizontal-view-movement for a view slide)
        m_tile.since = nowSeconds();
        const NiriAnim::Spec &spec = *m_tile.spec;
        m_tile.spring = NiriAnim::gestureSpring(spec, value, commit ? 1.0 : 0.0, v);
        // the zone goes on to its full size on a commit, and what has moved off its place (the window's lean, the slide)
        // springs to nothing while the real change (klass_motion animates the windows from where they were) carries them to
        // where they belong: the two add up to one continuous motion from where the preview was
        m_tile.lean = NiriAnim::gestureSpring(spec, value, 0.0, v);
        m_tile.state = commit ? Tile::State::Commit : Tile::State::Cancel;
        effects->addRepaintFull();
    } else if (aborted) {
        m_tile = Tile();
    }
    if (!m_hintShown.isEmpty()) {
        invokeShortcut(QStringLiteral("gesture-hint-clear"));
        m_hintShown.clear();
    }
    if (commit) {
        runDiscrete(m_bind ? m_bind->action : QString());
    }
    m_live.on = false;
    m_live.preview = Preview::None;
    m_live.samples.clear();
}

double SwipeEffect::tileValue() const
{
    switch (m_tile.state) {
    case Tile::State::Drag:
        return m_tile.value;
    case Tile::State::Commit:
    case Tile::State::Cancel:
        return std::clamp(m_tile.spring.value((m_frameTime - m_tile.since) * m_speed), 0.0, 1.3);
    default:
        return 0.0;
    }
}

double SwipeEffect::tileLean() const
{
    switch (m_tile.state) {
    case Tile::State::Drag:
        return m_tile.value;
    case Tile::State::Commit:
    case Tile::State::Cancel:
        return std::clamp(m_tile.lean.value((m_frameTime - m_tile.since) * m_speed), 0.0, 1.3);
    default:
        return 0.0;
    }
}

// the zone's opacity factor: full while the fingers are down, faded out after a commit
double SwipeEffect::tileFade() const
{
    if (m_tile.state == Tile::State::Commit) {
        const double x = std::clamp((m_frameTime - m_tile.since) / ZoneFade, 0.0, 1.0);
        return 1.0 - x * x;
    }
    return 1.0;
}

static QRectF lerpRect(const QRectF &a, const QRectF &b, double t)
{
    return QRectF(a.x() + (b.x() - a.x()) * t, a.y() + (b.y() - a.y()) * t, a.width() + (b.width() - a.width()) * t, a.height() + (b.height() - a.height()) * t);
}

static QPointF tileDirection(const QString &action)
{
    if (action.endsWith(QLatin1String("left"))) {
        return QPointF(-1, 0);
    }
    if (action.endsWith(QLatin1String("right"))) {
        return QPointF(1, 0);
    }
    if (action.endsWith(QLatin1String("up"))) {
        return QPointF(0, -1);
    }
    return QPointF(0, 1);
}

// where a window of the preview is painted away from its place
QPointF SwipeEffect::previewOffset(EffectWindow *w) const
{
    if (!tileActive()) {
        return QPointF();
    }
    const double lean = tileLean();
    if (m_tile.kind == Preview::Tile) {
        for (const QPointer<EffectWindow> &member : m_tile.family) {
            if (member == w) {
                return tileDirection(m_tile.action) * (LeanPixels * lean);
            }
        }
    } else if (m_tile.kind == Preview::Slide) {
        const auto it = m_tile.offsets.constFind(w);
        if (it != m_tile.offsets.constEnd()) {
            return *it * lean;
        }
        for (const QPointer<EffectWindow> &member : m_tile.family) { // a dialog goes with its window
            if (member == w) {
                return m_tile.offsets.value(m_tile.window) * lean;
            }
        }
    }
    return QPointF();
}

// a rounded rectangle as a closed outline of points, clockwise from the end of the top-left corner
static QList<QPointF> roundedOutline(const QRectF &r, double radius, int segments)
{
    const double maxRadius = std::max(0.0, std::min(r.width(), r.height()) / 2);
    radius = std::clamp(radius, 0.0, maxRadius);
    segments = std::max(1, segments);
    QList<QPointF> points;
    const QPointF centers[4] = {{r.right() - radius, r.top() + radius}, {r.right() - radius, r.bottom() - radius}, {r.left() + radius, r.bottom() - radius}, {r.left() + radius, r.top() + radius}};
    for (int corner = 0; corner < 4; corner++) {
        for (int i = 0; i <= segments; i++) {
            const double angle = (-90.0 + 90.0 * corner + 90.0 * i / segments) * M_PI / 180.0;
            points.append(centers[corner] + QPointF(std::cos(angle), std::sin(angle)) * radius);
        }
    }
    return points;
}

// the filled rounded rectangle, or just the band `inset` wide inside its outline, in the accent colour
void SwipeEffect::drawRounded(const QRectF &device, double radius, double inset, double alpha)
{
    if (alpha <= 0.002 || device.width() < 2 || device.height() < 2) {
        return;
    }
    GLShader *shader = ShaderManager::instance()->getBoundShader();
    shader->setUniform(GLShader::ColorUniform::Color, QVector4D(m_accent.redF() * alpha, m_accent.greenF() * alpha, m_accent.blueF() * alpha, alpha));
    const int segments = radius > 0 ? 10 : 1;
    const QList<QPointF> outer = roundedOutline(device, radius, segments);
    std::vector<QVector2D> vertices;
    if (inset <= 0) {
        const QPointF c = device.center();
        for (int i = 0; i < outer.size(); i++) {
            const QPointF &a = outer[i], &b = outer[(i + 1) % outer.size()];
            vertices.insert(vertices.end(), {QVector2D(c), QVector2D(a), QVector2D(b)});
        }
    } else {
        const QRectF innerRect = device.adjusted(inset, inset, -inset, -inset);
        if (innerRect.width() <= 0 || innerRect.height() <= 0) {
            // a tiny zone has no inside for the outline band: leave it empty rather than build an inverted rect
            return;
        }
        const QList<QPointF> inner = roundedOutline(innerRect, std::max(radius - inset, 0.0), segments);
        for (int i = 0; i < outer.size(); i++) {
            const int j = (i + 1) % outer.size();
            vertices.insert(vertices.end(), {QVector2D(outer[i]), QVector2D(outer[j]), QVector2D(inner[i]), QVector2D(inner[i]), QVector2D(outer[j]), QVector2D(inner[j])});
        }
    }
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setVertices(vertices);
    vbo->render(GL_TRIANGLES);
}

// one drawing session: the colour shader bound, blending on
void SwipeEffect::drawAccent(const RenderTarget &renderTarget, const RenderViewport &viewport, const std::function<void()> &draw)
{
    // save the GL blend state: other effects and KWin's own painting share it
    const GLboolean blendWasEnabled = glIsEnabled(GL_BLEND);
    GLint srcRgb = GL_ONE, dstRgb = GL_ZERO, srcAlpha = GL_ONE, dstAlpha = GL_ZERO;
    glGetIntegerv(GL_BLEND_SRC_RGB, &srcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &dstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
    struct BlendRestore
    {
        GLboolean enabled;
        GLint srcRgb, dstRgb, srcAlpha, dstAlpha;
        ~BlendRestore()
        {
            glBlendFuncSeparate(srcRgb, dstRgb, srcAlpha, dstAlpha);
            if (enabled) {
                glEnable(GL_BLEND);
            } else {
                glDisable(GL_BLEND);
            }
        }
    } restore{blendWasEnabled, srcRgb, dstRgb, srcAlpha, dstAlpha};

    ShaderManager *manager = ShaderManager::instance();
    manager->pushShader(ShaderTrait::UniformColor);
    GLShader *shader = manager->getBoundShader();
    shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, viewport.projectionMatrix());
    shader->setColorspaceUniforms(ColorDescription::sRGB, renderTarget.colorDescription(), RenderingIntent::Perceptual);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    draw();
    manager->popShader();
}

// The tile zone: a rounded translucent accent rectangle that grows from the window's frame to the target as p grows, drawn
// under the window being tiled (but over the others) so the window leans over it, like the snap previews of Mint and GNOME.
// It fades in with the progress, out after a commit.
void SwipeEffect::drawZone(const RenderTarget &renderTarget, const RenderViewport &viewport)
{
    EffectWindow *w = m_tile.window;
    const QRectF area = QRectF(effects->clientArea(MaximizeArea, w));
    const QRectF frame = QRectF(w->frameGeometry());
    QRectF target = area;
    if (m_tile.action.endsWith(QLatin1String("left"))) {
        target = QRectF(area.x(), area.y(), area.width() / 2, area.height());
    } else if (m_tile.action.endsWith(QLatin1String("right"))) {
        target = QRectF(area.x() + area.width() / 2, area.y(), area.width() / 2, area.height());
    } else if (m_tile.action.endsWith(QLatin1String("down"))) {
        target = QRectF(area.x() + area.width() * 0.2, area.y() + area.height() * 0.2, area.width() * 0.6, area.height() * 0.6);
    }
    const double grow = tileValue();
    const double fade = smooth01(grow / 0.45) * tileFade();
    if (fade <= 0.002) {
        return;
    }
    // the zone keeps a small margin off the screen edge and the other half, like the columns' gaps
    const QRectF zone = lerpRect(frame, target.adjusted(6, 6, -6, -6), std::min(grow, 1.0));
    const QRectF device = QRectF(viewport.mapToRenderTarget(KWin::RectF(zone)));
    const double scale = viewport.scale();
    const double radius = std::max(m_radius, 8.0) * scale;
    drawAccent(renderTarget, viewport, [&] {
        drawRounded(device, radius, 0, ZoneFillAlpha * fade);
        drawRounded(device, radius, std::max(3.0, 3.0 * scale), ZoneLineAlpha * fade);
    });
}

// ---- window-drag

static constexpr double OverviewDragGain = 2.4; // the same, for the virtual pointer that carries a tile of the overview
static constexpr double DragGain = 3.3; // pixels per unit of finger travel: one moderate swipe carries the window over a column (the script's drop target leads the window by a quarter of its width as well, see gestureDragCursor)

// the overview carries the window itself: a virtual pointer moves with the fingers and the overview's own drag (the one a
// mouse does) takes the tile it is on, in the overview's scale, with its drop targets on the desktop rows
void SwipeEffect::overviewTouch(const char *phase, const QPointF &delta)
{
    if (QObject *overview = effects->property("klassOverviewObject").value<QObject *>()) {
        bool taken = false;
        QMetaObject::invokeMethod(overview, "touchDrag", Qt::DirectConnection, Q_RETURN_ARG(bool, taken), Q_ARG(QString, QString::fromLatin1(phase)), Q_ARG(double, delta.x()),
                                  Q_ARG(double, delta.y()));
        Q_UNUSED(taken)
    }
}

void SwipeEffect::startDrag()
{
    m_drag = DragVis();
    m_dragInOverview = false;
    if (QObject *overview = effects->property("klassOverviewObject").value<QObject *>()) {
        bool taken = false;
        QMetaObject::invokeMethod(overview, "touchDrag", Qt::DirectConnection, Q_RETURN_ARG(bool, taken), Q_ARG(QString, QStringLiteral("b")), Q_ARG(double, 0.0), Q_ARG(double, 0.0));
        if (taken) {
            m_dragInOverview = true;
            overviewTouch("m", m_cumulative * OverviewDragGain);
            return;
        }
    }
    EffectWindow *w = effects->activeWindow();
    if (!w || !(w->isNormalWindow() || w->isDialog()) || w->isDesktop() || w->isFullScreen() || effects->activeFullScreenEffect()) {
        return;
    }
    m_speed = NiriAnim::clockSpeed(NiriAnim::gestureTimeFactor());
    m_drag.state = DragVis::State::Carry;
    m_drag.window = w;
    m_drag.family = familyOf(w);
    m_drag.anchor = QPointF(w->frameGeometry().topLeft());
    m_drag.pos = m_cumulative * DragGain;
    // painted at once: waiting for the script's answer (a poll, the script's own work, a D-Bus call back) left the window
    // standing still for the first frames of every drag. A window the script refuses (a floating one, which it moves
    // itself) drops the picture again in command("drag"); until then the offset is relative to the live frame, so it stays right.
    m_drag.acked = true;
    m_dragCancelled = false;
    // the script polls only while a swipe handler has told it to: wake it (the effect's swipes have no handler of their own)
    invokeShortcut(QStringLiteral("view-scroll-pointer"));
}

void SwipeEffect::releaseDrag(bool cancelled)
{
    m_dragCancelled = cancelled;
    if (m_dragInOverview) {
        overviewTouch(cancelled ? "c" : "e", QPointF());
        m_drag = DragVis();
        return;
    }
    if (m_drag.state != DragVis::State::Carry || !m_drag.acked || !m_drag.window) {
        m_drag = DragVis();
        return;
    }
    // from where it is painted now back to its place: the script drops the window (or not) meanwhile, and klass_motion carries
    // the real change from the old frame, so the offset that is left adds up to one continuous motion
    markGestureRelayout();
    m_drag.releaseOffset = dragOffset(m_drag.window);
    m_drag.state = DragVis::State::Release;
    m_drag.since = nowSeconds();
    // it settles from rest: carrying the fingers' speed into the spring lagged and overshot
    m_drag.spring = NiriAnim::gestureSpring(NiriAnim::config().windowMovement, 1.0, 0.0, 0.0);
    effects->addRepaintFull();
}

bool SwipeEffect::carries(QObject *window) const
{
    return window && m_drag.state == DragVis::State::Carry && m_drag.acked && m_drag.window == window;
}

QPointF SwipeEffect::dragOffset(EffectWindow *w) const
{
    if (m_drag.state == DragVis::State::Off || !m_drag.window || !m_drag.acked) {
        return QPointF();
    }
    bool member = false;
    for (const QPointer<EffectWindow> &candidate : m_drag.family) {
        member = member || candidate == w;
    }
    if (!member) {
        return QPointF();
    }
    if (m_drag.state == DragVis::State::Carry) {
        // under the fingers wherever the layout puts the window (a view that scrolls at the edge moves it)
        return m_drag.anchor + m_drag.pos - QPointF(m_drag.window->frameGeometry().topLeft());
    }
    return m_drag.releaseOffset * std::clamp(m_drag.spring.value((m_frameTime - m_drag.since) * m_speed), 0.0, 1.0);
}

// how far the window is lifted (0 to 1): it rises with the window-movement spring on the pick-up and settles with the release
void SwipeEffect::runDiscrete(const QString &action)
{
    m_dbgFired << action;
    invokeShortcut(action, true);
}

void SwipeEffect::invokeShortcut(const QString &action, bool pointer)
{
    if (pointer) {
        // pointer and gesture commands are mouse commands in Klass even when KWin never saw the key/button that started them:
        // releasing Meta afterwards must not open the launcher
        KlassModifierOnly::cancel();
    }
    const auto send = [this](const QString &name) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/klass"),
                                                              QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
        message << name;
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [name](QDBusPendingCallWatcher *w) {
            if (w->isError()) {
                qCWarning(KLASS_SWIPE) << "gesture bind: invoking" << name << "failed:" << w->error().message();
            }
            w->deleteLater();
        });
    };
    if (pointer) {
        send(QStringLiteral("pointer-shortcut"));
    }
    send(action);
}

void SwipeEffect::swipeGestureUpdate(PointerSwipeGestureUpdateEvent *event)
{
    // niri reads dx_unaccelerated(). KWin passes exactly that on since Plasma 6.2 (backends/libinput GestureEvent::delta
    // uses libinput_event_gesture_get_dx_unaccelerated, "don't apply pointer acceleration to touchpad gestures"), and this
    // effect needs KWin 6.7.90 or newer: the delta is niri's own, whatever the pointer speed and profile are. Undoing an
    // acceleration that was never applied made the view run at 0.4x to 4x the speed of niri's depending on the speed
    // setting.
    const double ux = event->delta.x();
    const double uy = event->delta.y();
    if (m_phase == Phase::Pending) {
        m_cumulative += QPointF(ux, uy);
        if (m_cumulative.x() * m_cumulative.x() + m_cumulative.y() * m_cumulative.y() >= AxisLockDistance * AxisLockDistance) {
            m_phase = std::abs(m_cumulative.x()) > std::abs(m_cumulative.y()) ? Phase::Horizontal : Phase::Vertical;
            const bool horizontal = m_phase == Phase::Horizontal;
            lockAction(horizontal, horizontal ? m_cumulative.x() > 0 : m_cumulative.y() > 0);
            // like niri, the travel before the lock is dropped; the view starts with this event's delta
            if (m_action == Action::Discrete) {
                // a discrete bind counts the whole travel; it runs once the travel passes the threshold
                discreteStep(event->time);
                return;
            }
            if (m_action == Action::Drag && m_dragInOverview) {
                return;
            }
            if (m_action == Action::Drag) {
                // the travel before the lock counts: the window has been following the fingers all along
                m_queue.append({event->time.count() / 1000.0, m_drag.pos.x(), m_drag.pos.y()});
                effects->addRepaintFull();
                return;
            }
        }
    }
    if (m_action == Action::Drag && m_dragInOverview) {
        overviewTouch("m", QPointF(ux, uy) * OverviewDragGain);
        return;
    }
    if (m_action == Action::Drag) {
        const QPointF d(ux * DragGain, uy * DragGain);
        m_drag.pos += d;
        m_queue.append({event->time.count() / 1000.0, d.x(), d.y()});
        effects->addRepaintFull();
        return;
    }
    if (m_action == Action::Discrete) {
        m_travel += (m_axisH ? ux : uy) * m_dirSign;
        discreteStep(event->time);
        return;
    }
    // the bound fingers: the horizontal travel scrolls the view, the vertical travel opens the overview
    if (m_phase == Phase::Horizontal && m_action == Action::Scroll) {
        const double dx = m_natural ? -ux : ux; // niri inverts the delta with natural scrolling
        m_queue.append({event->time.count() / 1000.0, dx});
        m_pos += dx;
        qCDebug(KLASS_SWIPE) << "in" << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() << "pos" << m_pos << "shift" << shift();
        if (m_visual == Visual::Drag) {
            effects->addRepaintFull();
        }
    } else if (m_phase == Phase::Vertical && m_action == Action::Overview) {
        // niri's overview gesture uses the delta as the touchpad reports it (uninverted_delta_y), not the natural-
        // scrolling one
        m_queue.append({event->time.count() / 1000.0, uy});
    }
}

// niri's SpatialMovementGrab for the view: Mod+middle button, then the pointer's travel. Below 8 px nothing happens (the
// press is not a click either); then a horizontal drag scrolls the view 1:1 with the pointer (the view moves the other
// way, as the content follows the pointer), a vertical one is the workspace switch (klass_desktop_switch).
void SwipeEffect::pointerButton(PointerButtonEvent *event)
{
    if (event->button != Qt::MiddleButton) {
        return;
    }
    if (event->state == PointerButtonState::Pressed) {
        if (m_pointer || !PointerGrab::mayStart(event->modifiers)) {
            return;
        }
        // the grab consumes the middle press, so KWin's shortcut manager does not see it: cancel a pending Meta-only launcher
        KlassModifierOnly::cancel();
        stashPrevious();
        m_queue.clear();
        m_ended = false;
        m_cumulative = QPointF();
        m_natural = false;
        m_fingers = 3;
        m_pointer = true;
        m_pointerSwipe = true;
        m_action = Action::None;
        m_consume = true;
        m_phase = Phase::Pending;
        m_id++;
    } else if (m_pointer) {
        // niri ends the grab when the middle button is released, whatever other buttons are still held (waiting for all of
        // them left the drag running with no button down)
        m_pointer = false;
        if (m_phase == Phase::Horizontal) {
            finish(event->timestamp);
        } else if (m_phase == Phase::Pending) {
            m_phase = Phase::Idle;
            performClick(); // never got to 8 px: the click that the grab took from Plasma's window actions
        } else {
            m_phase = Phase::Idle; // never got to 8 px, or went vertical (the workspace switch is klass_desktop_switch's)
        }
    }
}

// Plasma's Mod+middle click ([MouseBindings] CommandAll2) for the window under the pointer, as far as an effect can: the
// window menu (the "Window Operations Menu" shortcut acts on the active window, so it is activated first), the activating
// commands and Minimize. Raising and lowering have no effect API; the rest does nothing, as before.
void SwipeEffect::performClick()
{
    const QString command = PointerGrab::clickCommand();
    const QPointF pos = effects->cursorPos();
    EffectWindow *target = nullptr;
    const auto stack = effects->stackingOrder();
    for (auto it = stack.crbegin(); it != stack.crend(); ++it) {
        EffectWindow *w = *it;
        if (w->isOnCurrentDesktop() && w->isOnCurrentActivity() && !w->isMinimized() && w->isVisible() && !w->isDeleted() && w->isNormalWindow() && w->frameGeometry().contains(pos)) {
            target = w;
            break;
        }
    }
    if (!target) {
        return;
    }
    if (command == QLatin1String("operations menu")) {
        effects->activateWindow(target);
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/kwin"),
                                                              QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
        message << QStringLiteral("Window Operations Menu");
        QDBusConnection::sessionBus().asyncCall(message);
    } else if (command.startsWith(QLatin1String("activate"))) {
        effects->activateWindow(target);
    } else if (command == QLatin1String("minimize")) {
        target->minimize();
    }
}

void SwipeEffect::pointerMotion(PointerMotionEvent *event)
{
    if (!m_pointer) {
        return;
    }
    const QPointF delta = event->delta;
    if (m_phase == Phase::Pending) {
        m_cumulative += delta;
        if (m_cumulative.x() * m_cumulative.x() + m_cumulative.y() * m_cumulative.y() >= PointerGrab::AxisLockDistance * PointerGrab::AxisLockDistance) {
            m_phase = std::abs(m_cumulative.x()) > std::abs(m_cumulative.y()) ? Phase::Horizontal : Phase::Vertical;
            if (m_phase == Phase::Horizontal) {
                lockVisual();
                // the script is not polling for a pointer: wake it (it starts the poll timer)
                QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/klass"),
                                                                      QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
                message << QStringLiteral("view-scroll-pointer");
                QDBusConnection::sessionBus().asyncCall(message);
            }
            // niri sends the whole travel since the press to the gesture (-c.x), not just this event's delta
            if (m_phase == Phase::Horizontal) {
                const double dx = -m_cumulative.x();
                m_queue.append({event->timestamp.count() / 1000.0, dx});
                m_pos += dx;
            }
            return;
        }
        return;
    }
    if (m_phase == Phase::Horizontal) {
        const double dx = -delta.x();
        m_queue.append({event->timestamp.count() / 1000.0, dx});
        m_pos += dx;
        if (m_visual == Visual::Drag) {
            effects->addRepaintFull();
        }
    }
}

Qt::KeyboardModifiers SwipeEffect::currentMods() const
{
    const Qt::KeyboardModifiers keys = Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    if (m_modsOverride) {
        return *m_modsOverride & (keys | KlassGestures::buttonBits(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton | Qt::BackButton | Qt::ForwardButton));
    }
    return (input()->keyboardModifiers() & keys) | KlassGestures::buttonBits(m_buttonsDown);
}

bool SwipeEffect::consumesPointerButton(PointerButtonEvent *event)
{
    // a mouse button that a gesture bind uses as its modifier ("MouseBack+3+SwipeLeft=focus-left"), like the pointerBinds chords
    if (!m_replayingButton && (KlassGestures::modifierButtons(NiriAnim::gestures().binds) & event->button)) {
        if (event->state == PointerButtonState::Pressed) {
            m_buttonsDown |= event->button;
            if (m_heldButton == Qt::NoButton || m_heldButton == event->button) {
                m_heldButton = event->button;
                m_heldNative = event->nativeButton;
                m_heldPressTime = event->timestamp;
                m_heldDevice = event->device;
                m_heldUsed = false;
                return true;
            }
            return false;
        }
        m_buttonsDown &= ~Qt::MouseButtons(event->button);
        if (event->button == m_heldButton) {
            m_heldButton = Qt::NoButton;
            if (!m_heldUsed) {
                if (PointerInputRedirection *pointer = input() ? input()->pointer() : nullptr) {
                    m_replayingButton = true;
                    pointer->processButton(m_heldNative, PointerButtonState::Pressed, m_heldPressTime, m_heldDevice.data());
                    pointer->processButton(m_heldNative, PointerButtonState::Released, event->timestamp, m_heldDevice.data());
                    m_replayingButton = false;
                }
            }
            return true;
        }
    }
    if (event->button != Qt::MiddleButton || !m_consume) {
        return false;
    }
    if (event->state == PointerButtonState::Released) {
        m_consume = false;
    }
    return true;
}

void SwipeEffect::finish(std::chrono::microseconds time, bool cancelled)
{
    if (m_phase == Phase::Idle) {
        return;
    }
    if (m_action != Action::None && !m_pointerSwipe) {
        KlassGestures::markGestureEnd(m_fingers);
    }
    if (m_action == Action::Discrete) {
        if (m_bind && !m_bind->immediate) {
            liveEnd(cancelled, time);
        }
        // nothing for the script to hear about
        m_phase = Phase::Idle;
        m_action = Action::None;
        m_bind.reset();
        return;
    }
    if (m_action == Action::Drag) {
        const bool overview = m_dragInOverview;
        releaseDrag(cancelled);
        if (overview) {
            // the script hears nothing of it: the overview's own drag reports the drop
            m_dragInOverview = false;
            m_phase = Phase::Idle;
            m_action = Action::None;
            return;
        }
    }
    qCDebug(KLASS_SWIPE) << "end" << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    // niri ends the view gesture on cancel as well
    m_queue.append({time.count() / 1000.0, 0.0});
    m_ended = true;
    if (m_visual == Visual::Drag) {
        // the picture waits where the fingers left it for the script to say how the view settles
        m_sEnd = shift();
        m_visual = Visual::Held;
        m_since = nowSeconds();
        effects->addRepaintFull();
    }
}

void SwipeEffect::swipeGestureEnd(PointerSwipeGestureEndEvent *event)
{
    KlassModifierOnly::cancel();
    finish(event->time);
}

void SwipeEffect::swipeGestureCancelled(PointerSwipeGestureCancelEvent *event)
{
    // libinput cancels a swipe when the number of fingers changes (one lifts early) and begins a new one with the fingers
    // left, and KWin passes that on as a cancel: it is the end of the gesture where the fingers were, not a take-back
    finish(event->time, false);
}

// what poll() reports for the swipe that is running now; forceEnd: it is over (a new one starts on top of it)
QString SwipeEffect::snapshot(bool forceEnd) const
{
    static const char phases[] = {'i', 'p', 'h', 'v'};
    // a: what the script does with it, s view scroll or o overview (a swipe that is not locked yet, or nobody's, is the
    // one the finger count has a bind for)
    const QList<KlassGestures::Bind> &binds = NiriAnim::gestures().binds;
    QString action;
    if (m_pointerSwipe || m_action == Action::Scroll) {
        action = QStringLiteral("s");
    } else if (m_action == Action::Overview) {
        action = QStringLiteral("o");
    } else if (m_action == Action::Drag) {
        action = m_dragInOverview ? QString() : QStringLiteral("w");
    } else if (m_action == Action::None) {
        action = KlassGestures::hasKindFor(binds, m_fingers, KlassGestures::Kind::ViewScroll, m_mods) ? QStringLiteral("s")
            : KlassGestures::hasKindFor(binds, m_fingers, KlassGestures::Kind::Overview, m_mods)      ? QStringLiteral("o")
                                                                                           : QString();
    }
    QString out = QStringLiteral("{\"id\":%1,\"f\":%4,\"phase\":\"%2\",\"end\":%3,\"c\":%8,\"d0\":%5,\"ptr\":%6,\"a\":\"%7\",\"ev\":[")
                      .arg(m_id)
                      .arg(QLatin1Char(phases[static_cast<int>(m_phase)]))
                      .arg(m_ended || forceEnd ? QStringLiteral("true") : QStringLiteral("false"))
                      .arg(m_fingers)
                      .arg(m_d0, 0, 'f', 3)
                      .arg(m_pointerSwipe ? QStringLiteral("true") : QStringLiteral("false"))
                      .arg(action)
                      .arg(m_dragCancelled && m_action == Action::Drag ? QStringLiteral("true") : QStringLiteral("false"));
    for (int i = 0; i < m_queue.size(); i++) {
        out += QStringLiteral("%1[%2,%3,%4]").arg(i ? QStringLiteral(",") : QString()).arg(m_queue[i].ms, 0, 'f', 3).arg(m_queue[i].dx, 0, 'f', 4).arg(m_queue[i].dy, 0, 'f', 4);
    }
    out += QStringLiteral("]}");
    return out;
}

// a swipe that begins before the script has polled the end of the one before would drop that end: the old swipe is
// kept as it is, marked ended, and poll() hands it over first, so the script always sees every swipe through to its end
void SwipeEffect::stashPrevious()
{
    if (m_phase != Phase::Idle) {
        if (m_backlog.size() >= 8) {
            m_backlog.removeFirst();
        }
        m_backlog.append(snapshot(true));
    }
}

bool SwipeEffect::natural()
{
    if (m_touchGesture) {
        return true;
    }
    return TouchpadConfig::read().natural;
}

QString SwipeEffect::poll()
{
    if (!m_backlog.isEmpty()) {
        return m_backlog.takeFirst();
    }
    const QString out = snapshot(false);
    m_queue.clear();
    if (m_ended) {
        m_phase = Phase::Idle;
        m_ended = false;
    }
    return out;
}

double SwipeEffect::nowSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool SwipeEffect::isActive() const
{
    return m_visual != Visual::Off || tileActive() || m_drag.state != DragVis::State::Off;
}

int SwipeEffect::requestedEffectChainPosition() const
{
    return 97; // before klass_motion (98) and klass_decorations (99), which then see the shifted windows
}

// the swipe locked horizontally: remember where the windows are, and where the picture is if it still settles
void SwipeEffect::lockVisual()
{
    m_d0 = 0.0;
    double s0 = 0.0;
    // where every window is painted now, relative to its frame (a picture still held or settling)
    QHash<EffectWindow *, double> painted;
    if (m_visual != Visual::Off && m_visual != Visual::Fade && m_began) {
        bool found = false;
        for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
            const double offset = windowOffset(it.key());
            painted.insert(it.key(), offset);
            if (!found && scrolls(it.key())) {
                s0 = it.value() + shift() + (m_visual == Visual::Settle ? glideValue(it.key()) : 0.0) - stripX(it.key());
                found = true;
            }
        }
    }
    m_g0.clear();
    m_catch.clear();
    m_glide.clear();
    m_seen.clear();
    for (EffectWindow *w : effects->stackingOrder()) {
        m_g0.insert(w, stripX(w));
    }
    m_s0 = s0;
    m_x0Valid = false;
    m_d0 = -s0; // the script's view starts where the picture is
    m_pos = 0.0;
    // the script's begin needs its poll first, a round trip and a layout pass, often several frames: until it arrives
    // the swipe is painted with the scroll, windows and parking that the last begin said, which rarely change between
    // two swipes (a swipe that lands on a picture still held or settling goes on with that one). Without them the
    // windows stood still and then jumped to where the fingers had got to. Not for a swipe on another output than the
    // last begin was for: those windows are not the ones that scroll now (the other monitor's flinched with every swipe)
    m_lockScreen = quintptr(effects->screenAt(effects->cursorPos().toPoint()));
    m_began = m_known && m_lockScreen == m_knownScreen;
    m_bridgeSince = m_began ? nowSeconds() : 0.0;
    // Drag first: setCatchUp compares what was painted with windowOffset(), which reads shift(), and that is the settle's
    // (still the old view, a screen width away) until the state is Drag. The windows then flew in from a whole travel away
    m_visual = Visual::Drag;
    m_visualId = m_id;
    if (m_began) {
        setCatchUp(painted);
    }
    effects->setProperty("klassSwipeVisual", true);
}

void SwipeEffect::stopVisual()
{
    m_visual = Visual::Off;
    if (m_settlingFlag) {
        m_settlingFlag = false;
        effects->setProperty("klassSwipeSettling", false);
    }
    m_g0.clear();
    m_catch.clear();
    m_glide.clear();
    m_seen.clear();
    m_began = false;
    effects->setProperty("klassSwipeVisual", false);
    effects->addRepaintFull();
}

double SwipeEffect::shift() const
{
    return shiftAt(m_frameTime);
}

// where the strip is, as a scroll position of the script's (what a window's frame x says plus the shift is what is painted):
// the same picture that paints the windows, for the overview to paint its own strip with. Asked at any time.
QVariantMap SwipeEffect::viewState()
{
    QVariantMap out;
    const bool active = m_began && (m_visual == Visual::Drag || m_visual == Visual::Held || m_visual == Visual::Settle);
    out.insert(QStringLiteral("active"), active);
    if (!active) {
        return out;
    }
    out.insert(QStringLiteral("id"), m_visualId);
    out.insert(QStringLiteral("shift"), shiftAt(nowSeconds()));
    out.insert(QStringLiteral("s0"), m_s0);
    out.insert(QStringLiteral("absolute"), m_x0Valid);
    out.insert(QStringLiteral("x0"), m_x0);
    out.insert(QStringLiteral("ids"), QStringList(m_ids.begin(), m_ids.end()));
    return out;
}

double SwipeEffect::shiftAt(double frameTime) const
{
    switch (m_visual) {
    case Visual::Drag:
        return m_s0 - m_scale * m_pos;
    case Visual::Held:
    case Visual::Fade:
        return m_sEnd;
    case Visual::Settle:
        return m_sEnd - (m_spring.value(frameTime - m_since) - m_springFrom);
    case Visual::Off:
        break;
    }
    return 0.0;
}

bool SwipeEffect::scrolls(EffectWindow *w) const
{
    const QUuid &uuid = w->internalId();
    return m_idUuids.contains(uuid)
        || (m_hasStringIds && m_ids.contains(plainId(uuid.toString())))
        || w->caption().startsWith(QLatin1String("klass-ring-"));
}

// how far the window has to be painted from its frame: where the swipe says it belongs minus where it is
double SwipeEffect::windowOffset(EffectWindow *w) const
{
    double offset = 0.0;
    const auto it = m_g0.constFind(w);
    if (it != m_g0.constEnd() && scrolls(w) && m_visual != Visual::Fade) {
        offset = it.value() + shift() + (m_visual == Visual::Settle ? glideValue(w) : 0.0) - paintedX(w);
    }
    const auto c = m_catch.constFind(w);
    if (c != m_catch.constEnd()) {
        // smoothstep: no step at its start or end, and at most 1.5 times the average speed in between
        const double p = m_catchSince < 0.0 ? 0.0 : std::clamp((m_frameTime - m_catchSince) / catchUpTime(), 0.0, 1.0);
        offset += c.value() * (1.0 - p * p * (3.0 - 2.0 * p));
    }
    return offset;
}

// each window glides from where it is painted now (painted: offset from its frame, a missing one is at its frame) to
// where windowOffset() says from now on
void SwipeEffect::setCatchUp(const QHash<EffectWindow *, double> &painted)
{
    m_catch.clear();
    // it starts with the next frame: the screen may not have been painted for a while, and the first frame after this
    // still shows the window where it was
    m_catchSince = -1.0;
    for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
        const double difference = painted.value(it.key(), 0.0) - windowOffset(it.key());
        if (std::abs(difference) >= 0.5) {
            m_catch.insert(it.key(), difference);
        }
    }
}

// a window the script parked below the screens is painted at its height in view, clipped to its output by klass_decorations
double SwipeEffect::parkLift(EffectWindow *w) const
{
    if (m_park <= 0.0 || !m_g0.contains(w) || !scrolls(w)) {
        return 0.0;
    }
    const auto screens = effects->virtualScreenGeometry();
    // (and the rows the sideways move of a parked window put it further down by)
    return w->frameGeometry().top() >= screens.y() + screens.height() ? m_park + KlassPark::parkShift(w->frameGeometry()).y() : 0.0;
}

bool SwipeEffect::command(const QString &json)
{
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    const QString m = o.value(QStringLiteral("m")).toString();
    if (m == QLatin1String("drag")) {
        // the script took the window drag (the window is a tiled one) or left it (a floating window, which the script moves)
        if (o.value(QStringLiteral("id")).toInt() != m_id || m_drag.state != DragVis::State::Carry || !m_drag.window) {
            return false;
        }
        if (!o.value(QStringLiteral("ok")).toBool() || plainId(m_drag.window->internalId().toString()) != plainId(o.value(QStringLiteral("w")).toString())) {
            m_drag = DragVis();
            return true;
        }
        m_drag.acked = true;
        effects->addRepaintFull();
        return true;
    }
    // a call about an older swipe (its end arrived after a newer swipe had begun) must not act on the newer one's picture
    if (o.contains(QStringLiteral("id")) && o.value(QStringLiteral("id")).toInt() != m_visualId) {
        return false;
    }
    if (m == QLatin1String("begin")) {
        // a flick can end before this call arrives: the picture is then held and still has to follow the release
        if (m_visual != Visual::Drag && !(m_visual == Visual::Held && (!m_began || m_bridgeSince > 0.0))) {
            return false;
        }
        // what is painted until now, with what the last begin said (nothing when there was none)
        QHash<EffectWindow *, double> painted;
        if (m_began) {
            for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
                painted.insert(it.key(), windowOffset(it.key()));
            }
        }
        m_bridgeSince = 0.0;
        m_scale = o.value(QStringLiteral("scale")).toDouble();
        m_x0Valid = o.value(QStringLiteral("x0")).isDouble();
        m_x0 = o.value(QStringLiteral("x0")).toDouble();
        m_park = o.value(QStringLiteral("park")).toDouble(0.0);
        m_ids.clear();
        m_idUuids.clear();
        m_hasStringIds = false;
        for (const QJsonValue &v : o.value(QStringLiteral("ids")).toArray()) {
            const QString raw = v.toString();
            m_ids.insert(plainId(raw));
            if (const QUuid uuid = QUuid::fromString(raw); !uuid.isNull()) {
                m_idUuids.insert(uuid);
            } else {
                m_hasStringIds = true;
            }
        }
        const bool off = qEnvironmentVariableIsSet("KLASS_SWIPE_NOVISUAL"); // for measuring what the script alone does
        m_began = !off;
        m_known = !off;
        m_knownScreen = m_lockScreen;
        if (m_visual == Visual::Held) {
            // the fingers were lifted before: the held picture is where the view is with this begin's scale
            m_sEnd = m_s0 - m_scale * m_pos;
        }
        if (m_began) {
            // a window that scrolls now and did not, or the other way round, or another scale: no jump at the hand-over
            setCatchUp(painted);
        }
        qCDebug(KLASS_SWIPE) << "begin" << m_scale << m_ids.size() << "catch-up" << m_catch.size();
        effects->addRepaintFull();
        return !off;
    }
    if (m == QLatin1String("release") && m_began && (m_visual == Visual::Held || m_visual == Visual::Drag)) {
        const double from = o.value(QStringLiteral("from")).toDouble();
        const double to = o.value(QStringLiteral("to")).toDouble();
        if (m_visual == Visual::Drag) {
            m_sEnd = shift();
        }
        markGestureRelayout();
        qCDebug(KLASS_SWIPE) << "release" << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // niri's horizontal-view-movement (a spring 1.0 / 800 / 0.0001 by default), slowed down or off like niri's clock
        // says
        // (the time factor is KWin's animation speed times niri's slowdown, like for every other animation)
        // (the fingers' release does not follow the animations-off switch or KWin's animation speed: gestureTimeFactor)
        m_spring = NiriAnim::config().horizontalViewMovement.make(from, to, o.value(QStringLiteral("v")).toDouble(), NiriAnim::gestureTimeFactor());
        m_springFrom = from;
        m_springTo = to;
        m_glide.clear();
        m_seen.clear();
        for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
            m_seen.insert(it.key(), frameStripX(it.key()));
        }
        m_since = m_frameTime = nowSeconds();
        m_visual = Visual::Settle;
        effects->addRepaintFull();
        return true;
    }
    if (m == QLatin1String("cancel")) {
        stopVisual();
        return true;
    }
    return false;
}

void SwipeEffect::prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL)
{
    m_frameTime = nowSeconds();
    const bool idle = m_visual == Visual::Off && m_drag.state == DragVis::State::Off && !tileActive()
        && m_glide.isEmpty() && m_bridgeSince <= 0.0 && m_catchSince >= 0.0;
    if (idle) {
        effects->prePaintScreen(data KLASS_PT_ARG);
        return;
    }
    if (m_drag.state != DragVis::State::Off) {
        if (!m_drag.window || (m_drag.state == DragVis::State::Release && (m_frameTime - m_drag.since) * m_speed >= m_drag.spring.duration())) {
            m_drag = DragVis();
        } else {
            data.mask |= PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
            effects->addRepaintFull();
        }
    }
    if (tileActive() && effects->activeFullScreenEffect()) {
        m_tile = Tile(); // the overview opened mid-preview
    }
    if (tileActive()) {
        const double elapsed = (m_frameTime - m_tile.since) * m_speed;
        const double springs = std::max(m_tile.spring.duration(), m_tile.lean.duration());
        const bool done = (m_tile.state == Tile::State::Commit && elapsed >= springs && m_frameTime - m_tile.since > ZoneFade + 0.05)
            || (m_tile.state == Tile::State::Cancel && elapsed >= springs) || !m_tile.window;
        if (done) {
            m_tile = Tile();
        } else {
            data.mask |= PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
            effects->addRepaintFull();
        }
    }
    for (auto it = m_glide.begin(); it != m_glide.end(); ++it) {
        if (it->since < 0.0) {
            it->since = m_frameTime;
        }
    }
    checkRelayout();
    // klass_motion animates what the layout changes besides the position (sizes, heights) once the view only settles
    const bool settling = m_visual == Visual::Settle;
    if (settling != m_settlingFlag) {
        m_settlingFlag = settling;
        effects->setProperty("klassSwipeSettling", settling);
    }
    if (m_bridgeSince > 0.0 && m_frameTime - m_bridgeSince > BridgeTimeout) {
        // the script did not take this swipe over (Plasma mode, or a swipe it does not scroll): what the last begin said
        // is not trusted any more, and the windows glide back to their places instead of staying where they were put
        m_bridgeSince = 0.0;
        m_known = false;
        if (m_began && (m_visual == Visual::Drag || m_visual == Visual::Held)) {
            QHash<EffectWindow *, double> painted;
            for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
                painted.insert(it.key(), windowOffset(it.key()));
            }
            m_sEnd = shift();
            m_visual = Visual::Fade;
            setCatchUp(painted);
        } else {
            m_began = false;
        }
        effects->addRepaintFull();
    }
    if (m_catchSince < 0.0) {
        m_catchSince = m_frameTime;
    }
    if (m_visual == Visual::Held && m_frameTime - m_since > HeldTimeout) {
        stopVisual();
    }
    if (m_visual != Visual::Off && m_began) {
        data.mask |= PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
    }
    if (m_visual != Visual::Off) {
        if (KLASS_SWIPE().isDebugEnabled()) {
            QString line;
            for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
                if (scrolls(it.key())) {
                    line += QStringLiteral(" %1=%2/%3").arg(it.key()->caption().left(8)).arg(it.key()->frameGeometry().x() + (m_began ? windowOffset(it.key()) : 0.0), 0, 'f', 0).arg(it.key()->frameGeometry().x(), 0, 'f', 0);
                }
            }
            qCDebug(KLASS_SWIPE) << "paint" << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 1000 << line;
        }
    }
    effects->prePaintScreen(data KLASS_PT_ARG);
}

void SwipeEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL)
{
    if (m_drag.state != DragVis::State::Off && dragOffset(w) != QPointF()) {
        data.setTransformed();
        data.setTranslucent();
    }
    if (tileActive() && previewOffset(w) != QPointF()) {
        data.setTransformed();
    }
    if (tileActive() && w == m_tile.window) {
        data.setTransformed();
        data.setTranslucent();
    }
    if (tileActive() && m_tile.kind == Preview::Lift && m_tile.family.contains(w)) {
        data.setTransformed(); // its dialogs lift with it
    }
    if (m_visual != Visual::Off && m_began && (windowOffset(w) != 0.0 || parkLift(w) != 0.0)) {
        data.setTransformed();
    }
    effects->prePaintWindow(view, w, data KLASS_PT_ARG);
}

// Applied in paintWindow so that blur effects, which blur in drawWindow, see where the window is painted
KLASS_PAINT_RET SwipeEffect::paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data)
{
    {
        const QPointF carried = dragOffset(w);
        data.setXTranslation(data.xTranslation() + carried.x());
        data.setYTranslation(data.yTranslation() + carried.y());
    }
    const bool preview = tileActive() && m_tile.window;
    if (preview) {
        // the windows of a preview are painted away from their place (the tile lean, the slide)
        const QPointF offset = previewOffset(w);
        data.setXTranslation(data.xTranslation() + offset.x());
        data.setYTranslation(data.yTranslation() + offset.y());
        if (m_tile.kind == Preview::Tile && w == m_tile.window) {
            drawZone(renderTarget, viewport); // under the window
        }
        if (m_tile.kind == Preview::Lift) {
            for (const QPointer<EffectWindow> &member : m_tile.family) {
                if (member == w) {
                    // a little smaller about its centre, like the window the touchpad drag carries
                    const double s = 1.0 - m_tile.liftScale * std::clamp(tileLean(), 0.0, 1.2);
                    const QRectF frame = QRectF(w->frameGeometry());
                    data.setXTranslation(data.xTranslation() + frame.width() * (1.0 - s) / 2.0);
                    data.setYTranslation(data.yTranslation() + frame.height() * (1.0 - s) / 2.0);
                    data.setXScale(data.xScale() * s);
                    data.setYScale(data.yScale() * s);
                }
            }
        }
    }
    if (m_visual != Visual::Off && m_began) {
        data.setXTranslation(data.xTranslation() + windowOffset(w));
        data.setYTranslation(data.yTranslation() - parkLift(w));
    }
    const bool result = KLASS_CALL(effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data));
    if (m_recording && m_recorded.size() < MaxRecordedFrames && m_drag.state != DragVis::State::Off && w == m_drag.window) {
        const QPointF o = dragOffset(w);
        const double v = m_drag.state == DragVis::State::Carry ? 1.0 : std::clamp(m_drag.spring.value((m_frameTime - m_drag.since) * m_speed), 0.0, 1.0);
        m_recorded << QStringLiteral("[%1,\"%2\",%3,%4,%5,%6]").arg(m_frameTime, 0, 'f', 4).arg(QLatin1Char(m_drag.state == DragVis::State::Carry ? 'd' : 'k')).arg(v, 0, 'f', 5).arg(v, 0, 'f', 5).arg(o.x(), 0, 'f', 2).arg(o.y(), 0, 'f', 2);
    }
    if (m_recording && m_recorded.size() < MaxRecordedFrames && preview && w == m_tile.window) {
        const QPointF o = previewOffset(w);
        m_recorded << QStringLiteral("[%1,\"%2\",%3,%4,%5,%6]").arg(m_frameTime, 0, 'f', 4).arg(QLatin1Char(m_tile.state == Tile::State::Drag ? 'd' : (m_tile.state == Tile::State::Commit ? 'c' : 'k'))).arg(tileValue(), 0, 'f', 5).arg(tileLean(), 0, 'f', 5).arg(o.x(), 0, 'f', 2).arg(o.y(), 0, 'f', 2);
    }
    KLASS_RET(result);
}

void SwipeEffect::postPaintScreen()
{
    if (m_recording && m_recorded.size() < MaxRecordedFrames && m_began && m_visual != Visual::Off) {
        // the columns' view (the strip's shift) of the horizontal swipe, for the tests of the release (debugVisual)
        const char phase = m_visual == Visual::Drag ? 'd' : m_visual == Visual::Settle ? 'h' : 'f';
        m_recorded << QStringLiteral("[%1,\"%2\",%3,%3,0,0]").arg(m_frameTime, 0, 'f', 4).arg(QLatin1Char(phase)).arg(shift(), 0, 'f', 3);
    }
    if (m_visual == Visual::Settle && m_frameTime - m_since >= m_spring.duration() && !glidesActive()) {
        // the script has long moved the windows to where the spring ends. Where a relayout since then has left a window
        // painted away from its frame, it glides over instead of jumping when the picture stops
        QHash<EffectWindow *, double> painted;
        bool apart = false;
        for (auto it = m_g0.cbegin(); it != m_g0.cend(); ++it) {
            const double offset = windowOffset(it.key());
            painted.insert(it.key(), offset);
            apart = apart || std::abs(offset) >= 0.5;
        }
        if (apart && m_began) {
            m_sEnd = shift();
            m_visual = Visual::Fade;
            setCatchUp(painted);
        } else {
            stopVisual();
        }
    } else if (m_visual == Visual::Fade && m_frameTime - m_catchSince >= catchUpTime()) {
        stopVisual(); // back where they are
    } else if (m_visual != Visual::Off) {
        effects->addRepaintFull();
    }
    if (tileActive() || m_drag.state != DragVis::State::Off) {
        effects->addRepaintFull(); // the preview animates until its springs are done
    }
    effects->postPaintScreen();
}

// KWin triggers a gesture's action from a queued connection, so the hits arrive after debugSwipe returned
static QHash<int, int> &probeHits()
{
    static QHash<int, int> hits;
    return hits;
}

int SwipeEffect::debugProbeHits()
{
    if (!KlassTestHooks::enabled()) {
        return 0;
    }
    int total = 0;
    for (int hit : std::as_const(probeHits())) {
        total += hit;
    }
    return total;
}

// ---- test hook: a synthetic touchpad swipe or pinch through the real spies and filters (tools/test-mode.sh)
// KWin's own gestures stand in for "a gesture that is not ours": one probe per direction (and pinch direction) at this
// finger count; they stay registered (KWin cannot drop them) and only count
void SwipeEffect::debugProbes(int fingers)
{
    static QSet<int> registered;
    const SwipeDirection directions[] = {SwipeDirection::Left, SwipeDirection::Right, SwipeDirection::Up, SwipeDirection::Down};
    for (int d = 0; d < 4; d++) {
        const int key = fingers * 10 + d;
        if (!registered.contains(key)) {
            registered.insert(key);
            auto *probe = new QAction;
            connect(probe, &QAction::triggered, probe, [key] { probeHits()[key]++; });
            input()->registerTouchpadSwipeShortcut(directions[d], fingers, probe);
        }
    }
    const PinchDirection pinches[] = {PinchDirection::Expanding, PinchDirection::Contracting};
    for (int d = 0; d < 2; d++) {
        const int key = fingers * 10 + 4 + d;
        if (!registered.contains(key)) {
            registered.insert(key);
            auto *probe = new QAction;
            connect(probe, &QAction::triggered, probe, [key] { probeHits()[key]++; });
            input()->registerTouchpadPinchShortcut(pinches[d], fingers, probe);
        }
    }
}

void SwipeEffect::debugEvent(bool pinch, const QString &phase, int fingers, const QString &value, std::chrono::microseconds time)
{
    if (phase == QLatin1String("begin")) {
        if (pinch) {
            PointerPinchGestureBeginEvent begin{.fingerCount = fingers, .time = time};
            input()->processSpies(&InputEventSpy::pinchGestureBegin, &begin);
            input()->processFilters(&InputEventFilter::pinchGestureBegin, &begin);
        } else {
            PointerSwipeGestureBeginEvent begin{.fingerCount = fingers, .time = time};
            input()->processSpies(&InputEventSpy::swipeGestureBegin, &begin);
            input()->processFilters(&InputEventFilter::swipeGestureBegin, &begin);
        }
    } else if (phase == QLatin1String("update")) {
        if (pinch) {
            PointerPinchGestureUpdateEvent update{.scale = value.toDouble(), .angleDelta = 0.0, .delta = QPointF(), .time = time};
            input()->processSpies(&InputEventSpy::pinchGestureUpdate, &update);
            input()->processFilters(&InputEventFilter::pinchGestureUpdate, &update);
        } else {
            const QStringList xy = value.split(QLatin1Char(','));
            PointerSwipeGestureUpdateEvent update{.delta = QPointF(xy.value(0).toDouble(), xy.value(1).toDouble()), .time = time};
            input()->processSpies(&InputEventSpy::swipeGestureUpdate, &update);
            input()->processFilters(&InputEventFilter::swipeGestureUpdate, &update);
        }
    } else if (phase == QLatin1String("cancel")) {
        if (pinch) {
            PointerPinchGestureCancelEvent cancel{.time = time};
            input()->processSpies(&InputEventSpy::pinchGestureCancelled, &cancel);
            input()->processFilters(&InputEventFilter::pinchGestureCancelled, &cancel);
        } else {
            PointerSwipeGestureCancelEvent cancel{.time = time};
            input()->processSpies(&InputEventSpy::swipeGestureCancelled, &cancel);
            input()->processFilters(&InputEventFilter::swipeGestureCancelled, &cancel);
        }
        m_modsOverride.reset();
    } else {
        if (pinch) {
            PointerPinchGestureEndEvent end{.time = time};
            input()->processSpies(&InputEventSpy::pinchGestureEnd, &end);
            input()->processFilters(&InputEventFilter::pinchGestureEnd, &end);
        } else {
            PointerSwipeGestureEndEvent end{.time = time};
            input()->processSpies(&InputEventSpy::swipeGestureEnd, &end);
            input()->processFilters(&InputEventFilter::swipeGestureEnd, &end);
        }
        m_modsOverride.reset();
    }
}

QString SwipeEffect::debugReport(const QString &before)
{
    QJsonObject out;
    // the swipe as the script's poll() would have seen it (before its end), the discrete actions that ran, which events
    // the filter consumed, what the release decided
    out[QStringLiteral("poll")] = QJsonDocument::fromJson(before.toUtf8()).object();
    out[QStringLiteral("fired")] = QJsonArray::fromStringList(m_dbgFired);
    QJsonArray consumed;
    for (bool c : std::as_const(m_dbgConsumed)) {
        consumed.append(c);
    }
    out[QStringLiteral("consumed")] = consumed;
    out[QStringLiteral("decision")] = m_dbgDecision;
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

// spec: "dx,dy[@ms];...;end" (a pinch: "scale[@ms];...;end"), or ";cancel". The events are stamped 16 ms apart unless @ms
// says otherwise (the speed of the fingers matters to a release)
QString SwipeEffect::debugRun(bool pinch, int fingers, const QString &spec, int modifiers)
{
    // a whole synthetic gesture is its own touch: the one before it does not swallow it (the gest hooks keep the real rule)
    QCoreApplication::instance()->setProperty("klassGestureEndMs", QVariant());
    debugProbes(fingers);
    probeHits().clear();
    m_dbgFired.clear();
    m_dbgConsumed.clear();
    m_dbgDecision.clear();
    m_modsOverride = Qt::KeyboardModifiers(modifiers);
    auto now = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()); };
    std::chrono::microseconds time = now();
    debugEvent(pinch, QStringLiteral("begin"), fingers, QString(), time);
    bool cancelled = false;
    QString before;
    for (const QString &part : spec.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        if (part == QLatin1String("end") || part == QLatin1String("cancel")) {
            cancelled = part == QLatin1String("cancel");
            continue;
        }
        QString value = part;
        int ms = 16;
        const int at = part.indexOf(QLatin1Char('@'));
        if (at >= 0) {
            value = part.left(at);
            ms = part.mid(at + 1).toInt();
        }
        time += std::chrono::milliseconds(ms);
        debugEvent(pinch, QStringLiteral("update"), fingers, value, time);
    }
    before = snapshot(false);
    time += std::chrono::milliseconds(16);
    debugEvent(pinch, cancelled ? QStringLiteral("cancel") : QStringLiteral("end"), fingers, QString(), time);
    return debugReport(before);
}

QString SwipeEffect::debugSwipe(int fingers, const QString &spec, int modifiers)
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    return debugRun(false, fingers, spec, modifiers);
}

QString SwipeEffect::debugPinch(int fingers, const QString &spec, int modifiers)
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    return debugRun(true, fingers, spec, modifiers);
}

// one event at a time, stamped now: lets the compositor paint frames in between (the smoothness checks)
QString SwipeEffect::debugGesture(const QString &kind, const QString &phase, int fingers, const QString &value, int modifiers)
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    const bool pinch = kind == QLatin1String("pinch");
    if (phase == QLatin1String("begin")) {
        debugProbes(fingers);
        probeHits().clear();
        m_dbgFired.clear();
        m_dbgConsumed.clear();
        m_dbgDecision.clear();
        m_modsOverride = Qt::KeyboardModifiers(modifiers);
    }
    debugEvent(pinch, phase, fingers, value, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()));
    return debugReport(QString());
}

void SwipeEffect::debugKey(int key, bool pressed, int modifiers, int keysym, const QString &text)
{
    if (!KlassTestHooks::enabled()) {
        return;
    }
    static quint32 scan = 0;
    static QHash<int, quint32> down;
    if (pressed) {
        down[key] = ++scan + 200;
    }
    KeyboardKeyEvent event{};
    event.state = pressed ? KeyboardKeyState::Pressed : KeyboardKeyState::Released;
    event.key = Qt::Key(key);
    event.nativeScanCode = down.value(key, 199);
    event.nativeVirtualKey = keysym ? keysym : key;
    event.text = text;
    event.modifiers = Qt::KeyboardModifiers(modifiers);
    event.modifiersRelevantForGlobalShortcuts = Qt::KeyboardModifiers(modifiers);
    event.timestamp = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch());
    input()->processSpies(&InputEventSpy::keyboardKey, &event);
    input()->processFilters(&InputEventFilter::keyboardKey, &event);
}

QString SwipeEffect::debugVisual(bool start)
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    if (start) {
        m_recording = true;
        m_recorded.clear();
        return QStringLiteral("[]");
    }
    m_recording = false;
    const QString out = QLatin1Char('[') + m_recorded.join(QLatin1Char(',')) + QLatin1Char(']');
    m_recorded.clear();
    return out;
}

QString SwipeEffect::debugLive()
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    QJsonObject out;
    out[QStringLiteral("on")] = m_live.on;
    out[QStringLiteral("p")] = m_live.p;
    out[QStringLiteral("tile")] = m_tile.state != Tile::State::Off;
    out[QStringLiteral("kind")] = m_live.preview == Preview::Close ? QStringLiteral("close") : m_live.preview == Preview::Tile ? QStringLiteral("tile") : m_live.preview == Preview::Slide ? QStringLiteral("slide") : m_live.preview == Preview::Lift ? QStringLiteral("lift") : QStringLiteral("none");
    out[QStringLiteral("decision")] = m_dbgDecision;
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

} // namespace KWin

namespace KWin
{

QPointF SwipeEffect::touchCentroid() const
{
    QPointF sum;
    for (const QPointF &p : m_touchPoints) {
        sum += p;
    }
    return m_touchPoints.isEmpty() ? sum : sum / m_touchPoints.size();
}

// a finger count some bind of ours would take, with the modifiers held now
bool SwipeEffect::fingersBound(int fingers)
{
    const QList<KlassGestures::Bind> &binds = NiriAnim::gestures().binds;
    m_mods = currentMods();
    return KlassGestures::hasKind(binds, fingers, KlassGestures::Kind::ViewScroll)
        || KlassGestures::hasKind(binds, fingers, KlassGestures::Kind::Overview)
        || KlassGestures::hasKind(binds, fingers, KlassGestures::Kind::DesktopSwitch)
        || KlassGestures::hasKind(binds, fingers, KlassGestures::Kind::WindowDrag)
        || KlassGestures::hasDiscrete(binds, fingers, m_mods);
}

// kind: 0 begin, 1 update, 2 end, 3 cancel; the same events libinput's swipe gives, through KWin's own chain
void SwipeEffect::touchSwipe(int kind, const QPointF &delta, std::chrono::microseconds time, int fingers)
{
    switch (kind) {
    case 0: {
        PointerSwipeGestureBeginEvent begin{.fingerCount = fingers, .time = time};
        input()->processSpies(&InputEventSpy::swipeGestureBegin, &begin);
        input()->processFilters(&InputEventFilter::swipeGestureBegin, &begin);
        break;
    }
    case 1: {
        PointerSwipeGestureUpdateEvent update{.delta = delta, .time = time};
        input()->processSpies(&InputEventSpy::swipeGestureUpdate, &update);
        input()->processFilters(&InputEventFilter::swipeGestureUpdate, &update);
        break;
    }
    case 2: {
        PointerSwipeGestureEndEvent end{.time = time};
        input()->processSpies(&InputEventSpy::swipeGestureEnd, &end);
        input()->processFilters(&InputEventFilter::swipeGestureEnd, &end);
        break;
    }
    default: {
        PointerSwipeGestureCancelEvent cancel{.time = time};
        input()->processSpies(&InputEventSpy::swipeGestureCancelled, &cancel);
        input()->processFilters(&InputEventFilter::swipeGestureCancelled, &cancel);
        break;
    }
    }
}

bool SwipeEffect::touchDown(qint32 id, const QPointF &pos, std::chrono::microseconds time)
{
    if (m_touch == Touch::Swiping || m_touch == Touch::Drained) {
        m_touchPoints.insert(id, pos); // a late finger belongs to the gesture: nobody else gets it
        return true;
    }
    if (!m_touchPoints.isEmpty() && time - m_touchLastDown > std::chrono::seconds(10)) {
        m_touchPoints.clear(); // an up that another filter ate left a ghost behind
        m_touchDownPos.clear();
    }
    if (m_touchPoints.isEmpty()) {
        m_touchDownPos.clear();
        m_touchAllowed = true; // fingers have to land together: one that comes late is a pinch or a tap for the window
    } else if (time - m_touchLastDown > std::chrono::milliseconds(400)) {
        m_touchAllowed = false;
    }
    m_touchLastDown = time;
    m_touchPoints.insert(id, pos);
    m_touchDownPos.insert(id, pos);
    m_touch = Touch::Counting;
    return false;
}

bool SwipeEffect::touchMotion(qint32 id, const QPointF &pos, std::chrono::microseconds time)
{
    if (!m_touchPoints.contains(id)) {
        return false;
    }
    if (m_touch == Touch::Counting) {
        m_touchPoints[id] = pos;
        const int fingers = m_touchPoints.size();
        if (!m_touchAllowed || fingers < 3 || fingers > 5) {
            return false;
        }
        if (!PointerGrab::touchscreenGestures() || !fingersBound(fingers)) {
            m_touchAllowed = false;
            return false;
        }
        // a few mm of travel first: a tap, a rest or jitter stays with the window
        QPointF down;
        for (const QPointF &p : std::as_const(m_touchDownPos)) {
            down += p;
        }
        down /= std::max<qsizetype>(1, m_touchDownPos.size());
        const QPointF away = touchCentroid() - down;
        if (std::hypot(away.x(), away.y()) < 24.0) {
            return false;
        }
        // the windows that got the first fingers are told they ended; nothing after this reaches them
        if (input()->touch()) {
            m_touchCancelling = true;
            input()->touch()->cancel();
            m_touchCancelling = false;
        }
        m_touch = Touch::Swiping;
        m_touchLast = touchCentroid();
        QMetaObject::invokeMethod(this, [this, time, fingers] {
            m_touchSending = true;
            touchSwipe(0, QPointF(), time, fingers);
            m_touchSending = false;
        }, Qt::QueuedConnection);
        return true;
    }
    if (m_touch == Touch::Swiping) {
        m_touchPoints[id] = pos;
        const QPointF centre = touchCentroid();
        const QPointF delta = centre - m_touchLast;
        m_touchLast = centre;
        if (!delta.isNull()) {
            QMetaObject::invokeMethod(this, [this, delta, time] { touchSwipe(1, delta, time); }, Qt::QueuedConnection);
        }
        return true;
    }
    m_touchPoints[id] = pos;
    return m_touch == Touch::Drained;
}

bool SwipeEffect::touchUp(qint32 id, std::chrono::microseconds time)
{
    m_touchPoints.remove(id);
    if (m_touch == Touch::Swiping) {
        // the first finger up ends the swipe (libinput does the same when the count changes); the rest is eaten
        QMetaObject::invokeMethod(this, [this, time] { touchSwipe(2, QPointF(), time); }, Qt::QueuedConnection);
        m_touch = m_touchPoints.isEmpty() ? Touch::Idle : Touch::Drained;
        return true;
    }
    if (m_touch == Touch::Drained) {
        if (m_touchPoints.isEmpty()) {
            m_touch = Touch::Idle;
        }
        return true;
    }
    if (m_touchPoints.isEmpty()) {
        m_touch = Touch::Idle;
    }
    return false;
}

bool SwipeEffect::touchCancel(std::chrono::microseconds time)
{
    if (m_touchCancelling) {
        return false; // our own cancel for the windows: the fingers stay ours
    }
    const bool swiping = m_touch == Touch::Swiping;
    if (swiping) {
        QMetaObject::invokeMethod(this, [this, time] { touchSwipe(3, QPointF(), time); }, Qt::QueuedConnection);
    }
    m_touchPoints.clear();
    m_touchDownPos.clear();
    m_touch = Touch::Idle;
    return swiping;
}

} // namespace KWin
