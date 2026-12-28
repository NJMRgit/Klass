/*
    Klass touchpad swipe. License: GPL-3.0-or-later.

    KWin hands scripts a swipe only as `progress`, capped at 200 units of finger travel and split per direction.
    This effect spies on the input events instead (InputEventSpy sees every event, uncapped, and does not
    consume it) and keeps the niri state machine: three fingers (horizontal travel) or four (vertical travel, the overview), the axis is chosen once the travel
    reaches 16 units (copied from GNOME Shell by niri), and from then on every horizontal delta is queued.
    The Klass script polls `poll()` over D-Bus (scripts cannot receive calls) and drives the view itself, but that
    takes a round trip and a layout pass per poll, so the effect also paints the windows where the fingers put
    them, every frame, by shifting each tiled window from where the script has put it to where the swipe says it
    belongs (the shift drops to zero as the script catches up). The script tells the effect the scroll per unit
    of travel and which windows scroll (`command` begin), and how the release settles (`command` release); the
    effect then runs the settle spring itself, while the script has already moved the windows to where it ends.
*/
#pragma once
#include "KwinCompat.h"

#include "effect/effect.h"
#include "input_event_spy.h"
#include "input.h"
#include "../common/NiriSwipe.h"
#include "../common/GestureBinds.h"

#include "../common/AnimConfig.h"
#include "../common/NiriAnim.h"
#include "../config/KlassTestHooks.h"
#include <QPair>
#include <QColor>
#include <functional>

#include <QDBusConnection>
#include <QAction>
#include <optional>
#include <QHash>
#include <QList>
#include <QSet>
#include <chrono>
#include <memory>
#include <QPointer>
#include <QPointF>
#include <QString>
#include <QVariantMap>
#include <QStringList>
#include <QUuid>

namespace KWin
{

class SwipeEffect : public Effect, public InputEventSpy
{
    Q_OBJECT
public:
    SwipeEffect();
    ~SwipeEffect() override;

    static bool supported();

    void reconfigure(ReconfigureFlags flags) override;
    void animSettingsChanged();
    Q_INVOKABLE bool isActive() const override;
    int requestedEffectChainPosition() const override;
    void prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL) override;
    void prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL) override;
    KLASS_PAINT_RET paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data) override;
    void postPaintScreen() override;

    void swipeGestureBegin(PointerSwipeGestureBeginEvent *event) override;
    void swipeGestureUpdate(PointerSwipeGestureUpdateEvent *event) override;
    void swipeGestureEnd(PointerSwipeGestureEndEvent *event) override;
    void swipeGestureCancelled(PointerSwipeGestureCancelEvent *event) override;
    void pinchGestureBegin(PointerPinchGestureBeginEvent *event) override;
    void pinchGestureUpdate(PointerPinchGestureUpdateEvent *event) override;
    void pinchGestureEnd(PointerPinchGestureEndEvent *event) override;
    void pinchGestureCancelled(PointerPinchGestureCancelEvent *event) override;

    // the filter that holds back and consumes the swipes of discrete binds (see GestureFilter in the .cpp)
    bool filterSwipe(int kind, const QPointF &delta, std::chrono::microseconds time, int fingers);
    // the same for a pinch: kind 0 begin, 1 update, 2 end, 3 cancelled
    bool filterPinch(int kind, double scale, double angle, const QPointF &delta, std::chrono::microseconds time, int fingers);

    // niri's Mod+middle drag (see ../common/PointerGrab.h): a horizontal drag scrolls the view like the 3-finger swipe, 1:1
    void pointerButton(PointerButtonEvent *event) override;
    void pointerMotion(PointerMotionEvent *event) override;
    bool consumesPointerButton(PointerButtonEvent *event);
    // keyboard modifiers and the held mouse buttons that some gesture bind uses as a modifier
    Qt::KeyboardModifiers currentMods() const;

public Q_SLOTS:
    // tools/test-mode.sh: the animation setting this effect has loaded (a kwinrc key such as animWindowOpen), and its time factor
    Q_SCRIPTABLE QString debugAnim(const QString &key) { return KlassTestHooks::enabled() ? NiriAnim::debugAnim(key) : QString(); }
    Q_SCRIPTABLE double debugTimeFactor() { return KlassTestHooks::enabled() ? NiriAnim::timeFactor() : 0.0; }
    // {"id":<swipe number>,"f":<fingers>,"phase":"i|p|h|v","end":<bool>,"ev":[[ms, dx or dy], ...]}; drains the queue.
    // i idle (no 3-finger swipe), p pending (axis not chosen yet), h horizontal, v vertical.
    Q_SCRIPTABLE QString poll();
    // whether a touchpad has natural scrolling on; the script flips its own desktop-switch swipe (desktops in a row) with it
    Q_SCRIPTABLE bool natural();
    // {"m":"begin","scale":<scroll px per unit of travel, signed>,"ids":[<window ids that scroll>]}
    // {"m":"release","from":F,"to":T,"v":V} (scroll positions in px, V in px/s) or {"m":"cancel"}
    Q_SCRIPTABLE bool command(const QString &json);
    // {active, id, shift, s0, absolute, x0, ids}: the picture's place for klass_overview (see the .cpp)
    Q_INVOKABLE QVariantMap viewState();
    // klass_desktop_switch asks: is this window carried by the fingers (then it is not slid with the desktop switch, it stays under them)
    Q_INVOKABLE bool carries(QObject *window) const;
    // test hook (like klass_decorations' debugWheel): runs a synthetic touchpad swipe through the spies and the input
    // filters. spec: "dx,dy;dx,dy;...;end" (or ";cancel"). Four probe gestures (KWin's own, one per direction) are
    // registered for the finger count; the JSON says which bind the swipe took, what ran, which events the filter
    // consumed.
    Q_SCRIPTABLE QString debugSwipe(int fingers, const QString &spec, int modifiers = 0);
    // how many of KWin's own gestures (probes, one per direction) saw the swipes since the last debugSwipe; they arrive a
    // moment after it returns
    Q_SCRIPTABLE int debugProbeHits();
    // the same one step at a time, so that frames are painted in between (the smoothness checks): kind "swipe" or "pinch";
    // step: "dx,dy" or the pinch's scale; phase "begin", "update", "end" or "cancel"
    // a synthetic key press or release (Qt::Key, down or up, the modifiers held) through the real filter chain, for the tests of
    // Meta alone and the overview; modifiers are what KWin calls "relevant for global shortcuts"
    Q_SCRIPTABLE void debugKey(int key, bool pressed, int modifiers = 0, int keysym = 0, const QString &text = QString());
    Q_SCRIPTABLE QString debugGesture(const QString &kind, const QString &phase, int fingers, const QString &value, int modifiers = 0);
    // the live preview as JSON: {live, preview, p, v, fired}
    Q_SCRIPTABLE QString debugLive();
    // the visual preview (tile, slide, lift) of the active window, one entry per frame: [time, phase, value, lean, dx, dy]; start clears and starts recording
    Q_SCRIPTABLE QString debugVisual(bool start);
    Q_SCRIPTABLE QString debugPinch(int fingers, const QString &spec, int modifiers = 0);

private:
    void debugProbes(int fingers);
    void debugEvent(bool pinch, const QString &phase, int fingers, const QString &value, std::chrono::microseconds time);
    QString debugReport(const QString &before);
    QString debugRun(bool pinch, int fingers, const QString &spec, int modifiers);
    // ---- cancellable discrete actions: a gesture with a discrete bind drives a live preview with progress p (1 is the
    // threshold, where letting go commits); letting go earlier, or against the direction, springs back and nothing runs
    enum class Preview { None, Close, Tile, Slide, Lift };
    struct Live
    {
        bool on = false;
        bool pinch = false;
        Preview preview = Preview::None;
        double p = 0.0;
        QList<QPair<double, double>> samples; // (seconds, p) of the last 100 ms
        QPointer<EffectWindow> window;
    } m_live;
    static void markGestureRelayout();
    void liveStart(const KlassGestures::Bind &bind);
    void liveUpdate(double p, std::chrono::microseconds time);
    void liveEnd(bool cancelled, std::chrono::microseconds time);
    double liveVelocity(std::chrono::microseconds releaseTime) const; // progress per second at release
    static double closeVisual(double p, double *slope = nullptr);
    QObject *motion() const;
    // the visual previews: the tile zone (the window leans toward it), a slide (focus and column-move: the view or the
    // columns follow the fingers up to one step), a lift (the window is painted a little smaller). The window close preview is klass_motion's.
    struct Tile
    {
        enum class State { Off, Drag, Commit, Cancel } state = State::Off;
        Preview kind = Preview::Tile;
        QString action;
        double liftScale = 0.035;                 // Lift: how much smaller the window is painted at 1 (see LiftScale, HintScale)
        QPointer<EffectWindow> window;
        QList<QPointer<EffectWindow>> family;     // the window and its dialogs
        QHash<EffectWindow *, QPointF> offsets;   // Slide: where each window is painted when the preview is at 1
        double value = 0.0;     // painted progress (Drag: p with a rubber band beyond 1)
        NiriAnim::Spring spring; // Commit, Cancel: the zone's size
        NiriAnim::Spring lean;   // Commit, Cancel: how far the windows are still off their place
        const NiriAnim::Spec *spec = nullptr; // the user's animation the springs are made from
        double since = 0.0;
    } m_tile;
    void slideOffsets(EffectWindow *active, bool right, bool moveColumn);
    void placeOffsets(EffectWindow *active, const QString &action);
    void invokeShortcut(const QString &name, bool pointer = false);
    QString m_hintShown; // the insert hint the script shows for a directional preview (its internal action's name)
    // ---- window-drag: the focused window follows the fingers (the script moves the insert hint and drops it on release)
    struct DragVis
    {
        enum class State { Off, Carry, Release } state = State::Off;
        QPointer<EffectWindow> window;
        QList<QPointer<EffectWindow>> family;
        QPointF anchor;        // the window's top-left when the drag began
        QPointF pos;           // the fingers' travel, in pixels
        bool acked = false;    // the script took the drag (a tiled window): only then is it painted
        QPointF releaseOffset; // where it was painted off its place at the release
        NiriAnim::Spring spring;
        double since = 0.0;
    } m_drag;
    bool m_dragCancelled = false;
    bool m_dragInOverview = false; // the drag of this swipe belongs to klass_overview (a virtual pointer carries a tile)
    void overviewTouch(const char *phase, const QPointF &delta);
    void startDrag();
    void releaseDrag(bool cancelled);
    QPointF dragOffset(EffectWindow *w) const;
    QPointF previewOffset(EffectWindow *w) const;
    double tileValue() const;
    double tileLean() const;
    QColor m_accent;
    double m_radius = 0.0;
    double m_speed = 1.0; // the animations' clock rate (1 / time factor)
    
    QString m_dbgDecision;
    QStringList m_recorded;
    bool m_recording = false;
    double tileFade() const;
    bool tileActive() const { return m_tile.state != Tile::State::Off; }
    void drawZone(const RenderTarget &renderTarget, const RenderViewport &viewport);
    void drawRounded(const QRectF &device, double radius, double inset, double alpha);
    void drawAccent(const RenderTarget &renderTarget, const RenderViewport &viewport, const std::function<void()> &draw);
    // a pinch: progress from the scale (see KlassGestures::pinchProgress)
    enum class PinchPhase { Idle, Pending, Locked, Unbound };
    PinchPhase m_pinchPhase = PinchPhase::Idle;
    int m_pinchFingers = 0;
    std::optional<KlassGestures::Bind> m_pinchBind;
    double m_pinchScale = 1.0;
    enum class Phase { Idle, Pending, Horizontal, Vertical };
    // what the locked swipe does: the polled continuous ones (the script drives them), a discrete bind (this effect runs
    // it), or nothing of ours (KWin's own gesture, or the desktop switch effect's)
    enum class Action { None, Scroll, Overview, Discrete, Drag };
    void lockAction(bool horizontal, bool positive);
    void discreteStep(std::chrono::microseconds time);
    std::optional<Qt::KeyboardModifiers> m_modsOverride; // the test hook's modifiers
    void runDiscrete(const QString &action);
    void replayHeld();
    Action m_action = Action::None;
    Qt::KeyboardModifiers m_mods;
    std::optional<KlassGestures::Bind> m_bind;
    double m_travel = 0.0;   // discrete: travel along the bind's direction since the swipe began
    double m_nextAt = 0.0;   // discrete: the travel that runs it next
    double m_dirSign = 1.0;
    bool m_axisH = true;
    // the filter: a swipe of a finger count with a discrete bind is held back until its axis is known
    enum class Hold { None, Holding, Consuming, Passing };
    Hold m_hold = Hold::None;
    struct Held { QPointF delta; std::chrono::microseconds time; };
    QList<Held> m_held;
    int m_heldFingers = 0;
    std::chrono::microseconds m_heldTime{0};
    bool m_replaying = false;
    bool m_swipeSwallowed = false; // the swipe that is running is the rest of a touch that just ended one of ours: consumed, nothing runs
    bool m_pinchSwallowed = false;
    struct HeldPinch { double scale; double angle; QPointF delta; std::chrono::microseconds time; };
    QList<HeldPinch> m_heldPinch;
    Hold m_pinchHold = Hold::None;
    void replayHeldPinch();
    class GestureFilter;
    std::unique_ptr<GestureFilter> m_gestureFilter;
    // debug record of the last swipe
    QStringList m_dbgFired;
    QList<bool> m_dbgConsumed;
    int m_dbgEvents = 0;
    struct Sample { double ms; double dx; double dy = 0.0; };
    void finish(std::chrono::microseconds time, bool cancelled = false);
    QString snapshot(bool forceEnd) const;
    void stashPrevious();
    QStringList m_backlog; // ended swipes the script has not been told about yet
    int m_visualId = 0;    // the swipe the picture belongs to
    void performClick();

    // what is painted: every scrolling window at its frame x when the swipe locked + shift()
    // Fade: the script did not take the swipe, the windows glide back to their frames
    enum class Visual { Off, Drag, Held, Settle, Fade };
    // a relayout while the view settles (a window closed, opened or moved): every window keeps gliding where the settle was
    // taking it and eases over to where the new layout puts it, instead of jumping there when the settle ends
    struct Glide { double from = 0; double v0 = 0; double to = 0; double since = -1; }; // v0: px per second at the start
    void checkRelayout();
    QHash<EffectWindow *, double> m_seen; // each scrolling window's frame x as last looked at, while the view settles
    double glideValue(EffectWindow *w) const;
    double glideVelocity(EffectWindow *w) const;
    bool glidesActive() const;
    QHash<EffectWindow *, Glide> m_glide;
    double m_springTo = 0;
    bool m_settlingFlag = false;
    void lockVisual();
    void stopVisual();
    double shift() const;
    double shiftAt(double frameTime) const;
    bool m_x0Valid = false;
    double m_x0 = 0.0; // the script's scroll at the swipe's start (its begin says)
    double windowOffset(EffectWindow *w) const;
    void setCatchUp(const QHash<EffectWindow *, double> &painted);
    double parkLift(EffectWindow *w) const;
    bool scrolls(EffectWindow *w) const;
    static double nowSeconds();

    Visual m_visual = Visual::Off;
    QHash<EffectWindow *, double> m_g0; // frame x of every window when the swipe locked
    QSet<QString> m_ids;
    QSet<QUuid> m_idUuids; // the UUID window ids of m_ids, checked without allocating strings per window
    bool m_hasStringIds = false; // m_ids has an entry that did not parse as a UUID
    bool m_began = false; // the swipe is painted: the script's begin arrived, or the last one's is used until it does
    bool m_known = false; // a begin arrived since the effect was loaded, and the script took every swipe since
    quintptr m_lockScreen = 0;  // the output under the pointer when the swipe locked
    quintptr m_knownScreen = 0; // the one the last begin was for: a swipe on another output has other windows, nothing to bridge with
    QHash<EffectWindow *, double> m_catch; // how far each window is still painted from windowOffset's place, fading out
    double m_catchSince = 0.0;
    double m_bridgeSince = 0.0; // a new swipe locked on a painted picture and waits for the script's begin since then
    double m_scale = 0.0;
    double m_park = 0.0; // how far below its place the script parks a window out of view (0: none)
    double m_pos = 0.0; // travel since the lock
    double m_s0 = 0.0;  // the shift when the swipe locked (a swipe that lands on a settling view)
    double m_sEnd = 0.0;
    double m_since = 0.0; // start of the Held / Settle state
    double m_frameTime = 0.0;
    NiriAnim::Anim m_spring;
    KConfigWatcher::Ptr m_animWatch; // niri's `animations` block (kwinrc [Script-klass])
    double m_springFrom = 0.0;
    double m_d0 = 0.0; // reported to the script with the first events

    bool m_pointer = false;  // the swipe is a Mod+middle drag of the pointer, not fingers on the touchpad
    bool m_pointerSwipe = false; // the swipe that poll() reports is one
    // mouse buttons as gesture modifiers: the press of one is held back until it is known what it was for (a swipe began
    // while it was down: neither press nor release go on; none did: both are replayed as a plain click on release)
    Qt::MouseButtons m_buttonsDown;
    Qt::MouseButton m_heldButton = Qt::NoButton;
    quint32 m_heldNative = 0;
    std::chrono::microseconds m_heldPressTime{0};
    QPointer<InputDevice> m_heldDevice;
    bool m_heldUsed = false;
    bool m_replayingButton = false;
    bool m_consume = false;  // the middle button's press went to the drag, so its release does too
    class PointerFilter;
    std::unique_ptr<PointerFilter> m_filter;
    // touchscreen: three or more fingers that land together and move become a swipe, fed to the same pipeline as a touchpad's
    class TouchFilter;
    std::unique_ptr<TouchFilter> m_touchFilter;
    bool touchDown(qint32 id, const QPointF &pos, std::chrono::microseconds time);
    bool touchMotion(qint32 id, const QPointF &pos, std::chrono::microseconds time);
    bool touchUp(qint32 id, std::chrono::microseconds time);
    bool touchCancel(std::chrono::microseconds time);
    bool fingersBound(int fingers);
    void touchSwipe(int kind, const QPointF &delta, std::chrono::microseconds time, int fingers = 0);
    QPointF touchCentroid() const;
    enum class Touch { Idle, Counting, Swiping, Drained };
    Touch m_touch = Touch::Idle;
    QHash<qint32, QPointF> m_touchPoints;
    QHash<qint32, QPointF> m_touchDownPos;
    bool m_touchCancelling = false; // our own touch cancel is running
    bool m_touchSending = false;    // the swipe begin we send is running
    QPointF m_touchLast;
    std::chrono::microseconds m_touchLastDown{0};
    bool m_touchAllowed = false;
    bool m_touchGesture = false; // the swipe that is running (or ran last) came from the touchscreen

    Phase m_phase = Phase::Idle;
    int m_fingers = 3;
    QPointF m_cumulative;
    bool m_natural = false;
    int m_id = 0;
    bool m_ended = false;
    QList<Sample> m_queue;
};

} // namespace KWin
