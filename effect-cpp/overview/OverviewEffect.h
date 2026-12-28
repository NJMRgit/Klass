/*
    Klass overview. License: GPL-3.0-or-later.

    niri's overview as a KWin effect: every virtual desktop is drawn zoomed out (niri's default zoom 0.5) and
    stacked vertically, with the windows where the Klass script placed them. The script sends the layout (rects per
    window per desktop) as JSON, opens and closes the overview, and polls for what the user did in it (activate a
    window, drop one, scroll a desktop), because scripts cannot receive calls. The scene is drawn by QML
    (qml/Main.qml) on top of KWin's QuickSceneEffect, which also supplies the window thumbnails; the springs for the
    open/close and desktop-switch animations run here and are niri's (common/NiriAnim.h).
*/
#pragma once

#include "KwinCompat.h"
#include "AnimConfig.h"
#include "BlurMatch.h"
#include "NiriSwipe.h"
#include "KlassColor.h"
#include "KlassDBus.h"
#include "../config/KlassTestHooks.h"
#include "effect/effectwindow.h"
#include "effect/quickeffect.h"

#include <KConfigWatcher>
#include <QColor>
#include <vector>
#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <memory>
#include <unordered_map>
#include <QStringList>
#include <QTimer>
#include <QFileSystemWatcher>
#include <QVariantMap>

namespace KWin
{

class InhibitedKeyFilter;
class OverviewKeyGate;

class OverviewEffect : public QuickSceneEffect
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.klass.Overview")
    Q_PROPERTY(QString layout READ layout NOTIFY layoutChanged)
    // 0 = normal view, 1 = fully zoomed out
    Q_PROPERTY(qreal progress READ progress NOTIFY progressChanged)
    // changes whenever a screen's (fractional) desktop index moves; the index itself is wsIndexOf()
    Q_PROPERTY(qreal wsIndex READ wsIndex NOTIFY wsIndexChanged)
    // "output name/desktop id" -> horizontal view offset being shown (springs to the layout's scroll)
    Q_PROPERTY(QVariantMap viewOffsets READ viewOffsets NOTIFY viewOffsetsChanged)
    // "output name/desktop id" -> the script's layout scroll (updated without layoutChanged for scroll-only layouts)
    Q_PROPERTY(QVariantMap layoutScrolls READ layoutScrolls NOTIFY layoutScrollsChanged)
    // niri's overview { zoom; backdrop-color; workspace-shadow } from the Klass settings
    Q_PROPERTY(qreal zoom READ zoom NOTIFY optionsChanged)
    // niri gestures { dnd-edge-view-scroll; dnd-edge-workspace-switch }: viewWidth/viewDelay/viewSpeed,
    // wsHeight/wsDelay/wsSpeed
    Q_PROPERTY(QVariantMap dnd READ dnd NOTIFY optionsChanged)
    Q_PROPERTY(QColor backdropColor READ backdropColor NOTIFY optionsChanged)
    Q_PROPERTY(bool shadowOn READ shadowOn NOTIFY optionsChanged)
    Q_PROPERTY(bool backdropBlur READ backdropBlur NOTIFY optionsChanged)
    Q_PROPERTY(int backdropBlurRadius READ backdropBlurRadius NOTIFY optionsChanged)
    // the corner radius of the normal view (the Klass setting), in layout px
    Q_PROPERTY(qreal cornerRadius READ cornerRadius NOTIFY optionsChanged)
    // KDE-Rounded-Corners (ShapeCorners) effect settings, emulated by the tiles when it is loaded
    Q_PROPERTY(bool shapeLoaded READ shapeLoaded NOTIFY optionsChanged)
    Q_PROPERTY(QVariantMap shapeActive READ shapeActive NOTIFY optionsChanged)
    Q_PROPERTY(QVariantMap shapeInactive READ shapeInactive NOTIFY optionsChanged)
    // bumped when the Glass blur/tint settings (Effect-blurplus) changed: blurPasses() depends on it
    Q_PROPERTY(int blurRevision READ blurRevision NOTIFY blurChanged)
    // bumped when an output's blending color space changes: screenColor() depends on it
    Q_PROPERTY(int colorRevision READ colorRevision NOTIFY optionsChanged)
    // true while KWin renders the scene into an SDR/sRGB offscreen target (screencast, screenshot): the overview then
    // mirrors the desktop's Glass grading in that sRGB encoding instead of the output's HDR blending space
    Q_PROPERTY(bool targetSrgb READ targetSrgb NOTIFY targetSpaceChanged)
    // overviewDesktopCornerRadius: the desktops' corners, in pixels of the normal view (0: square)
    Q_PROPERTY(qreal desktopCornerRadius READ desktopCornerRadius NOTIFY optionsChanged)
    Q_PROPERTY(bool minimap READ minimap NOTIFY optionsChanged)
    Q_PROPERTY(qreal shadowSoftness READ shadowSoftness NOTIFY optionsChanged)
    Q_PROPERTY(qreal shadowSpread READ shadowSpread NOTIFY optionsChanged)
    Q_PROPERTY(qreal shadowOffsetX READ shadowOffsetX NOTIFY optionsChanged)
    Q_PROPERTY(qreal shadowOffsetY READ shadowOffsetY NOTIFY optionsChanged)
    Q_PROPERTY(QColor shadowColor READ shadowColor NOTIFY optionsChanged)
    // the window shadow of the normal view (klass_decorations), which the tiles draw the same
    Q_PROPERTY(bool winShadowOn READ winShadowOn NOTIFY optionsChanged)
    Q_PROPERTY(qreal winShadowOffsetX READ winShadowOffsetX NOTIFY optionsChanged)
    Q_PROPERTY(qreal winShadowOffsetY READ winShadowOffsetY NOTIFY optionsChanged)
    Q_PROPERTY(qreal winShadowSoftness READ winShadowSoftness NOTIFY optionsChanged)
    Q_PROPERTY(qreal winShadowSpread READ winShadowSpread NOTIFY optionsChanged)
    Q_PROPERTY(bool winShadowBehind READ winShadowBehind NOTIFY optionsChanged)
    Q_PROPERTY(QColor winShadowColor READ winShadowColor NOTIFY optionsChanged)
    Q_PROPERTY(QColor winShadowInactiveColor READ winShadowInactiveColor NOTIFY optionsChanged)
    Q_PROPERTY(bool ringOn READ ringOn NOTIFY optionsChanged)
    Q_PROPERTY(qreal ringWidth READ ringWidth NOTIFY optionsChanged)
    Q_PROPERTY(QColor ringColor READ ringColor NOTIFY optionsChanged)
    Q_PROPERTY(bool borderOn READ borderOn NOTIFY optionsChanged)
    Q_PROPERTY(qreal borderWidth READ borderWidth NOTIFY optionsChanged)
    Q_PROPERTY(QColor borderActiveColor READ borderActiveColor NOTIFY optionsChanged)
    Q_PROPERTY(QColor borderInactiveColor READ borderInactiveColor NOTIFY optionsChanged)
    Q_PROPERTY(QColor hintColor READ hintColor NOTIFY optionsChanged)
    Q_PROPERTY(bool insertHintEnabled READ insertHintEnabled NOTIFY optionsChanged)
    Q_PROPERTY(bool metaHeld READ metaHeld NOTIFY metaHeldChanged)
    Q_PROPERTY(bool windowIcons READ windowIcons NOTIFY optionsChanged)
    // "off", "hover" or "always"
    Q_PROPERTY(QString windowTitles READ windowTitles NOTIFY optionsChanged)
    Q_PROPERTY(bool closing READ isClosing NOTIFY closingChanged)
    // true while the scene is running (opening, open, the closing animation, or held for the hand-over); false once closed
    Q_PROPERTY(bool running READ isRunning NOTIFY activeChanged)
    // true while the overview is open or opening (including a gesture); false as soon as closing starts
    Q_PROPERTY(bool expanded READ isExpanded NOTIFY closingChanged)
    // window id -> rect where klass_motion paints it at the moment the overview opens (see acquire())
    Q_PROPERTY(QVariantMap startRects READ startRects NOTIFY startRectsChanged)
    // KWin's seat has a drag-and-drop going on (a file, text, ... dragged between clients)
    Q_PROPERTY(bool seatDrag READ seatDrag NOTIFY seatDragChanged)
    // the window being dragged, for the scenes of the other outputs: {out, wid, floating, x, y (pointer), tx, ty (tile), all global}
    Q_PROPERTY(QVariantMap drag READ drag NOTIFY dragChanged)
    // the pointer as KWin reports it, so a drag does not depend on Qt's pointer grabs
    Q_PROPERTY(QPointF pointerPos READ pointerPos NOTIFY pointerChanged)
    Q_PROPERTY(bool leftHeld READ leftHeld NOTIFY leftHeldChanged)
    Q_PROPERTY(bool debugDrag READ debugDrag CONSTANT)
    Q_PROPERTY(QString searchText MEMBER m_searchText WRITE setSearchText NOTIFY searchTextChanged)
    // the primary output (System Settings > Display): only its scene shows the search field and KRunner's results
    Q_PROPERTY(QString mainScreen READ mainScreen NOTIFY mainScreenChanged)
    // the main screen's scene lists KRunner's results: the arrows and Enter are for them, on whatever screen the keys arrive
    Q_PROPERTY(bool searchResults MEMBER m_searchResults NOTIFY searchResultsChanged)

public:
    OverviewEffect();
    ~OverviewEffect() override;

    QString layout() const { return m_layout; }
    qreal progress() const { return m_progress; }
    qreal wsIndex() const { return m_wsTick; }
    // the (fractional) index of the desktop in the middle of one output
    Q_INVOKABLE qreal wsIndexOf(const QString &outputName) const;
    QVariantMap viewOffsets() const { return m_viewOffsets; }
    QVariantMap layoutScrolls() const { return m_layoutScrolls; }
    qreal zoom() const { return m_zoom; }
    QVariantMap dnd() const { return m_dnd; }
    QColor backdropColor() const { return m_backdrop; }
    // niri's output { backdrop-color }: the backdrop of the overview on one output
    Q_INVOKABLE QColor backdropFor(const QString &outputName) const;
    bool shadowOn() const { return m_shadowOn; }
    bool backdropBlur() const { return m_backdropBlur; }
    int backdropBlurRadius() const { return m_backdropBlurRadius; }
    qreal cornerRadius() const { return m_cornerRadius; }
    bool shapeLoaded() const { return m_shape.loaded; }
    QVariantMap shapeActive() const { return m_shapeActive; }
    QVariantMap shapeInactive() const { return m_shapeInactive; }
    int blurRevision() const { return m_blurRevision; }
    int colorRevision() const { return m_colorRevision; }
    bool targetSrgb() const { return m_targetSrgb; }
    qreal desktopCornerRadius() const { return m_desktopCornerRadius; }
    bool minimap() const { return m_minimap; }
    // How the normal view draws one window: {blur: a blur effect blurs what is behind it, contentBlur: the blur uses
    // Glass's content blur settings (the client asked for blur) rather than the decoration settings, round: it has
    // rounded corners (not full screen or maximized), outline: the rounded-corners effect draws an outline, shape:
    // ShapeCorners applies}
    Q_INVOKABLE QVariantMap tileLook(const QString &windowId);
    // the passes of the blur effect's blur behind windows: {iterations, offset, saturation, noise} (see BlurMatch::passes);
    // each window uses contentBlurPasses() when its tileLook() says contentBlur, decorationBlurPasses() otherwise
    Q_INVOKABLE QVariantMap decorationBlurPasses() const;
    Q_INVOKABLE QVariantMap contentBlurPasses() const;
    Q_INVOKABLE QVariantMap blurPasses() const { return m_decorationBlurPasses; }
    // the color space conversion between the QML scene (sRGB, as KWin's ColorDescription::sRGB encodes it) and the
    // output's blending space, where KWin's effects (Glass, ShapeCorners) do their color math. The tiles convert to it
    // before applying the glass color matrix/tint and back afterwards, so HDR output looks like the real desktop.
    Q_INVOKABLE QVariantMap screenColor(const QString &outputName) const;
    // niri's window-movement spring, with which the normal view fades a dragged window: its value (1 to 0) `ms` after the
    // start, and how long it lasts in ms (0 when animations are off)
    Q_INVOKABLE double moveCurve(double ms) const;
    Q_INVOKABLE double moveDuration() const;
    // the length in ms of niri's window-close animation: a tile fades out and shrinks while it runs
    Q_INVOKABLE double closeDuration() const;
    // the length in ms of niri's workspace-switch spring
    Q_INVOKABLE double workspaceDuration() const;
    // the window is closed (or gone): its tile plays the close animation instead of just vanishing
    Q_INVOKABLE bool windowGone(const QString &windowId) const;
    // Animations for the tiles: window-movement (kind 0) or window-resize (kind 1) springs from `from` to `to`; a retarget restarts
    // from the current value at rest, exactly like niri's animate_move_*_from and klass_motion do. Kind 2 is window-open and kind 3
    // window-close (their curves and lengths, from `from` to `to`); kind 4 is the workspace-switch spring.
    // The handle is -1 when the animation is off (jump), and must be freed when done.
    Q_INVOKABLE int glideStart(int kind, double from, double to);
    // the value and whether it is at rest, on the effect's animation clock (the one the view's scroll spring runs on, so a tile
    // and the scroll that moves it step together); glideTick() comes once per frame while a glide runs
    Q_INVOKABLE double glideValue(int handle) const;
    Q_INVOKABLE bool glideDone(int handle) const;
    Q_INVOKABLE void glideFree(int handle);
    // a fixed duration in ms scaled by the animation speed setting
    Q_INVOKABLE double animMs(double ms) const;
    qreal shadowSoftness() const { return m_shadowSoftness; }
    qreal shadowSpread() const { return m_shadowSpread; }
    qreal shadowOffsetX() const { return m_shadowOffsetX; }
    qreal shadowOffsetY() const { return m_shadowOffsetY; }
    QColor shadowColor() const { return m_shadowColor; }
    bool winShadowOn() const { return m_winShadowOn; }
    qreal winShadowOffsetX() const { return m_winShadowOffsetX; }
    qreal winShadowOffsetY() const { return m_winShadowOffsetY; }
    qreal winShadowSoftness() const { return m_winShadowSoftness; }
    qreal winShadowSpread() const { return m_winShadowSpread; }
    bool winShadowBehind() const { return m_winShadowBehind; }
    QColor winShadowColor() const { return m_winShadowColor; }
    QColor winShadowInactiveColor() const { return m_winShadowInactive; }
    bool ringOn() const { return m_ringOn; }
    qreal ringWidth() const { return m_ringWidth; }
    QColor ringColor() const { return m_ringColor; }
    bool borderOn() const { return m_borderOn; }
    qreal borderWidth() const { return m_borderWidth; }
    QColor borderActiveColor() const { return m_borderActive; }
    QColor borderInactiveColor() const { return m_borderInactive; }
    QColor hintColor() const { return m_hintColor; }
    bool insertHintEnabled() const { return m_insertHintEnabled; }
    bool metaHeld() const { return m_metaHeld; }
    bool windowIcons() const { return m_windowIcons; }
    QString windowTitles() const { return m_windowTitles; }
    bool isClosing() const { return !m_open; }
    bool isExpanded() const { return m_open || m_gesture; }
    QVariantMap startRects() const { return m_startRects; }
    void setSearchText(const QString &text);
    QString mainScreen() const;
    bool seatDrag() const { return m_seatDrag; }
    QVariantMap drag() const { return m_drag; }

    void prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL) override;
    // the settings page sends no kconfig change notification (see ReconfigureEffects.h): this is how a new animation or
    // theme setting arrives; reload everything read from kwinrc and tell the scene (glass tint, ShapeCorners outlines)
    void reconfigure(ReconfigureFlags) override;
    void postPaintScreen() override;
    void prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL) override;
    int requestedEffectChainPosition() const override { return 70; }
    // The overview covers the whole screen, so leave direct scanout to the real desktop: scanout of the overview view
    // itself did not keep its thumbnails updating while nothing else changed (a playing video stayed frozen until the
    // pointer moved). Compositing the scene each frame while the overview runs keeps them in step with the windows.
    bool blocksDirectScanout() const override { return isRunning(); }
    // QuickSceneEffect takes every touch while it holds views, and the cached views of a closed overview stay (see warm()):
    // only a running overview, or a finger that went down while it was open, may take touches (issue 134)
    bool touchDown(qint32 id, const QPointF &pos, std::chrono::microseconds time) override;
    bool touchMotion(qint32 id, const QPointF &pos, std::chrono::microseconds time) override;
    bool touchUp(qint32 id, std::chrono::microseconds time) override;
    void touchCancel() override;


public Q_SLOTS:
    // ---- from the Klass script (D-Bus), every argument a JSON string
    // opens, or closes when it is open; `layout` is the layout JSON: one screen's layout, or {"screens":[layout,...]}
    // with one layout per screen (the desktops of each screen, with that screen's own current one)
    Q_SCRIPTABLE QString toggle(const QString &layout);
    Q_SCRIPTABLE QString open(const QString &layout);
    // builds the scene invisibly for a moment so that the first real open is smooth
    Q_SCRIPTABLE QString warm(const QString &layout);
    Q_SCRIPTABLE QString close();
    Q_SCRIPTABLE QString setLayout(const QString &layout);
    // the script's appearance settings (the same JSON the decorations get): the ring and the insert hint
    Q_SCRIPTABLE QString setStyle(const QString &json);
    // the script's saved state ({"path": the file, "state": the text}), written on a thread of its own: an fsync on the
    // compositor's thread, with a compile busy on the disk, froze every frame for up to a second or two
    Q_SCRIPTABLE QString storeState(const QString &json);
    // {"p":0..1,"layout":{...}} follows the fingers; {"settle":true|false,"v":units/s} lets go
    Q_SCRIPTABLE QString gesture(const QString &json);
    // {"open":bool,"p":progress,"events":[...]}; drains the events
    Q_SCRIPTABLE QString poll();
    // whether the overview is open (without poll(), which takes the script's events)
    Q_SCRIPTABLE QString debugSearch() { return KlassTestHooks::enabled() ? m_searchText : QString(); }
    Q_SCRIPTABLE bool debugOpen() { return KlassTestHooks::enabled() && isRunning() && m_open; }
    // how many window tiles the warm-up has built (a test reads it: every window must be counted before an opening shows)
    Q_SCRIPTABLE int debugWarmed() { return KlassTestHooks::enabled() ? m_warmedKeys.size() : 0; }
    // differs between two loads of the effect: the script sends its state again when it changes
    // for tools/test-mode.sh: a touchpad scroll event on the first desktop of the first screen; "<axis> <view offset>"
    Q_SCRIPTABLE QString debugScroll(double right, double down);
    Q_SCRIPTABLE int generation() { return m_generation; }
    // "style" once the script has sent its style to this instance (for tools/test-mode.sh)
    Q_SCRIPTABLE double debugProgress() { return KlassTestHooks::enabled() ? m_progress : 0.0; }
    // the time factor of the gesture-driven animations (niri's slowdown only)
    Q_SCRIPTABLE double debugGestureTimeFactor() { return KlassTestHooks::enabled() ? NiriAnim::gestureTimeFactor() : 0.0; }
    // the overview's progress at every painted frame, [ms, progress, the first strip's shown scroll] (the tests of the gesture release)
    Q_SCRIPTABLE QString debugProgressTrace(bool start)
    {
        if (!KlassTestHooks::enabled()) {
            return QStringLiteral("[]");
        }
        if (start) {
            m_progTrace.clear();
            m_progTraceOn = true;
            return QStringLiteral("[]");
        }
        m_progTraceOn = false;
        return QLatin1Char('[') + m_progTrace.join(QLatin1Char(',')) + QLatin1Char(']');
    }
    Q_SCRIPTABLE QString debugState() { return KlassTestHooks::enabled() ? (m_styleSet ? QStringLiteral("style") : QStringLiteral("none")) : QString(); }
    // the divisor of time the overview animates with now (0: animations off), for the tests of the settings
    Q_SCRIPTABLE double debugTimeFactor() { return KlassTestHooks::enabled() ? NiriAnim::timeFactor() : 0.0; }
    Q_SCRIPTABLE QString debugAnim(const QString &key) { return KlassTestHooks::enabled() ? NiriAnim::debugAnim(key) : QString(); }

    // ---- from the QML scene
    // `output` is the name of the screen the overview scene belongs to; the events sent to the script carry it as "o"
    void activateWindow(const QString &windowId, const QString &desktopId, int desktopIndex, const QString &output);
    void activateDesktop(int desktopIndex, const QString &output);
    void removeDesktop(const QString &desktopId, const QString &output);
    void noteKeyboardModifiers(Qt::KeyboardModifiers modifiers);
    void dragStarted(const QString &windowId, const QString &output);
    void dragCancelled(const QString &windowId, const QString &output);
    void dropWindow(const QString &windowId, const QString &desktopId, int column, int tile, const QString &output);
    void dropFloating(const QString &windowId, const QString &desktopId, qreal x, qreal y, const QString &output);
    // dropped past the first/last desktop: `edge` -1 creates a desktop above, 1 below the last
    void dropWindowNew(const QString &windowId, int edge, const QString &output);
    void dropFloatingNew(const QString &windowId, int edge, qreal x, qreal y, const QString &output);
    void goToDesktop(int index, const QString &output);
    void stepDesktop(int direction, const QString &output);
    void scrollView(const QString &desktopId, qreal delta, const QString &output, bool gesture = false);
    void requestClose();
    // niri focus-column-left/right-under-mouse (wheel, Shift+wheel in the overview)
    void focusColumn(const QString &desktopId, int direction, const QString &output);
    // niri overview_scroll_swipe_gesture: two-finger touchpad scroll. `down` is towards the next desktop, `right`
    // scrolls the view of `desktopId` (the one under the pointer) in layout px
    void touchpadScroll(qreal right, qreal down, const QString &desktopId, const QString &output);
    // runs a Klass action by name (the keys niri hardcodes in the overview: Left/Right/Up/Down)
    void invokeKlassAction(const QString &action);
    // niri dnd-edge-workspace-switch: moves the desktops by `delta` indices while a window is dragged at the top/bottom edge
    void dndEdgeWorkspace(qreal delta, const QString &output);
    void dndEdgeEnd(const QString &output);
    // the pointer in global logical coordinates (the QML scene polls it during a drag-and-drop, which sends it no events)
    QPointF cursorPosition() const;
    // klass_swipe's window-drag in the overview: phase b (begin: true when the overview is open and takes it), m (move by dx, dy
    // of a virtual pointer that replaces the mouse pointer), e (end: drop) or c (cancel)
    bool touchDrag(const QString &phase, double dx, double dy);
    // the scene found no window to carry: the virtual pointer is let go
    void touchRelease() { m_touch = false; }
    void moveTouch(double x, double y) { m_touchPos = QPointF(x, y); }
    QPointF pointerPos() const { return m_pointerPos; }
    bool leftHeld() const { return m_leftHeld; }
    bool debugDrag() const { return qEnvironmentVariableIsSet("KLASS_OVERVIEW_DEBUG"); }
    // the scene of the dragged window publishes it; the scene under the pointer on another output publishes where a drop would go
    void setDrag(const QVariantMap &drag);
    void setDropTarget(const QVariantMap &target);
    QVariantMap dropTarget() const { return m_dropTarget; }

Q_SIGNALS:
    void activeChanged();
    void targetSpaceChanged();
    void touchBegan();
    void touchMoved();
    void touchEnded(bool cancelled);
    void pointerChanged();
    void metaHeldChanged();
    void leftHeldChanged();
    void seatDragChanged();
    void dragChanged();
    void layoutChanged();
    void layoutScrollsChanged();
    void progressChanged();
    void wsIndexChanged();
    void viewOffsetsChanged();
    void closingChanged();
    void startRectsChanged();
    void searchTextChanged();
    void mainScreenChanged();
    void searchResultsChanged();
    // KWin gives the keys to the scene of the active screen; it hands those for the results to the main screen's scene
    void searchMove(bool down);
    void searchRun(int modifiers);
    void optionsChanged();
    void blurChanged();
    // a window's frame or shadow changed: its tile's crop needs another look
    void windowLookChanged(const QString &windowId);
    // a window was closed: its tile plays the close animation at once
    void windowClosed(const QString &windowId);
    // a frame with tile springs running: they step now
    void glideTick();

private:
    void invokeAction(const QString &action, bool pointer);
    int m_generation = KlassDBus::newGeneration();
    struct Scroll
    {
        NiriAnim::Anim spring;
        qint64 start = 0; // ms
        double factor = 1.0; // the time factor the spring was made with
        bool gesture = false; // the last scroll was a touchpad one: its settle runs on the gestures' clock
        bool animating = false;
        double target = 0;
        double shown = 0;
        qint64 localUntil = 0; // the user is scrolling it: the layout does not move it
        // the script's last published place. While the user scrolls it is an echo of an older scroll message and must
        // not move the strip under the pointer; once he stops (hasPublished) the strip settles on it, which is the
        // clamped place when he dragged past the end (the script publishes nothing more when its scroll stays put)
        bool hasPublished = false;
        double published = 0;
        // a touchpad swipe moves it (klass_swipe's picture, the same motion as outside the overview)
        bool swiping = false;
        int swipeId = 0;
        double anchorShown = 0, anchorShift = 0; // what was shown and klass_swipe's shift when the swipe was first seen
        bool absolute = false;
        double residual = 0; // shown minus the swipe's own place when that became known; it fades out
        double residualSince = 0;
    };

    void run(bool on);
    void syncKeyGrab();
    void loadHotCorner();
    QJsonObject m_style;
    bool m_styleSet = false;
    bool inHotCorner(const QPointF &pos) const;
    QVariantMap m_dnd;
    // niri DnD hold (layout/mod.rs, 750 ms like gnome-shell): holding a drag-and-drop over a window activates it. The
    // overview's own hold (a window, a desktop) is in qml/Main.qml
    void setSeatDrag(bool on);
    void dndHoldTick();
    bool m_seatDrag = false;
    QVariantMap m_drag;
    QVariantMap m_dropTarget;
    QTimer m_dndHoldTimer;
    QString m_dndHoldTarget;
    qint64 m_dndHoldSince = 0;
    QPointF m_dndHoldPos;
    bool m_dndWs = false;
    QString m_dndOutput;
    // niri overview_scroll_swipe_gesture (two-finger touchpad scroll in the overview)
    bool m_swipeOn = false;
    bool m_swipeVertical = false;
    int m_swipeAxis = 0; // 0 undecided, 1 horizontal, 2 vertical
    double m_swipeAccX = 0, m_swipeAccY = 0;
    double m_swipeStart = 0;
    QString m_swipeDesktop;
    QString m_swipeOutput;
    NiriSwipe::SwipeTracker m_swipeTracker;
    QTimer m_swipeEnd;
    void endTouchpadScroll();
    qreal m_zoom = 0.5, m_zoomConfig = 0.5;
    QColor m_backdrop = QColor(0x26, 0x26, 0x26);
    bool m_shadowOn = true;
    bool m_backdropBlur = false;
    int m_backdropBlurRadius = 48;
    qreal m_cornerRadius = 0;
    qreal m_desktopCornerRadius = 0;
    bool m_minimap = false;
    BlurMatch m_blur;
    struct ShapeOutline
    {
        double thickness = 0;
        QColor color1 = QColor(Qt::transparent);
        QColor color2 = QColor(Qt::transparent);
        double angle = 0;
    };
    struct ShapeStyle
    {
        bool loaded = false;
        double activeRadius = 20, inactiveRadius = 20;
        bool useSquircle = true;
        double squircleBlend = 0.55;
        bool includeNormal = true, includeDialogs = true;
        QStringList inclusions, exclusions;
        bool disableRoundTile = true, disableOutlineTile = true;
        bool disableRoundMaximize = true, disableOutlineMaximize = true;
        bool disableRoundFullScreen = true, disableOutlineFullScreen = true;
        ShapeOutline active[3]; // primary, second, outer
        ShapeOutline inactive[3];
    };
    ShapeStyle m_shape;
    QVariantMap m_shapeActive, m_shapeInactive;
    QVariantMap m_decorationBlurPasses;
    QVariantMap m_contentBlurPasses;
    int m_blurRevision = 0;
    int m_colorRevision = 0;
    bool m_targetSrgb = false;
    void loadShapeCorners();
    void refreshBlurPasses();
    void syncThemeIfChanged();
    qint64 m_themeStamp = -1;
    QVariantMap shapeMap(bool active) const;
    bool shapeExcluded(const EffectWindow *w, bool &included) const;
    bool shapeIsMaximized(const EffectWindow *w) const;
    bool shapeIsTiled(const EffectWindow *w) const;
    static bool shapeHasOutline(const ShapeOutline outlines[3]);
    qreal m_shadowSoftness = 40, m_shadowSpread = 10, m_shadowOffsetX = 0, m_shadowOffsetY = 10;
    QColor m_shadowColor = QColor(0, 0, 0, 0x50);
    bool m_winShadowOn = false, m_winShadowBehind = false;
    qreal m_winShadowOffsetX = 0, m_winShadowOffsetY = 5, m_winShadowSoftness = 30, m_winShadowSpread = 5;
    QColor m_winShadowColor = QColor(0, 0, 0, 0x77), m_winShadowInactive = QColor(0, 0, 0, 0x59);
    // the focus ring, border and insert hint of the normal view, as set in Klass's settings
    bool m_ringOn = true;
    qreal m_ringWidth = 4;
    QColor m_ringColor = QColor(0x7f, 0xc8, 0xff);
    bool m_borderOn = false;
    qreal m_borderWidth = 4;
    QColor m_borderActive = QColor(0xff, 0xc8, 0x7f);
    QColor m_borderInactive = QColor(0x50, 0x50, 0x50);
    QColor m_hintColor = QColor(127, 200, 255, 128);
    bool m_insertHintEnabled = true;
    bool m_metaHeld = false;
    bool m_windowIcons = false;
    QString m_windowTitles = QStringLiteral("off");
    // niri's hot-corners: top-left, top-right, bottom-left, bottom-right
    bool m_corners[4] = {true, false, false, false};
    bool m_cornersOn = true; // the global hot-corners are not off
    // niri's output { backdrop-color; hot-corners }, from the `outputOverrides` setting (JSON, keyed by the output's name)
    struct OutputOptions
    {
        QString id; // lower case: the connector name
        QColor backdrop; // invalid: the global one
        bool hasCorners = false;
        bool cornersOn = true;
        bool corners[4] = {false, false, false, false};
    };
    std::vector<OutputOptions> m_outputs;
    const OutputOptions *optionsOf(const QString &outputName) const;
    void flushPointer();
    void pointerMoved(const QPointF &pos, const QPointF &, Qt::MouseButtons buttons, Qt::MouseButtons, Qt::KeyboardModifiers modifiers, Qt::KeyboardModifiers);
    KConfigWatcher::Ptr m_watcher;
    QFileSystemWatcher *m_themeWatcher = nullptr;
    KConfigWatcher::Ptr m_animWatch;
    KConfigWatcher::Ptr m_colorWatcher;
    QTimer m_colorReload;
    // a focused game that grabs the keyboard (XGrabKeyboard, SDL, a shortcuts inhibitor) keeps KWin's global shortcuts from
    // firing; the keys it leaves over reach this filter, which opens the overview from them
    std::unique_ptr<InhibitedKeyFilter> m_keyFilter;
    std::unique_ptr<OverviewKeyGate> m_keyGate;
    bool m_hotCorner = true;
    bool m_insideCorner = false;
    QPointF m_pointerPos;
    QSet<qint32> m_screenTouches; // the fingers of the touchscreen that went down while the overview was running
    bool m_touch = false;
    QPointF m_touchPos;
    bool m_pointerPending = false;
    bool m_leftHeld = false;
    void holdWindow(EffectWindow *w);
    std::unordered_map<EffectWindow *, std::unique_ptr<EffectWindowVisibleRef>> m_visibleRefs;

    bool acquire();
    void startOpen(bool gesture = false);
    double progressVelocity() const;
    qint64 animStart();
    void startProgress(double to, double velocity, bool gesture = false);
    // where the desktops of one output are: it moves on its own with the screen's desktops, so each output has its own
    struct Ws
    {
        double index = 0;
        double target = 0;
        NiriAnim::Anim spring;
        qint64 start = 0;
        double factor = 1.0; // the time factor the spring was made with
        bool animating = false;
        int count = 0;
        int layoutCurrent = -1;
        int pendingCurrent = -1;
        qint64 pendingUntil = 0;
    };
    void startWorkspace(Ws &ws, double to);
    QString outputNameAt(double x, double y) const;
    void resetLayoutCurrent();
    bool pendingSwitch(qint64 t) const;
    void applyLayout(const QString &layout);
    void queue(const QString &json);
    bool tick();
    QVariantMap swipeState() const;
    bool swipeMoves(const QString &key, const QVariantMap &swipe) const;
    void moveWithSwipe(Scroll &sc, const QVariantMap &swipe);
    qint64 now() const { return m_clock.elapsed(); }
    double seconds(qint64 start, double factor) const;
    void logFrames();

    QString m_layout;
    QJsonObject m_lastLayoutObject;
    QVariantMap m_layoutScrolls;
    bool m_hasLayoutObject = false;
    QString m_searchText;
    bool m_searchResults = false;
    QStringList m_events;

    bool m_open = false;
    bool m_keysFreed = false;
    bool m_progTraceOn = false;
    QStringList m_progTrace;
    bool m_gesture = false;

    double m_progress = 0;
    NiriAnim::Anim m_progressSpring;
    qint64 m_progressStart = 0;
    double m_progressFactor = 1.0; // the time factor m_progressSpring was made with
    bool m_progressAnimating = false;

    QHash<QString, Ws> m_ws; // by output name
    double m_wsTick = 0;

    QHash<QString, Scroll> m_scrolls;
    QHash<QString, QSet<QString>> m_deskIds; // window ids (plain) of each desktop, by the same key
    QVariantMap m_viewOffsets;
    QElapsedTimer m_clock;
    qint64 m_lastFrame = 0;
    qint64 m_prePaint = 0; // when the frame being painted began (0: none)
    qint64 m_ftApply = 0, m_ftTick = 0, m_ftPre = 0, m_ftStart = 0, m_ftLast = 0, m_ftCpu = 0; // KLASS_OVERVIEW_FRAMES timing (us)
    qint64 m_costMax = 0;  // the longest prePaint-to-postPaint time of this animation
    bool m_moving = false; // an animation runs: ask for the next frame (see postPaintScreen)
    // the scene was built once (see warm()); later calls do nothing
    bool m_warmed = false;
    QSet<QString> m_warmedKeys; // "output/desktop|window" of every tile the warm-up has built
    bool warmedCovers() const;
    bool m_viewsStale = false; // an output changed its size or scale since the cached views were built
    int m_warmRetries = 0;
    bool m_repaintAfter = false; // one more full repaint after the hand-back frame
    bool m_closedZoom = false; // the zoom is back at 0, the hand-back waits for the desktops to settle
    QVariantMap m_startRects;
    qint64 m_openCall = 0;
    qint64 m_firstFrameMs = 0;
    qint64 m_frameSlow = 0;
    qint64 m_noCloseUntil = 0; // after a drop, a click can not close the overview
    struct Glide
    {
        NiriAnim::Anim anim;
        qint64 start = 0; // m_anim when it started
    };
    QHash<int, Glide> m_glides;
    int m_glideSeq = 0;
    QString m_pendingLayout;
    qint64 m_anim = 0; // animation clock (ms), see prePaintScreen
    qint64 m_frames = 0;
    qint64 m_frameSum = 0;
    qint64 m_frameMax = 0;
};

} // namespace KWin
