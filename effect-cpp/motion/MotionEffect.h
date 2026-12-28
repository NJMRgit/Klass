/*
    Klass motion: niri's window animations for KWin. Windows that Klass moves and resizes follow niri's
    window-movement / window-resize springs, new windows open and closing windows close with niri's
    window-open / window-close animations, and a resized window's live contents scale with it on the
    resize spring (no old-picture cross-fade snapshot, which showed double-image ghosting).
    License: GPL-3.0-or-later; the maths is niri's (see NiriAnim.h).
*/

#pragma once
#include "KwinCompat.h"

#include <chrono>
#include <memory>
#include <optional>
#include <effect/effect.h>
#include <effect/effectwindow.h>
#include <effect/offscreeneffect.h>
#include <opengl/glframebuffer.h>
#include <opengl/gltexture.h>
#include <scene/item.h>

#include <QHash>
#include <QString>
#include <QPointF>
#include <QSizeF>

#include "AnimConfig.h"
#include "NiriAnim.h"
#include "../config/KlassTestHooks.h"
#include <QStringList>
#include <QList>

namespace KlassMotion
{

struct WindowState
{
    // move: the window is painted at its real place plus from * spring(1 -> 0), per axis
    QPointF moveFrom;
    NiriAnim::Anim moveAnim, resizeAnim, openAnim, closeAnim; // made when each one started: a settings change does not jump a running one
    // Enhanced motion: per-axis animations built from the user's configured
    // spring/easing specs. move: offset multiplier 1 -> 0 on each axis;
    // resize: progress 0 -> 1.  The leading arc axis simply runs faster via
    // its time factor, so damping and springiness stay intact.
    bool axisMove = false;
    bool axisResize = false;
    NiriAnim::Anim moveAxisX, moveAxisY;
    NiriAnim::Anim resizeAxisX, resizeAxisY;
    bool hasLastMove = false;
    QPointF lastMoveDelta;
    bool viewMove = false; // a pure horizontal move: niri's horizontal-view-movement, not window-movement
    double moveStart = 0; // seconds on the effect's clock
    bool moving = false;
    double moveSpeed = 1.0;       // the clock rate of the move now running (the effect's, or the gestures' when a gesture caused it)
    bool moveGesture = false;     // the move runs on the gestures' clock: the animations-off switch does not touch it
    double parkLift = 0; // a column sliding out of view into the parking place is painted this much higher until the slide ends
    double parkShiftX = 0; // and this much further right: the script also parks it sideways, below its own output (KlassPark.h)

    // resize: the painted size goes from sizeFrom to the real size with spring(0 -> 1)
    QSizeF sizeFrom;
    double resizeStart = 0;
    bool resizing = false;
    double resizeSpeed = 1.0;    // the clock rate of the resize now running (independent of a move on the same window)
    bool resizeGesture = false;  // the resize runs on the gestures' clock
    double userResizeEnd = -1;   // when an interactive resize this window took part in ended
    bool resizeTouched = false;  // changed geometry while an interactive resize was going on

    // open (150 ms ease-out-expo) and close (150 ms ease-out-quad)
    double openStart = -1;
    bool openHold = false; // a new window is not painted until Klass has placed it
    bool openWaitVisible = false; // an overlay is held until it is actually shown: its open animation starts on that frame
    bool openAsked = false; // Klass asked for a geometry while it was held
    bool lateCommit = false; // the hold ran out before the client committed that geometry: its arrival is the placement, not a move
    bool openFadeOnly = false; // an overlay set to fade only: open with opacity, no scale
    bool openDeferred = false; // an overlay added under the overview: held until the overview hands the screen back
    double closeStart = -1;
    bool closeFadeOnly = false; // an overlay set to fade only: close with opacity, no scale
    std::optional<QPointF> zoomCenter; // a transient of a closing window zooms about the parent's centre, not its own
    std::optional<NiriAnim::Spring> closeSpring; // a close that continues a gesture preview (previewRelease): the spring that drove it, started at closeStart
    // Context menus, submenus and Plasma flyouts: the optional two-step opening (quick fade-in at a small size,
    // then a spring grow from the pointer). Closing runs the steps in reverse. It owns both animations instead of
    // KWin's separate popup fade.
    bool popupShown = false;      // last visibility state, so a reuse of a hidden popup starts a new opening
    bool popupGrow = false;       // opening animation running
    bool popupClosing = false;    // reverse closing animation running
    bool popupOwnBlur = false;    // this effect forced blur during the transform and must clear it afterwards
    double popupGrowStart = 0;
    double popupCloseStart = 0;
    double popupStartScale = NiriAnim::popupGrowStartScale;
    bool popupNoOvershoot = false; // a layer-shell panel flyout: scaling past 1 clips the Glass blur to the original frame
    double popupCloseFromScale = 1.0;
    double popupCloseFromOpacity = 1.0;
    QPointF popupGrowOrigin;      // global coordinates of the pointer at the opening, clamped onto the frame
    NiriAnim::Spring popupGrowAnim;
    NiriAnim::Spring popupCloseAnim;
    std::optional<KWin::EffectWindowDeletedRef> deletedRef;
    std::shared_ptr<KWin::ItemEffect> itemEffect;
    KWin::RectF closedFrame;
    int pid = 0; // of a closing window, to find the window that replaces it
    QString windowClass;

    double created = 0;
    bool fullScreenGame = false; // this window is (or was last seen) a full-screen game: steady changes are left untouched
};

class Effect final : public KWin::CrossFadeEffect
{
    Q_OBJECT

public:
    Effect();
    ~Effect() override;

    static bool supported();

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(KWin::ScreenPrePaintData &data KLASS_PT_DECL) override;
    void prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *w, KWin::WindowPrePaintData &data KLASS_PT_DECL) override;
    KLASS_PAINT_RET paintWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data) override;
    void postPaintScreen() override;

    // The gesture preview of window-close (klass_swipe drives these through effects->property("klassMotionObject")): the active
    // window follows niri's close animation scrubbed by `v` (0 = open, 1 = closed; scale (1 - v) / 5 + 0.8, opacity 1 - v).
    // On release a commit runs a spring on to 1 and, when the window really closes (onClosed), that very spring goes on as the
    // close animation (same value, same velocity: no restart). A cancel, or a window that does not close in time, springs
    // back to 0 with the finger's velocity.
    Q_INVOKABLE bool previewBegin();
    Q_INVOKABLE void previewSet(double v);
    Q_INVOKABLE void previewRelease(bool commit, double velocity);
    Q_INVOKABLE bool previewActive() const { return m_preview.state != PreviewState::Off; }
    // test hook: the painted state of the previewed (or closing) window, one entry per frame, as JSON; recording starts with
    // debugFrames(true) and is read and cleared with debugFrames(false)
public Q_SLOTS:
    // tools/test-mode.sh: the animation setting this effect has loaded (a kwinrc key such as animWindowOpen), and its time factor
    Q_SCRIPTABLE QString debugAnim(const QString &key) { return KlassTestHooks::enabled() ? NiriAnim::debugAnim(key) : QString(); }
    Q_SCRIPTABLE double debugTimeFactor() { return KlassTestHooks::enabled() ? NiriAnim::timeFactor() : 0.0; }
    Q_SCRIPTABLE QString debugFrames(bool start);
    // how many windows are animating (move, resize, open, close) now, for tools/test-mode.sh
    Q_SCRIPTABLE int debugBusy() const
    {
        int n = 0;
        for (const WindowState &s : m_windows) {
            n += (s.moving || s.resizing || s.openStart >= 0 || s.closeStart >= 0 || s.popupGrow || s.popupClosing) ? 1 : 0;
        }
        return n;
    }

public:
    bool isActive() const override;
    int requestedEffectChainPosition() const override;
    bool blocksDirectScanout() const override;

private:
    void manage(KWin::EffectWindow *w);
    bool anyUserResize(const KWin::EffectWindow *w) const;
    void onGeometryChanged(KWin::EffectWindow *w, const KWin::RectF &old);
    void onAboutToChange(KWin::EffectWindow *w);
    void onClosed(KWin::EffectWindow *w);
    void onAdded(KWin::EffectWindow *w);
    void onVisibilityChanged(KWin::EffectWindow *w);
    void animSettingsChanged();
    void releaseOpen(KWin::EffectWindow *w, WindowState &s);
    void startPopupGrow(KWin::EffectWindow *w, WindowState &s);
    void startPopupClose(KWin::EffectWindow *w, WindowState &s);
    void cancelPopupGrow(KWin::EffectWindow *w, WindowState &s);
    void finishPopupClose(KWin::EffectWindow *w, WindowState &s);
    bool eventFilter(QObject *watched, QEvent *event) override;
    void stopWindow(KWin::EffectWindow *w, WindowState &s);
    bool animatable(KWin::EffectWindow *w) const;
    double now() const;
    bool windowActive(const WindowState &s, double t) const;
    QPointF moveOffset(const WindowState &s, double t) const;
    QSizeF paintedSize(const WindowState &s, const KWin::RectF &frame, double t) const;
    double moveDuration(const WindowState &s) const;
    double resizeDuration(const WindowState &s) const;

    QHash<KWin::EffectWindow *, WindowState> m_windows;
    std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
    double m_frameTime = 0;
    bool m_screencastPass = false; // the pass being painted is a screencast's, not the output's
    double m_speed = 1;
    KConfigWatcher::Ptr m_animWatch; // niri's `animations` block (kwinrc [Script-klass])
    KWin::EffectWindow *m_resizedWindow = nullptr; // the window the user is resizing (or was, until windowDeleted)
    bool resizeSettling(const WindowState &s, double t) const;

    enum class PreviewState { Off, Drag, Commit, Cancel };
    struct Preview
    {
        PreviewState state = PreviewState::Off;
        KWin::EffectWindow *window = nullptr;
        double value = 0;    // painted progress
        double target = 0;   // Drag: what the gesture says
        NiriAnim::Spring spring; // Commit and Cancel
        double since = 0;    // when the spring started, on the effect's clock
        QList<KWin::EffectWindow *> family; // the window and its transients (dialogs follow the window's preview)
        QPointF center;      // the window's centre when the preview began: the family zooms about it
        bool closing = false; // the window is closing: its spring is the close animation now (kept for the transients that close after it)
    };
    Preview m_preview;
    // the clock of what the fingers drive (a gesture's preview and the close that goes on from it): the same with the animations on or off
    // a gesture ended a moment ago: the windows' moves it causes belong to it (klass_swipe sets klassGestureUntil, in ms since the epoch)
    static bool gestureRelayout() { return KWin::effects->property("klassGestureUntil").toLongLong() > QDateTime::currentMSecsSinceEpoch(); }
    static double gestureSpeed() { return NiriAnim::clockSpeed(NiriAnim::gestureTimeFactor()); }
    double previewValue(double t) const;
    double previewVelocity(double t) const;
    void startSpring(PreviewState state, double to, double velocity, double t);
    void stopPreview();
    bool recording = false;
    KWin::EffectWindow *m_recordWindow = nullptr;
    QStringList m_frames;
    void record(KWin::EffectWindow *w, double t, char phase, double zoom, double opacity, double x);
    bool inFamily(KWin::EffectWindow *w) const { return m_preview.state != PreviewState::Off && m_preview.family.contains(w); }
};

} // namespace KlassMotion
