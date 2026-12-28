/*
    Klass decorations: rounded window corners, focus ring and borders painted with the window.
    See DecorationsEffect.h for credits. License: GPL-3.0-or-later.
*/

#include "DecorationsEffect.h"
#include "KlassFullScreen.h"

#include <core/output.h>
#include <scene/scene.h>
#include <input.h>
#include <input_event.h>
#include <pointer_input.h>
#include <virtualdesktops.h>
#include <workspace.h>
#include <main.h>
#include <options.h>
#include <window.h>
#include <scene/surfaceitem.h>
#include <scene/windowitem.h>
#include <core/colorspace.h>
#include <core/pixelgrid.h>
#include <core/renderviewport.h>
#include <effect/effecthandler.h>
#include <effect/effectwindow.h>
#include <opengl/glshader.h>
#include <opengl/glshadermanager.h>
#include <opengl/glutils.h>

#include <KConfigGroup>
#include <KDesktopFile>
#include <KSharedConfig>


#include <QDateTime>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QPointer>
#include <QStyleHints>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopedValueRollback>
#include "KlassDBus.h"
#include "MixRole.h"
#include "../common/ModifierOnly.h"
#include "../common/KlassRoles.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QLoggingCategory>
#include <xcb/shape.h>
#include <xcb/xcb.h>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>

#include <cmath>
#include <epoxy/gl.h>

// xdg_toplevel's tiled states: KWin sets them only for a window in one of its own tiles, which Klass does not use. They live in a private
// member of KWin's XdgToplevelWindow, which is reached with the member-pointer trick (an explicit instantiation may name a private
// member, so this is standard C++), and the configure that sends them is scheduled by starting the timer KWin's own scheduleConfigure
// starts. The classes are not exported, so none of their functions can be linked; the layout is what KWin's header says, and the effect
// is rebuilt for every KWin version.
#if __has_include(<xdgshellwindow.h>)
#define KLASS_XDG_TILED 1
#include <xdgshellwindow.h>
#include <window.h>
#include <QTimer>

namespace KlassPrivate
{
template<typename Tag, typename Tag::type Member>
struct Robber
{
    friend typename Tag::type privateMember(Tag)
    {
        return Member;
    }
};
struct NextStatesTag
{
    using type = KWin::XdgToplevelInterface::States KWin::XdgToplevelWindow::*;
    friend type privateMember(NextStatesTag);
};
struct ConfigureTimerTag
{
    using type = QTimer *KWin::XdgSurfaceWindow::*;
    friend type privateMember(ConfigureTimerTag);
};
template struct Robber<NextStatesTag, &KWin::XdgToplevelWindow::m_nextStates>;
template struct Robber<ConfigureTimerTag, &KWin::XdgSurfaceWindow::m_configureTimer>;
}
#endif

Q_LOGGING_CATEGORY(KLASS_DECO, "klass.decorations", QtWarningMsg)
Q_LOGGING_CATEGORY(KLASS_PAINT, "klass.decorations.paint", QtWarningMsg)

namespace KlassDecorations
{

namespace
{
constexpr int CaptureRole = 0x4B495249;
// set on a parked window (see setParkedPositions): the offset from its real top-left corner to where it is painted
constexpr int ParkedOffsetRole = 0x4B495250;
constexpr double DraggedAlpha = 0.9; // a carried window stays almost opaque: it reads as lifted, not as a ghost
QString shaderPath(const QString &name)
{
    return QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("kwin/shaders/") + name);
}

Gradient solid(const QColor &color)
{
    Gradient g;
    g.from = g.to = color;
    g.angle = 0;
    return g;
}

// a tab's gradient for its state (0 active, 1 inactive, 2 urgent): its own, else the focus ring's or the border's
Gradient tabGradient(const Look &look, int state, double alpha)
{
    Gradient g = look.tabColors.set[state] ? look.tabColors.colors[state] : (look.ring.enabled ? look.ring.colors[state] : look.border.colors[state]);
    g.from.setAlphaF(g.from.alphaF() * alpha);
    g.to.setAlphaF(g.to.alphaF() * alpha);
    return g;
}

// WCAG's relative luminance of an sRGB colour
double luminance(const QColor &c)
{
    auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
}

bool parseGradient(const QString &text, Gradient &out)
{
    Gradient g;
    bool haveFrom = false, haveTo = false;
    for (const auto &[name, value] : KlassColor::gradientParts(text)) {
        if (name == QLatin1String("from")) {
            haveFrom = KlassColor::parse(value, g.from);
        } else if (name == QLatin1String("to")) {
            haveTo = KlassColor::parse(value, g.to);
        } else if (name == QLatin1String("angle")) {
            g.angle = value.toDouble();
        } else if (name == QLatin1String("relative-to")) {
            g.viewRelative = value == QLatin1String("workspace-view");
        } else if (name == QLatin1String("in")) {
            const QStringList words = value.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            static const QStringList spaces = {QStringLiteral("srgb"), QStringLiteral("srgb-linear"), QStringLiteral("oklab"), QStringLiteral("oklch")};
            static const QStringList hues = {QStringLiteral("shorter"), QStringLiteral("longer"), QStringLiteral("increasing"), QStringLiteral("decreasing")};
            if (!words.isEmpty()) {
                g.space = std::max(0, int(spaces.indexOf(words[0])));
            }
            if (words.size() > 1) {
                g.hue = std::max(0, int(hues.indexOf(words[1])));
            }
        }
    }
    if (!haveFrom || !haveTo) {
        return false;
    }
    out = g;
    return true;
}

QString str(const QVariantMap &m, const char *key, const QString &def = QString())
{
    const auto it = m.constFind(QLatin1String(key));
    return it == m.constEnd() ? def : it->toString();
}
bool flag(const QVariantMap &m, const char *key, bool def)
{
    const auto it = m.constFind(QLatin1String(key));
    if (it == m.constEnd()) {
        return def;
    }
    const QString s = it->toString().toLower();
    return !(s == QLatin1String("false") || s == QLatin1String("0") || s.isEmpty());
}
int integer(const QVariantMap &m, const char *key, int def)
{
    const auto it = m.constFind(QLatin1String(key));
    bool ok = false;
    const double v = it == m.constEnd() ? def : it->toDouble(&ok);
    return it == m.constEnd() || !ok ? def : int(std::lround(v));
}
double real(const QVariantMap &m, const char *key, double def)
{
    const auto it = m.constFind(QLatin1String(key));
    bool ok = false;
    const double v = it == m.constEnd() ? def : it->toDouble(&ok);
    return it == m.constEnd() || !ok ? def : v;
}

// the colour and the gradient of a state: niri's gradient wins when both are set
Gradient paint(const QVariantMap &m, const QString &colorKey, const QString &gradientKey, const QColor &fallback)
{
    Gradient g;
    if (parseGradient(m.value(gradientKey).toString(), g)) {
        return g;
    }
    return solid(KlassColor::parseOr(m.value(colorKey).toString(), fallback));
}

// The vertices Klass hands to its shaders are in logical pixels, but viewport.projectionMatrix() maps device pixels (KWin's
// item renderer multiplies the scale in itself); without the scale everything lands at frame / scale.
QMatrix4x4 logicalProjection(const KWin::RenderViewport &viewport)
{
    QMatrix4x4 m = viewport.projectionMatrix();
    m.scale(viewport.scale());
    return m;
}

// Klass's colours are sRGB; the shaders convert them to the encoding and gamut of the output being painted, like KWin's own
// effects do (matters under HDR or a wide-gamut ICC profile).
void setOutputColorspace(KWin::GLShader *shader, const KWin::RenderTarget &renderTarget)
{
    shader->setColorspaceUniforms(KWin::ColorDescription::sRGB, renderTarget.colorDescription(), KWin::RenderingIntent::Perceptual);
}

void appendQuads(std::vector<QVector2D> &vertices, const KWin::RenderViewport &viewport, const KWin::Region &deviceRegion, const KWin::RectF &rect)
{
    for (const KWin::Rect &deviceRect : deviceRegion.rects()) {
        const KWin::RectF part = viewport.mapFromDeviceCoordinates(KWin::RectF(deviceRect)).intersected(rect);
        if (part.isEmpty()) {
            continue;
        }
        const QVector2D tl(part.left(), part.top()), tr(part.right(), part.top());
        const QVector2D bl(part.left(), part.bottom()), br(part.right(), part.bottom());
        for (const QVector2D &v : {tl, tr, bl, bl, tr, br}) {
            vertices.push_back(v);
        }
    }
}

// Saves and restores the global GL blend state around our draws, like MirrorEffect::drawConverted does.
struct BlendStateGuard
{
    GLboolean enabled = glIsEnabled(GL_BLEND);
    GLint srcRgb = GL_ONE, dstRgb = GL_ZERO, srcAlpha = GL_ONE, dstAlpha = GL_ZERO;
    BlendStateGuard()
    {
        glGetIntegerv(GL_BLEND_SRC_RGB, &srcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &dstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
    }
    ~BlendStateGuard()
    {
        glBlendFuncSeparate(srcRgb, dstRgb, srcAlpha, dstAlpha);
        if (enabled) {
            glEnable(GL_BLEND);
        } else {
            glDisable(GL_BLEND);
        }
    }
};

template<typename Vertex>
void renderBlended(const std::vector<Vertex> &vertices)
{
    if (vertices.empty()) {
        return;
    }
    const BlendStateGuard blendGuard;
    KWin::GLVertexBuffer *vbo = KWin::GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setVertices(vertices);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->render(GL_TRIANGLES);
}

// like niri's tab_rects: the rectangle of every tab of an indicator beside `area`; `progress` is the open animation
QList<QRectF> tabRects(const Settings &s, int count, const QRectF &area, double scale, double progress)
{
    auto round = [scale](double v) { return std::round(v * scale) / scale; };
    auto round1 = [scale](double v) { return std::max(1 / scale, std::round(v * scale) / scale); };
    auto floor1 = [scale](double v) { return std::max(1 / scale, std::floor(v * scale) / scale); };
    const double width = round1(s.tabWidth);
    const double gap = std::copysign(round1(std::abs(double(s.tabGap))), double(s.tabGap));
    const double gapsShortest = round1(s.tabGapsBetween);
    const bool vertical = s.tabPosition == QLatin1String("left") || s.tabPosition == QLatin1String("right");
    const double side = vertical ? area.height() : area.width();
    const double minLength = round(side * std::clamp(s.tabLength, 0.0, 2.0));
    const double pixel = 1 / scale;
    // px_per_tab is worked out before the animation touches gaps_between
    const double shortest = count * (pixel + gapsShortest) - gapsShortest;
    const double requested = std::max(minLength, shortest);
    double perTab = (requested + gapsShortest) / count - gapsShortest;
    perTab *= progress;
    const double gapsBetween = round(s.tabGapsBetween * progress);
    const double length = count * (perTab + gapsBetween) - gapsBetween;
    perTab = floor1(perTab);
    const double floored = count * (perTab + gapsBetween) - gapsBetween;
    int onesLeft = std::max(0, int(std::lround((length - floored) / pixel)));
    const double across = -gap - width;
    const double along = round((side - length) / 2);
    double x, y;
    if (s.tabPosition == QLatin1String("right")) {
        x = area.width() + gap;
        y = along;
    } else if (s.tabPosition == QLatin1String("top")) {
        x = along;
        y = across;
    } else if (s.tabPosition == QLatin1String("bottom")) {
        x = along;
        y = area.height() + gap;
    } else {
        x = across;
        y = along;
    }
    x += area.x();
    y += area.y();
    QList<QRectF> rects;
    for (int i = 0; i < count; ++i) {
        double size = perTab;
        if (onesLeft > 0) {
            --onesLeft;
            size += pixel;
        }
        rects.push_back(vertical ? QRectF(x, y, width, size) : QRectF(x, y, size, width));
        if (vertical) {
            y += size + gapsBetween;
        } else {
            x += size + gapsBetween;
        }
    }
    return rects;
}

} // namespace

double Effect::clock() const
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_clockStart).count();
}

// setUniform by name asks the driver for the location each time; the locations of a shader never change, so they are asked once.
// The key is the address of the name (the callers pass string literals), a shader of ours only.
template<class T>
void Effect::uni(KWin::GLShader *shader, const char *name, const T &value) const
{
    QHash<const char *, int> &locations = shader == m_ringShader.get() ? m_ringLocations : shader == m_shadowShader.get() ? m_shadowLocations : m_cornerLocations;
    auto it = locations.find(name);
    if (it == locations.end()) {
        it = locations.insert(name, shader->uniformLocation(name));
    }
    if (*it >= 0) {
        shader->setUniform(*it, value);
    }
}

// like niri's expanded_progress: a spring from 0 to 1 when the window becomes full screen or reaches the screen edges
double Effect::expandedProgress(KWin::EffectWindow *w) const
{
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->expandedKnown) {
        return cached->expanded;
    }
    bool expanded = w->isFullScreen() && !w->screen();
    if (!expanded) {
        if (const auto *output = w->screen()) {
            const KWin::RectF screen = output->geometry();
            const KWin::RectF frame = w->frameGeometry();
            expanded = frame.width() >= screen.width() - 0.5 && frame.height() >= screen.height() - 0.5;
            if (!expanded && w->isNormalWindow()) {
                const auto area = KWin::effects->clientArea(KWin::MaximizeArea, w);
                expanded = area.width() > 0 && frame.width() >= area.width() - 0.5 && frame.height() >= area.height() - 0.5
                    && frame.left() <= area.left() + 0.5 && frame.top() <= area.top() + 0.5;
            }
        }
    }
    ExpandedState &s = m_expanded[w];
    const double t = m_frameTime;
    const double target = expanded ? 1.0 : 0.0;
    const double factor = NiriAnim::timeFactor();
    const double speed = factor > 0 ? 1.0 / factor : 0;
    auto value = [&]() {
        if (speed <= 0) {
            return s.to;
        }
        return s.from + (s.to - s.from) * NiriAnim::resizeSpring().value((t - s.start) * speed);
    };
    if (!s.known) {
        s = ExpandedState{target, target, t, true};
    } else if (s.to != target) {
        s = ExpandedState{value(), target, t, true};
    }
    if (s.from != s.to) {
        m_animRunning = true;
    }
    const double result = value();
    FrameWindowState &state = m_frameState[w];
    state.expanded = result;
    state.expandedKnown = true;
    return result;
}

// niri's tab indicator open animation
double Effect::tabProgress(const TabGroup &group) const
{
    const auto it = m_tabOpen.constFind(group.windows.first());
    if (it == m_tabOpen.constEnd()) {
        return 1.0;
    }
    const double factor = NiriAnim::timeFactor();
    const double speed = factor > 0 ? 1.0 / factor : 0;
    const double t = (m_frameTime - it->first) * speed;
    if (speed <= 0) {
        return 1.0;
    }
    if (it->second) {
        return std::max(0.0, NiriAnim::openAnim().value(t));
    }
    return std::max(0.0, 1.0 - NiriAnim::moveSpring().value(t));
}

void Effect::refreshBlurPresence()
{
    m_blurLoaded = KWin::effects->isEffectLoaded(QStringLiteral("blur")) || KWin::effects->isEffectLoaded(QStringLiteral("better_blur_dx")) || KWin::effects->isEffectLoaded(QStringLiteral("glass")) || KWin::effects->isEffectLoaded(QStringLiteral("glassfix")) || KWin::effects->isEffectLoaded(QStringLiteral("glasspatched"));
    m_blurProbeTime = m_frameTime;
    m_blurProbeValid = true;
}

void Effect::prePaintScreen(KWin::ScreenPrePaintData &data KLASS_PT_DECL)
{
    if (!m_shadersReady) {
        KWin::OffscreenEffect::prePaintScreen(data KLASS_PT_ARG);
        return;
    }
    // per-frame lookups/derived state for the windows are only valid for the frame being painted
    m_frameState.clear();
    // A screencast paints the scene again with a view of its own, on its own timer: the animations belong to the output's
    // frames, the screencast shows the time of the last of them
    m_screencastPass = data.view && !data.view->backendOutput();
    if (!m_screencastPass) {
        m_frameTime = clock();
        updateVeilAnimation(m_frameTime);
        // plugin changes are not announced as kwinrc edits: probe the blur effect at a low frequency (a load/unload is
        // noticed within a second), and immediately on reconfigure / Plugins conflict resolution
        if (!m_blurProbeValid || m_frameTime - m_blurProbeTime >= 1.0) {
            refreshBlurPresence();
        }
        syncOffscreenVisibility();
    }
    KWin::OffscreenEffect::prePaintScreen(data KLASS_PT_ARG);
}

// KWin's WindowItem::computeVisibility() ignores geometry: a mapped window outside every output is still "visible" to
// KWin, gets frame callbacks on every presented frame and its Wayland client keeps rendering. Klass scrolls columns out
// of view instead of minimizing them, so stop that for windows that are really outside every output.
bool Effect::offscreenWindowStateVisible(KWin::EffectWindow *w) const
{
    KWin::Window *window = w->window();
    return window && !w->isDeleted() && window->readyForPainting()
        && w->isOnCurrentDesktop() && w->isOnCurrentActivity()
        && !w->isMinimized() && !w->isHidden() && !w->isHiddenByShowDesktop();
}

bool Effect::motionBusy() const
{
    QObject *motion = KWin::effects->property("klassMotionObject").value<QObject *>();
    if (!motion) {
        return false;
    }
    int busy = 0;
    return QMetaObject::invokeMethod(motion, "debugBusy", Qt::DirectConnection, Q_RETURN_ARG(int, busy)) && busy > 0;
}

void Effect::restoreOffscreenWindow(KWin::EffectWindow *w)
{
    if (!w || !m_offscreenHidden.remove(w->internalId())) {
        return;
    }
    if (offscreenWindowStateVisible(w)) {
        if (KWin::WindowItem *item = w->windowItem(); item && !item->explicitVisible()) {
            item->setVisible(true);
        }
        if (KWin::Window *window = w->window(); window->isSuspended()) {
            window->setSuspended(false);
        }
    }
}

void Effect::restoreOffscreenWindows()
{
    const QSet<QUuid> hidden = m_offscreenHidden;
    for (const QUuid &id : hidden) {
        if (KWin::EffectWindow *w = KWin::effects->findWindow(id)) {
            restoreOffscreenWindow(w);
        }
    }
    m_offscreenHidden.clear();
}

void Effect::syncOffscreenVisibility()
{
    if (!m_settings.klassEnabled || !isActive() || KWin::effects->isScreenLocked()) {
        restoreOffscreenWindows();
        return;
    }
    // the overview, a desktop switch and touchpad gestures paint windows at their own positions (possibly outside the
    // strip), and while a window animates its painted place can differ from its real geometry: leave everything alone
    // during those, and stop hiding again once the motion effect is at rest
    const bool swipeVisual = KWin::effects->property("klassSwipeVisual").toBool()
        || KWin::effects->property("klassSwipeSettling").toBool();
    if (KWin::effects->activeFullScreenEffect() || swipeVisual) {
        restoreOffscreenWindows();
        return;
    }
    QList<QRectF> outputs;
    for (KWin::LogicalOutput *output : KWin::effects->screens()) {
        if (output) {
            outputs.append(QRectF(output->geometry()));
        }
    }
    if (outputs.isEmpty()) {
        restoreOffscreenWindows();
        return;
    }
    const bool animating = motionBusy();
    KWin::EffectWindow *active = KWin::effects->activeWindow();
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        if (!w || w->isDeleted() || !w->window()) {
            continue;
        }
        const QUuid id = w->internalId();
        // only windows Klass lays out and decorates; panels, docks, menus, popups and other shell surfaces stay KWin's
        if (!decoratable(w)) {
            restoreOffscreenWindow(w);
            continue;
        }
        if (!offscreenWindowStateVisible(w)) {
            // KWin's own visibility handling (minimized, another desktop, lock screen, ...) owns the item now
            m_offscreenHidden.remove(id);
            continue;
        }
        if (w == active || w->isUserMove() || w->isUserResize() || id == m_hintWindow || w->window()->isOffscreenRendering()) {
            // thumbnails and window recordings ask KWin to render the window off-screen; keep it driven for them
            restoreOffscreenWindow(w);
            continue;
        }
        const KWin::RectF painted = paintedFrameOf(w);
        bool onScreen = false;
        for (const QRectF &output : std::as_const(outputs)) {
            if (QRectF(painted).intersects(output)) {
                onScreen = true;
                break;
            }
        }
        if (onScreen) {
            restoreOffscreenWindow(w);
        } else if (!animating) {
            if (KWin::WindowItem *item = w->windowItem(); item && item->explicitVisible()) {
                item->setVisible(false);
            }
            if (KWin::Window *window = w->window(); !window->isSuspended()) {
                window->setSuspended(true);
            }
            m_offscreenHidden.insert(id);
        }
    }
}

// the first draw with a shader makes the driver compile it, which costs 10-30 ms: done once a few seconds after load into a throwaway texture
void Effect::warmShaders()
{
    m_warmed = true;
    if (!m_cornerShader || !m_ringShader || !m_shadowShader || !KWin::effects->isOpenGLCompositing()) {
        return;
    }
    const auto texture = KWin::GLTexture::allocate(GL_RGBA8, QSize(64, 64));
    if (!texture) {
        return;
    }
    KWin::GLFramebuffer fbo(texture.get());
    if (!fbo.valid()) {
        return;
    }
    GLint viewportBefore[4];
    glGetIntegerv(GL_VIEWPORT, viewportBefore);
    GLint drawFboBefore = 0, readFboBefore = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFboBefore);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFboBefore);
    const BlendStateGuard blendGuard;
    KWin::GLFramebuffer::pushFramebuffer(&fbo);
    glViewport(0, 0, 64, 64);
    QMatrix4x4 projection;
    projection.ortho(0, 64, 64, 0, -1, 1);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    KWin::ShaderManager::instance()->pushShader(m_cornerShader.get());
    m_cornerShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, projection);
    uni(m_cornerShader.get(), "radius", 8.0f);
    uni(m_cornerShader.get(), "windowSize", QVector2D(64, 64));
    uni(m_cornerShader.get(), "windowExpandedSize", QVector2D(64, 64));
    uni(m_cornerShader.get(), "windowTopLeft", QVector2D(0, 0));
    uni(m_cornerShader.get(), "veilActiveRect", QVector4D(0, 0, 0, 0));
    uni(m_cornerShader.get(), "veilWindowOrigin", QVector2D(0, 0));
    uni(m_cornerShader.get(), "veilRadius", 0.0f);
    uni(m_cornerShader.get(), "veilBlurPx", 0.0f);
    uni(m_cornerShader.get(), "veilDesat", 0.0f);
    uni(m_cornerShader.get(), "veilBright", 0.0f);
    uni(m_cornerShader.get(), "veilTint", 0.0f);
    uni(m_cornerShader.get(), "veilTintColor", QVector3D(0, 0, 0));
    uni(m_cornerShader.get(), "opaqueMaskRadius", 0.0f);
    uni(m_cornerShader.get(), "opaqueMaskSquircle", 0.0f);
    texture->render(QSizeF(64, 64));
    KWin::ShaderManager::instance()->popShader();
    KWin::ShaderManager::instance()->pushShader(m_ringShader.get());
    m_ringShader->setColorspaceUniforms(KWin::ColorDescription::sRGB, KWin::ColorDescription::sRGB, KWin::RenderingIntent::Perceptual); // the texture is sRGB: no conversion
    m_ringShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, projection);
    uni(m_ringShader.get(), "rect", QVector4D(8, 8, 48, 48));
    uni(m_ringShader.get(), "radii", QVector4D(8, 8, 8, 8));
    uni(m_ringShader.get(), "bands", QVector2D(2, 2));
    uni(m_ringShader.get(), "layers", QVector3D(1, 1, 1));
    uni(m_ringShader.get(), "pixel", 1.0f);
    uni(m_ringShader.get(), "alpha", 0.0f);
    for (int i = 0; i < 3; ++i) {
        setGradient(m_ringShader.get(), i, Gradient(), QRectF(0, 0, 64, 64));
    }
    const std::vector<QVector2D> vertices{{0, 0}, {64, 0}, {0, 64}, {0, 64}, {64, 0}, {64, 64}};
    KWin::GLVertexBuffer *vbo = KWin::GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setVertices(vertices);
    vbo->render(GL_TRIANGLES);
    KWin::ShaderManager::instance()->popShader();
    KWin::ShaderManager::instance()->pushShader(m_shadowShader.get());
    m_shadowShader->setColorspaceUniforms(KWin::ColorDescription::sRGB, KWin::ColorDescription::sRGB, KWin::RenderingIntent::Perceptual); // the texture is sRGB: no conversion
    m_shadowShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, projection);
    uni(m_shadowShader.get(), "box", QVector4D(8, 8, 48, 48));
    uni(m_shadowShader.get(), "boxRadius", 8.0f);
    uni(m_shadowShader.get(), "sigma", 4.0f);
    uni(m_shadowShader.get(), "window", QVector4D(8, 8, 48, 48));
    uni(m_shadowShader.get(), "windowRadii", QVector4D(8, 8, 8, 8));
    uni(m_shadowShader.get(), "cutout", 1.0f);
    uni(m_shadowShader.get(), "color", QVector4D(0, 0, 0, 0));
    uni(m_shadowShader.get(), "pixel", 1.0f);
    vbo->reset();
    vbo->setVertices(vertices);
    vbo->render(GL_TRIANGLES);
    KWin::ShaderManager::instance()->popShader();
    glDisable(GL_BLEND);
    KWin::GLFramebuffer::popFramebuffer();
    glViewport(viewportBefore[0], viewportBefore[1], viewportBefore[2], viewportBefore[3]);
    // leave the framebuffer bindings as they were, and log if anything was off
    GLint drawFboAfter = 0, readFboAfter = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFboAfter);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFboAfter);
    if (drawFboAfter != drawFboBefore || readFboAfter != readFboBefore) {
        qCWarning(KLASS_DECO) << "shader warm-up changed the framebuffer binding" << drawFboBefore << readFboBefore << "->" << drawFboAfter << readFboAfter << "(restored)";
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFboBefore);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFboBefore);
    }
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        qCWarning(KLASS_DECO) << "shader warm-up left GL error" << Qt::hex << error;
    }
}

void Effect::postPaintScreen()
{
    if (!m_shadersReady) {
        KWin::OffscreenEffect::postPaintScreen();
        return;
    }
    if (m_screencastPass) {
        // the animations are advanced (and their repaints asked for) by the output's frames only
        KWin::OffscreenEffect::postPaintScreen();
        return;
    }
    if (!m_warmed && std::chrono::steady_clock::now() - m_clockStart > std::chrono::seconds(6)) {
        warmShaders();
    }
    const bool busy = m_animRunning || m_anyBaba || hintBusy() || veilAnimating();
    if (busy) {
        const double factor = NiriAnim::timeFactor();
        const double speed = factor > 0 ? 1.0 / factor : 0;
        bool again = false;
        for (auto it = m_expanded.begin(); it != m_expanded.end();) {
            if (it.key()->isDeleted() && it->to == 1) {
                it = m_expanded.erase(it);
                continue;
            }
            if (it->from != it->to && speed > 0 && !NiriAnim::resizeSpring().isDone((m_frameTime - it->start) * speed)) {
                again = true;
            }
            ++it;
        }
        for (auto it = m_park.begin(); it != m_park.end();) {
            const bool done = factor <= 0 || NiriAnim::moveSpring().isDone((m_frameTime - it->start) * speed);
            if (it->toReal && done) {
                m_parkPainted.remove(it.key());
                it = m_park.erase(it);
                again = true;
                continue;
            }
            if (!done) {
                again = true;
            }
            ++it;
        }
        if (hintBusy()) {
            again = true;
        }
        for (auto it = m_alpha.begin(); it != m_alpha.end();) {
            const bool done = speed <= 0 || NiriAnim::moveSpring().isDone((m_frameTime - it->start) * speed);
            if (done && it->to == 1.0) {
                it = m_alpha.erase(it);
                again = true;
            } else {
                again = again || !done;
                ++it;
            }
        }
        for (auto it = m_tabOpen.begin(); it != m_tabOpen.end();) {
            const double length = it->second ? NiriAnim::openAnim().duration() : NiriAnim::moveSpring().duration();
            if (speed <= 0 || (m_frameTime - it->first) * speed >= length) {
                it = m_tabOpen.erase(it);
                again = true;
            } else {
                again = true;
                ++it;
            }
        }
        for (auto it = m_releasing.begin(); it != m_releasing.end();) {
            if (it->start < 0 && m_frameTime - it->created > 0.3) {
                it->start = m_frameTime;
            }
            if (it->start >= 0 && (speed <= 0 || NiriAnim::moveSpring().isDone((m_frameTime - it->start) * speed))) {
                it = m_releasing.erase(it);
                again = true;
            } else {
                again = true;
                ++it;
            }
        }
        if (m_anyBaba) {
            again = true;
        }
        if (veilAnimating()) {
            again = true;
        } else if (m_veilAnim.from != m_veilAnim.to) {
            m_veilAnim.from = m_veilAnim.to;
        }
        if (again) {
            KWin::effects->addRepaintFull();
        }
        m_animRunning = again;
    }
    KWin::OffscreenEffect::postPaintScreen();
}

// Issue 124: a tiled column scrolled partly past the edge shared with another output is painted only on its own output
// (paintWindow), but its frame still reaches over the neighbour, so KWin's hit test (InputRedirection::findToplevel:
// the topmost window whose frame and input region contain the point, no hook for a plugin) sends the pointer to the
// invisible part. This filter runs after KWin chose the focus and before anything uses it (window actions, activation,
// the Wayland seat's forward filter): if the focus is a clipped window under the pointer outside its output, the
// focus goes to the topmost window that really shows there, or to what is under it when nothing does.
class OverhangFilter : public KWin::InputEventFilter
{
public:
    explicit OverhangFilter(Effect *effect)
        : KWin::InputEventFilter(KWin::InputFilterOrder::GlobalShortcut)
        , m_effect(effect)
    {
    }
    bool pointerMotion(KWin::PointerMotionEvent *) override
    {
        m_effect->correctPointerFocus(false);
        return false;
    }
    bool pointerButton(KWin::PointerButtonEvent *event) override
    {
        // the press itself is already counted as held; a second held button means the grab started earlier
        m_effect->correctPointerFocus(event->state == KWin::PointerButtonState::Pressed && (event->buttons & ~event->button) == 0);
        return false;
    }
    bool pointerAxis(KWin::PointerAxisEvent *) override
    {
        m_effect->correctPointerFocus(false);
        return false;
    }

private:
    Effect *m_effect;
};

// "MouseBack+WheelScrollDown=focus-right": a held mouse button as the modifier of the wheel. KWin's axis shortcuts take
// keyboard modifiers only, so this filter does it. The press of a button used that way is held back until it is known
// what it was for: if the wheel turned while the button was down, neither the press nor the release reaches anything;
// if it did not, both are sent on as a plain click when the button comes up, so Back and Forward still work in apps
// (KWin's own ButtonRebindsFilter sends events from inside a filter the same way).
class PointerChordFilter : public KWin::InputEventFilter
{
public:
    explicit PointerChordFilter(Effect *effect)
        : KWin::InputEventFilter(KWin::InputFilterOrder::Effects)
        , m_effect(effect)
    {
    }

    bool pointerButton(KWin::PointerButtonEvent *event) override
    {
        if (m_replaying) {
            return false;
        }
        if (m_held != Qt::NoButton && event->button == m_held) {
            if (event->state == KWin::PointerButtonState::Pressed) {
                // the release went to a filter before this one (the lock screen): start over
                hold(event);
                return true;
            }
            m_held = Qt::NoButton;
            if (!m_used) {
                replay(event);
            }
            return true;
        }
        if (m_held == Qt::NoButton && event->state == KWin::PointerButtonState::Pressed && m_effect->isChordButton(event->button)) {
            hold(event);
            return true;
        }
        return false;
    }

    bool pointerAxis(KWin::PointerAxisEvent *event) override
    {
        if (m_held == Qt::NoButton && !m_replaying && m_effect->tabWheelEnabled()) {
            // a plain wheel over a tab indicator switches tabs; touchpad scrolling (fingers, continuous) is left alone; emulated wheels (remote desktop) report an unknown source
            const bool wheel = event->source != KWin::PointerAxisSource::Finger && event->source != KWin::PointerAxisSource::Continuous && event->deltaV120 != 0;
            const bool plain = !(event->modifiers & (Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier)) && event->buttons == Qt::NoButton;
            if (wheel && plain && m_effect->tabIndicatorAt(event->position)) {
                // one step per notch (120), also for high-resolution wheels; down and right go to the next tab
                m_tabSum += event->deltaV120;
                while (std::abs(m_tabSum) >= 120) {
                    const bool positive = m_tabSum > 0;
                    m_tabSum -= positive ? 120 : -120;
                    m_effect->wheelOnTab(event->position, positive ? 1 : -1);
                }
                return true;
            }
            m_tabSum = 0;
        }
        if (m_held == Qt::NoButton || m_replaying) {
            return false;
        }
        // any scrolling makes the press a chord, so it is not sent on as a click afterwards
        m_used = true;
        if ((event->source != KWin::PointerAxisSource::Wheel && event->source != KWin::PointerAxisSource::WheelTilt) || event->deltaV120 == 0) {
            return true;
        }
        // one step per notch (120), also for high-resolution wheels that send parts of one; a positive delta is down
        // or right, as for KWin's wheel shortcuts
        const bool vertical = event->orientation == Qt::Vertical;
        int &sum = vertical ? m_sumV : m_sumH;
        sum += event->deltaV120;
        while (std::abs(sum) >= 120) {
            const bool positive = sum > 0;
            sum -= positive ? 120 : -120;
            const KWin::PointerAxisDirection direction = vertical ? (positive ? KWin::PointerAxisDown : KWin::PointerAxisUp)
                                                                  : (positive ? KWin::PointerAxisRight : KWin::PointerAxisLeft);
            m_effect->runChord(m_held, event->modifiers, direction);
        }
        return true;
    }

private:
    void hold(KWin::PointerButtonEvent *event)
    {
        m_held = event->button;
        m_native = event->nativeButton;
        m_pressTime = event->timestamp;
        m_device = event->device;
        m_used = false;
        m_sumV = 0;
        m_sumH = 0;
    }

    void replay(KWin::PointerButtonEvent *release)
    {
        KWin::PointerInputRedirection *pointer = KWin::input() ? KWin::input()->pointer() : nullptr;
        if (!pointer) {
            return;
        }
        m_replaying = true;
        pointer->processButton(m_native, KWin::PointerButtonState::Pressed, m_pressTime, m_device.data());
        pointer->processButton(m_native, KWin::PointerButtonState::Released, release->timestamp, m_device.data());
        m_replaying = false;
    }

    Effect *m_effect;
    Qt::MouseButton m_held = Qt::NoButton;
    quint32 m_native = 0;
    std::chrono::microseconds m_pressTime{0};
    QPointer<KWin::InputDevice> m_device;
    bool m_used = false;
    bool m_replaying = false;
    int m_sumV = 0;
    int m_sumH = 0;
    int m_tabSum = 0;
};

// pointerBinds' wheel shortcuts. KWin's own axis shortcuts are matched before any an effect registers, and its
// VirtualDesktopManager binds Meta+Alt+wheel to the neighbouring desktop; a Klass bind on that combination would never
// run. This filter sits before KWin's global shortcut filter and runs the configured bind itself.
class PointerAxisBindFilter : public KWin::InputEventFilter
{
public:
    explicit PointerAxisBindFilter(Effect *effect)
        : KWin::InputEventFilter(KWin::InputFilterOrder::TabBox)
        , m_effect(effect)
    {
    }

    bool pointerAxis(KWin::PointerAxisEvent *event) override
    {
        const double raw = event->delta != 0 ? event->delta : double(event->deltaV120);
        KWin::PointerAxisDirection direction = KWin::PointerAxisDirection::PointerAxisUp;
        if (event->orientation == Qt::Horizontal) {
            if (raw > 0) {
                direction = KWin::PointerAxisRight;
            } else if (raw < 0) {
                direction = KWin::PointerAxisLeft;
            }
        } else {
            if (raw > 0) {
                direction = KWin::PointerAxisDown;
            } else if (raw < 0) {
                direction = KWin::PointerAxisUp;
            }
        }
        const Qt::KeyboardModifiers modifiers = event->modifiers & (Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
        double &sum = event->orientation == Qt::Horizontal ? m_sumH : m_sumV;
        if (!m_effect->hasAxisBind(modifiers, direction)) {
            sum = 0;
            return false;
        }
        // one step per notch, like KWin's MouseWheelAccumulator: high-resolution wheels send parts of one
        const double delta = event->deltaV120 != 0 ? event->deltaV120 / 120.0 : event->delta / 15.0;
        if (std::signbit(sum) != std::signbit(delta)) {
            sum = 0;
        }
        sum += delta;
        if (std::abs(sum) >= 1.0) {
            const double whole = std::trunc(sum);
            sum -= whole;
            for (int i = 0; i < int(std::abs(whole)); ++i) {
                m_effect->runAxisBind(modifiers, direction);
            }
        }
        return true;
    }

private:
    Effect *m_effect;
    double m_sumV = 0;
    double m_sumH = 0;
};

// focus-follows-mouse assigned to a held key: KWin scripts see no key events, so this filter watches the modifiers and
// asks the script to focus the window under the pointer the moment the key goes down
class FocusModifierFilter : public KWin::InputEventFilter
{
public:
    explicit FocusModifierFilter(Effect *effect)
        : KWin::InputEventFilter(KWin::InputFilterOrder::WindowSelector)
        , m_effect(effect)
        , m_previous(KWin::input() ? KWin::input()->keyboardModifiers() : Qt::KeyboardModifiers())
    {
    }

    bool keyboardKey(KWin::KeyboardKeyEvent *event) override
    {
        const Qt::KeyboardModifiers mask = Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
        const Qt::KeyboardModifiers now = event->modifiers & mask;
        if (event->state == KWin::KeyboardKeyState::Pressed) {
            m_effect->focusModifierKey(now, m_previous);
        }
        m_previous = now;
        return false;
    }

private:
    Effect *m_effect;
    Qt::KeyboardModifiers m_previous;
};

// The tab bar (tabIndicatorStyle "tabs") takes the presses on its tabs, so they do not reach what is under the bar (a click
// on Plasma's desktop, a middle click that pastes a note there): left switches tabs and drags them, middle closes the
// window. A drag that leaves the bar becomes KWin's move of the window, whose filter comes before this one and takes
// the rest of it, the release included.
class TabBarFilter : public KWin::InputEventFilter
{
public:
    // after KWin's popups (a click outside closes them) and its window move
    explicit TabBarFilter(Effect *effect)
        : KWin::InputEventFilter(KWin::InputFilterOrder::Decoration)
        , m_effect(effect)
    {
    }

    bool pointerButton(KWin::PointerButtonEvent *event) override
    {
        if (event->state == KWin::PointerButtonState::Pressed) {
            if (event->buttons == event->button) {
                // the first button down: a release KWin's move took before this filter ends nothing here
                m_button = Qt::NoButton;
            }
            if (m_button == Qt::NoButton && (event->button == Qt::LeftButton || event->button == Qt::MiddleButton)
                && event->buttons == event->button && m_effect->pressOnTabBar(event->button, event->position)) {
                m_button = event->button;
                m_moving = false;
                return true;
            }
            return false;
        }
        if (m_button == Qt::NoButton || event->button != m_button) {
            return false;
        }
        m_button = Qt::NoButton;
        if (m_moving) {
            return false;
        }
        m_effect->releaseOnTabBar(event->button, event->position);
        return true;
    }

    bool pointerMotion(KWin::PointerMotionEvent *event) override
    {
        if (m_button == Qt::LeftButton && !m_moving && !m_effect->dragOnTabBar(event->position)) {
            m_moving = true;
        }
        return false;
    }

private:
    Effect *m_effect;
    Qt::MouseButton m_button = Qt::NoButton;
    bool m_moving = false;
};

Effect::Effect()
{
    m_cornerShader = KWin::ShaderManager::instance()->generateShaderFromFile(
        KWin::ShaderTrait::MapTexture | KWin::ShaderTrait::RoundedCorners, QString(), shaderPath(KLASS_SHADER_FILE("klass_corners", "frag")));
    m_ringShader = KWin::ShaderManager::instance()->generateShaderFromFile(
        KWin::ShaderTraits(), shaderPath(KLASS_SHADER_FILE("klass_ring", "vert")), shaderPath(KLASS_SHADER_FILE("klass_ring", "frag")));
    m_shadowShader = KWin::ShaderManager::instance()->generateShaderFromFile(
        KWin::ShaderTraits(), shaderPath(KLASS_SHADER_FILE("klass_ring", "vert")), shaderPath(KLASS_SHADER_FILE("klass_shadow", "frag")));
    m_shadersReady = m_cornerShader && m_ringShader && m_shadowShader;
    if (!m_shadersReady) {
        qCCritical(KLASS_DECO) << "Klass decorations: shaders not found or not valid, the effect does nothing";
        // Leave the effect inert: no D-Bus object, input filters or watchers when the shaders are missing.
        return;
    }
    // klass_motion mixes the old picture of a translucent window into the corner shader while it cross-fades
    KWin::effects->setProperty("klassCornerMix", QVariant::fromValue<QObject *>(this));

    KlassColor::reload();
    loadTabLabelStyle();
    loadSettings();
    if (!KlassDBus::registerObject(QStringLiteral("/KlassDecorations"), this)) {
        qCWarning(KLASS_DECO) << "could not register the debug D-Bus object";
    }
    NiriAnim::startPolling(this); // animation settings of a kwinrc change that nobody announced (not from the paint path)
    m_watcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kwinrc")));
    connect(m_watcher.data(), &KConfigWatcher::configChanged, this, [this](const KConfigGroup &group) {
        if (group.name() == QLatin1String("Script-klass") || group.name() == QLatin1String("Plugins") || group.name() == QLatin1String("Round-Corners")) {
            loadSettings();
            KWin::effects->addRepaintFull();
        }
    });

    // the accent and the colour scheme roles change in kdeglobals: the General key, and the colour scheme groups
    m_colorWatcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kdeglobals")));
    // a scheme change notifies many groups at once: one reload for all of them
    m_colorReload.setSingleShot(true);
    connect(&m_colorReload, &QTimer::timeout, this, [this]() {
        KlassColor::reload();
        loadTabLabelStyle();
        dropTabLabels([](const QUuid &) { return true; });
        loadSettings();
        KWin::effects->addRepaintFull();
    });
    connect(m_colorWatcher.data(), &KConfigWatcher::configChanged, this, [this](const KConfigGroup &group) {
        if (PlasmaAccent::isAccentGroup(group.name())) {
            m_colorReload.start(0);
        }
    });

    m_active = KWin::effects->activeWindow();
    connect(KWin::effects, &KWin::EffectsHandler::windowActivated, this, [this](KWin::EffectWindow *w) {
        KWin::EffectWindow *previous = std::exchange(m_active, w);
        if (previous && !previous->isDeleted()) {
            repaintAround(previous);
        }
        if (w) {
            repaintAround(w);
        }
        if (m_veilEnabled) {
            KWin::effects->addRepaintFull();
        }
    });
    auto watch = [this](KWin::EffectWindow *w) {
        if (w->window()) {
            // KWin rewrites the tiled states when a window enters or leaves one of its tiles
            connect(w->window(), &KWin::Window::requestedTileChanged, this, [this]() {
                queueTiledSync();
            });
            // a tab shows the window's title and icon
            auto relabel = [this, w]() {
                if (m_settings.tabBar && m_tabGroupOf.contains(w->internalId())) {
                    repaintAround(w);
                    const TabGroup *group = tabGroupOf(w);
                    if (KWin::EffectWindow *shown = KWin::effects->findWindow(group->windows.value(group->active))) {
                        repaintAround(shown);
                    }
                }
            };
            connect(w->window(), &KWin::Window::captionChanged, this, relabel);
            connect(w->window(), &KWin::Window::iconChanged, this, relabel);
        }
        queueTiledSync();
        connect(w, &KWin::EffectWindow::windowDamaged, this, [this](KWin::EffectWindow *w) {
            if (!m_park.isEmpty()) {
                if (const auto it = m_parkPainted.constFind(w->internalId()); it != m_parkPainted.constEnd()) {
                    KWin::effects->addRepaint(KWin::RectF(*it, w->frameGeometry().size()));
                }
            }
        });
        // the pointer was let go: Klass clears the visual position by D-Bus, which can arrive after the real geometry changed; the offset to the old place is taken here
        connect(w, &KWin::EffectWindow::windowFinishUserMovedResized, this, [this](KWin::EffectWindow *w) {
            const QUuid id = w->internalId();
            if (m_visualPositions.contains(id) && m_lastVisualOffset.contains(id)) {
                m_releasing.insert(id, VisualRelease{m_lastVisualOffset.value(id), -1, clock()});
                m_animRunning = true;
                m_visualPositions.remove(id);
                m_lastVisualOffset.remove(id);
                KWin::effects->addRepaintFull();
            }
        });
        auto stateChanged = [this](KWin::EffectWindow *w) {
            repaintAround(w);
        };
        connect(w, &KWin::EffectWindow::minimizedChanged, this, stateChanged);
        connect(w, &KWin::EffectWindow::windowDesktopsChanged, this, stateChanged);
        connect(w, &KWin::EffectWindow::windowHiddenChanged, this, stateChanged);
        connect(w, &KWin::EffectWindow::windowOpacityChanged, this, stateChanged);
        connect(w, &KWin::EffectWindow::windowFullScreenChanged, this, stateChanged);
        connect(w, &KWin::EffectWindow::windowMaximizedStateChanged, this, [this](KWin::EffectWindow *w) {
            repaintAround(w);
        });
        connect(w, &KWin::EffectWindow::windowFrameGeometryChanged, this, [this](KWin::EffectWindow *w, const KWin::RectF &old) {
            if (auto release = m_releasing.find(w->internalId()); release != m_releasing.end() && release->start < 0 && old.topLeft() != w->frameGeometry().topLeft()) {
                release->start = clock();
                m_animRunning = true;
            }
            // Klass has parked the window: it stays painted where it was until the place Klass wants for it arrives
            if (w->isX11Client() && w->isFullScreen() && !m_park.contains(w->internalId())) {
                const QRectF screen = w->screen() ? QRectF(w->screen()->geometry()) : QRectF();
                const QPointF parkPoint(screen.right() - 1, screen.bottom() - 1);
                if (screen.isValid() && qFuzzyCompare(w->frameGeometry().x() + 1, parkPoint.x() + 1) && qFuzzyCompare(w->frameGeometry().y() + 1, parkPoint.y() + 1)) {
                    const QPointF there = m_parkPainted.value(w->internalId(), old.topLeft());
                    m_park.insert(w->internalId(), ParkAnim{there, there, false, clock()});
                    m_animRunning = true;
                }
            }
            const double reach = this->reach() + (m_veilEnabled ? m_veilRadius : 0.0);
            KWin::effects->addRepaint(old.adjusted(-reach, -reach, reach, reach));
            repaintPainted(w);
            repaintAround(w);
            // Klass put the window back onto an output: make the scene item visible before the next frame is painted
            if (m_offscreenHidden.contains(w->internalId())) {
                const KWin::RectF painted = paintedFrameOf(w);
                for (KWin::LogicalOutput *output : KWin::effects->screens()) {
                    if (output && QRectF(painted).intersects(QRectF(output->geometry()))) {
                        restoreOffscreenWindow(w);
                        break;
                    }
                }
            }
        });
    };
    connect(KWin::effects, &KWin::EffectsHandler::mouseChanged, this, [this](const QPointF &pos, const QPointF &, Qt::MouseButtons buttons, Qt::MouseButtons oldButtons, Qt::KeyboardModifiers, Qt::KeyboardModifiers) {
        // niri's move grab: the right button toggles floating while a window is dragged with the left one
        if ((buttons & Qt::RightButton) && !(oldButtons & Qt::RightButton) && (buttons & Qt::LeftButton) && m_settings.klassEnabled) {
            for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
                if (w->isUserMove()) {
                    invokeShortcut(QStringLiteral("window-drag-toggle-floating"));
                    break;
                }
            }
        }
        // niri: a click on an output with no window focuses that output. The script is asked only when the press is on
        // no window, or on another output than the active window's, or right after such a press (it may have to undo it)
        // a press on a tab bar is the bar's (TabBarFilter), not a click on the output
        if ((buttons & ~oldButtons).toInt() != 0 && m_settings.klassEnabled && KWin::effects->screens().size() > 1 && tabBarAt(pos).isNull()) {
            bool onWindow = false;
            const auto stack = KWin::effects->stackingOrder();
            for (auto it = stack.crbegin(); it != stack.crend() && !onWindow; ++it) {
                KWin::EffectWindow *w = *it;
                onWindow = (w->isNormalWindow() || w->isDialog()) && !w->isMinimized() && !w->isHidden() && w->isOnCurrentDesktop()
                    && w->isVisible() && w->frameGeometry().contains(pos);
            }
            KWin::EffectWindow *active = KWin::effects->activeWindow();
            const bool otherOutput = !active || active->screen() != KWin::effects->screenAt(pos.toPoint());
            if (!onWindow || otherOutput || m_outputClickPending) {
                invokeShortcut(QStringLiteral("focus-output-at-pointer"));
            }
            m_outputClickPending = !onWindow || otherOutput;
        }
        if ((buttons & Qt::LeftButton) && !(oldButtons & Qt::LeftButton)) {
            if (!m_park.isEmpty()) {
                clickOnParked(pos);
            }
            if (!m_tabHits.isEmpty() && isActive() && !m_settings.tabBar) {
                clickOnTab(pos);
            }
        }
    });
    connect(KWin::effects, &KWin::EffectsHandler::windowAdded, this, watch);
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        watch(w);
    }
    connect(KWin::effects, &KWin::EffectsHandler::windowClosed, this, [this](KWin::EffectWindow *w) {
        if (m_active == w) {
            m_active = nullptr;
        }
        if (m_veilEnabled) {
            KWin::effects->addRepaintFull();
        }
    });
    connect(KWin::effects, &KWin::EffectsHandler::windowDeleted, this, [this](KWin::EffectWindow *w) {
        const QUuid id = w->internalId();
        repaintPainted(w);
        if (m_active == w) {
            m_active = nullptr;
        }
        m_tiledSent.remove(id);
        m_offscreenHidden.remove(id);
        m_park.remove(id);
        m_inputShaped.remove(id);
        m_windowOutputs.remove(id);
        m_overhangShaped.remove(id);
        m_windowOpacities.remove(id);
        m_parkPainted.remove(id);
        m_textureView.remove(id);
        m_viewDrawsWindow.remove(id);
        m_painted.remove(w);
        m_frameState.remove(w);
        m_alpha.remove(id);
        m_expanded.remove(w);
        m_visualPositions.remove(id);
        m_lastVisualOffset.remove(id);
        m_releasing.remove(id);
        m_looks.remove(id);
        m_urgent.remove(id);
        m_forcedBlur.remove(id);
        m_lastRing.remove(id);
        m_tabGroupOf.remove(id);
        m_tabOpen.remove(id);
        for (auto it = m_tabHits.begin(); it != m_tabHits.end();) {
            if (it.key() == id || it->shown == id || it->windows.contains(id)) {
                it = m_tabHits.erase(it);
            } else {
                ++it;
            }
        }
        bool groupsChanged = false;
        for (auto it = m_tabGroups.begin(); it != m_tabGroups.end();) {
            if (it->windows.removeAll(id) > 0) {
                groupsChanged = true;
                if (it->windows.isEmpty()) {
                    it = m_tabGroups.erase(it);
                    continue;
                }
                it->active = std::clamp(it->active, 0, int(it->windows.size()) - 1);
            }
            ++it;
        }
        if (groupsChanged) {
            m_tabGroupOf.clear();
            for (int gi = 0; gi < m_tabGroups.size(); ++gi) {
                for (const QUuid &member : std::as_const(m_tabGroups[gi].windows)) {
                    m_tabGroupOf.insert(member, gi);
                }
            }
            m_tabOpen.clear();
            m_tabHits.clear();
        }
        dropTabLabels([id](const QUuid &label) { return label == id; });
#ifdef KLASS_BORDER_RADIUS
        m_ownRadius.remove(id);
#endif
    });
    m_chordFilter = std::make_unique<PointerChordFilter>(this);
    KWin::input()->installInputEventFilter(m_chordFilter.get());
    m_overhangFilter = std::make_unique<OverhangFilter>(this);
    KWin::input()->installInputEventFilter(m_overhangFilter.get());
    m_tabBarFilter = std::make_unique<TabBarFilter>(this);
    KWin::input()->installInputEventFilter(m_tabBarFilter.get());
    m_axisBindFilter = std::make_unique<PointerAxisBindFilter>(this);
    KWin::input()->installInputEventFilter(m_axisBindFilter.get());
    m_focusModifierFilter = std::make_unique<FocusModifierFilter>(this);
    KWin::input()->installInputEventFilter(m_focusModifierFilter.get());
}

bool Effect::blurredBehind(KWin::EffectWindow *w)
{
    return m_blur.blurs(w);
}

#ifdef KLASS_BORDER_RADIUS
// Blur effects round their blur with the window's corner radius; give them Klass's while the blur effect is loaded
void Effect::syncBlurRadius(KWin::EffectWindow *w)
{
    const bool blur = m_blurLoaded;
    const double radius = blur ? shadowRadiusFor(w, w == m_active) : 0;
    KWin::Window *window = w->window();
    if (!window) {
        return;
    }
    if (radius > 0) {
        if (!m_ownRadius.contains(w->internalId())) {
            m_ownRadius.insert(w->internalId(), window->borderRadius());
        }
        // the side an attached tab bar sits on stays square, as the corner shader paints it
        const bool attached = attachedBarOf(w) > 0;
        const bool squareLeft = attached && tabsVertical();
        const bool squareTop = attached && !tabsVertical();
        const KWin::BorderRadius wanted(squareTop || squareLeft ? 0 : radius,
                                        squareTop ? 0 : radius,
                                        radius,
                                        squareLeft ? 0 : radius);
        if (window->borderRadius() != wanted) {
            window->setBorderRadius(wanted);
        }
    } else {
        restoreBlurRadius(w);
    }
    syncItemRadius(w, radiusFor(w) > 0);
}

void Effect::restoreBlurRadius(KWin::EffectWindow *w)
{
    const auto it = m_ownRadius.find(w->internalId());
    if (it != m_ownRadius.end()) {
        if (w->window()) {
            w->window()->setBorderRadius(*it);
        }
        m_ownRadius.erase(it);
    }
}

// KWin clips the window's items with its radius too: drop that while Klass's shader rounds the window, or the corner is cut twice
void Effect::syncItemRadius(KWin::EffectWindow *w, bool klassRounds)
{
    KWin::WindowItem *item = w->windowItem();
    KWin::Window *window = w->window();
    if (!item || !window || !item->windowContainer()) {
        return;
    }
    const KWin::BorderRadius wanted = klassRounds ? KWin::BorderRadius() : window->borderRadius();
    if (item->windowContainer()->borderRadius() != wanted) {
        item->windowContainer()->setBorderRadius(wanted);
    }
}
#endif

Effect::~Effect()
{
    if (!m_shadersReady) {
        KlassDBus::unregisterObject(QStringLiteral("/KlassDecorations"), this);
        return;
    }
    restoreOffscreenWindows();
    // the urgent role is shared with Rounded Corners; do not leave it set when Klass goes away
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        if (w->data(KlassRoles::UrgentWindow).isValid()) {
            w->setData(KlassRoles::UrgentWindow, QVariant());
        }
    }
    // a reload builds the new instance before this one is deleted
    if (KWin::effects->property("klassCornerMix").value<QObject *>() == this) {
        KWin::effects->setProperty("klassCornerMix", QVariant());
    }
    for (const QUuid &id : std::as_const(m_inputShaped)) {
        if (KWin::EffectWindow *w = KWin::effects->findWindow(id)) {
            setInputShape(w, false);
        }
    }
    m_inputShaped.clear();
    releaseOverhangShapes({});
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        if (m_tiledSent.contains(w->internalId())) {
            syncTiledState(w, true);
        }
    }
#ifdef KLASS_BORDER_RADIUS
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        restoreBlurRadius(w);
        syncItemRadius(w, false);
    }
#endif
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        if (m_forcedBlur.contains(w->internalId())) {
            w->setData(KWin::WindowForceBlurRole, QVariant());
        }
    }
    if (m_chordFilter) {
        KWin::input()->uninstallInputEventFilter(m_chordFilter.get());
    }
    if (m_overhangFilter) {
        KWin::input()->uninstallInputEventFilter(m_overhangFilter.get());
    }
    if (m_tabBarFilter) {
        KWin::input()->uninstallInputEventFilter(m_tabBarFilter.get());
    }
    if (m_axisBindFilter) {
        KWin::input()->uninstallInputEventFilter(m_axisBindFilter.get());
    }
    if (m_focusModifierFilter) {
        KWin::input()->uninstallInputEventFilter(m_focusModifierFilter.get());
    }
    KWin::effects->makeOpenGLContextCurrent();
    m_tabLabels.clear();
    KlassDBus::unregisterObject(QStringLiteral("/KlassDecorations"), this);
}

void Effect::invokeShortcut(const QString &shortcut, bool pointer)
{
    if (pointer) {
        // a pointer bind consumes its wheel/button before KWin's global shortcut filter sees it, so KWin cannot cancel a
        // pending Meta-only shortcut (Plasma's launcher) on its own: a Klass mouse command counts as "something else happened"
        KlassModifierOnly::cancel();
    }
    const auto send = [this](const QString &name) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/klass"),
                                                              QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
        message << name;
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [name](QDBusPendingCallWatcher *w) {
            if (w->isError()) {
                qCWarning(KLASS_DECO) << "invoking" << name << "failed:" << w->error().message();
            }
            w->deleteLater();
        });
    };
    if (pointer) {
        // the script tags this invocation as a mouse command, so focus-follows-mouse does not treat it as a keyboard shortcut
        send(QStringLiteral("pointer-shortcut"));
    }
    send(shortcut);
    qCDebug(KLASS_DECO) << "invoked" << shortcut;
}

// mouse wheel and button binds like niri's; KWin scripts can't bind them, so this effect does and runs Klass's shortcuts, with a cooldown per bind like `cooldown-ms`
static const QHash<QString, KWin::PointerAxisDirection> &bindAxes()
{
    static const QHash<QString, KWin::PointerAxisDirection> axes = {
        {QStringLiteral("WheelScrollDown"), KWin::PointerAxisDown}, {QStringLiteral("WheelScrollUp"), KWin::PointerAxisUp},
        {QStringLiteral("WheelScrollLeft"), KWin::PointerAxisLeft}, {QStringLiteral("WheelScrollRight"), KWin::PointerAxisRight},
    };
    return axes;
}

static const QHash<QString, Qt::MouseButton> &bindButtons()
{
    static const QHash<QString, Qt::MouseButton> buttons = {
        {QStringLiteral("MouseLeft"), Qt::LeftButton}, {QStringLiteral("MouseRight"), Qt::RightButton}, {QStringLiteral("MouseMiddle"), Qt::MiddleButton},
        {QStringLiteral("MouseBack"), Qt::BackButton}, {QStringLiteral("MouseForward"), Qt::ForwardButton},
    };
    return buttons;
}

QAction *Effect::bind(Qt::KeyboardModifiers modifiers, const QString &trigger, const QString &shortcut, int cooldownMs)
{
    const auto &axes = bindAxes();
    const auto &buttons = bindButtons();
    if (!axes.contains(trigger) && !buttons.contains(trigger)) {
        qCWarning(KLASS_DECO) << "pointerBinds: unknown trigger" << trigger;
        return nullptr;
    }
    auto action = std::make_unique<QAction>();
    auto cooldown = std::make_shared<QElapsedTimer>();
    connect(action.get(), &QAction::triggered, this, [this, shortcut, cooldown, cooldownMs] {
        qCDebug(KLASS_DECO) << "pointer bind" << shortcut << m_settings.klassEnabled;
        if (!m_settings.klassEnabled || (cooldownMs > 0 && cooldown->isValid() && cooldown->elapsed() < cooldownMs)) {
            return;
        }
        cooldown->start();
        invokeShortcut(shortcut, true);
    });
    // wheel binds run through PointerAxisBindFilter, pointer buttons through KWin's global shortcut manager
    if (!axes.contains(trigger)) {
        KWin::effects->registerPointerShortcut(modifiers, buttons.value(trigger), action.get());
    }
    QAction *raw = action.get();
    m_wheelActions.push_back(std::move(action));
    return raw;
}

void Effect::debugWheel(int i)
{
    if (!KlassTestHooks::enabled()) {
        return;
    }
    if (i >= 0 && i < int(m_wheelActions.size())) {
        m_wheelActions[i]->trigger();
    }
}

// the binds are the `pointerBinds` setting: "<modifiers>+<trigger>=<Klass shortcut>[@<cooldown ms>]", separated by ; or new lines;
// a mouse button among the modifiers of a wheel trigger ("MouseBack+WheelScrollDown") makes a chord for PointerChordFilter
void Effect::registerPointerBinds()
{
    m_wheelActions.clear();
    m_chords.clear();
    m_axisBinds.clear();
    m_pointerBindsRegistered = true;
    if (!m_settings.klassEnabled) {
        return;
    }
    for (const QString &entry : m_settings.pointerBinds.split(QRegularExpression(QStringLiteral("[;\r\n]")), Qt::SkipEmptyParts)) {
        const int equals = entry.indexOf(QLatin1Char('='));
        if (equals < 0) {
            continue;
        }
        QStringList keys = entry.left(equals).trimmed().split(QLatin1Char('+'));
        QString shortcut = entry.mid(equals + 1).trimmed();
        int cooldown = 0;
        if (shortcut.contains(QLatin1Char('@'))) {
            cooldown = shortcut.section(QLatin1Char('@'), 1).toInt();
            shortcut = shortcut.section(QLatin1Char('@'), 0, 0);
        }
        const QString trigger = keys.takeLast().trimmed();
        Qt::KeyboardModifiers modifiers;
        Qt::MouseButton heldButton = Qt::NoButton;
        bool valid = !shortcut.isEmpty();
        for (QString key : std::as_const(keys)) {
            key = key.trimmed();
            if (key == QLatin1String("Meta")) {
                modifiers |= Qt::MetaModifier;
            } else if (key == QLatin1String("Ctrl")) {
                modifiers |= Qt::ControlModifier;
            } else if (key == QLatin1String("Alt")) {
                modifiers |= Qt::AltModifier;
            } else if (key == QLatin1String("Shift")) {
                modifiers |= Qt::ShiftModifier;
            } else if (bindButtons().contains(key) && heldButton == Qt::NoButton) {
                heldButton = bindButtons().value(key);
            } else {
                valid = false;
            }
        }
        if (valid && heldButton != Qt::NoButton) {
            // the held button has to wait for its release to become a click, which the left button can't do
            if (heldButton == Qt::LeftButton || !bindAxes().contains(trigger)) {
                qCWarning(KLASS_DECO) << "pointerBinds: a held mouse button (not MouseLeft) can only be the modifier of a wheel trigger:" << entry;
                continue;
            }
            PointerChord chord;
            chord.button = heldButton;
            chord.modifiers = modifiers;
            chord.direction = bindAxes().value(trigger);
            chord.shortcut = shortcut;
            chord.cooldownMs = cooldown;
            m_chords.push_back(std::move(chord));
        } else if (valid) {
            QAction *action = bind(modifiers, trigger, shortcut, cooldown);
            if (action != nullptr && bindAxes().contains(trigger)) {
                m_axisBinds.push_back(PointerAxisBind{modifiers, bindAxes().value(trigger), action});
            }
        } else {
            qCWarning(KLASS_DECO) << "pointerBinds: cannot read" << entry;
        }
    }
}

bool Effect::isChordButton(Qt::MouseButton button) const
{
    if (!isActive()) {
        return false;
    }
    return std::any_of(m_chords.begin(), m_chords.end(), [button](const PointerChord &chord) {
        return chord.button == button;
    });
}

void Effect::runChord(Qt::MouseButton button, Qt::KeyboardModifiers modifiers, KWin::PointerAxisDirection direction)
{
    modifiers &= Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    for (PointerChord &chord : m_chords) {
        if (chord.button != button || chord.modifiers != modifiers || chord.direction != direction) {
            continue;
        }
        if (chord.cooldownMs > 0 && chord.cooldown.isValid() && chord.cooldown.elapsed() < chord.cooldownMs) {
            return;
        }
        chord.cooldown.start();
        qCDebug(KLASS_DECO) << "pointer chord" << chord.shortcut;
        invokeShortcut(chord.shortcut, true);
        return;
    }
}

bool Effect::hasAxisBind(Qt::KeyboardModifiers modifiers, KWin::PointerAxisDirection direction) const
{
    if (!isActive()) {
        return false;
    }
    modifiers &= Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    return std::any_of(m_axisBinds.begin(), m_axisBinds.end(), [modifiers, direction](const PointerAxisBind &bind) {
        return bind.modifiers == modifiers && bind.direction == direction;
    });
}

void Effect::runAxisBind(Qt::KeyboardModifiers modifiers, KWin::PointerAxisDirection direction)
{
    modifiers &= Qt::MetaModifier | Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    for (const PointerAxisBind &bind : m_axisBinds) {
        if (bind.action != nullptr && bind.modifiers == modifiers && bind.direction == direction) {
            qCDebug(KLASS_DECO) << "pointer axis bind";
            bind.action->trigger();
            return;
        }
    }
}

Qt::KeyboardModifiers Effect::focusModifier() const
{
    if (!m_settings.klassEnabled || !m_settings.focusFollowsMouse) {
        return Qt::KeyboardModifiers();
    }
    const QString &name = m_settings.focusFollowsMouseModifier;
    if (name == QLatin1String("Meta")) {
        return Qt::MetaModifier;
    } else if (name == QLatin1String("Alt")) {
        return Qt::AltModifier;
    } else if (name == QLatin1String("Ctrl")) {
        return Qt::ControlModifier;
    } else if (name == QLatin1String("Shift")) {
        return Qt::ShiftModifier;
    }
    return Qt::KeyboardModifiers();
}

void Effect::focusModifierKey(Qt::KeyboardModifiers modifiers, Qt::KeyboardModifiers previous)
{
    const Qt::KeyboardModifiers bit = focusModifier();
    if (bit != Qt::KeyboardModifiers() && (modifiers & bit) == bit && (previous & bit) != bit) {
        invokeShortcut(QStringLiteral("focus-under-pointer"));
    }
}

bool Effect::supported()
{
    return KWin::effects->isOpenGLCompositing();
}

Look Effect::parseLook(const QVariantMap &m) const
{
    Look look;
    look.cornerRadius = std::max(0, integer(m, "cornerRadius", 0));
    look.tiledState = flag(m, "tiledState", true);
    auto band = [&](BandStyle &b, const QString &prefix, bool enabled, const char *active, const char *inactive) {
        b.enabled = flag(m, qPrintable(prefix + QLatin1String("Enabled")), enabled);
        b.width = std::max(0, integer(m, qPrintable(prefix + QLatin1String("Width")), 4));
        b.colors[0] = paint(m, prefix + QLatin1String("ActiveColor"), prefix + QLatin1String("ActiveGradient"), QColor(QLatin1String(active)));
        // the accent replaces the plain colour only; a gradient still wins
        Gradient unused;
        if (flag(m, qPrintable(prefix + QLatin1String("UseAccent")), false) && !parseGradient(m.value(prefix + QLatin1String("ActiveGradient")).toString(), unused)) {
            b.colors[0] = solid(KlassColor::accent());
        }
        b.colors[1] = paint(m, prefix + QLatin1String("InactiveColor"), prefix + QLatin1String("InactiveGradient"), QColor(QLatin1String(inactive)));
        b.colors[2] = paint(m, prefix + QLatin1String("UrgentColor"), prefix + QLatin1String("UrgentGradient"), QColor(0x9b, 0, 0));
    };
    band(look.ring, QStringLiteral("focusRing"), true, "#7fc8ff", "#505050");
    band(look.border, QStringLiteral("border"), false, "#ffc87f", "#505050");

    ShadowStyle &sh = look.shadow;
    sh.on = flag(m, "shadowEnabled", false);
    sh.offsetX = real(m, "shadowOffsetX", 0);
    sh.offsetY = real(m, "shadowOffsetY", 5);
    sh.softness = std::max(0.0, real(m, "shadowSoftness", 30));
    sh.spread = real(m, "shadowSpread", 5);
    sh.drawBehindWindow = flag(m, "shadowDrawBehindWindow", false);
    sh.underTiled = flag(m, "shadowUnderTiled", false);
    sh.color = KlassColor::parseOr(str(m, "shadowColor", QStringLiteral("#00000077")), QColor(0, 0, 0, 0x77));
    sh.hasInactiveColor = KlassColor::parse(str(m, "shadowInactiveColor"), sh.inactiveColor);

    static const char *states[3] = {"Active", "Inactive", "Urgent"};
    for (int i = 0; i < 3; ++i) {
        const QString color = QStringLiteral("tabIndicator") + QLatin1String(states[i]) + QLatin1String("Color");
        const QString gradient = QStringLiteral("tabIndicator") + QLatin1String(states[i]) + QLatin1String("Gradient");
        Gradient g;
        if (parseGradient(m.value(gradient).toString(), g)) {
            look.tabColors.set[i] = true;
            look.tabColors.colors[i] = g;
        } else if (QColor c; KlassColor::parse(m.value(color).toString(), c)) {
            look.tabColors.set[i] = true;
            look.tabColors.colors[i] = solid(c);
        }
    }
    return look;
}

void Effect::applyOverride(Look &look, const QVariantMap &rule) const
{
    if (QColor c; KlassColor::parse(rule.value(QStringLiteral("fullscreenBackdropColor")).toString(), c)) {
        look.fullscreenBackdrop = c;
    }
    if (rule.contains(QStringLiteral("cornerRadius"))) {
        look.cornerRadius = std::max(0, integer(rule, "cornerRadius", look.cornerRadius));
    }
    auto colors = [](const QVariantMap &g, const QString &state, bool &set, Gradient &target) {
        Gradient parsed;
        QColor c;
        if (KlassColor::parse(g.value(state + QLatin1String("Color")).toString(), c)) {
            set = true;
            target = solid(c);
        }
        if (parseGradient(g.value(state + QLatin1String("Gradient")).toString(), parsed)) {
            set = true;
            target = parsed;
        }
    };
    auto band = [&](BandStyle &b, const QVariantMap &g) {
        if (g.isEmpty()) {
            return;
        }
        b.enabled = flag(g, "enabled", b.enabled);
        b.width = std::max(0, integer(g, "width", b.width));
        static const QString names[3] = {QStringLiteral("active"), QStringLiteral("inactive"), QStringLiteral("urgent")};
        // an explicit colour or gradient in the rule wins over the accent, in the rule or in the global setting
        if (flag(g, "useAccent", false)) {
            b.colors[0] = solid(KlassColor::accent());
        }
        for (int i = 0; i < 3; ++i) {
            bool set = false;
            colors(g, names[i], set, b.colors[i]);
        }
    };
    if (rule.contains(QStringLiteral("drawBorderWithBackground"))) {
        look.background = flag(rule, "drawBorderWithBackground", false) ? 1 : 0;
    }
    look.floating = flag(rule, "floating", false);
    if (rule.contains(QStringLiteral("tiledState"))) {
        look.tiledState = flag(rule, "tiledState", true);
    }
    if (rule.contains(QStringLiteral("babaIsFloat"))) {
        look.baba = flag(rule, "babaIsFloat", false);
    }
    band(look.ring, rule.value(QStringLiteral("focusRing")).toMap());
    band(look.border, rule.value(QStringLiteral("border")).toMap());
    if (const QVariantMap g = rule.value(QStringLiteral("shadow")).toMap(); !g.isEmpty()) {
        ShadowStyle &sh = look.shadow;
        sh.on = flag(g, "enabled", sh.on);
        sh.offsetX = real(g, "offsetX", sh.offsetX);
        sh.offsetY = real(g, "offsetY", sh.offsetY);
        sh.softness = std::max(0.0, real(g, "softness", sh.softness));
        sh.spread = real(g, "spread", sh.spread);
        sh.drawBehindWindow = flag(g, "drawBehindWindow", sh.drawBehindWindow);
        if (QColor c; KlassColor::parse(str(g, "color"), c)) {
            sh.color = c;
        }
        if (QColor c; KlassColor::parse(str(g, "inactiveColor"), c)) {
            sh.hasInactiveColor = true;
            sh.inactiveColor = c;
        }
    }
    if (const QVariantMap g = rule.value(QStringLiteral("tabIndicator")).toMap(); !g.isEmpty()) {
        static const QString names[3] = {QStringLiteral("active"), QStringLiteral("inactive"), QStringLiteral("urgent")};
        for (int i = 0; i < 3; ++i) {
            colors(g, names[i], look.tabColors.set[i], look.tabColors.colors[i]);
        }
    }
}

Settings Effect::parseSettings(const QVariantMap &m, bool klassEnabled) const
{
    Settings s;
    s.klassEnabled = klassEnabled;
    s.look = parseLook(m);
    s.tabEnabled = flag(m, "tabIndicatorEnabled", true);
    s.tabWidth = std::max(0, integer(m, "tabIndicatorWidth", 4));
    s.tabGap = integer(m, "tabIndicatorGap", 5);
    s.tabGapsBetween = std::max(0, integer(m, "tabIndicatorGapsBetweenTabs", 0));
    s.tabCornerRadius = std::max(0, integer(m, "tabIndicatorCornerRadius", 0));
    s.tabLength = std::clamp(real(m, "tabIndicatorLength", 0.5), 0.0, 2.0);
    static const QStringList positions = {QStringLiteral("left"), QStringLiteral("right"), QStringLiteral("top"), QStringLiteral("bottom")};
    const QString position = str(m, "tabIndicatorPosition", QStringLiteral("left"));
    bool isNumber = false;
    const int number = position.toInt(&isNumber);
    s.tabPosition = isNumber ? positions.value(number, QStringLiteral("left")) : (positions.contains(position) ? position : QStringLiteral("left"));
    s.tabHideWhenSingle = flag(m, "tabIndicatorHideWhenSingleTab", false);
    s.tabWheel = flag(m, "tabIndicatorWheelSwitches", false);
    // the script sends the indicator settings the bar needs (resolveTabIndicator in config.ts)
    const QString style = str(m, "tabIndicatorStyle");
    s.tabAttached = style == QLatin1String("attached") || style == QLatin1String("2");
    s.tabBar = s.tabAttached || style == QLatin1String("tabs") || style == QLatin1String("1");
    const QString barColors = str(m, "tabIndicatorBarColors");
    s.tabHeaderColors = barColors == QLatin1String("header") || barColors == QLatin1String("1");
    KlassColor::parse(str(m, "tabIndicatorTitleActiveColor"), s.tabTitleActive);
    KlassColor::parse(str(m, "tabIndicatorTitleInactiveColor"), s.tabTitleInactive);
    s.insertHintEnabled = flag(m, "insertHintEnabled", true);
    s.insertHint = paint(m, QStringLiteral("insertHintColor"), QStringLiteral("insertHintGradient"), QColor(127, 200, 255, 128));
    // the accent gives the colour and the configured colour keeps its transparency; a gradient still wins
    if (Gradient unused; flag(m, "insertHintUseAccent", false) && !parseGradient(str(m, "insertHintGradient"), unused)) {
        QColor c = KlassColor::accent();
        c.setAlpha(KlassColor::parseOr(str(m, "insertHintColor", QStringLiteral("#7fc8ff80")), QColor(127, 200, 255, 128)).alpha());
        s.insertHint = solid(c);
    }
    s.fullscreenBackdrop = KlassColor::parseOr(str(m, "fullscreenBackdropColor", QStringLiteral("#000000")), QColor(Qt::black));
    QColor background;
    if (KlassColor::parse(str(m, "backgroundColor"), background)) {
        s.background = background;
    }
    const QVariantMap backgrounds = m.value(QStringLiteral("outputBackgrounds")).toMap();
    for (auto it = backgrounds.constBegin(); it != backgrounds.constEnd(); ++it) {
        if (QColor c; KlassColor::parse(it.value().toString(), c)) {
            s.outputBackgrounds.insert(it.key(), c);
        }
    }
    s.pointerBinds = str(m, "pointerBinds", QStringLiteral(
        "Meta+WheelScrollDown=desktop-next@150\n"
        "Meta+WheelScrollUp=desktop-previous@150\n"
        "Meta+Ctrl+WheelScrollDown=column-move-to-next-desktop@150\n"
        "Meta+Ctrl+WheelScrollUp=column-move-to-previous-desktop@150\n"
        "Meta+WheelScrollRight=focus-right\n"
        "Meta+WheelScrollLeft=focus-left\n"
        "Meta+Ctrl+WheelScrollRight=column-move-right\n"
        "Meta+Ctrl+WheelScrollLeft=column-move-left\n"
        "Meta+Shift+WheelScrollDown=focus-right\n"
        "Meta+Shift+WheelScrollUp=focus-left\n"
        "Meta+Ctrl+Shift+WheelScrollDown=column-move-right\n"
        "Meta+Ctrl+Shift+WheelScrollUp=column-move-left"));
    s.focusFollowsMouse = flag(m, "focusFollowsMouse", false);
    s.focusFollowsMouseModifier = str(m, "focusFollowsMouseModifier", QStringLiteral("off"));
    return s;
}

void Effect::loadSettings()
{
    NiriAnim::reload();
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    const KConfigGroup plugins = config->group(QStringLiteral("Plugins"));
    m_kwinrcEnabled = plugins.readEntry("klassEnabled", false);
    // Rounded Corners (ShapeCorners) draws the corners and outlines now; Klass keeps the shadow and reads its corner radius.
    m_shapeCornersOn = plugins.readEntry("kwin4_effect_shapecornersEnabled", true);
    const KConfigGroup shape = config->group(QStringLiteral("Round-Corners"));
    m_shapeRadiusActive = std::max(0u, shape.readEntry("Size", 20u));
    m_shapeRadiusInactive = std::max(0u, shape.readEntry("InactiveCornerRadius", 20u));
    m_shapeSquircleBlend = shape.readEntry("UseSquircleShape", true)
        ? std::clamp(shape.readEntry("Squircleness", 0.55), 0.0, 1.0)
        : 0.0;
    m_kwinrcMap.clear();
    {
        const KConfigGroup klass = config->group(QStringLiteral("Script-klass"));
        for (const QString &key : klass.keyList()) {
            m_kwinrcMap.insert(key, klass.readEntry(key, QString()));
        }
        // Focus blur (manual keys; no settings-page strings needed).
        const bool veilAllowed = qEnvironmentVariableIsEmpty("KLASS_NO_KRUNNER_BLUR");
        m_veilKRunner = veilAllowed && klass.readEntry("krunnerBlur", false);
        m_veilPolkit = veilAllowed && klass.readEntry("krunnerBlurPolkit", false);
        m_veilChildPopups = veilAllowed && klass.readEntry("krunnerBlurChildPopups", false);
        m_veilEnabled = m_veilKRunner || m_veilPolkit || m_veilChildPopups;
        m_veilRadius = std::clamp(klass.readEntry("krunnerBlurRadius", 900.0), 0.0, 2000.0);
        m_veilDesaturation = std::clamp(klass.readEntry("krunnerBlurDesaturation", 0.50), 0.0, 0.8);
        m_veilBrightness = std::clamp(klass.readEntry("krunnerBlurBrightness", 0.03), 0.0, 0.5);
        m_veilBlur = std::clamp(klass.readEntry("krunnerBlurSigma", 2.0), 0.0, 16.0);
        m_veilTint = veilAllowed && klass.readEntry("krunnerBlurTint", false);
        m_veilTintColor = QColor();
        if (m_veilTint) {
            // The theme's dominant colour: the active outline colour written by the theme
            // (same RGB as Glass's TintColor), falling back to the Plasma accent.
            QString text = shape.readEntry("OutlineColor", QString());
            const QStringList rgb = text.split(QLatin1Char(','));
            if (rgb.size() >= 3) {
                bool okR = false, okG = false, okB = false;
                const int r = rgb[0].trimmed().toInt(&okR);
                const int g = rgb[1].trimmed().toInt(&okG);
                const int b = rgb[2].trimmed().toInt(&okB);
                if (okR && okG && okB) {
                    m_veilTintColor = QColor(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
                }
            }
            if (!m_veilTintColor.isValid()) {
                m_veilTintColor = QColor();
                KlassColor::parse(text, m_veilTintColor);
            }
            if (!m_veilTintColor.isValid()) {
                m_veilTintColor = KlassColor::accent();
            }
        }
        if (!m_veilEnabled) {
            m_veilTarget = false;
            m_veilAnim = VeilAnim{};
            m_veilAnchor = nullptr;
        }
    }
    refreshBlurPresence();
    applySettings();
}

// Builds the settings and the per-window looks from what loadSettings read from kwinrc (or the script pushed with setConfig) and
// the rules in m_overrides. The D-Bus setters that change only those call this, not loadSettings: kwinrc is not parsed again.
void Effect::applySettings()
{
    m_frameState.clear();
    const bool enabled = m_kwinrcEnabled;
    QVariantMap map = m_config;
    if (!m_haveConfig) {
        for (auto it = m_kwinrcMap.cbegin(); it != m_kwinrcMap.cend(); ++it) {
            map.insert(it.key(), it.value());
        }
    }
    const QString oldBinds = m_settings.pointerBinds;
    const bool oldEnabled = m_settings.klassEnabled;
    const bool oldHeaderColors = m_settings.tabHeaderColors;
    m_settings = parseSettings(map, enabled);
    if (m_settings.tabHeaderColors != oldHeaderColors) {
        loadTabLabelStyle();
    }
    if (!m_pointerBindsRegistered || m_settings.pointerBinds != oldBinds || enabled != oldEnabled) {
        registerPointerBinds();
    }
    m_looks.clear();
    m_anyBaba = false;
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it) {
        const QUuid id(it.key());
        if (!id.isNull()) {
            Look look = m_settings.look;
            applyOverride(look, it.value().toMap());
            m_anyBaba = m_anyBaba || look.baba;
            m_looks.insert(id, look);
        }
    }
    updateReach();
    queueTiledSync();
    m_frameState.clear();
    if (!m_settings.klassEnabled) {
        restoreOffscreenWindows();
    }
}

void Effect::setConfig(const QString &json)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    m_config = doc.object().toVariantMap();
    m_haveConfig = true;
    applySettings();
    KWin::effects->addRepaintFull();
}

void Effect::setWindowDecorations(const QString &json)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    m_overrides = doc.isObject() ? doc.object().toVariantMap() : QVariantMap();
    applySettings();
    KWin::effects->addRepaintFull();
}

void Effect::setUrgentWindows(const QString &json)
{
    QSet<QUuid> urgent;
    for (const QJsonValue &id : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const QUuid uuid(id.toString());
        if (!uuid.isNull()) {
            urgent.insert(uuid);
        }
    }
    const QSet<QUuid> changed = (urgent - m_urgent) | (m_urgent - urgent);
    m_urgent = urgent;
    for (const QUuid &id : changed) {
        if (KWin::EffectWindow *w = KWin::effects->findWindow(id)) {
            // the bundled Rounded Corners effect draws the urgent outline colour from this shared role
            w->setData(KlassRoles::UrgentWindow, m_urgent.contains(id));
            repaintAround(w);
        }
    }
    // a restarted Klass or a window that was urgent before ShapeCorners/Decorations loaded: keep the role in step
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        const bool now = m_urgent.contains(w->internalId());
        if (w->data(KlassRoles::UrgentWindow).toBool() != now) {
            w->setData(KlassRoles::UrgentWindow, now);
        }
    }
}

// niri's baba_is_float_offset: amplitude * (sin(2 pi t / 3.6 s) - 1), the amplitude a 96th of the output's height
double Effect::babaOffset(KWin::EffectWindow *w) const
{
    if (!lookOf(w).baba || !decorated(w) || !w->screen()) {
        return 0;
    }
    const double scale = w->screen()->scale();
    const double amplitude = w->screen()->geometry().height() / 96.0;
    const double y = amplitude * (std::sin(2 * M_PI * m_frameTime / 3.6) - 1);
    return std::round(y * scale) / scale;
}

const Look &Effect::lookOf(KWin::EffectWindow *w) const
{
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->lookKnown) {
        return *cached->look;
    }
    const Look *look = &m_settings.look;
    if (!m_looks.isEmpty()) {
        const auto it = m_looks.constFind(w->internalId());
        if (it != m_looks.constEnd()) {
            look = &*it;
        }
    }
    FrameWindowState &state = m_frameState[w];
    state.look = look;
    state.lookKnown = true;
    return *look;
}

void Effect::updateReach()
{
    auto reachOf = [](const Look &look) {
        double reach = 2;
        if (look.shadow.on) {
            const double sigma = look.shadow.softness / 2;
            reach = std::max(reach, std::ceil(sigma * 3) + std::max(std::abs(look.shadow.offsetX), std::abs(look.shadow.offsetY)) + std::max(look.shadow.spread, 0.0) + 3);
        }
        return reach;
    };
    double reach = reachOf(m_settings.look);
    for (const Look &look : std::as_const(m_looks)) {
        reach = std::max(reach, reachOf(look));
    }
    if (m_settings.tabEnabled) {
        // the attached bar carries the ring and the shadow above it
        reach = m_settings.tabAttached ? reach + m_settings.tabWidth : std::max<double>(reach, std::abs(m_settings.tabGap) + m_settings.tabWidth + 3);
    }
    m_reach = reach;
}

void Effect::reloadSettings(const QString &)
{
    loadSettings();
    KWin::effects->addRepaintFull();
}

int Effect::pointerButtons()
{
    return KWin::input() ? int(KWin::input()->qtButtonStates()) : 0;
}

QString Effect::pointerState()
{
    const int buttons = KWin::input() ? int(KWin::input()->qtButtonStates()) : 0;
    const int modifiers = KWin::input() ? int(KWin::input()->keyboardModifiers()) : 0;
    return QString::number(buttons) + QLatin1Char(' ') + QString::number(modifiers);
}

QString Effect::pointerFocus()
{
    if (!KlassTestHooks::enabled()) {
        return QString();
    }
    KWin::Window *focus = KWin::input() && KWin::input()->pointer() ? KWin::input()->pointer()->focus() : nullptr;
    return focus ? focus->internalId().toString() : QString();
}

void Effect::warpPointer(const QString &xy)
{
    const QStringList parts = xy.split(QLatin1Char(','));
    bool okX = false;
    bool okY = false;
    const double x = parts.value(0).toDouble(&okX);
    const double y = parts.value(1).toDouble(&okY);
    if (!okX || !okY || !std::isfinite(x) || !std::isfinite(y)) {
        return;
    }
    const KWin::Rect bounds = KWin::effects->virtualScreenGeometry();
    if (bounds.width() <= 0 || bounds.height() <= 0) {
        return;
    }
    const QPointF target(std::clamp(x, double(bounds.left()), double(bounds.right())), std::clamp(y, double(bounds.top()), double(bounds.bottom())));
    if (KWin::input() && KWin::input()->pointer()) {
        KWin::input()->pointer()->warp(target);
    }
}

void Effect::setDesktopRows(const QString &rows)
{
    bool ok = false;
    const uint n = rows.toUInt(&ok);
    auto *manager = KWin::VirtualDesktopManager::self();
    if (ok && n > 0 && n <= manager->count() && manager->rows() != n) {
        manager->setRows(n);
        // setRows alone leaves kwinrc's Rows one change behind, and the next login lays the desktops out by it
        manager->save();
    }
}

// kcmshell6 run as a child KWin waits for: KWin may use another platform plugin than the apps it starts
static void startKcmShell(const QStringList &arguments)
{
    // not startDetached(): KWin must wait for the child, or every closed settings window stays a zombie
    auto *process = new QProcess();
    QObject::connect(process, &QProcess::finished, process, &QObject::deleteLater);
    QObject::connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
        }
    });
    process->setProgram(QStringLiteral("kcmshell6"));
    process->setArguments(arguments);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("wayland"));
    process->setProcessEnvironment(env);
    process->start();
}

void Effect::openSettings(const QString &action)
{
    // the page needs the script's id as its argument (as KWin's script page passes it), so a plain "kcmshell6 kcm_klass" is not enough;
    // a shortcut's name after it (from the hotkey overlay) opens the Shortcuts tab on that shortcut. kcmshell6 splits
    // --args at spaces, and the names have none
    static const QRegularExpression actionName(QStringLiteral("^[a-z0-9-]+$"));
    const QString args = actionName.match(action).hasMatch() ? QStringLiteral("klass ") + action : QStringLiteral("klass");
    startKcmShell({QStringLiteral("--args"), args, QStringLiteral("kwin/effects/configs/kcm_klass")});
}

void Effect::openShortcutSettings(const QString &component)
{
    // System Settings' Shortcuts page, on a kglobalaccel component ("kwin", "org.kde.konsole.desktop") when given
    static const QRegularExpression componentName(QStringLiteral("^[A-Za-z0-9._-]+$"));
    QStringList arguments{QStringLiteral("kcm_keys")};
    if (componentName.match(component).hasMatch()) {
        arguments << QStringLiteral("--args") << component;
    }
    startKcmShell(arguments);
}

bool Effect::isX11Window(const QString &id)
{
    const KWin::EffectWindow *w = KWin::effects->findWindow(QUuid(id));
    return w && w->isX11Client();
}

void Effect::setInsertHint(const QString &json)
{
    const QJsonObject object = QJsonDocument::fromJson(json.toUtf8()).object();
    const QJsonArray a = object.value(QStringLiteral("r")).toArray();
    KWin::RectF hint;
    if (a.size() == 4 && a[0].isDouble() && a[1].isDouble() && a[2].isDouble() && a[3].isDouble()) {
        const double x = a[0].toDouble(), y = a[1].toDouble(), w = a[2].toDouble(), h = a[3].toDouble();
        if (std::isfinite(x) && std::isfinite(y) && std::isfinite(w) && std::isfinite(h) && w >= 0 && h >= 0
            && std::abs(x) < 1e7 && std::abs(y) < 1e7 && w < 1e7 && h < 1e7) {
            hint = KWin::RectF(x, y, w, h);
        }
    }
    const QUuid dragged = QUuid::fromString(object.value(QStringLiteral("w")).toString());
    if (hint == m_insertHint && dragged == m_hintWindow) {
        return;
    }
    m_animRunning = true;
    if (!m_insertHint.isEmpty()) {
        KWin::effects->addRepaintFull();
    }
    if (hint != m_insertHint) {
        // the hint glides to its new place with the window-movement spring, and fades in where there was none
        if (hint.isEmpty()) {
            m_hintFrom = KWin::RectF();
            m_hintFadeStart = 0;
        } else if (m_insertHint.isEmpty()) {
            m_hintFrom = hint;
            m_hintFadeStart = clock();
            m_hintStart = m_hintFadeStart;
        } else {
            m_hintFrom = hintNow();
            m_hintStart = clock();
        }
    }
    m_insertHint = hint;
    if (dragged != m_hintWindow) {
        if (!m_hintWindow.isNull()) {
            fadeTo(m_hintWindow, 1.0);
        }
        if (!dragged.isNull()) {
            fadeTo(dragged, DraggedAlpha);
        }
    }
    m_hintWindow = dragged;
    if (!m_insertHint.isEmpty()) {
        KWin::effects->addRepaintFull();
    }
}

// where the hint is painted now: between where it was and where it goes
KWin::RectF Effect::hintNow() const
{
    const double factor = NiriAnim::timeFactor();
    if (m_insertHint.isEmpty() || m_hintFrom.isEmpty() || factor <= 0) {
        return m_insertHint;
    }
    const double v = NiriAnim::moveSpring().value((m_frameTime - m_hintStart) / factor);
    const double k = 1.0 - std::clamp(v, -0.5, 1.5); // the move spring runs 1 to 0
    return KWin::RectF(m_hintFrom.x() + (m_insertHint.x() - m_hintFrom.x()) * k, m_hintFrom.y() + (m_insertHint.y() - m_hintFrom.y()) * k,
                       m_hintFrom.width() + (m_insertHint.width() - m_hintFrom.width()) * k, m_hintFrom.height() + (m_insertHint.height() - m_hintFrom.height()) * k);
}

double Effect::hintAlpha() const
{
    const double factor = NiriAnim::timeFactor();
    if (factor <= 0 || m_hintFadeStart <= 0) {
        return 1.0;
    }
    return std::clamp(1.0 - NiriAnim::moveSpring().value((m_frameTime - m_hintFadeStart) / factor), 0.0, 1.0);
}

bool Effect::hintBusy() const
{
    if (m_insertHint.isEmpty()) {
        return false;
    }
    const double factor = NiriAnim::timeFactor();
    if (factor <= 0) {
        return false;
    }
    return !NiriAnim::moveSpring().isDone((m_frameTime - m_hintStart) / factor);
}

// niri's insert hint: filled with a colour or gradient, drawn like a focus ring of width 0
void Effect::drawInsertHint(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const KWin::Region &deviceRegion)
{
    if (m_insertHint.isEmpty() || deviceRegion.isEmpty() || !m_settings.insertHintEnabled) {
        return;
    }
    const KWin::RectF hint = hintNow();
    const double baseRadius = m_shapeCornersOn ? m_shapeRadiusActive : 0;
    const double radius = std::min<double>(baseRadius, std::min(hint.width(), hint.height()) / 2);
    KWin::ShaderManager::instance()->pushShader(m_ringShader.get());
    setOutputColorspace(m_ringShader.get(), renderTarget);
    m_ringShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, logicalProjection(viewport));
    uni(m_ringShader.get(), "rect", QVector4D(hint.x(), hint.y(), hint.width(), hint.height()));
    uni(m_ringShader.get(), "radii", QVector4D(radius, radius, radius, radius));
    uni(m_ringShader.get(), "bands", QVector2D(0, 0));
    uni(m_ringShader.get(), "layers", QVector3D(0, 0, 1));
    uni(m_ringShader.get(), "pixel", float(1.0 / viewport.scale()));
    uni(m_ringShader.get(), "alpha", float(hintAlpha()));
    QRectF area(hint.x(), hint.y(), hint.width(), hint.height());
    if (m_settings.insertHint.viewRelative) {
        for (KWin::LogicalOutput *output : KWin::effects->screens()) {
            if (QRectF(output->geometry()).intersects(area)) {
                area = QRectF(output->geometry());
                break;
            }
        }
    }
    setGradient(m_ringShader.get(), 2, m_settings.insertHint, area);
    std::vector<QVector2D> vertices;
    appendQuads(vertices, viewport, deviceRegion, hint);
    renderBlended(vertices);
    KWin::ShaderManager::instance()->popShader();
}

void Effect::setGradient(KWin::GLShader *shader, int layer, const Gradient &g, const QRectF &area) const
{
    const double angle = (g.angle - 90) * M_PI / 180;
    const QPointF dir(std::cos(angle), std::sin(angle));
    QPointF diag(area.width(), area.height());
    if ((dir.x() < 0 && 0 <= dir.y()) || (0 <= dir.x() && dir.y() < 0)) {
        diag.setX(-area.width());
    }
    const double along = diag.x() * dir.x() + diag.y() * dir.y();
    QPointF vec(dir.x() * along, dir.y() * along);
    if (dir.y() < 0) {
        vec = -vec;
    }
    static const char *const kFrom[] = {"gFrom[0]", "gFrom[1]", "gFrom[2]"};
    static const char *const kTo[] = {"gTo[0]", "gTo[1]", "gTo[2]"};
    static const char *const kArea[] = {"gArea[0]", "gArea[1]", "gArea[2]"};
    static const char *const kMisc[] = {"gMisc[0]", "gMisc[1]", "gMisc[2]"};
    uni(shader, kFrom[layer], QVector4D(g.from.redF(), g.from.greenF(), g.from.blueF(), g.from.alphaF()));
    uni(shader, kTo[layer], QVector4D(g.to.redF(), g.to.greenF(), g.to.blueF(), g.to.alphaF()));
    uni(shader, kArea[layer], QVector4D(area.x(), area.y(), area.width(), area.height()));
    uni(shader, kMisc[layer], QVector4D(vec.x(), vec.y(), g.space, g.hue));
}

// the hint is drawn under the dragged window, which stays on top of it like in niri
KLASS_PAINT_RET Effect::paintScreen(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, int mask, const KWin::Region &deviceRegion, KWin::LogicalOutput *screen)
{
    m_tiledShadowsDrawn = false;
    m_hintWindowPainted.reset();
    const bool result = KLASS_CALL(OffscreenEffect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen));
    if (!m_insertHint.isEmpty() && isActive()) {
        KWin::Region region = deviceRegion;
        if (!m_hintWindow.isNull()) {
            // cut out where the window was painted, not its frame: the touchpad drag paints it under the fingers while the
            // real window stays in its place, and the hint drawn over it there covered the carried window
            for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
                if (w->internalId() == m_hintWindow) {
                    region = region.subtracted(viewport.mapToDeviceCoordinatesAligned(m_hintWindowPainted.value_or(KWin::RectF(w->frameGeometry()))));
                }
            }
        }
        // floating windows (and the ones kept above) are above the tiled layer the hint belongs to: it does not cover them
        for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
            if (w->internalId() != m_hintWindow && (w->isNormalWindow() || w->isDialog()) && w->isOnCurrentDesktop() && w->isVisible()
                && !w->isMinimized() && !w->isDeleted() && (lookOf(w).floating || w->keepAbove() || w->isDialog())) {
                region = region.subtracted(viewport.mapToDeviceCoordinatesAligned(paintedFrameOf(w)));
            }
        }
        drawInsertHint(renderTarget, viewport, region);
    }
    KLASS_RET(result);
}

// a tiled window: Klass's shadow is drawn for it and it is not floating (Klass keeps floating windows above the tiled ones)
bool Effect::shadowUnderTiled(KWin::EffectWindow *w) const
{
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->shadowUnderTiled >= 0) {
        return cached->shadowUnderTiled != 0;
    }
    const Look &look = lookOf(w);
    const bool value = decorated(w) && look.shadow.on && look.shadow.underTiled && !look.floating && !w->keepAbove() && !w->data(CaptureRole).toBool();
    m_frameState[w].shadowUnderTiled = value ? 1 : 0;
    return value;
}

// where paintWindow puts the window this frame (the same offsets, without the scale)
KWin::RectF Effect::paintedFrameOf(KWin::EffectWindow *w) const
{
    KWin::RectF f = w->frameGeometry();
    QPointF at = f.topLeft();
    if (const auto parkIt = m_park.constFind(w->internalId()); parkIt != m_park.constEnd()) {
        at = parkedPosition(w, *parkIt);
    }
    if (const auto visualIt = m_visualPositions.constFind(w->internalId()); visualIt != m_visualPositions.constEnd()) {
        at = *visualIt;
    } else if (const auto releaseIt = m_releasing.constFind(w->internalId()); releaseIt != m_releasing.constEnd()) {
        const double factor = NiriAnim::timeFactor();
        const double k = releaseIt->start < 0 ? 1.0 : (factor > 0 ? NiriAnim::moveSpring().value((m_frameTime - releaseIt->start) / factor) : 0);
        at += releaseIt->offset * k;
    }
    if (m_anyBaba) {
        at.setY(at.y() + babaOffset(w));
    }
    return KWin::RectF(at.x(), at.y(), f.width(), f.height());
}

double Effect::alphaOf(const QUuid &id) const
{
    const auto it = m_alpha.constFind(id);
    if (it == m_alpha.constEnd()) {
        return 1.0;
    }
    const double factor = NiriAnim::timeFactor();
    const double k = factor > 0 ? NiriAnim::moveSpring().value((m_frameTime - it->start) / factor) : 0.0;
    return it->to + (it->from - it->to) * k;
}

void Effect::fadeTo(const QUuid &id, double to)
{
    const double from = alphaOf(id);
    if (from == to) {
        if (to == 1.0) {
            m_alpha.remove(id);
        }
        return;
    }
    m_alpha.insert(id, AlphaAnim{from, to, clock()});
    m_animRunning = true;
    KWin::effects->addRepaintFull();
}

void Effect::setTabGroups(const QString &json)
{
    QList<TabGroup> groups;
    QHash<QUuid, int> index;
    const QJsonArray array = QJsonDocument::fromJson(json.toUtf8()).array();
    for (const QJsonValue &value : array) {
        const QJsonObject object = value.toObject();
        TabGroup group;
        for (const QJsonValue &id : object.value(QStringLiteral("windows")).toArray()) {
            const QUuid uuid(id.toString());
            if (!uuid.isNull()) {
                group.windows.push_back(uuid);
            }
        }
        group.active = std::clamp(object.value(QStringLiteral("active")).toInt(), 0, std::max(0, int(group.windows.size()) - 1));
        if (group.windows.isEmpty()) {
            continue;
        }
        for (const QUuid &uuid : std::as_const(group.windows)) {
            index.insert(uuid, groups.size());
        }
        groups.push_back(group);
    }
    auto repaint = [this](const QList<TabGroup> &list) {
        for (const TabGroup &group : list) {
            for (const QUuid &uuid : group.windows) {
                if (KWin::EffectWindow *w = KWin::effects->findWindow(uuid)) {
                    repaintAround(w);
                }
            }
        }
    };
    if (groups.size() != m_tabGroups.size() || !std::equal(groups.begin(), groups.end(), m_tabGroups.begin(), [](const TabGroup &a, const TabGroup &b) { return a.windows == b.windows && a.active == b.active; })) {
        repaint(m_tabGroups);
        for (const TabGroup &group : std::as_const(groups)) {
            const bool known = std::any_of(group.windows.begin(), group.windows.end(), [this](const QUuid &id) { return m_tabGroupOf.contains(id); });
            if (!known && m_frameTime > 0) {
                m_tabOpen.insert(group.windows.first(), {clock(), group.windows.size() == 1});
                m_animRunning = true;
            }
        }
        m_tabGroups = groups;
        m_tabGroupOf = index;
        // the tabs changed: they can be clicked again once they are drawn
        m_tabHits.clear();
        dropTabLabels([&index](const QUuid &id) { return !index.contains(id); });
        repaint(m_tabGroups);
    }
}

QPointF Effect::parkedPosition(KWin::EffectWindow *w, const ParkAnim &anim) const
{
    const QPointF target = anim.toReal ? w->frameGeometry().topLeft() : anim.to;
    const double factor = NiriAnim::timeFactor();
    const double k = factor > 0 ? NiriAnim::moveSpring().value((m_frameTime - anim.start) / factor) : 0.0;
    return target + (anim.from - target) * k;
}

bool Effect::isParked(KWin::EffectWindow *w) const
{
    const auto it = m_park.constFind(w->internalId());
    return it != m_park.constEnd() && !it->toReal;
}

// a click on a parked window's painted place focuses it, unless another window is above it
void Effect::clickOnParked(const QPointF &pos)
{
    const auto windows = KWin::effects->stackingOrder();
    for (auto it = windows.crbegin(); it != windows.crend(); ++it) {
        KWin::EffectWindow *w = *it;
        if (w->isDeleted() || w->isHidden() || w->isMinimized() || !w->isOnCurrentDesktop() || !w->isVisible() || !(w->isNormalWindow() || w->isDock())) {
            continue;
        }
        if (isParked(w)) {
            const auto painted = m_parkPainted.constFind(w->internalId());
            if (painted != m_parkPainted.constEnd() && KWin::RectF(*painted, w->frameGeometry().size()).contains(pos)) {
                KWin::effects->activateWindow(w);
                return;
            }
        } else if (w->frameGeometry().contains(pos)) {
            return;
        }
    }
}

void Effect::setWindowOutputs(const QString &json)
{
    QHash<QUuid, QString> outputs;
    const QJsonObject object = QJsonDocument::fromJson(json.toUtf8()).object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QUuid uuid(it.key());
        if (!uuid.isNull() && it.value().isString()) {
            outputs.insert(uuid, it.value().toString());
        }
    }
    if (outputs != m_windowOutputs) {
        m_windowOutputs = outputs;
        releaseOverhangShapes(QSet<QUuid>(outputs.keyBegin(), outputs.keyEnd()));
        KWin::effects->addRepaintFull();
    }
}

void Effect::setWindowOpacities(const QString &json)
{
    QHash<QUuid, double> opacities;
    const QJsonObject object = QJsonDocument::fromJson(json.toUtf8()).object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QUuid uuid(it.key());
        if (!uuid.isNull() && it.value().isDouble()) {
            opacities.insert(uuid, std::clamp(it.value().toDouble(), 0.0, 1.0));
        }
    }
    if (opacities != m_windowOpacities) {
        m_windowOpacities = opacities;
        KWin::effects->addRepaintFull();
    }
}

// a parked full-screen X11 window is painted in its column but really covers the screen: an empty input shape (which
// Xwayland passes on as an empty input region) lets pointer events go to what is under it, and the plain shape is back
// as soon as it is unparked. The window's size, position and state do not change, so the client sees no event
void Effect::setInputShape(KWin::EffectWindow *w, bool empty)
{
    xcb_connection_t *connection = KWin::effects->xcbConnection();
    if (!connection || !w->isX11Client() || w->isDeleted()) {
        return;
    }
    const xcb_window_t id = w->windowId();
    if (empty) {
        xcb_shape_rectangles(connection, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, id, 0, 0, 0, nullptr);
    } else {
        xcb_shape_mask(connection, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, id, 0, 0, XCB_PIXMAP_NONE);
    }
    xcb_flush(connection);
}

// the X input shape of a window that hangs past the edge of its strip's output holds only the part on that output
// (the client window's coordinates, in X pixels); a window that does not hang gets the plain shape back
void Effect::syncOverhangShape(KWin::EffectWindow *w, const KWin::RectF &home)
{
    if (!w->isX11Client() || w->isDeleted() || m_inputShaped.contains(w->internalId())) {
        return;
    }
    const KWin::RectF client = w->clientGeometry();
    const KWin::RectF visible = client & home;
    const auto it = m_overhangShaped.constFind(w->internalId());
    if (visible == client) {
        if (it != m_overhangShaped.constEnd()) {
            setInputShape(w, false);
            m_overhangShaped.erase(it);
        }
        return;
    }
    const double scale = KWin::kwinApp()->xwaylandScale();
    const QRect local = QRectF((visible.x() - client.x()) * scale, (visible.y() - client.y()) * scale, visible.width() * scale, visible.height() * scale).toAlignedRect();
    if (it != m_overhangShaped.constEnd() && *it == local) {
        return;
    }
    xcb_connection_t *connection = KWin::effects->xcbConnection();
    if (!connection) {
        return;
    }
    if (visible.isEmpty()) {
        xcb_shape_rectangles(connection, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, w->windowId(), 0, 0, 0, nullptr);
    } else {
        const xcb_rectangle_t rect{int16_t(local.x()), int16_t(local.y()), uint16_t(local.width()), uint16_t(local.height())};
        xcb_shape_rectangles(connection, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, XCB_CLIP_ORDERING_UNSORTED, w->windowId(), 0, 0, 1, &rect);
    }
    xcb_flush(connection);
    m_overhangShaped.insert(w->internalId(), local);
}

void Effect::releaseOverhangShapes(const QSet<QUuid> &keep)
{
    for (auto it = m_overhangShaped.begin(); it != m_overhangShaped.end();) {
        if (keep.contains(it.key())) {
            ++it;
            continue;
        }
        if (KWin::EffectWindow *w = KWin::effects->findWindow(it.key())) {
            setInputShape(w, false);
        }
        it = m_overhangShaped.erase(it);
    }
}

// OverhangFilter: see there. Not while a button is held (KWin keeps the focus on the window that got the press), nor
// when a full-screen effect, the lock screen or a window drag decides who gets the pointer, the same cases in which
// paintWindow does not clip.
void Effect::correctPointerFocus(bool pressing)
{
    if (m_windowOutputs.isEmpty() || KWin::effects->screens().size() < 2 || KWin::effects->isScreenLocked() || KWin::effects->activeFullScreenEffect()) {
        return;
    }
    KWin::PointerInputRedirection *pointer = KWin::input() ? KWin::input()->pointer() : nullptr;
    if (!pointer || (!pressing && pointer->areButtonsPressed())) {
        return;
    }
    const QPointF pos = pointer->pos();
    const auto outside = [&](KWin::Window *window) {
        const auto it = m_windowOutputs.constFind(window->internalId());
        if (it == m_windowOutputs.constEnd() || window->isInteractiveMove() || window->isInteractiveResize()) {
            return false;
        }
        const KWin::LogicalOutput *home = KWin::effects->findScreen(*it);
        return home && !KWin::RectF(home->geometry()).contains(pos);
    };
    KWin::Window *hover = pointer->hover();
    if (!hover || !outside(hover)) {
        return;
    }
    KWin::Window *target = nullptr;
    const QList<KWin::Window *> &stacking = KWin::Workspace::self()->stackingOrder();
    for (auto it = stacking.crbegin(); it != stacking.crend(); ++it) {
        KWin::Window *window = *it;
        if (window->isDeleted() || !window->isOnCurrentActivity() || !window->isOnCurrentDesktop() || window->isMinimized()
            || window->isHidden() || window->isHiddenByShowDesktop() || !window->readyForPainting()) {
            continue;
        }
        if (window->hitTest(pos) && !outside(window)) {
            target = window;
            break;
        }
    }
    if (pointer->decoration()) {
        pointer->setDecoration(nullptr);
    }
    if (pointer->focus() != target) {
        pointer->setFocus(target);
    }
}

void Effect::setParkedPositions(const QString &json)
{
    const QJsonObject object = QJsonDocument::fromJson(json.toUtf8()).object();
    QSet<QUuid> wanted;
    int count = 0;
    for (auto it = object.begin(); it != object.end() && count < 4096; ++it, ++count) {
        const QJsonArray xy = it.value().toArray();
        const QUuid uuid(it.key());
        KWin::EffectWindow *w = uuid.isNull() ? nullptr : KWin::effects->findWindow(uuid);
        if (!w || xy.size() != 2 || !xy.at(0).isDouble() || !xy.at(1).isDouble()) {
            continue;
        }
        const double px = xy.at(0).toDouble(), py = xy.at(1).toDouble();
        if (!std::isfinite(px) || !std::isfinite(py) || std::abs(px) > 1e7 || std::abs(py) > 1e7) {
            continue;
        }
        wanted.insert(uuid);
        if (!m_inputShaped.contains(uuid)) {
            setInputShape(w, true);
            m_inputShaped.insert(uuid);
        }
        const QPointF to(px, py);
        const auto old = m_park.constFind(uuid);
        if (old != m_park.constEnd() && !old->toReal && old->to == to) {
            continue;
        }
        const bool instant = KWin::effects->property("klassSwipeVisual").toBool();
        const QPointF from = instant ? to : (m_parkPainted.contains(uuid) ? m_parkPainted.value(uuid) : w->frameGeometry().topLeft());
        m_park.insert(uuid, ParkAnim{from, to, false, clock()});
        m_animRunning = true;
    }
    for (auto it = m_inputShaped.begin(); it != m_inputShaped.end();) {
        if (wanted.contains(*it)) {
            ++it;
            continue;
        }
        if (KWin::EffectWindow *w = KWin::effects->findWindow(*it)) {
            setInputShape(w, false);
        }
        it = m_inputShaped.erase(it);
    }
    for (auto it = m_park.begin(); it != m_park.end(); ++it) {
        if (!wanted.contains(it.key()) && !it->toReal) {
            if (KWin::EffectWindow *w = KWin::effects->findWindow(it.key())) {
                const QPointF from = m_parkPainted.contains(it.key()) ? m_parkPainted.value(it.key()) : w->frameGeometry().topLeft();
                *it = ParkAnim{from, from, true, clock()};
                m_animRunning = true;
            }
        }
    }
    KWin::effects->addRepaintFull();
}

void Effect::setVisualPositions(const QString &json)
{
    QHash<QUuid, QPointF> positions;
    const QJsonObject object = QJsonDocument::fromJson(json.toUtf8()).object();
    int count = 0;
    for (auto it = object.begin(); it != object.end() && count < 4096; ++it, ++count) {
        const QJsonArray xy = it.value().toArray();
        const QUuid uuid(it.key());
        if (uuid.isNull() || xy.size() != 2 || !xy.at(0).isDouble() || !xy.at(1).isDouble()) {
            continue;
        }
        const double px = xy.at(0).toDouble(), py = xy.at(1).toDouble();
        if (std::isfinite(px) && std::isfinite(py) && std::abs(px) <= 1e7 && std::abs(py) <= 1e7) {
            positions.insert(uuid, QPointF(px, py));
        }
    }
    auto repaint = [this](const QHash<QUuid, QPointF> &list) {
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (KWin::EffectWindow *w = KWin::effects->findWindow(it.key())) {
                const double reach = this->reach();
                const KWin::RectF f = w->frameGeometry();
                KWin::effects->addRepaint(KWin::RectF(it.value().x(), it.value().y(), f.width(), f.height()).adjusted(-reach, -reach, reach, reach));
                repaintPainted(w);
                repaintAround(w);
            }
        }
    };
    repaint(m_visualPositions);
    // niri's animate_move_from: what is left of the offset to the real place is animated away
    for (auto it = m_visualPositions.cbegin(); it != m_visualPositions.cend(); ++it) {
        if (!positions.contains(it.key()) && m_lastVisualOffset.contains(it.key())) {
            m_releasing.insert(it.key(), VisualRelease{m_lastVisualOffset.value(it.key()), -1, clock()});
        }
    }
    for (auto it = positions.cbegin(); it != positions.cend(); ++it) {
        m_releasing.remove(it.key());
    }
    for (auto it = m_lastVisualOffset.begin(); it != m_lastVisualOffset.end();) {
        it = positions.contains(it.key()) ? std::next(it) : m_lastVisualOffset.erase(it);
    }
    m_visualPositions = positions;
    repaint(m_visualPositions);
    if (!m_releasing.isEmpty()) {
        m_animRunning = true;
        KWin::effects->addRepaintFull();
    }
}

double Effect::reach() const
{
    return m_reach;
}

const TabGroup *Effect::tabGroupOf(KWin::EffectWindow *w) const
{
    const auto it = m_tabGroupOf.constFind(w->internalId());
    return it == m_tabGroupOf.constEnd() ? nullptr : &m_tabGroups[it.value()];
}

void Effect::reconfigure(ReconfigureFlags)
{
    loadSettings();
}

bool Effect::isActive() const
{
    return m_shadersReady && m_cornerShader && m_ringShader && m_shadowShader && m_settings.klassEnabled;
}

bool Effect::provides(Feature feature)
{
    return feature == Nothing;
}

int Effect::requestedEffectChainPosition() const
{
    // Before Rounded Corners (100): the veil shader has to run outside its cached
    // window texture, or the focus blur only updates when a window paints.
    return 99;
}

bool Effect::blocksDirectScanout() const
{
    // KWin can promote a wayland surface to a direct-scanout overlay plane,
    // which bypasses the scene and therefore this effect's corner/focus-blur shader.
    // While the focus blur is visible or fading, keep every surface in the scene.
    return m_veilEnabled && (m_veilTarget || m_veilAnim.from > 0.0 || m_veilAnim.to > 0.0 || veilMix() > 0.001);
}

// Plasma's own windows (panels and their settings, the widget explorer, KRunner, the lock screen) are never decorated;
// plasmashell's ordinary windows, like a widget's settings, are windows like any other and get a border, tiled or not
static bool isPlasmaShell(KWin::EffectWindow *w)
{
    // asked several times per window and frame: plain comparisons, not regular expressions
    QString resourceClass = w->window()->resourceClass();
    QStringView name(resourceClass);
    if (name.startsWith(QLatin1String("org.kde."))) {
        name = name.sliced(8);
    }
    return name == QLatin1String("krunner") || name == QLatin1String("kscreenlocker_greet") ||
        (name == QLatin1String("plasmashell") && (w->window()->skipTaskbar() || !(w->isNormalWindow() || w->isDialog())));
}

// KRunner keeps its blur while Klass's window animations scale it (BlurEffect skips transformed windows unless
// WindowForceBlurRole is set); it is a normal layer-shell window that Klass paints itself (Plasma's own windows).
static bool isKRunner(KWin::EffectWindow *w)
{
    const KWin::Window *window = w->window();
    if (!window) {
        return false;
    }
    QString resourceClass = window->resourceClass();
    QStringView name(resourceClass);
    if (name.startsWith(QLatin1String("org.kde."))) {
        name = name.sliced(8);
    }
    return name == QLatin1String("krunner") && (w->isNormalWindow() || w->isDialog()) && !w->isSpecialWindow();
}

// The polkit authentication agent's prompt (KDE's name is either
// polkit-kde-authentication-agent-1 or org.kde.polkit-kde-authentication-agent-1;
// on Wayland the class can live in either resourceClass or resourceName).
static bool isPolkitAgent(const KWin::EffectWindow *w)
{
    const KWin::Window *window = w ? w->window() : nullptr;
    if (!window) {
        return false;
    }
    const auto matches = [](QString text) {
        text = text.trimmed().toLower();
        if (text.startsWith(QLatin1String("org.kde."))) {
            text = text.sliced(8);
        }
        return text == QLatin1String("polkit-kde-authentication-agent-1")
            || text == QLatin1String("polkit-kde-manager");
    };
    return matches(window->resourceClass()) || matches(window->resourceName());
}

// A popup window (menus, dropdowns, tooltips) or a transient child window.
static bool isChildPopup(KWin::EffectWindow *w)
{
    if (!w) {
        return false;
    }
    if (w->isPopupWindow()) {
        return true;
    }
    return w->transientFor() != nullptr && (w->isDialog() || w->isUtility());
}

// a window with no application id that hides from the task bar or has no title is not an app window but a helper surface
// (an input method's or portal's placeholder, an empty transparent toplevel): nothing to frame, and a ring around it
// would show up as an empty box (issue 109)
static bool isPhantom(KWin::EffectWindow *w)
{
    return w->window()->resourceClass().isEmpty() && w->window()->resourceName().isEmpty() &&
        (w->window()->skipTaskbar() || w->caption().isEmpty());
}

// windows that get a ring, a border and rounded corners; like niri, floating windows too. Menus, panels, pop-ups and windows that skip the taskbar are left alone
bool Effect::decoratable(KWin::EffectWindow *w) const
{
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->decoratableKnown) {
        return cached->decoratable;
    }
    if (!isActive() || w->isSpecialWindow() || w->window()->isInternal() || isPlasmaShell(w) || isPhantom(w) || klassInvisible(w)) {
        return false;
    }
    const bool value = isActive() && !w->isSpecialWindow() && !w->window()->isInternal() && !isPlasmaShell(w) && !isPhantom(w) && !klassInvisible(w)
        && (w->isNormalWindow() || w->isDialog()) && !w->caption().startsWith(QLatin1String("klass-ring-"));
    FrameWindowState &state = m_frameState[w];
    state.decoratable = value;
    state.decoratableKnown = true;
    return value;
}

// decoratable and not expanded (maximized, full-screen)
bool Effect::decorated(KWin::EffectWindow *w) const
{
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->decoratedKnown) {
        return cached->decorated;
    }
    // A window entering or leaving full screen fades its ring, shadow and rounding with the expand spring; one that was
    // already full screen (a game opening full screen) starts expanded and is untouched at once. Not part of
    // decoratable(), so that going full screen does not change the window's tiled state.
    const bool value = decoratable(w) && expandedProgress(w) < 1.0;
    FrameWindowState &state = m_frameState[w];
    state.decorated = value;
    state.decoratedKnown = true;
    return value;
}

// niri's tiled-state (prefer-no-csd): windows that Klass decorates are told they are tiled, so libadwaita and GTK draw square corners
// and no shadow of their own, and Klass's corner radius and ring apply to every window alike. A window the user put in one of KWin's
// own tiles keeps what KWin sends for it. X11 windows have no such state.
void Effect::syncTiledStates()
{
    for (KWin::EffectWindow *w : KWin::effects->stackingOrder()) {
        syncTiledState(w);
    }
}

void Effect::queueTiledSync()
{
    if (m_tiledPending) {
        return;
    }
    m_tiledPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_tiledPending = false;
        syncTiledStates();
    });
}

void Effect::syncTiledState(KWin::EffectWindow *w, bool off)
{
#ifdef KLASS_XDG_TILED
    using namespace KlassPrivate;
    KWin::Window *window = w->window();
    // the class check works on the meta object (virtual, from KWin's moc), so it needs nothing that is not exported
    if (!window || window->isDeleted() || !w->isWaylandClient() || klassInvisible(w)
        || qstrcmp(window->metaObject()->className(), "KWin::XdgToplevelWindow") != 0 || window->requestedTile()) {
        return;
    }
    auto *xdg = static_cast<KWin::XdgToplevelWindow *>(window);
    using States = KWin::XdgToplevelInterface::States;
    constexpr States mask = States(KWin::XdgToplevelInterface::State::TiledLeft | KWin::XdgToplevelInterface::State::TiledRight
                                   | KWin::XdgToplevelInterface::State::TiledTop | KWin::XdgToplevelInterface::State::TiledBottom);
    const bool want = !off && decoratable(w) && lookOf(w).tiledState;
    States &states = xdg->*privateMember(NextStatesTag{});
    if (want) {
        m_tiledSent.insert(w->internalId());
    } else {
        m_tiledSent.remove(w->internalId());
    }
    if ((states & mask) == (want ? mask : States())) {
        return;
    }
    states &= ~mask;
    if (want) {
        states |= mask;
    }
    (xdg->*privateMember(ConfigureTimerTag{}))->start();
#else
    Q_UNUSED(w)
    Q_UNUSED(off)
#endif
}

double Effect::radiusFor(KWin::EffectWindow *w) const
{
    // window corners and outlines are drawn by the bundled Rounded Corners effect; Klass's corner shader is only used to
    // hide the client-side shadow under Klass's own shadow (radius 0)
    Q_UNUSED(w);
    return 0;
}

// the corner radius the rounded-corners effect uses for this window; Klass's shadow and the tab bar follow it
double Effect::shadowRadiusFor(KWin::EffectWindow *w, bool active) const
{
    const int slot = active ? 1 : 0;
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->shadowRadiusKnown[slot]) {
        return cached->shadowRadius[slot];
    }
    double radius = 0.0;
    if (decorated(w) && m_shapeCornersOn) {
        const double base = active ? m_shapeRadiusActive : m_shapeRadiusInactive;
        radius = base * (1.0 - expandedProgress(w));
        const double bar = attachedBarOf(w);
        if (bar > 0) {
            radius = std::min(radius, bar);
        }
    }
    FrameWindowState &state = m_frameState[w];
    state.shadowRadius[slot] = radius;
    state.shadowRadiusKnown[slot] = true;
    return radius;
}

// an opaque border or ring covers the corner's edge, so the corner can reach under it without a seam between them
bool Effect::edgeCovered(KWin::EffectWindow *w) const
{
    const Look &look = lookOf(w);
    const bool active = w == m_active;
    const bool urgent = m_urgent.contains(w->internalId());
    const bool border = look.border.enabled && look.border.width > 0;
    const bool ring = active && look.ring.enabled && look.ring.width > 0;
    const auto opaque = [](const Gradient &g) {
        return g.from.alpha() == 255 && g.to.alpha() == 255;
    };
    if (!border && !ring) {
        return false;
    }
    if (border && !opaque(look.border.colors[urgent ? 2 : (active ? 0 : 1)])) {
        return false;
    }
    if (ring && !opaque(look.ring.colors[urgent ? 2 : 0])) {
        return false;
    }
    return (border ? look.border.width : 0) + (ring ? look.ring.width : 0) >= 2;
}

KWin::RectF Effect::outerBounds(KWin::EffectWindow *w) const
{
    const double reach = this->reach();
    return w->frameGeometry().adjusted(-reach, -reach, reach, reach);
}

void Effect::repaintPainted(KWin::EffectWindow *w)
{
    const auto it = m_painted.constFind(w);
    if (it != m_painted.constEnd()) {
        KWin::effects->addRepaint(*it);
    }
}

void Effect::repaintAround(KWin::EffectWindow *w)
{
    if (!w->isDeleted()) {
        KWin::effects->addRepaint(outerBounds(w));
        if (const TabGroup *group = tabGroupOf(w)) {
            if (const auto it = m_tabHits.constFind(group->windows.first()); it != m_tabHits.constEnd()) {
                for (const QRectF &rect : it->rects) {
                    KWin::effects->addRepaint(KWin::RectF(rect).adjusted(-2, -2, 2, 2));
                }
            }
        }
    }
    repaintPainted(w);
}

// a full-screen window (a game) at rest that Klass is not moving or fading: it goes through every hook as it is, so the
// compositor can scan it out directly. While it is entering full screen its expand spring is still running, so it stays
// decorated and redirected until the transition has finished.
bool Effect::untouched(KWin::EffectWindow *w) const
{
    const QUuid id = w->internalId();
    return KlassFullScreen::active(w) && expandedProgress(w) >= 1.0 && !m_park.contains(id) && !m_visualPositions.contains(id) && !m_releasing.contains(id)
        && !m_alpha.contains(id) && !m_windowOpacities.contains(id);
}

void Effect::prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *w, KWin::WindowPrePaintData &data KLASS_PT_DECL)
{
    if (untouched(w)) {
        // keeps the expanded state current, so the ring and shadow fade back in when the window leaves full screen
        expandedProgress(w);
        unredirect(w);
        if (m_forcedBlur.remove(w->internalId())) {
            w->setData(KWin::WindowForceBlurRole, QVariant());
        }
        if (w->data(ParkedOffsetRole).isValid()) {
            w->setData(ParkedOffsetRole, QVariant());
        }
        KWin::effects->prePaintWindow(view, w, data KLASS_PT_ARG);
        return;
    }
    if (radiusFor(w) > 0 || (decorated(w) && lookOf(w).shadow.on)) {
        data.setTranslucent();
    }
    if (decorated(w)) {
        // KWin clips a window that is not transformed to its bounding rect, which cut the ring away
        data.setTransformed();
    }
    if (m_windowOutputs.contains(w->internalId())) {
        // painted clipped to its strip's output (see paintWindow); KWin's opaque-region culling would otherwise leave a hole
        // on the neighbouring output where the clipped part of this window would have been
        data.setTransformed();
    }
    if (m_visualPositions.contains(w->internalId()) || m_releasing.contains(w->internalId()) || m_park.contains(w->internalId())) {
        data.setTransformed();
    }
    if (m_alpha.contains(w->internalId()) || m_windowOpacities.contains(w->internalId())) {
        data.setTranslucent();
    }
    if (m_anyBaba && babaOffset(w) != 0) {
        data.setTransformed();
    }
    // klass_swipe reads where a parked window is painted: it has to be this frame's place, not the last one's
    if (const auto parkIt = m_park.constFind(w->internalId()); parkIt != m_park.constEnd()) {
        w->setData(ParkedOffsetRole, parkedPosition(w, *parkIt) - w->frameGeometry().topLeft());
    } else if (w->data(ParkedOffsetRole).isValid()) {
        w->setData(ParkedOffsetRole, QVariant());
    }
    // Blur skips a transformed window. Klass marks decorated windows transformed to keep their ring from being clipped and
    // moves them in paintWindow, so decorated windows are told to keep their blur. A full-screen effect that forces blur on
    // every window itself (the desktop switch) is left alone; any other one gets no forced blur, so blur stays off in it.
    syncBlurRadius(w);
    {
        const QUuid id = w->internalId();
        const bool fullScreen = KWin::effects->activeFullScreenEffect() != nullptr;
        // forced for the expanded (maximized, full-screen) window too, not only while it is decorated: the first frame of the
        // way back is painted transformed (shrinking from its old size) while it still counts as expanded, and blur, not
        // being forced then, skipped the window for that frame
        const bool still = !fullScreen && (decoratable(w) || isKRunner(w));
        if (still) {
            // setData tells every listener, so only when it is not set yet
            if (!w->data(KWin::WindowForceBlurRole).toBool()) {
                w->setData(KWin::WindowForceBlurRole, QVariant(true));
            }
            m_forcedBlur.insert(id);
        } else if (m_forcedBlur.contains(id) && !(fullScreen && w->data(KWin::WindowForceBackgroundContrastRole).toBool())) {
            m_forcedBlur.remove(id);
            w->setData(KWin::WindowForceBlurRole, QVariant());
        }
    }
    // The redirect texture is rendered once and shared by every view that paints the window (the output, a screencast), but
    // what a view draws of the window depends on the view: one leaves the window to a hardware plane or filters it out, the
    // other paints it. A texture rendered for the one and reused by the other showed the blur and the ring and nothing of the
    // window in a screen recording. So the texture is rendered again when another view paints the window than the one before
    // AND the two differ in whether they draw it. Rendering it again for every change of view cost the GPU a second render of
    // every window each frame while a recording ran, which made the recording (and the screen) miss frames.
    {
        const QUuid id = w->internalId();
        bool drawn = true;
        if (KWin::WindowItem *item = w->windowItem()) {
            drawn = view->shouldRenderItem(item) && !view->shouldRenderHole(item);
        }
        const auto before = m_viewDrawsWindow.constFind(id);
        const bool changed = before != m_viewDrawsWindow.constEnd() && m_textureView.value(id, nullptr) != view && *before != drawn;
        m_textureView.insert(id, view);
        m_viewDrawsWindow.insert(id, drawn);
        if (changed) {
            QMetaObject::invokeMethod(this, "handleWindowDamaged", Qt::DirectConnection, Q_ARG(KWin::EffectWindow *, w));
        }
    }
    OffscreenEffect::prePaintWindow(view, w, data KLASS_PT_ARG);
}

// KRunner focus blur fade duration (seconds, before KWin/niri animation speed).
static constexpr double VeilFadeSeconds = 0.16;

double Effect::veilValue(double t) const
{
    const double factor = NiriAnim::timeFactor();
    const double speed = factor > 0 ? 1.0 / factor : 0.0;
    if (speed <= 0.0 || m_veilAnim.start < 0.0)
        return m_veilAnim.to;
    const double x = std::clamp((t - m_veilAnim.start) * speed / VeilFadeSeconds, 0.0, 1.0);
    const double ease = 1.0 - std::pow(1.0 - x, 3.0);
    return m_veilAnim.from + (m_veilAnim.to - m_veilAnim.from) * ease;
}

double Effect::veilMix() const
{
    return std::clamp(veilValue(m_frameTime), 0.0, 1.0);
}

bool Effect::veilAnimating() const
{
    const double factor = NiriAnim::timeFactor();
    if (factor <= 0.0 || m_veilAnim.start < 0.0 || m_veilAnim.from == m_veilAnim.to)
        return false;
    return (m_frameTime - m_veilAnim.start) / factor < VeilFadeSeconds;
}

KWin::EffectWindow *Effect::veilAnchorWindow() const
{
    if (!m_veilEnabled) {
        return nullptr;
    }
    KWin::EffectWindow *active = KWin::effects->activeWindow();
    if (active && !active->isDeleted() && active->isVisible() && !active->isMinimized()) {
        if (m_veilKRunner && isKRunner(active)) {
            return active;
        }
        if (m_veilPolkit && isPolkitAgent(active)) {
            return active;
        }
        if (m_veilChildPopups && isChildPopup(active)) {
            return active;
        }
    }
    if (m_veilChildPopups) {
        // Popup menus, dropdowns and tooltips normally do not become the active
        // window; anchor on the topmost visible one instead.
        const auto stack = KWin::effects->stackingOrder();
        KWin::LogicalOutput *screen = active ? active->screen() : KWin::effects->activeScreen();
        for (auto it = stack.crbegin(); it != stack.crend(); ++it) {
            KWin::EffectWindow *w = *it;
            if (!w || w->isDeleted() || !w->isVisible() || w->isMinimized() || !w->isOnCurrentDesktop()
                || w->data(CaptureRole).toBool() || !w->isPopupWindow()) {
                continue;
            }
            if (screen && w->screen() && w->screen() != screen) {
                continue;
            }
            return w;
        }
    }
    return nullptr;
}

void Effect::updateVeilAnimation(double t)
{
    if (!m_veilEnabled) {
        if (m_veilTarget || m_veilAnim.to != 0.0) {
            m_veilTarget = false;
            m_veilAnim = VeilAnim{};
        }
        m_veilAnchor = nullptr;
        return;
    }
    KWin::EffectWindow *anchor = veilAnchorWindow();
    if (anchor) {
        m_veilAnchor = anchor;
        if (anchor->screen())
            m_veilScreenName = anchor->screen()->name();
        m_veilRect = QRectF(anchor->frameGeometry());
        if (!m_veilTarget) {
            m_veilAnim.from = veilValue(t);
            m_veilAnim.to = 1.0;
            m_veilAnim.start = t;
            m_veilTarget = true;
        }
    } else {
        m_veilAnchor = nullptr;
        if (m_veilTarget) {
            m_veilAnim.from = veilValue(t);
            m_veilAnim.to = 0.0;
            m_veilAnim.start = t;
            m_veilTarget = false;
        }
    }
}

// Focus blur is active for other surfaces on the anchor window's screen while
// a trigger window is active (or while its fade-out is running). Blur is
// uniform for all of them; the corner shader does the radial desaturation per pixel.
bool Effect::veilActive(const KWin::EffectWindow *w) const
{
    if (!m_veilEnabled || !w || w->data(CaptureRole).toBool() || veilMix() <= 0.001)
        return false;
    if (!w->isVisible() || !w->isOnCurrentDesktop() || w->isMinimized() || w->isDeleted())
        return false;
    if (!(w->isNormalWindow() || w->isDialog() || w->isDock() || w->isDesktop()))
        return false;
    if (!m_veilScreenName.isEmpty() && w->screen() && w->screen()->name() != m_veilScreenName)
        return false;
    if (m_veilTarget && m_veilAnchor && w == m_veilAnchor)
        return false;
    return true;
}

// The offsets are applied here, not in drawWindow, so that blur effects (which blur in drawWindow) see where the window is painted
KLASS_PAINT_RET Effect::paintWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data)
{
    if (untouched(w)) {
        return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    if (const auto parkIt = m_park.constFind(w->internalId()); parkIt != m_park.constEnd()) {
        const QPointF at = parkedPosition(w, *parkIt);
        data.setXTranslation(data.xTranslation() + at.x() - w->frameGeometry().x());
        data.setYTranslation(data.yTranslation() + at.y() - w->frameGeometry().y());
        m_parkPainted.insert(w->internalId(), at);
        w->setData(ParkedOffsetRole, at - w->frameGeometry().topLeft());
    } else if (w->data(ParkedOffsetRole).isValid()) {
        w->setData(ParkedOffsetRole, QVariant());
    }
    const auto visualIt = m_visualPositions.constFind(w->internalId());
    if (visualIt != m_visualPositions.constEnd()) {
        data.setXTranslation(data.xTranslation() + visualIt->x() - w->frameGeometry().x());
        data.setYTranslation(data.yTranslation() + visualIt->y() - w->frameGeometry().y());
        m_lastVisualOffset.insert(w->internalId(), QPointF(visualIt->x() - w->frameGeometry().x(), visualIt->y() - w->frameGeometry().y()));
    } else if (const auto releaseIt = m_releasing.constFind(w->internalId()); releaseIt != m_releasing.constEnd()) {
        const double factor = NiriAnim::timeFactor();
        const double k = releaseIt->start < 0 ? 1.0 : (factor > 0 ? NiriAnim::moveSpring().value((m_frameTime - releaseIt->start) / factor) : 0);
        data.setXTranslation(data.xTranslation() + releaseIt->offset.x() * k);
        data.setYTranslation(data.yTranslation() + releaseIt->offset.y() * k);
    }

    if (m_anyBaba && !w->data(CaptureRole).toBool()) {
        data.setYTranslation(data.yTranslation() + babaOffset(w));
    }
    // the drag fade is applied in drawWindow (see there), only for the window painted through here
    const QScopedValueRollback<KWin::EffectWindow *> painting(m_painting, w);
    // A tiled window is painted only on the output its strip belongs to (niri clips a workspace to its monitor): a column
    // hanging past the edge, scrolling off it or coming back from the parking spot is cut off instead of showing up on the
    // neighbouring monitor. Not for snapshots, not while a full-screen effect (overview, desktop switch) lays the windows
    // out, not while the user drags or resizes the window. Full-screen windows too while they stay in the strip
    // (tileFullScreen): they scroll with it; one outside the grid has no output set, so it is never clipped (issue 117).
    if (!m_windowOutputs.isEmpty() && KWin::effects->screens().size() > 1 && !w->data(CaptureRole).toBool()
        && !(mask & PAINT_SCREEN_TRANSFORMED) && !KWin::effects->activeFullScreenEffect()
        && !w->isUserMove() && !w->isUserResize()) {
        if (const auto it = m_windowOutputs.constFind(w->internalId()); it != m_windowOutputs.constEnd()) {
            if (KWin::LogicalOutput *home = KWin::effects->findScreen(*it)) {
                syncOverhangShape(w, KWin::RectF(home->geometry()));
                const KWin::Region clip = deviceRegion & viewport.mapToDeviceCoordinatesAligned(KWin::RectF(home->geometry()));
                if (clip.isEmpty()) {
                    KLASS_RET(true); // nothing of this window belongs on the output being painted
                }
                return KWin::effects->paintWindow(renderTarget, viewport, w, mask, clip, data);
            }
        }
    }
    return KWin::effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
}

KLASS_PAINT_RET Effect::drawWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data)
{
    if (untouched(w) && !w->data(CaptureRole).toBool()) {
        return KWin::effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }
    // the drag fade (window, ring and shadow) here rather than in paintWindow: KWin's blur runs before this effect, so the
    // faded window keeps its blur behind it, like in the overview
    if (!m_alpha.isEmpty() && w == m_painting) {
        data.multiplyOpacity(alphaOf(w->internalId()));
    }
    if (!m_hintWindow.isNull() && w->internalId() == m_hintWindow && !w->data(CaptureRole).toBool()) {
        const KWin::RectF f = w->frameGeometry();
        m_hintWindowPainted = KWin::RectF(f.x() + data.xTranslation(), f.y() + data.yTranslation(), f.width() * data.xScale(), f.height() * data.yScale());
    }
    QColor background = m_settings.background;
    if (w->isDesktop() && w->screen()) {
        background = m_settings.outputBackgrounds.value(w->screen()->name(), background);
    }
    if (w->isDesktop() && isActive() && background.isValid() && !w->data(CaptureRole).toBool()) {
        fillRect(renderTarget, viewport, KWin::RectF(w->frameGeometry()), background, deviceRegion, data.opacity());
        KLASS_RET(true);
    }
    const double radius = radiusFor(w);
    // Klass owns the window's shadow (or the user turned it off): the one in the window's texture would either be
    // a second shadow under Klass's own, or expose a different shadow briefly while ShapeCorners reloads.
    const bool hideShadow = decorated(w);
    const auto *mix = static_cast<const KlassMix::Info *>(w->data(KlassMix::Role).value<void *>());
    const bool veil = veilActive(w);
    if (m_shadersReady && (radius > 0 || hideShadow || mix || veil)) {
        const double scale = w->screen() ? w->screen()->scale() : 1.0;
        const auto frame = klassScaled(KWin::snapToPixels(w->frameGeometry(), scale), scale);
        const auto expanded = klassScaled(KWin::snapToPixels(w->expandedGeometry(), scale), scale);
        redirect(w);
        setShader(w, m_cornerShader.get());
        KWin::ShaderManager::instance()->pushShader(m_cornerShader.get());
        uni(m_cornerShader.get(), "radius", float(radius * scale));
        uni(m_cornerShader.get(), "windowSize", QVector2D(frame.width(), frame.height()));
        uni(m_cornerShader.get(), "windowExpandedSize", QVector2D(expanded.width(), expanded.height()));
        uni(m_cornerShader.get(), "windowTopLeft", QVector2D(frame.x() - expanded.x(), frame.y() - expanded.y()));
        uni(m_cornerShader.get(), "outlineWidth", float(std::ceil(scale)));
        uni(m_cornerShader.get(), "hideShadow", hideShadow ? 1.0f : 0.0f);
        {
            const double mix = veilMix();
            const bool sameScreen = m_veilScreenName.isEmpty() || !w->screen() || w->screen()->name() == m_veilScreenName;
            if (veil && mix > 0.001 && sameScreen && !m_veilRect.isEmpty()) {
                const auto activeRect = klassScaled(KWin::snapToPixels(KWin::RectF(m_veilRect), scale), scale);
                uni(m_cornerShader.get(), "veilActiveRect", QVector4D(activeRect.x(), activeRect.y(), activeRect.width(), activeRect.height()));
                uni(m_cornerShader.get(), "veilWindowOrigin", QVector2D(frame.x(), frame.y()));
                uni(m_cornerShader.get(), "veilRadius", float(m_veilRadius * scale));
                uni(m_cornerShader.get(), "veilBlurPx", float(m_veilBlur * scale * mix));
                uni(m_cornerShader.get(), "veilDesat", float(m_veilDesaturation * mix));
                uni(m_cornerShader.get(), "veilBright", float(m_veilBrightness * mix));
                const bool tint = m_veilTint && m_veilTintColor.isValid();
                uni(m_cornerShader.get(), "veilTint", tint ? 1.0f : 0.0f);
                uni(m_cornerShader.get(), "veilTintColor", tint ? QVector3D(float(m_veilTintColor.redF()), float(m_veilTintColor.greenF()), float(m_veilTintColor.blueF())) : QVector3D(0, 0, 0));
            } else {
                uni(m_cornerShader.get(), "veilActiveRect", QVector4D(0, 0, 0, 0));
                uni(m_cornerShader.get(), "veilWindowOrigin", QVector2D(0, 0));
                uni(m_cornerShader.get(), "veilRadius", 0.0f);
                uni(m_cornerShader.get(), "veilBlurPx", 0.0f);
                uni(m_cornerShader.get(), "veilDesat", 0.0f);
                uni(m_cornerShader.get(), "veilBright", 0.0f);
                uni(m_cornerShader.get(), "veilTint", 0.0f);
                uni(m_cornerShader.get(), "veilTintColor", QVector3D(0, 0, 0));
            }
        }
        const bool attached = attachedBarOf(w) > 0;
        uni(m_cornerShader.get(), "square", QVector2D(attached && tabsVertical() ? 1 : 0, attached && !tabsVertical() ? 1 : 0));
        // Rounded Corners cuts the window shape inside this outer pass; keep its cut-away corners out of the
        // opaqueRect alpha restore so they stay transparent instead of turning into black triangles.
        const double roundedRadius = w->data(KlassRoles::RoundedCornerRadius).toDouble();
        uni(m_cornerShader.get(), "opaqueMaskRadius", float(std::max(0.0, roundedRadius) * scale));
        uni(m_cornerShader.get(), "opaqueMaskSquircle", float(m_shapeSquircleBlend));
        // a fading border or ring no longer covers the corner, which then has to end at the rounded edge
        const bool covered = radius > 0 && data.opacity() * w->opacity() * (1.0 - expandedProgress(w)) >= 0.999 && edgeCovered(w);
        uni(m_cornerShader.get(), "grow", covered ? 1.0f : 0.0f);
        {
            // The part of the frame the client declared opaque (one rectangle, the usual case): its alpha is
            // normally not shown. In Glass mode a QtQuick/Kirigami window created under an opaque theme keeps
            // a stale full-surface opaque region after the palette turns translucent (its buffer has ARGB pixels
            // painted with the alpha-1 Window colour). Glass force-blurs that window and marks it translucent;
            // forcing alpha back to 1 here made the whole Overview window opaque (#232323) until restarted.
            QVector4D opaque(0, 0, 0, 0);
            if (const KWin::WindowItem *item = w->windowItem(); item && item->surfaceItem()) {
                const QPalette windowPalette = w->window() ? w->window()->palette() : QPalette();
                const bool translucentPalette = windowPalette.color(QPalette::Window).alpha() < 255;
                const bool glassWindow = blurredBehind(w) && item->surfaceItem()->hasAlphaChannel() && translucentPalette;
                const auto region = item->surfaceItem()->opaque(); // a Region on 6.6, a RegionF from 6.7
                if (!glassWindow && region.rects().size() == 1) {
                    const KWin::RectF r = KWin::RectF(region.rects().front()).translated(w->bufferGeometry().topLeft() - w->frameGeometry().topLeft());
                    opaque = QVector4D(r.x() * scale, r.y() * scale, r.width() * scale, r.height() * scale);
                }
            }
            uni(m_cornerShader.get(), "opaqueRect", opaque);
            uni(m_cornerShader.get(), "windowOpacity", float(w->opacity()));
            uni(m_cornerShader.get(), "oldSampler", 1);
            if (mix && mix->old) {
                uni(m_cornerShader.get(), "oldMatrix", mix->old->matrix(KWin::NormalizedCoordinates));
            }
            uni(m_cornerShader.get(), "mixEnabled", mix && mix->old ? 1.0f : 0.0f);
            uni(m_cornerShader.get(), "mixProgress", mix ? float(mix->progress) : 1.0f);
        }
        KWin::ShaderManager::instance()->popShader();
    } else {
        unredirect(w);
    }

    if (isActive() && !w->data(CaptureRole).toBool() && (w->isNormalWindow() || w->isDialog()) && !isPlasmaShell(w) && !isPhantom(w)) {
        const KWin::RectF f = w->frameGeometry();
        const KWin::RectF painted(f.x() + data.xTranslation(), f.y() + data.yTranslation(), f.width() * data.xScale(), f.height() * data.yScale());
        drawBackdrop(renderTarget, viewport, w, painted, deviceRegion, data.opacity() * w->opacity());
        if (decorated(w) && lookOf(w).shadow.on) {
            if (shadowUnderTiled(w) && !w->isDeleted() && data.opacity() >= 0.999) {
                // "Shadows stay under tiled windows": the first tiled window painted in this screen paint draws the shadows of all
                // of them, so none falls on a tiled neighbour (floating windows, above the tiled ones, still cast onto them)
                if (!m_tiledShadowsDrawn) {
                    m_tiledShadowsDrawn = true;
                    for (KWin::EffectWindow *other : KWin::effects->stackingOrder()) {
                        if (other == w || !shadowUnderTiled(other) || other->isDeleted() || other->isMinimized() || !other->isOnCurrentDesktop()
                            || !other->isVisible() || isParked(other)) {
                            continue;
                        }
                        drawShadow(renderTarget, viewport, other, paintedFrameOf(other), deviceRegion, alphaOf(other->internalId()) * other->opacity() * (1.0 - expandedProgress(other)));
                    }
                    drawShadow(renderTarget, viewport, w, painted, deviceRegion, alphaOf(w->internalId()) * w->opacity() * (1.0 - expandedProgress(w)));
                }
            } else {
                drawShadow(renderTarget, viewport, w, painted, deviceRegion, data.opacity() * w->opacity() * (1.0 - expandedProgress(w)));
            }
        }
    }
    if (!m_insertHint.isEmpty() && !m_hintWindow.isNull() && w->internalId() == m_hintWindow && isActive() && !w->data(CaptureRole).toBool()) {
        drawInsertHint(renderTarget, viewport, deviceRegion);
    }
    if (KLASS_PAINT().isDebugEnabled() && w->isNormalWindow() && !w->data(CaptureRole).toBool()) {
        const KWin::RectF f = w->frameGeometry();
        qCDebug(KLASS_PAINT).noquote() << "PD" << QDateTime::currentMSecsSinceEpoch() << qint64(m_frameTime * 1000) << w->caption()
                                      << qRound(f.x() + data.xTranslation()) << qRound(f.y() + data.yTranslation())
                                      << qRound(f.width() * data.xScale()) << qRound(f.height() * data.yScale())
                                      << "frame" << qRound(f.x()) << qRound(f.y()) << qRound(f.width()) << qRound(f.height())
                                      << "cur" << qRound(KWin::effects->cursorPos().x()) << qRound(KWin::effects->cursorPos().y());
    }
    if (decorated(w) && !w->data(CaptureRole).toBool()) {
        // debugRing reports where the active window is painted (the ring/border is drawn by Rounded Corners now)
        const Look &fillLook = lookOf(w);
        const bool withBackground = fillLook.background >= 0 ? fillLook.background == 1 : (!w->hasDecoration() && !blurredBehind(w));
        if (withBackground && ((fillLook.border.enabled && fillLook.border.width > 0) || (w == m_active && fillLook.ring.enabled && fillLook.ring.width > 0))) {
            const KWin::RectF frame = w->frameGeometry();
            m_lastRing.insert(w->internalId(), QRectF(frame.x() + data.xTranslation(), frame.y() + data.yTranslation(),
                                                    frame.width() * data.xScale(), frame.height() * data.yScale()));
        }
    }
    // Klass's dimming of the window itself, after KWin's blur (which runs before this effect) and without the ring or shadow,
    // like KWin's own window opacity, which would fade the blur too
    const double dim = m_windowOpacities.value(w->internalId(), 1.0);
    const double opacity = data.opacity();
    if (dim < 1.0) {
        data.multiplyOpacity(dim);
    }
    GLint activeTextureBefore = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTextureBefore);
    if (mix && mix->old) {
        glActiveTexture(GL_TEXTURE1);
        mix->old->bind();
        glActiveTexture(GL_TEXTURE0);
    }
    bool result = KLASS_CALL(OffscreenEffect::drawWindow(renderTarget, viewport, w, mask, deviceRegion, data));
    if (mix && mix->old) {
        glActiveTexture(GL_TEXTURE1);
        mix->old->unbind();
        glActiveTexture(GL_TEXTURE0);
    }
    glActiveTexture(activeTextureBefore);
    if (!result) {
        // A false from here ends the whole screen paint at this window, and a screencast sends the half-painted frame (the
        // wallpaper and whatever was below this window); the output just skips the frame, so it is never seen live. Draw the
        // window itself, without the redirect, and carry on.
        qCWarning(KLASS_DECO) << "redirected drawing of" << w->caption() << "failed, drawing it directly";
        result = KLASS_CALL(KWin::effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data));
    }
    if (dim < 1.0) {
        data.setOpacity(opacity);
    }
    if (w->data(CaptureRole).toBool()) {
        KLASS_RET(result);
    }

    {
        // where the window and its ring are drawn this frame; when that changes the old place is cleared
        const KWin::RectF frame = w->frameGeometry();
        const double reach = this->reach();
        const KWin::RectF painted = KWin::RectF(frame.x() + data.xTranslation(), frame.y() + data.yTranslation(),
                                                frame.width() * data.xScale(), frame.height() * data.yScale())
                                        .adjusted(-reach, -reach, reach, reach);
        const auto previous = m_painted.constFind(w);
        if (previous != m_painted.constEnd() && *previous != painted) {
            KWin::effects->addRepaint(*previous);
        }
        m_painted.insert(w, painted);
    }

    // KWin applies the window's own opacity (a script fading it) inside its item, not in data
    const double fade = decorated(w) ? (1.0 - expandedProgress(w)) * w->opacity() : 0.0;
    if (const TabGroup *group = tabGroupOf(w); group && group->windows.value(group->active) == w->internalId()) {
        if (m_settings.tabEnabled && isActive() && fade > 0 && (group->windows.size() >= 2 || !m_settings.tabHideWhenSingle)) {
            const KWin::RectF frame = w->frameGeometry();
            const KWin::RectF visual(frame.x() + data.xTranslation(), frame.y() + data.yTranslation(),
                                     frame.width() * data.xScale(), frame.height() * data.yScale());
            drawTabIndicator(renderTarget, viewport, *group, w, visual, deviceRegion, data.opacity() * fade, tabProgress(*group));
        } else {
            // not drawn (full screen, maximized, a single tab hidden): nothing there to click
            m_tabHits.remove(group->windows.first());
        }
    }
    KLASS_RET(result);
}

void Effect::fillRect(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const KWin::RectF &rect, const QColor &color, const KWin::Region &deviceRegion, double opacity)
{
    std::vector<QVector2D> vertices;
    for (const KWin::Rect &deviceRect : deviceRegion.rects()) {
        const KWin::RectF part = viewport.mapFromDeviceCoordinates(KWin::RectF(deviceRect)).intersected(rect);
        if (part.isEmpty()) {
            continue;
        }
        const QVector2D tl(part.left(), part.top()), tr(part.right(), part.top());
        const QVector2D bl(part.left(), part.bottom()), br(part.right(), part.bottom());
        for (const QVector2D &v : {tl, tr, bl, bl, tr, br}) {
            vertices.push_back(v);
        }
    }
    if (vertices.empty()) {
        return;
    }
    const double alpha = color.alphaF() * opacity;
    const BlendStateGuard blendGuard;
    KWin::GLShader *shader = KWin::ShaderManager::instance()->pushShader(KWin::ShaderTrait::UniformColor | KWin::ShaderTrait::TransformColorspace);
    setOutputColorspace(shader, renderTarget);
    shader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, logicalProjection(viewport));
    shader->setUniform(KWin::GLShader::ColorUniform::Color, QVector4D(color.redF() * alpha, color.greenF() * alpha, color.blueF() * alpha, alpha));
    KWin::GLVertexBuffer *vbo = KWin::GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setVertices(vertices);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->render(GL_TRIANGLES);
    KWin::ShaderManager::instance()->popShader();
}

// niri's tab indicator: one rectangle per window beside the column, in the gradient of its state, dimmed when the column is not active; `frame` is where the shown window is painted
void Effect::drawTabIndicator(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const TabGroup &group, KWin::EffectWindow *active, const KWin::RectF &frame, const KWin::Region &deviceRegion, double opacity, double progress)
{
    if (m_settings.tabAttached) {
        drawAttachedTabs(renderTarget, viewport, group, active, frame, deviceRegion, opacity);
        return;
    }
    const int count = group.windows.size();
    const double scale = active->screen() ? active->screen()->scale() : 1.0;
    const QList<QRectF> rects = tabRects(m_settings, count, QRectF(frame.x(), frame.y(), frame.width(), frame.height()), scale, progress);
    TabHit &hit = m_tabHits[group.windows.first()];
    hit.windows = group.windows;
    hit.rects = rects;
    hit.shown = active->internalId();
    // the tab bar's labels go over the tabs once they are fully open
    const bool labels = m_settings.tabBar && progress >= 1.0;
    QList<std::pair<KWin::EffectWindow *, QColor>> labelled;

    const bool columnActive = m_active && group.windows.contains(m_active->internalId());
    const bool vertical = m_settings.tabPosition == QLatin1String("left") || m_settings.tabPosition == QLatin1String("right");
    const bool shared = m_settings.tabGapsBetween == 0 && count > 1;
    const double r = m_settings.tabCornerRadius;
    QRectF viewArea = QRectF(frame.x(), frame.y(), frame.width(), frame.height());
    if (const auto *output = active->screen()) {
        viewArea = QRectF(output->geometry());
    }

    KWin::ShaderManager::instance()->pushShader(m_ringShader.get());
    setOutputColorspace(m_ringShader.get(), renderTarget);
    m_ringShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, logicalProjection(viewport));
    uni(m_ringShader.get(), "bands", QVector2D(0, 0));
    uni(m_ringShader.get(), "layers", QVector3D(0, 0, 1));
    uni(m_ringShader.get(), "pixel", float(1.0 / viewport.scale()));
    uni(m_ringShader.get(), "alpha", float(opacity));
    for (int i = 0; i < count; ++i) {
        const QRectF rect = rects[i];
        KWin::EffectWindow *tabWindow = KWin::effects->findWindow(group.windows[i]);
        const Look &look = tabWindow ? lookOf(tabWindow) : m_settings.look;
        const int state = m_urgent.contains(group.windows[i]) ? 2 : (i == group.active ? 0 : 1);
        const Gradient g = tabGradient(look, state, columnActive ? 1.0 : 0.5);
        double tl = r, tr = r, br = r, bl = r;
        if (shared) {
            if (i == 0) {
                if (vertical) {
                    br = bl = 0;
                } else {
                    tr = br = 0;
                }
            } else if (i == count - 1) {
                if (vertical) {
                    tl = tr = 0;
                } else {
                    tl = bl = 0;
                }
            } else {
                tl = tr = br = bl = 0;
            }
        }
        const double reduction = std::min(1.0, std::min(std::min(rect.width() / std::max(tl + tr, 1e-6), rect.width() / std::max(bl + br, 1e-6)),
                                                        std::min(rect.height() / std::max(tl + bl, 1e-6), rect.height() / std::max(tr + br, 1e-6))));
        uni(m_ringShader.get(), "rect", QVector4D(rect.x(), rect.y(), rect.width(), rect.height()));
        uni(m_ringShader.get(), "radii", QVector4D(tl * reduction, tr * reduction, br * reduction, bl * reduction));
        setGradient(m_ringShader.get(), 2, g, g.viewRelative ? viewArea : QRectF(frame.x(), frame.y(), frame.width(), frame.height()));
        std::vector<QVector2D> vertices;
        appendQuads(vertices, viewport, deviceRegion, KWin::RectF(rect).adjusted(-1, -1, 1, 1));
        renderBlended(vertices);
        if (labels) {
            const QColor &own = i == group.active ? m_settings.tabTitleActive : m_settings.tabTitleInactive;
            labelled.push_back({tabWindow, own.isValid() ? own : tabTextColor(QColor::fromRgbF((g.from.redF() + g.to.redF()) / 2, (g.from.greenF() + g.to.greenF()) / 2, (g.from.blueF() + g.to.blueF()) / 2))});
        }
    }
    KWin::ShaderManager::instance()->popShader();
    for (int i = 0; i < labelled.size(); ++i) {
        if (labelled[i].first) {
            drawTabLabel(renderTarget, viewport, labelled[i].first, rects[i], scale, labelled[i].second, false, deviceRegion, opacity);
        }
    }
}

void Effect::drawTabLabel(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, const QRectF &rect, double scale, const QColor &text, bool left, const KWin::Region &deviceRegion, double opacity)
{
    const bool vertical = tabsVertical();
    // whole device pixels, so the text stays sharp
    const QRectF device(std::round(rect.x() * scale), std::round(rect.y() * scale), std::round(rect.width() * scale), std::round(rect.height() * scale));
    const KWin::RectF place(device.x() / scale, device.y() / scale, device.width() / scale, device.height() / scale);
    const TabLabel *label = tabLabel(w, device.size().toSize(), scale, text, left, vertical);
    if (!label || !label->texture) {
        return;
    }
    // a label of another size (the column is being resized) keeps its own size, centred or at its start (the left, or the
    // bottom of a vertical tab), until the size settles
    const QSizeF size = QSizeF(label->pixels) / scale;
    auto snap = [scale](double v) { return std::round(v * scale) / scale; };
    const KWin::RectF at = vertical
        ? KWin::RectF(place.x(), left ? place.bottom() - size.height() : snap(place.center().y() - size.height() / 2), size.width(), size.height())
        : KWin::RectF(left ? place.x() : snap(place.center().x() - size.width() / 2), place.y(), size.width(), size.height());
    drawTexture(renderTarget, viewport, label->texture.get(), at, at.intersected(place), deviceRegion, opacity);
}

void Effect::loadTabLabelStyle()
{
    auto config = KSharedConfig::openConfig(QStringLiteral("kdeglobals"));
    config->reparseConfiguration();
    // the title bar font
    m_tabFont = QGuiApplication::font();
    if (QFont font; font.fromString(config->group(QStringLiteral("WM")).readEntry("activeFont", QString()))) {
        m_tabFont = font;
    }
    const QPalette palette = QGuiApplication::palette();
    const KConfigGroup window = config->group(QStringLiteral("Colors:Window"));
    auto read = [&](const KConfigGroup &colors) {
        TabPalette p;
        p.text = colors.readEntry("ForegroundNormal", window.readEntry("ForegroundNormal", palette.windowText().color()));
        p.textInactive = colors.readEntry("ForegroundInactive", window.readEntry("ForegroundInactive", palette.placeholderText().color()));
        p.window = colors.readEntry("BackgroundNormal", window.readEntry("BackgroundNormal", palette.window().color()));
        // the attached bar's strip is darker than the window: a light window's a little, a dark one's more, so the step shows in both
        p.strip = p.window.darker(luminance(p.window) > 0.18 ? 112 : 140);
        p.separator = p.textInactive;
        p.separator.setAlphaF(p.separator.alphaF() * 0.35);
        return p;
    };
    const KConfigGroup header = config->group(QStringLiteral("Colors:Header"));
    const bool useHeader = m_settings.tabHeaderColors && header.exists();
    m_tabPalette = read(useHeader ? header : window);
    m_tabPaletteUnfocused = useHeader && header.group(QStringLiteral("Inactive")).exists() ? read(header.group(QStringLiteral("Inactive"))) : m_tabPalette;
    m_appNames.clear();
}

// labels are GL textures: freed with the context current
void Effect::dropTabLabels(const std::function<bool(const QUuid &)> &drop)
{
    if (std::none_of(m_tabLabels.keyBegin(), m_tabLabels.keyEnd(), drop) || !KWin::effects->makeOpenGLContextCurrent()) {
        return;
    }
    m_tabLabels.removeIf([&](const auto &it) { return drop(it.key()); });
}

// the colour scheme's text colour, or its window colour where that stands out more from the tab
QColor Effect::tabTextColor(const QColor &background) const
{
    // WCAG's contrast ratio of two sRGB colours
    auto contrast = [&](const QColor &a) {
        const double x = luminance(a), y = luminance(background);
        return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
    };
    return contrast(m_tabPalette.text) >= contrast(m_tabPalette.window) ? m_tabPalette.text : m_tabPalette.window;
}

// the caption without a trailing " — <app>" naming the window's own app ("~ : dv@nuc:~ — Konsole"): the icon shows the app
QString Effect::tabTitle(KWin::EffectWindow *w)
{
    // KWin numbers windows of the same caption ("… — Konsole <2>"): the number stays, after the cut title
    static const QRegularExpression numbered(QStringLiteral(" <\\d+>$"));
    QString caption = w->caption();
    const QRegularExpressionMatch number = numbered.match(caption);
    if (number.hasMatch()) {
        caption.chop(number.capturedLength());
    }
    int cut = -1, length = 0;
    for (const QLatin1String dash : {QLatin1String(" — "), QLatin1String(" – "), QLatin1String(" - ")}) {
        if (const int at = caption.lastIndexOf(dash); at > cut) {
            cut = at;
            length = dash.size();
        }
    }
    if (cut <= 0) {
        return w->caption();
    }
    // only letters and digits, lower case: "Mozilla Firefox" -> "mozillafirefox"
    auto squash = [](const QString &text) {
        QString out;
        for (const QChar c : text) {
            if (c.isLetterOrNumber()) {
                out += c.toLower();
            }
        }
        return out;
    };
    // the suffix's last words, squashed: "Mozilla Firefox" -> "firefox", "mozillafirefox"
    const QStringList words = caption.mid(cut + length).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QStringList endings;
    for (int i = words.size() - 1; i >= 0; --i) {
        endings << squash(words.mid(i).join(QLatin1Char(' ')));
    }
    QStringList names;
    if (KWin::Window *window = w->window()) {
        const QString desktopFile = window->desktopFileName();
        names << window->resourceClass() << window->resourceName() << desktopFile.section(QLatin1Char('.'), -1);
        if (!desktopFile.isEmpty()) {
            auto it = m_appNames.find(desktopFile);
            if (it == m_appNames.end()) {
                const QString path = QStandardPaths::locate(QStandardPaths::ApplicationsLocation, desktopFile + QStringLiteral(".desktop"));
                it = m_appNames.insert(desktopFile, path.isEmpty() ? QString() : KDesktopFile(path).readName());
            }
            names << *it;
        }
    }
    for (const QString &name : std::as_const(names)) {
        if (const QString app = squash(name); app.size() >= 3 && endings.contains(app)) {
            return caption.left(cut) + number.captured();
        }
    }
    return w->caption();
}

// the height of the attached tab bar drawn on top of `w` (0: none), the shown window of a tabbed column
double Effect::attachedBarOf(KWin::EffectWindow *w) const
{
    if (const auto cached = m_frameState.constFind(w); cached != m_frameState.constEnd() && cached->attachedBarKnown) {
        return cached->attachedBar;
    }
    double bar = 0.0;
    if (m_settings.tabAttached && m_settings.tabEnabled && isActive() && decorated(w)) {
        const TabGroup *group = tabGroupOf(w);
        if (group && group->windows.value(group->active) == w->internalId() && (group->windows.size() >= 2 || !m_settings.tabHideWhenSingle)) {
            const double scale = w->screen() ? w->screen()->scale() : 1.0;
            bar = std::max(1.0, std::round(m_settings.tabWidth * scale)) / scale;
        }
    }
    FrameWindowState &state = m_frameState[w];
    state.attachedBar = bar;
    state.attachedBarKnown = true;
    return bar;
}

// a rounded rectangle in one gradient (the ring shader's fill)
void Effect::fillRounded(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const QRectF &rect, const QVector4D &radii, const Gradient &g, const KWin::Region &deviceRegion, double opacity)
{
    KWin::ShaderManager::instance()->pushShader(m_ringShader.get());
    setOutputColorspace(m_ringShader.get(), renderTarget);
    m_ringShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, logicalProjection(viewport));
    uni(m_ringShader.get(), "bands", QVector2D(0, 0));
    uni(m_ringShader.get(), "layers", QVector3D(0, 0, 1));
    uni(m_ringShader.get(), "pixel", float(1.0 / viewport.scale()));
    uni(m_ringShader.get(), "alpha", float(opacity));
    uni(m_ringShader.get(), "rect", QVector4D(rect.x(), rect.y(), rect.width(), rect.height()));
    uni(m_ringShader.get(), "radii", radii);
    setGradient(m_ringShader.get(), 2, g, rect);
    std::vector<QVector2D> vertices;
    appendQuads(vertices, viewport, deviceRegion, KWin::RectF(rect).adjusted(-1, -1, 1, 1));
    renderBlended(vertices);
    KWin::ShaderManager::instance()->popShader();
}

bool Effect::tabsVertical() const
{
    return m_settings.tabPosition == QLatin1String("left") || m_settings.tabPosition == QLatin1String("right");
}

// `frame` (where the window is painted) with its attached tab bar: the shape the ring, border and shadow go around
KWin::RectF Effect::withAttachedBar(KWin::EffectWindow *w, const KWin::RectF &frame) const
{
    const double bar = attachedBarOf(w);
    return tabsVertical() ? frame.adjusted(-bar, 0, 0, 0) : frame.adjusted(0, -bar, 0, 0);
}

// the attached tab bar (browser tabs): a strip on top of the shown window `frame` (or on its left), rounded like it on its
// outer corners, a bit darker than the window; the active tab has the window's colour and runs into it, thin lines part the
// other tabs. The ring and border go around the strip and the window together (withAttachedBar)
void Effect::drawAttachedTabs(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, const TabGroup &group, KWin::EffectWindow *active, const KWin::RectF &frame, const KWin::Region &deviceRegion, double opacity)
{
    const int count = group.windows.size();
    const double scale = active->screen() ? active->screen()->scale() : 1.0;
    const double thickness = attachedBarOf(active);
    if (count == 0 || thickness <= 0) {
        return;
    }
    const bool vertical = tabsVertical();
    const TabPalette &colors = KWin::effects->activeWindow() == active ? m_tabPalette : m_tabPaletteUnfocused;
    const QRectF bar = vertical ? QRectF(frame.x() - thickness, frame.y(), thickness, frame.height()) : QRectF(frame.x(), frame.y() - thickness, frame.width(), thickness);
    auto snap = [scale](double v) { return std::round(v * scale) / scale; };
    // the tabs share the bar's length, in whole device pixels
    const double start = vertical ? bar.top() : bar.left();
    const double length = vertical ? bar.height() : bar.width();
    QList<QRectF> rects;
    for (int i = 0; i < count; ++i) {
        const double from = i == 0 ? start : snap(start + length * i / count);
        const double to = i == count - 1 ? start + length : snap(start + length * (i + 1) / count);
        rects.push_back(vertical ? QRectF(bar.left(), from, thickness, to - from) : QRectF(from, bar.top(), to - from, thickness));
    }
    TabHit &hit = m_tabHits[group.windows.first()];
    hit.windows = group.windows;
    hit.rects = rects;
    hit.shown = active->internalId();

    const double radius = std::min({shadowRadiusFor(active, active == m_active), thickness, length / 2});
    // top-left, top-right, bottom-right, bottom-left: the corners away from the window
    const QVector4D outer = vertical ? QVector4D(radius, 0, 0, radius) : QVector4D(radius, radius, 0, 0);
    fillRounded(renderTarget, viewport, bar, outer, solid(colors.strip), deviceRegion, opacity);
    const double line = 1 / scale;
    for (int i = 0; i < count; ++i) {
        KWin::EffectWindow *tabWindow = KWin::effects->findWindow(group.windows[i]);
        if (i == group.active) {
            fillRounded(renderTarget, viewport, rects[i], outer, solid(colors.window), deviceRegion, opacity);
        } else if (m_urgent.contains(group.windows[i])) {
            fillRounded(renderTarget, viewport, rects[i], outer, tabGradient(tabWindow ? lookOf(tabWindow) : m_settings.look, 2, 0.4), deviceRegion, opacity);
        }
        if (i > 0 && i != group.active && i - 1 != group.active) {
            const KWin::RectF separator = vertical
                ? KWin::RectF(bar.left() + snap(thickness * 0.25), snap(rects[i].top()) - line, snap(thickness * 0.5), line)
                : KWin::RectF(snap(rects[i].left()) - line, bar.top() + snap(thickness * 0.25), line, snap(thickness * 0.5));
            fillRect(renderTarget, viewport, separator, colors.separator, deviceRegion, opacity);
        }
        if (tabWindow) {
            drawTabLabel(renderTarget, viewport, tabWindow, rects[i], scale, i == group.active ? (m_settings.tabTitleActive.isValid() ? m_settings.tabTitleActive : colors.text)
                                                                                    : (m_settings.tabTitleInactive.isValid() ? m_settings.tabTitleInactive : colors.textInactive),
                         true, deviceRegion, opacity);
        }
    }
}

// the window's icon and title (elided; centred when it fits, or on the left), drawn into a texture of the tab's size. While
// the size changes from frame to frame (a column resized or animated) the old texture is kept: it is drawn again once the
// same size comes twice in a row
const Effect::TabLabel *Effect::tabLabel(KWin::EffectWindow *w, const QSize &pixels, double scale, const QColor &text, bool left, bool vertical)
{
    if (pixels.isEmpty()) {
        return nullptr;
    }
    TabLabel &label = m_tabLabels[w->internalId()];
    if (label.texture && label.rawCaption != w->caption()) {
        label.texture.reset();
    }
    const QString caption = label.texture ? label.caption : tabTitle(w);
    const QIcon icon = w->icon();
    const bool same = label.texture && label.caption == caption && label.icon == icon.cacheKey() && label.color == text && label.left == left && label.vertical == vertical;
    if (same && label.pixels == pixels) {
        return &label;
    }
    if (same && label.pending != pixels) {
        label.pending = pixels;
        KWin::effects->addRepaintFull();
        return &label;
    }
    label.color = text;
    label.left = left;
    label.vertical = vertical;
    // laid out along the tab: a vertical one is drawn turned a quarter left, reading upwards from its bottom
    const QSizeF size = vertical ? QSizeF(pixels).transposed() / scale : QSizeF(pixels) / scale;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setFont(m_tabFont);
        if (vertical) {
            painter.translate(0, size.width());
            painter.rotate(-90);
        }
        const double h = size.height();
        const double pad = std::round(h * 0.3);
        const double iconSize = std::min(32.0, std::round(h * 0.57));
        const double spacing = std::round(h * 0.2);
        const bool showIcon = !icon.isNull() && iconSize >= 8 && size.width() >= iconSize + 2 * pad;
        const double iconRoom = showIcon ? iconSize + spacing : 0;
        const QFontMetricsF metrics(m_tabFont);
        const double room = size.width() - 2 * pad - iconRoom;
        const QString title = room > metrics.averageCharWidth() ? metrics.elidedText(caption, Qt::ElideRight, room) : QString();
        double x = left ? pad : std::max(pad, std::round((size.width() - iconRoom - metrics.horizontalAdvance(title)) / 2));
        if (showIcon) {
            const QPixmap pixmap = icon.pixmap(QSize(iconSize, iconSize), scale);
            painter.drawPixmap(QRectF(x, std::round((h - iconSize) / 2), iconSize, iconSize), pixmap, QRectF(pixmap.rect()));
            x += iconRoom;
        }
        painter.setPen(label.color);
        painter.drawText(QRectF(x, 0, std::max(0.0, size.width() - x - pad / 2), h), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, title);
    }
    label.caption = caption;
    label.rawCaption = w->caption();
    label.icon = icon.cacheKey();
    label.pixels = pixels;
    label.pending = pixels;
    label.texture = KWin::GLTexture::upload(image);
    if (label.texture) {
        label.texture->setFilter(GL_LINEAR);
    }
    return &label;
}

// a premultiplied texture over `rect` (logical px), only inside `clip` and where the frame is repainted
void Effect::drawTexture(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::GLTexture *texture, const KWin::RectF &rect, const KWin::RectF &clip, const KWin::Region &deviceRegion, double opacity)
{
    std::vector<QVector2D> positions;
    appendQuads(positions, viewport, deviceRegion, clip.intersected(rect));
    if (positions.empty()) {
        return;
    }
    const QMatrix4x4 toTexture = texture->matrix(KWin::NormalizedCoordinates);
    std::vector<KWin::GLVertex2D> vertices;
    vertices.reserve(positions.size());
    for (const QVector2D &p : positions) {
        const QPointF uv = toTexture.map(QPointF((p.x() - rect.x()) / rect.width(), (p.y() - rect.y()) / rect.height()));
        vertices.push_back(KWin::GLVertex2D{p, QVector2D(uv)});
    }
    KWin::GLShader *shader = KWin::ShaderManager::instance()->pushShader(KWin::ShaderTrait::MapTexture | KWin::ShaderTrait::Modulate | KWin::ShaderTrait::TransformColorspace);
    setOutputColorspace(shader, renderTarget);
    shader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, logicalProjection(viewport));
    shader->setUniform(KWin::GLShader::Vec4Uniform::ModulationConstant, QVector4D(opacity, opacity, opacity, opacity));
    texture->bind();
    renderBlended(vertices);
    texture->unbind();
    KWin::ShaderManager::instance()->popShader();
}

void Effect::clickOnTab(const QPointF &pos)
{
    for (auto it = m_tabHits.constBegin(); it != m_tabHits.constEnd(); ++it) {
        for (int i = 0; i < it->rects.size(); ++i) {
            if (!it->rects[i].contains(pos)) {
                continue;
            }
            KWin::EffectWindow *shown = KWin::effects->findWindow(it->windows.first());
            if (!shown || shown->isDeleted() || shown->isMinimized() || !shown->isOnCurrentDesktop() || !shown->isVisible()) {
                continue;
            }
            if (KWin::EffectWindow *target = KWin::effects->findWindow(it->windows[i]); target && target != KWin::effects->activeWindow()) {
                KWin::effects->activateWindow(target);
            }
            return;
        }
    }
}

// the strip around all tabs of an indicator, gaps between them included
static QRectF tabStrip(const QList<QRectF> &rects)
{
    QRectF strip;
    for (const QRectF &rect : rects) {
        strip = strip.united(rect);
    }
    return strip;
}

// the tab indicator of a tabbed column under `pos`
const Effect::TabHit *Effect::tabHitAt(const QPointF &pos) const
{
    for (auto it = m_tabHits.constBegin(); it != m_tabHits.constEnd(); ++it) {
        if (!tabStrip(it->rects).contains(pos)) {
            continue;
        }
        KWin::EffectWindow *shown = KWin::effects->findWindow(it->shown);
        if (!shown || shown->isDeleted() || shown->isMinimized() || !shown->isOnCurrentDesktop() || !shown->isVisible() || shown->frameGeometry().contains(pos)) {
            continue;
        }
        // the indicator is painted with its window: one stacked above that window covers it there
        const auto stack = KWin::effects->stackingOrder();
        const bool covered = std::any_of(stack.begin() + stack.indexOf(shown) + 1, stack.end(), [&](KWin::EffectWindow *w) {
            return !w->isDesktop() && !w->isMinimized() && w->isOnCurrentDesktop() && w->isVisible() && w->frameGeometry().contains(pos);
        });
        if (!covered) {
            return &*it;
        }
    }
    return nullptr;
}

// the window of the tab bar's tab under `pos`; null for none (a gap between tabs, or the thin indicator)
QUuid Effect::tabBarAt(const QPointF &pos) const
{
    if (!m_settings.klassEnabled || !m_settings.tabEnabled || !m_settings.tabBar || !isActive() || KWin::effects->hasActiveFullScreenEffect()) {
        return QUuid();
    }
    if (const TabHit *hit = tabHitAt(pos)) {
        for (int i = 0; i < hit->rects.size(); ++i) {
            if (hit->rects[i].contains(pos)) {
                return hit->windows[i];
            }
        }
    }
    return QUuid();
}

bool Effect::pressOnTabBar(Qt::MouseButton button, const QPointF &pos)
{
    const QUuid window = tabBarAt(pos);
    if (window.isNull()) {
        return false;
    }
    m_tabDrag = TabDrag{window, pos, false, {}};
    if (button == Qt::LeftButton) {
        if (KWin::EffectWindow *target = KWin::effects->findWindow(window); target && target != KWin::effects->activeWindow()) {
            KWin::effects->activateWindow(target);
        }
    }
    return true;
}

// along the bar the tab trades places with its neighbours (Klass's move up and down in the column, one step at a time);
// away from it the window is dragged like by its title bar, which takes it out of the column
bool Effect::dragOnTabBar(const QPointF &pos)
{
    if (!m_tabDrag) {
        return true;
    }
    if (!m_tabDrag->dragging) {
        if ((pos - m_tabDrag->press).manhattanLength() < QGuiApplication::styleHints()->startDragDistance()) {
            return true;
        }
        m_tabDrag->dragging = true;
    }
    const TabGroup *group = nullptr;
    KWin::EffectWindow *w = KWin::effects->findWindow(m_tabDrag->window);
    if (w) {
        group = tabGroupOf(w);
    }
    const auto hit = group ? m_tabHits.constFind(group->windows.first()) : m_tabHits.constEnd();
    if (!w) {
        m_tabDrag.reset();
        return true;
    }
    if (hit == m_tabHits.constEnd() || hit->rects.isEmpty()) {
        return true; // the tabs changed and are not drawn again yet
    }
    const QRectF strip = tabStrip(hit->rects);
    // near the bar the drag stays a reorder: as far again on both sides across it
    const bool vertical = tabsVertical();
    const QRectF near = vertical ? strip.adjusted(-strip.width(), 0, strip.width(), 0) : strip.adjusted(0, -strip.height(), 0, strip.height());
    if (near.contains(pos)) {
        const int from = hit->windows.indexOf(m_tabDrag->window);
        int to = from;
        for (int i = 0; i < hit->rects.size(); ++i) {
            const QRectF &rect = hit->rects[i];
            if (vertical ? (pos.y() >= rect.top() && pos.y() < rect.bottom()) : (pos.x() >= rect.left() && pos.x() < rect.right())) {
                to = i;
            }
        }
        if (to != from && hit->windows != m_tabDrag->sentOrder) {
            m_tabDrag->sentOrder = hit->windows;
            invokeShortcut(to < from ? QStringLiteral("window-move-up") : QStringLiteral("window-move-down"), true);
        }
        return true;
    }
    m_tabDrag.reset();
    if (KWin::Window *window = w->window()) {
        window->performMousePressCommand(KWin::Options::MouseMove, pos);
    }
    return false;
}

void Effect::releaseOnTabBar(Qt::MouseButton button, const QPointF &pos)
{
    const std::optional<TabDrag> drag = std::exchange(m_tabDrag, std::nullopt);
    // a middle click closes the window of the tab it was pressed and let go on
    if (drag && button == Qt::MiddleButton && tabBarAt(pos) == drag->window) {
        if (KWin::EffectWindow *w = KWin::effects->findWindow(drag->window)) {
            w->closeWindow();
        }
    }
}

bool Effect::tabWheelEnabled() const
{
    // the wheel over a tab bar always switches its tabs
    return m_settings.klassEnabled && (m_settings.tabWheel || m_settings.tabBar) && !m_tabHits.isEmpty() && isActive();
}

bool Effect::tabIndicatorAt(const QPointF &pos) const
{
    return tabHitAt(pos) != nullptr;
}

// the wheel over the indicator: the next (+1) or previous (-1) window of the column gets the focus; it stops at the ends
// (a fast flick should not go round the column and come back to where it started)
void Effect::wheelOnTab(const QPointF &pos, int step)
{
    const TabHit *hit = tabHitAt(pos);
    if (!hit) {
        return;
    }
    KWin::EffectWindow *current = KWin::effects->activeWindow();
    int index = current ? hit->windows.indexOf(current->internalId()) : -1;
    if (index < 0) {
        for (const TabGroup &g : std::as_const(m_tabGroups)) {
            if (g.windows == hit->windows) {
                index = g.active;
            }
        }
        if (index < 0) {
            return;
        }
    }
    const int next = std::clamp(index + step, 0, int(hit->windows.size()) - 1);
    if (next == index && current && hit->windows.contains(current->internalId())) {
        return;
    }
    if (KWin::EffectWindow *target = KWin::effects->findWindow(hit->windows[next]); target && target != current) {
        KWin::effects->activateWindow(target);
    }
}

void Effect::drawShadow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, const KWin::RectF &windowFrame, const KWin::Region &deviceRegion, double opacity)
{
    const KWin::RectF frame = withAttachedBar(w, windowFrame);
    const Look &look = lookOf(w);
    const ShadowStyle &sh = look.shadow;
    const bool active = w == m_active;
    if (!sh.on || opacity <= 0 || (!active && m_active && m_active->frameGeometry() == w->frameGeometry())) {
        return;
    }
    const double scale = viewport.scale();
    auto ceilPx = [scale](double v) { return std::ceil(v * scale) / scale; };
    const double sigma = sh.softness / 2;
    const double width = ceilPx(sigma * 3);
    double offX = ceilPx(sh.offsetX), offY = ceilPx(sh.offsetY);
    const double spread = std::copysign(ceilPx(std::abs(sh.spread)), sh.spread);
    offX -= spread;
    offY -= spread;
    const double radius = std::min<double>(shadowRadiusFor(w, active), std::min(frame.width(), frame.height()) / 2);
    const double boxW = spread >= 0 ? frame.width() + 2 * spread : std::max(0.0, frame.width() - 2 * -spread);
    const double boxH = spread >= 0 ? frame.height() + 2 * spread : std::max(0.0, frame.height() - 2 * -spread);
    const double boxRadius = radius > 0 ? std::max(0.0, radius + spread) : 0.0;
    const QRectF box(frame.x() + offX, frame.y() + offY, boxW, boxH);
    const QRectF bounds = box.adjusted(-width, -width, width, width);
    QColor color = sh.color;
    if (!active) {
        if (sh.hasInactiveColor) {
            color = sh.inactiveColor;
        } else {
            color.setAlphaF(color.alphaF() * 0.75);
        }
    }
    const double alpha = color.alphaF() * opacity;
    if (alpha <= 0) {
        return;
    }

    KWin::ShaderManager::instance()->pushShader(m_shadowShader.get());
    setOutputColorspace(m_shadowShader.get(), renderTarget);
    m_shadowShader->setUniform(KWin::GLShader::Mat4Uniform::ModelViewProjectionMatrix, logicalProjection(viewport));
    uni(m_shadowShader.get(), "box", QVector4D(box.x(), box.y(), box.width(), box.height()));
    uni(m_shadowShader.get(), "boxRadius", float(boxRadius));
    uni(m_shadowShader.get(), "sigma", float(sigma));
    uni(m_shadowShader.get(), "window", QVector4D(frame.x(), frame.y(), frame.width(), frame.height()));
    uni(m_shadowShader.get(), "windowRadii", QVector4D(radius, radius, radius, radius));
    uni(m_shadowShader.get(), "cutout", sh.drawBehindWindow ? 0.0f : 1.0f);
    uni(m_shadowShader.get(), "color", QVector4D(color.redF() * alpha, color.greenF() * alpha, color.blueF() * alpha, alpha));
    uni(m_shadowShader.get(), "pixel", float(1.0 / scale));

    std::vector<QVector2D> vertices;
    if (sh.drawBehindWindow) {
        appendQuads(vertices, viewport, deviceRegion, KWin::RectF(bounds));
    } else {
        const double inset = std::ceil(radius) + 1;
        const QRectF inner = QRectF(frame.x(), frame.y(), frame.width(), frame.height()).adjusted(inset, inset, -inset, -inset);
        const QRectF i = inner.intersected(bounds);
        if (inner.width() <= 0 || inner.height() <= 0 || i.isEmpty()) {
            appendQuads(vertices, viewport, deviceRegion, KWin::RectF(bounds));
        } else {
            appendQuads(vertices, viewport, deviceRegion, KWin::RectF(bounds.left(), bounds.top(), bounds.width(), i.top() - bounds.top()));
            appendQuads(vertices, viewport, deviceRegion, KWin::RectF(bounds.left(), i.bottom(), bounds.width(), bounds.bottom() - i.bottom()));
            appendQuads(vertices, viewport, deviceRegion, KWin::RectF(bounds.left(), i.top(), i.left() - bounds.left(), i.height()));
            appendQuads(vertices, viewport, deviceRegion, KWin::RectF(i.right(), i.top(), bounds.right() - i.right(), i.height()));
        }
    }
    renderBlended(vertices);
    KWin::ShaderManager::instance()->popShader();
}

// niri's fullscreen-backdrop-color: a solid rectangle around a full-screen window, the size of the window's own tile
void Effect::drawBackdrop(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w, const KWin::RectF &painted, const KWin::Region &deviceRegion, double opacity)
{
    const QColor &color = lookOf(w).fullscreenBackdrop.isValid() ? lookOf(w).fullscreenBackdrop : m_settings.fullscreenBackdrop;
    // nothing around a window that is not there (opacity 0, like xwaylandvideobridge's)
    if (!w->isFullScreen() || !w->screen() || color.alphaF() <= 0 || w->opacity() <= 0) {
        return;
    }
    const double progress = expandedProgress(w);
    if (progress <= 0) {
        return;
    }
    const KWin::RectF screen(w->screen()->geometry());
    const double tw = std::max(painted.width(), screen.width()), th = std::max(painted.height(), screen.height());
    const KWin::RectF tile(painted.x() + painted.width() / 2 - tw / 2, painted.y() + painted.height() / 2 - th / 2, tw, th);
    const auto mix = [progress](double a, double b) { return a + (b - a) * progress; };
    const KWin::RectF rect(mix(painted.x(), tile.x()), mix(painted.y(), tile.y()), mix(painted.width(), tile.width()), mix(painted.height(), tile.height()));
    // only around the window, not under it: a translucent full-screen window shows the wallpaper and its blur, like in
    // Plasma, instead of the solid backdrop
    const KWin::RectF window = painted.intersected(rect);
    if (window.isEmpty()) {
        fillRect(renderTarget, viewport, rect, color, deviceRegion, opacity * progress);
        return;
    }
    const KWin::RectF strips[] = {
        KWin::RectF(rect.left(), rect.top(), rect.width(), window.top() - rect.top()),
        KWin::RectF(rect.left(), window.bottom(), rect.width(), rect.bottom() - window.bottom()),
        KWin::RectF(rect.left(), window.top(), window.left() - rect.left(), window.height()),
        KWin::RectF(window.right(), window.top(), rect.right() - window.right(), window.height()),
    };
    for (const KWin::RectF &strip : strips) {
        if (strip.width() > 0 && strip.height() > 0) {
            fillRect(renderTarget, viewport, strip, color, deviceRegion, opacity * progress);
        }
    }
}

} // namespace KlassDecorations
