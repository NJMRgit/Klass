/*
    Klass decorations: rounded window corners, focus ring and borders painted with the window.

    The way a window is redirected to an offscreen texture and shaded to cut its corners follows the
    "Rounded Corners" KWin effect (https://github.com/matinlotfali/KDE-Rounded-Corners),
    Copyright 2015 Robert Metsaranta, and 2023-2026 Matin Lotfaliei, GPL-2.0-or-later.
    Everything else was written for Klass. License: GPL-3.0-or-later.
*/

#pragma once

#include <functional>
#include <optional>
#include "KwinCompat.h"

#include <QAction>
#include <QElapsedTimer>
#include <QTimer>
#include <QRegularExpression>
#include <QStringList>
#include <memory>
#include <vector>
#include <effect/globals.h>
#include <effect/offscreeneffect.h>
#include <opengl/gltexture.h>
#if __has_include(<scene/borderradius.h>)
#include <scene/borderradius.h>
#define KLASS_BORDER_RADIUS 1
#endif

#include <QColor>
#include <QVector4D>
#include <QFont>
#include <QHash>
#include <QList>
#include <QSet>
#include <QVariantMap>
#include <QUuid>
#include <KConfigWatcher>
#include <chrono>

#include "AnimConfig.h"
#include "BlurMatch.h"
#include "KlassColor.h"
#include "KlassDBus.h"
#include "../config/KlassTestHooks.h"

#include <memory>

namespace KWin
{
class GLShader;
}

namespace KlassDecorations
{

// a niri gradient: `from` to `to` along `angle` degrees in a colour space; a plain colour has equal ends
struct Gradient
{
    QColor from = QColor(Qt::transparent);
    QColor to = QColor(Qt::transparent);
    double angle = 180;
    bool viewRelative = false;
    int space = 0;
    int hue = 0;
    bool operator==(const Gradient &o) const
    {
        return from == o.from && to == o.to && angle == o.angle && viewRelative == o.viewRelative && space == o.space && hue == o.hue;
    }
};

struct BandStyle
{
    bool enabled = true;
    int width = 4;
    Gradient colors[3];
};

struct ShadowStyle
{
    bool on = false;
    double offsetX = 0, offsetY = 5;
    double softness = 30, spread = 5;
    bool drawBehindWindow = false;
    bool underTiled = false; // every tiled window's shadow is drawn below all tiled windows
    QColor color = QColor(0, 0, 0, 0x77);
    bool hasInactiveColor = false;
    QColor inactiveColor;
};

struct TabColors
{
    bool set[3] = {false, false, false};
    Gradient colors[3];
};

struct Look
{
    int cornerRadius = 0;
    BandStyle ring{true, 4, {}};
    BandStyle border{false, 4, {}};
    ShadowStyle shadow;
    TabColors tabColors;
    QColor fullscreenBackdrop;
    int background = -1;
    bool baba = false;
    bool floating = false; // not tiled (set by the script)
    bool tiledState = true; // niri's tiled-state: tell the window (xdg toplevel) it is tiled
};

struct Settings
{
    bool klassEnabled = false;
    Look look;
    bool tabEnabled = true;
    int tabWidth = 4;
    int tabGap = 5;
    int tabGapsBetween = 0;
    int tabCornerRadius = 0;
    double tabLength = 0.5;
    QString tabPosition = QStringLiteral("left");
    bool tabHideWhenSingle = false;
    bool tabWheel = false;
    // tabIndicatorStyle "tabs": a bar of titled tabs on top of the column; the indicator settings above are set to fit it
    bool tabBar = false;
    // tabIndicatorStyle "attached": the bar is part of the shown window's frame, like a browser's tabs
    bool tabAttached = false;
    // tabIndicatorBarColors "header": the bar in the colour scheme's Header colours (KDE apps' toolbars), not Window's
    bool tabHeaderColors = false;
    // the tab bar's title colours; invalid: Plasma's text colours
    QColor tabTitleActive;
    QColor tabTitleInactive;
    bool insertHintEnabled = true;
    Gradient insertHint;
    QColor fullscreenBackdrop = QColor(Qt::black);
    QColor background;
    QHash<QString, QColor> outputBackgrounds;
    QString pointerBinds;
    bool focusFollowsMouse = false;
    QString focusFollowsMouseModifier = QStringLiteral("off");
};

struct TabGroup
{
    QList<QUuid> windows;
    int active = 0;
};

// how far a window has gone to "expanded" (full screen or maximized to the edges): 0 normal, 1 expanded, like niri's expanded_progress
struct ExpandedState
{
    double from = 0, to = 0, start = 0;
    bool known = false;
};

// a `pointerBinds` entry with a held mouse button as the modifier of the wheel, like "MouseBack+WheelScrollDown=focus-right"
struct PointerChord
{
    Qt::MouseButton button = Qt::NoButton;
    Qt::KeyboardModifiers modifiers;
    KWin::PointerAxisDirection direction = KWin::PointerAxisUp;
    QString shortcut;
    int cooldownMs = 0;
    QElapsedTimer cooldown;
};

struct PointerAxisBind
{
    Qt::KeyboardModifiers modifiers;
    KWin::PointerAxisDirection direction = KWin::PointerAxisUp;
    QAction *action = nullptr;
};

class PointerChordFilter;
class PointerAxisBindFilter;
class FocusModifierFilter;
class OverhangFilter;
class TabBarFilter;

class Effect final : public KWin::OffscreenEffect
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.klass.Decorations")

public:
    Effect();
    ~Effect() override;

    static bool supported();

    // for PointerChordFilter: whether a press of this button is held back as a possible chord, and running a chord
    bool isChordButton(Qt::MouseButton button) const;
    // for OverhangFilter: after KWin picked the pointer focus, hand it to the window really visible there (issue 124)
    void correctPointerFocus(bool pressing);
    void runChord(Qt::MouseButton button, Qt::KeyboardModifiers modifiers, KWin::PointerAxisDirection direction);
    // wheel binds are handled by PointerAxisBindFilter before KWin's global shortcuts, so they win over KWin's own
    // Meta+Alt+wheel desktop switching
    bool hasAxisBind(Qt::KeyboardModifiers modifiers, KWin::PointerAxisDirection direction) const;
    void runAxisBind(Qt::KeyboardModifiers modifiers, KWin::PointerAxisDirection direction);
    // the focus-follows-mouse modifier key went down: focus the window under the pointer now
    void focusModifierKey(Qt::KeyboardModifiers modifiers, Qt::KeyboardModifiers previous);
    // the wheel over a tab indicator switches tabs (setting tabIndicatorWheelSwitches)
    bool tabWheelEnabled() const;
    bool tabIndicatorAt(const QPointF &pos) const;
    void wheelOnTab(const QPointF &pos, int step);
    // for TabBarFilter: a press on a tab of a tab bar (false: not on one), the pointer moving while the left button
    // holds a tab (false once it became KWin's move of the window), and the release
    bool pressOnTabBar(Qt::MouseButton button, const QPointF &pos);
    bool dragOnTabBar(const QPointF &pos);
    void releaseOnTabBar(Qt::MouseButton button, const QPointF &pos);

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(KWin::ScreenPrePaintData &data KLASS_PT_DECL) override;
    void postPaintScreen() override;
    KLASS_PAINT_RET paintScreen(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, int mask, const KWin::Region &deviceRegion, KWin::LogicalOutput *screen) override;
    void prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *w, KWin::WindowPrePaintData &data KLASS_PT_DECL) override;
    bool untouched(KWin::EffectWindow *w) const;
    KLASS_PAINT_RET paintWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data) override;
    KLASS_PAINT_RET drawWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data) override;

    bool isActive() const override;
    bool provides(Feature feature) override;
    int requestedEffectChainPosition() const override;
    bool blocksDirectScanout() const override;

public Q_SLOTS:
    // tools/test-mode.sh: the animation setting this effect has loaded (a kwinrc key such as animWindowOpen), and its time factor
    Q_SCRIPTABLE QString debugAnim(const QString &key) { return KlassTestHooks::enabled() ? NiriAnim::debugAnim(key) : QString(); }
    Q_SCRIPTABLE double debugTimeFactor() { return KlassTestHooks::enabled() ? NiriAnim::timeFactor() : 0.0; }
    Q_SCRIPTABLE void debugWheel(int i);
    Q_SCRIPTABLE void setTabGroups(const QString &json);
    // where Klass wants windows painted while KWin's interactive resize owns their real position: {"{uuid}": [x, y]}
    Q_SCRIPTABLE void setVisualPositions(const QString &json);
    // where Klass wants full-screen X11 windows painted while their real place is parked in the corner: {"{uuid}": [x, y]}
    Q_SCRIPTABLE void setParkedPositions(const QString &json);
    // the output each tiled window's strip is on (only sent with more than one output): {"{uuid}": "DP-3"}; the window is clipped to it when painted
    Q_SCRIPTABLE void setWindowOutputs(const QString &json);
    // how much Klass dims windows (off-screen opacity, opacity rules): {"{uuid}": 0.7}; painted after KWin's blur, which a
    // window opacity set in KWin would fade as well
    Q_SCRIPTABLE void setWindowOpacities(const QString &json);
    // Klass's resolved appearance settings as JSON; until the first call the effect reads kwinrc itself
    Q_SCRIPTABLE void setConfig(const QString &json);
    // per-window overrides from niri's window rules, by window id; a missing field keeps the global setting; see WindowDecorationRule in src/lib/Klass.ts
    Q_SCRIPTABLE void setWindowDecorations(const QString &json);
    Q_SCRIPTABLE void setUrgentWindows(const QString &json);
    // niri's insert hint while a window is dragged: {"r": [x, y, w, h], "w": "{uuid}"} or "null"
    Q_SCRIPTABLE void setInsertHint(const QString &json);
    Q_SCRIPTABLE int pointerButtons();
    // differs between two loads of the effect: the script sends its state again when it changes
    Q_SCRIPTABLE int generation() { return m_generation; }
    // "config" once the script has sent its settings to this instance (for tests/test-mode.sh)
    // test hook: where the ring (or border) of the window with this internal id was last drawn ("x,y,w,h", logical px), "" if never
    Q_SCRIPTABLE QString debugRing(const QString &id) const { if (!KlassTestHooks::enabled()) return QString(); const auto it = m_lastRing.constFind(QUuid::fromString(id)); return it == m_lastRing.constEnd() ? QString() : QStringLiteral("%1,%2,%3,%4").arg(it->x(), 0, 'f', 2).arg(it->y(), 0, 'f', 2).arg(it->width(), 0, 'f', 2).arg(it->height(), 0, 'f', 2); }
    // test hook: the insert hint now shown ("x,y,w,h"), "" when none
    Q_SCRIPTABLE QString debugHint() const { return !KlassTestHooks::enabled() ? QString() : (m_insertHint.isEmpty() ? QString() : QStringLiteral("%1,%2,%3,%4").arg(m_insertHint.x(), 0, 'f', 1).arg(m_insertHint.y(), 0, 'f', 1).arg(m_insertHint.width(), 0, 'f', 1).arg(m_insertHint.height(), 0, 'f', 1)); }
    // read-only readiness check used by tools/klass-mode; kept available outside test mode
    Q_SCRIPTABLE QString debugState() { return m_haveConfig ? QStringLiteral("config") : QStringLiteral("none"); }
    // "<Qt::MouseButtons> <Qt::KeyboardModifiers>" as numbers: the buttons and the keys held now
    Q_SCRIPTABLE QString pointerState();
    // the id of the window that has the pointer focus right now (empty: none); for the tests
    Q_SCRIPTABLE QString pointerFocus();
    // niri's warp-mouse-to-focus: moves the pointer to "x,y" in global logical coordinates
    Q_SCRIPTABLE void warpPointer(const QString &xy);
    Q_SCRIPTABLE bool isX11Window(const QString &id);
    Q_SCRIPTABLE void setDesktopRows(const QString &rows);
    // starts Klass's settings window (the same page System Settings opens from KWin Scripts > Klass > Configure); a script cannot start programs
    Q_SCRIPTABLE void openSettings(const QString &action);
    Q_SCRIPTABLE void openShortcutSettings(const QString &component);
    Q_SCRIPTABLE void reloadSettings(const QString &unused);

private:
    QHash<QUuid, QRectF> m_lastRing;
    int m_generation = KlassDBus::newGeneration();
    struct FrameWindowState
    {
        bool decoratableKnown = false;
        bool decoratable = false;
        bool decoratedKnown = false;
        bool decorated = false;
        bool expandedKnown = false;
        double expanded = 0.0;
        bool lookKnown = false;
        const Look *look = nullptr;
        bool attachedBarKnown = false;
        double attachedBar = 0.0;
        bool shadowRadiusKnown[2] = {false, false};
        double shadowRadius[2] = {0.0, 0.0};
        int shadowUnderTiled = -1;
    };
    mutable QHash<KWin::EffectWindow *, FrameWindowState> m_frameState;
    void loadSettings();
    void applySettings();
    Settings parseSettings(const QVariantMap &map, bool klassEnabled) const;
    Look parseLook(const QVariantMap &map) const;
    void applyOverride(Look &look, const QVariantMap &rule) const;
    const Look &lookOf(KWin::EffectWindow *w) const;
    double babaOffset(KWin::EffectWindow *w) const;
    void updateReach();
    void registerPointerBinds();
    // `pointer`: the command comes from a pointer bind/drag, not a keyboard shortcut
    void invokeShortcut(const QString &shortcut, bool pointer = false);
    QAction *bind(Qt::KeyboardModifiers modifiers, const QString &trigger, const QString &shortcut, int cooldownMs);
    Qt::KeyboardModifiers focusModifier() const;
    bool decoratable(KWin::EffectWindow *w) const;
    bool decorated(KWin::EffectWindow *w) const;
    // niri's tiled-state: the xdg_toplevel tiled states of every window follow the setting and the window's rule
    void syncTiledStates();
    void syncTiledState(KWin::EffectWindow *w, bool off = false);
    void queueTiledSync();
    QSet<QUuid> m_tiledSent; // windows that have been told they are tiled
    bool m_tiledPending = false;
    double radiusFor(KWin::EffectWindow *w) const;
    double shadowRadiusFor(KWin::EffectWindow *w, bool active) const;
    bool edgeCovered(KWin::EffectWindow *w) const;
    double expandedProgress(KWin::EffectWindow *w) const;
    double tabProgress(const TabGroup &group) const;
    double clock() const;
    KWin::RectF outerBounds(KWin::EffectWindow *w) const;
    void repaintAround(KWin::EffectWindow *w);
    double reach() const;
    const TabGroup *tabGroupOf(KWin::EffectWindow *w) const;
    void drawTabIndicator(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const TabGroup &group, KWin::EffectWindow *active, const KWin::RectF &frame, const KWin::Region &deviceRegion, double opacity, double progress);
    void drawShadow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, const KWin::RectF &frame, const KWin::Region &deviceRegion, double opacity);
    void drawBackdrop(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, const KWin::RectF &painted, const KWin::Region &deviceRegion, double opacity);
    void setGradient(KWin::GLShader *shader, int layer, const Gradient &gradient, const QRectF &area) const;
    template<class T> void uni(KWin::GLShader *shader, const char *name, const T &value) const;
    mutable QHash<const char *, int> m_ringLocations, m_shadowLocations, m_cornerLocations; // uniform locations, see uni()
    void clickOnTab(const QPointF &pos);
    void fillRect(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const KWin::RectF &rect, const QColor &color, const KWin::Region &deviceRegion, double opacity);

    Settings m_settings;
    double m_reach = 12;
    QVariantMap m_config;
    bool m_haveConfig = false;
    bool m_shadersReady = false;
    QVariantMap m_kwinrcMap;         // [Script-klass] as loadSettings last read it
    bool m_kwinrcEnabled = false;    // [Plugins] klassEnabled, likewise
    bool m_shapeCornersOn = true;    // [Plugins] kwin4_effect_shapecornersEnabled: Rounded Corners draws corners and outlines
    double m_shapeRadiusActive = 20, m_shapeRadiusInactive = 20; // [Round-Corners] Size / InactiveCornerRadius, for Klass's shadow
    double m_shapeSquircleBlend = 0.0; // [Round-Corners] effective squircle blend of the corners Rounded Corners cuts
    bool m_blurLoaded = false;       // a blur effect is loaded, probed at low frequency and on reconfigure
    bool m_blurProbeValid = false;
    double m_blurProbeTime = 0.0;
    void refreshBlurPresence();
    QVariantMap m_overrides;
    bool m_anyBaba = false;
    QHash<QUuid, Look> m_looks;
    QSet<QUuid> m_urgent;
    // windows this effect has told the blur effect to keep blurring
    QSet<QUuid> m_forcedBlur;
    bool m_screencastPass = false; // the pass being painted is a screencast's, not the output's
    QHash<QUuid, bool> m_viewDrawsWindow; // whether that view drew the window
    QHash<QUuid, const void *> m_textureView; // the view (output, screencast, ...) that last painted each window: its redirect texture is rendered again when another one paints it
    bool blurredBehind(KWin::EffectWindow *w);
    KWin::BlurMatch m_blur;
#ifdef KLASS_BORDER_RADIUS
    // the corner radius KWin had on a window before this effect gave it Klass's, so the blur effect rounds the blur the same way
    QHash<QUuid, KWin::BorderRadius> m_ownRadius;
    void syncBlurRadius(KWin::EffectWindow *w);
    void restoreBlurRadius(KWin::EffectWindow *w);
    void syncItemRadius(KWin::EffectWindow *w, bool klassRounds);
#endif
    struct TabHit
    {
        QList<QUuid> windows;
        QList<QRectF> rects;
        QUuid shown;
    };
    QHash<QUuid, TabHit> m_tabHits;
    const TabHit *tabHitAt(const QPointF &pos) const;
    QUuid tabBarAt(const QPointF &pos) const;
    // the icon and title of a window on its tab, drawn again only when one of these changes
    struct TabLabel
    {
        QString caption; // without the app's name (tabTitle)
        QString rawCaption;
        qint64 icon = 0;
        QSize pixels;
        QSize pending; // a new size seen once: drawn when it comes again
        QColor color;
        bool left = false;
        bool vertical = false;
        std::shared_ptr<KWin::GLTexture> texture;
    };
    QHash<QUuid, TabLabel> m_tabLabels;
    QHash<QString, QString> m_appNames; // desktop file -> its Name
    QFont m_tabFont;
    struct TabPalette {
        QColor text;
        QColor textInactive;
        QColor window;
        QColor strip;
        QColor separator;
    };
    TabPalette m_tabPalette;
    TabPalette m_tabPaletteUnfocused; // a window out of focus: the scheme's inactive Header colours
    void loadTabLabelStyle();
    void dropTabLabels(const std::function<bool(const QUuid &)> &drop);
    QColor tabTextColor(const QColor &background) const;
    QString tabTitle(KWin::EffectWindow *w);
    const TabLabel *tabLabel(KWin::EffectWindow *w, const QSize &pixels, double scale, const QColor &text, bool left, bool vertical);
    void drawTabLabel(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, const QRectF &rect, double scale, const QColor &text, bool left, const KWin::Region &deviceRegion, double opacity);
    double attachedBarOf(KWin::EffectWindow *w) const;
    KWin::RectF withAttachedBar(KWin::EffectWindow *w, const KWin::RectF &frame) const;
    bool tabsVertical() const;
    void drawAttachedTabs(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const TabGroup &group, KWin::EffectWindow *active, const KWin::RectF &frame, const KWin::Region &deviceRegion, double opacity);
    void fillRounded(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const QRectF &rect, const QVector4D &radii, const Gradient &g, const KWin::Region &deviceRegion, double opacity);
    void drawTexture(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::GLTexture *texture, const KWin::RectF &rect, const KWin::RectF &clip, const KWin::Region &deviceRegion, double opacity);
    struct TabDrag
    {
        QUuid window;
        QPointF press;
        bool dragging = false;
        QList<QUuid> sentOrder; // the tab order when the last reorder step was asked for: one step at a time
    };
    std::optional<TabDrag> m_tabDrag;
    std::unique_ptr<TabBarFilter> m_tabBarFilter;
    std::unique_ptr<KWin::GLShader> m_shadowShader;
    KConfigWatcher::Ptr m_watcher;
    KConfigWatcher::Ptr m_colorWatcher;
    QTimer m_colorReload;
    std::unique_ptr<KWin::GLShader> m_cornerShader;
    std::unique_ptr<KWin::GLShader> m_ringShader;
    KWin::EffectWindow *m_active = nullptr;
    QList<TabGroup> m_tabGroups;
    QHash<QUuid, int> m_tabGroupOf;
    QHash<QUuid, QPointF> m_visualPositions;
    struct VisualRelease
    {
        QPointF offset;
        double start = -1;
        double created = 0;
    };
    struct ParkAnim
    {
        QPointF from;
        QPointF to;
        bool toReal = false;
        double start = 0;
    };
    QHash<QUuid, ParkAnim> m_park;
    bool m_outputClickPending = false; // the last press was sent to the script as a possible output change
    QHash<QUuid, QString> m_windowOutputs;
    QHash<QUuid, double> m_windowOpacities;
    // the window going through paintWindow right now
    KWin::EffectWindow *m_painting = nullptr;
    QHash<QUuid, QPointF> m_parkPainted;
    // parked windows whose X input shape is empty (they stay over the screen but take no pointer input)
    QSet<QUuid> m_inputShaped;
    void setInputShape(KWin::EffectWindow *w, bool empty);
    // X11 windows hanging past the edge of their strip's output: the input shape holds only the part on that output
    QHash<QUuid, QRect> m_overhangShaped;
    void syncOverhangShape(KWin::EffectWindow *w, const KWin::RectF &home);
    void releaseOverhangShapes(const QSet<QUuid> &keep);
    QPointF parkedPosition(KWin::EffectWindow *w, const ParkAnim &anim) const;
    bool isParked(KWin::EffectWindow *w) const;
    void clickOnParked(const QPointF &pos);
    QHash<QUuid, QPointF> m_lastVisualOffset;
    QHash<QUuid, VisualRelease> m_releasing;
    KWin::RectF m_insertHint;
    KWin::RectF m_hintFrom; // the glide of the hint: where it came from
    double m_hintStart = 0, m_hintFadeStart = 0;
    KWin::RectF hintNow() const;
    double hintAlpha() const;
    bool hintBusy() const;
    QUuid m_hintWindow;
    struct AlphaAnim
    {
        double from = 1, to = 1, start = 0;
    };
    QHash<QUuid, AlphaAnim> m_alpha;
    double alphaOf(const QUuid &id) const;
    bool shadowUnderTiled(KWin::EffectWindow *w) const;
    KWin::RectF paintedFrameOf(KWin::EffectWindow *w) const;
    // off-screen windows of the strip stay mapped so Klass can scroll them in. KWin keeps sending frame callbacks to
    // mapped windows even when they are outside every output, so a video in a hidden column would keep rendering and
    // committing frames (and competing with the full-screen game for the compositor and the GPU). Hide the scene item and
    // suspend the client while the window is painted outside every output; KWin drives it again once it scrolls in.
    void syncOffscreenVisibility();
    void restoreOffscreenWindows();
    void restoreOffscreenWindow(KWin::EffectWindow *w);
    bool offscreenWindowStateVisible(KWin::EffectWindow *w) const;
    bool motionBusy() const;
    QSet<QUuid> m_offscreenHidden;
    // Focus blur: blur, desaturate and darken other surfaces gradually with
    // distance from the active anchor window (none at its edge, full at the radius).
    bool m_veilEnabled = false;
    bool m_veilKRunner = false;
    bool m_veilPolkit = false;
    bool m_veilChildPopups = false;
    QPointer<KWin::EffectWindow> m_veilAnchor;
    double m_veilRadius = 900.0;
    double m_veilDesaturation = 0.50;
    double m_veilBrightness = 0.03;
    double m_veilBlur = 2.0;
    bool m_veilTint = false;
    QColor m_veilTintColor;
    struct VeilAnim
    {
        double from = 0.0;
        double to = 0.0;
        double start = -1.0;
    };
    mutable VeilAnim m_veilAnim;
    bool m_veilTarget = false;
    QString m_veilScreenName;
    QRectF m_veilRect;
    double veilValue(double t) const;
    double veilMix() const;
    bool veilAnimating() const;
    void updateVeilAnimation(double t);
    KWin::EffectWindow *veilAnchorWindow() const;
    bool veilActive(const KWin::EffectWindow *w) const;
    bool m_tiledShadowsDrawn = false; // this screen paint has drawn the shadows of the tiled windows already
    std::optional<KWin::RectF> m_hintWindowPainted; // where the dragged window was really painted this frame (a touchpad drag paints it off its frame)
    void fadeTo(const QUuid &id, double to);
    void drawInsertHint(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const KWin::Region &deviceRegion);
    QHash<KWin::EffectWindow *, KWin::RectF> m_painted;
    void repaintPainted(KWin::EffectWindow *w);
    mutable QHash<KWin::EffectWindow *, ExpandedState> m_expanded;
    mutable bool m_animRunning = true;
    QHash<QUuid, std::pair<double, bool>> m_tabOpen;
    std::chrono::steady_clock::time_point m_clockStart = std::chrono::steady_clock::now();
    double m_frameTime = 0;
    bool m_warmed = false;
    void warmShaders();
    std::vector<std::unique_ptr<QAction>> m_wheelActions;
    bool m_pointerBindsRegistered = false;
    std::vector<PointerChord> m_chords;
    std::vector<PointerAxisBind> m_axisBinds;
    std::unique_ptr<PointerChordFilter> m_chordFilter;
    std::unique_ptr<PointerAxisBindFilter> m_axisBindFilter;
    std::unique_ptr<FocusModifierFilter> m_focusModifierFilter;
    std::unique_ptr<OverhangFilter> m_overhangFilter;
};

} // namespace KlassDecorations
