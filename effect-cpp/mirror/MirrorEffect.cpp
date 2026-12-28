/*
    Klass screencast mirror. License: GPL-3.0-or-later. See MirrorEffect.h.
*/
#include "MirrorEffect.h"
#include "KlassFullScreen.h"

#include "core/outputlayer.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "effect/effectwindow.h"
#include "opengl/glshader.h"
#include "opengl/glshadermanager.h"
#include "opengl/glvertexbuffer.h"
#include "scene/scene.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "scene/workspacescene.h"
#include "window.h"

#include <QLoggingCategory>
#include <array>
#include <epoxy/gl.h>

Q_LOGGING_CATEGORY(KLASS_MIRROR, "kwin_effect_klass_mirror", QtWarningMsg)

namespace KWin
{

MirrorEffect::MirrorEffect()
{
    m_enabled = qEnvironmentVariableIsEmpty("KLASS_NO_MIRROR");
    m_log = !qEnvironmentVariableIsEmpty("KLASS_MIRROR_LOG");
    connect(effects, &EffectsHandler::viewRemoved, this, [this](RenderView *view) {
        for (auto &[screen, mirror] : m_mirrors) {
            mirror.given.remove(view);
        }
        if (m_casts.remove(view) && m_casts.isEmpty()) {
            // the last recording ended: free the copies, a later recording must never get a frame from this one
            effects->makeOpenGLContextCurrent();
            m_mirrors.clear();
        }
        if (m_view == view) {
            m_view = nullptr;
        }
    });
    connect(effects, &EffectsHandler::screenRemoved, this, [this](LogicalOutput *screen) {
        effects->makeOpenGLContextCurrent();
        m_mirrors.erase(screen);
    });
}

// a full-screen window (a game) keeps direct scanout while recording too: the screencast is then painted as usual
bool MirrorEffect::blocksDirectScanout() const
{
    return !m_casts.isEmpty() && !KlassFullScreen::active(effects->activeWindow());
}

MirrorEffect::~MirrorEffect()
{
    // the mirror textures/framebuffers and the optional GL timestamp queries belong to the compositor's GL context
    effects->makeOpenGLContextCurrent();
    for (Probe &p : m_probes) {
        if (p.begin) {
            glDeleteQueries(1, &p.begin);
            p.begin = 0;
        }
        if (p.end) {
            glDeleteQueries(1, &p.end);
            p.end = 0;
        }
        p.pending = false;
    }
    m_mirrors.clear();
    m_casts.clear();
    m_view = nullptr;
    m_probe = nullptr;
}

static bool isOutputView(RenderView *view)
{
    // the view of the output itself has a backend output; a screencast's has none
    return view && view->backendOutput() && qobject_cast<SceneView *>(view);
}

void MirrorEffect::prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL)
{
    // paintScreen gets no view, only this call does
    m_view = data.view;
    m_skippedView = false;
#ifndef KLASS_KWIN_OLD
    // KWin 6.7 has no render device per view to prove the cast target is on the same GPU before paint; only newer
    // KWin skips the rest of the chain here. Paint still mirrors on older versions, just with the normal prePaint.
    if (m_enabled && m_view && !isOutputView(m_view) && m_casts.contains(m_view)) {
        auto *cast = qobject_cast<SceneView *>(m_view);
        const auto it = m_mirrors.find(data.screen);
        if (cast && it != m_mirrors.end() && !whyNotMirror(it->second, cast, data.screen, cast->deviceSize(), nullptr)) {
            // The paint of this view will be a copy of the output's frame, not the scene. Do not run the rest of the
            // chain's prePaint for it: the overview (and anything else that paints per view) would otherwise switch its
            // scene target, advance its springs and prepare QML twice per recorded frame, which is the most expensive
            // part of screen recording.
            m_skippedView = true;
            return;
        }
    }
#endif
    Effect::prePaintScreen(data KLASS_PT_ARG);
}

void MirrorEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL)
{
    if (m_skippedView && view == m_view) {
        return;
    }
    Effect::prePaintWindow(view, w, data KLASS_PT_ARG);
}

void MirrorEffect::capture(Mirror &mirror, const RenderTarget &renderTarget, const RenderViewport &viewport, RenderView *view)
{
    GLFramebuffer *source = renderTarget.framebuffer();
    if (!source) {
        mirror.generation = 0;
        return;
    }
    const QSize size = renderTarget.size();
    GLenum format = GL_RGBA8;
    if (GLTexture *t = renderTarget.texture()) {
        format = t->internalFormat();
    }
    const bool fresh = !mirror.texture || mirror.texture->size() != size || mirror.texture->internalFormat() != format
        || mirror.context != static_cast<const void *>(source->context());
    if (fresh) {
        mirror.framebuffer.reset();
        mirror.texture = GLTexture::allocate(format, size);
        if (!mirror.texture) {
            mirror.generation = 0;
            return;
        }
        mirror.texture->setFilter(GL_NEAREST);
        mirror.framebuffer = std::make_unique<GLFramebuffer>(mirror.texture.get());
        if (!mirror.framebuffer->valid()) {
            mirror.texture.reset();
            mirror.framebuffer.reset();
            mirror.generation = 0;
            return;
        }
        mirror.context = static_cast<const void *>(source->context());
        mirror.given.clear();
    }
    mirror.transform = renderTarget.transform();
    mirror.color = renderTarget.colorDescription();
    mirror.projection = viewport.projectionMatrix();
    GLint drawBinding = 0;
    GLint readBinding = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawBinding);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readBinding);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source->handle());
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mirror.framebuffer->handle());
    glBlitFramebuffer(0, 0, size.width(), size.height(), 0, 0, size.width(), size.height(), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readBinding);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawBinding);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    mirror.primary = view;
    mirror.time = std::chrono::steady_clock::now();
    mirror.generation++;
}

const char *MirrorEffect::whyNotMirror(const Mirror &mirror, SceneView *cast, LogicalOutput *screen, const QSize &targetSize, const void *targetContext) const
{
    auto *primary = qobject_cast<SceneView *>(mirror.primary.data());
    if (!primary || !mirror.generation || !mirror.framebuffer || !mirror.texture) {
        return "no output frame";
    }
    if (targetContext && targetContext != mirror.context) {
        return "other GPU context";
    }
    if (cast->logicalOutput() != screen || cast->viewport() != screen->geometryF() || cast->scale() != screen->scale()) {
        return "not the whole output";
    }
#ifndef KLASS_KWIN_OLD
    if (cast->renderDevice() != primary->renderDevice()) {
        return "other GPU context";
    }
#endif
    if (targetSize != mirror.texture->size()) {
        return "size differs";
    }
    if (!mirror.color) {
        return "no colour description";
    }
    // how old the copy may be: the output paints on damage only, so an old copy is fine while nothing waits to be painted,
    // but a repaint pending for longer than a few frames means the output is not painting (direct scanout, DPMS)
    if (primary->layer() && primary->layer()->needsRepaint()) {
        const auto frame = std::chrono::nanoseconds(1'000'000'000'000LL / std::max<int64_t>(screen->refreshRate(), 1000));
        if (std::chrono::steady_clock::now() - mirror.time > 3 * frame) {
            return "copy too old";
        }
    }
    if (WorkspaceScene *scene = effects->scene()) {
        // a hidden cursor is drawn by neither, whichever view has the item on its list
        if (Item *cursor = scene->cursorItem(); cursor && cursor->isVisible() && !effects->isCursorHidden() && primary->shouldRenderItem(cursor) != cast->shouldRenderItem(cursor)) {
            return primary->shouldRenderItem(cursor) ? "cursor in the output view only" : "cursor in the screencast only";
        }
    }
    const auto windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        // the output may be scanning a full-screen window out, so the copy would be a stale one
        if (KlassFullScreen::active(w) && w->screen() == screen && w->isOnCurrentDesktop() && !w->isMinimized() && screen->geometryF().intersects(w->frameGeometry())) {
            return "full-screen window";
        }
        Window *window = w->window();
        if (window && primary->shouldHideWindow(window) != cast->shouldHideWindow(window)) {
            return "window hidden in one view";
        }
        WindowItem *item = w->windowItem();
        SurfaceItem *surface = item ? item->surfaceItem() : nullptr;
        if (surface && primary->shouldRenderItem(surface) != cast->shouldRenderItem(surface)) {
            return "window on a plane in one view";
        }
    }
    return nullptr;
}

bool MirrorEffect::mayMirror(const Mirror &mirror, SceneView *cast, const RenderTarget &renderTarget, LogicalOutput *screen) const
{
    auto no = [this](const char *why) {
        // each reason once in the journal, so a recording that is not mirrored on real hardware says why
        if (const_cast<MirrorEffect *>(this)->m_why[QLatin1String(why)]++ == 0 && qstrcmp(why, "no output frame") != 0) {
            qCWarning(KLASS_MIRROR) << "screencast painted normally:" << why;
        }
        return false;
    };
    GLFramebuffer *target = renderTarget.framebuffer();
    if (!target) {
        return no("not a GL target");
    }
    if (!renderTarget.colorDescription()) {
        return no("no colour description");
    }
    // KWin 6.7 has no render device per view: the GL context alone tells the GPU apart there
    if (const char *why = whyNotMirror(mirror, cast, screen, renderTarget.size(), static_cast<const void *>(target->context()))) {
        return no(why);
    }
    return true;
}

// Draw the mirrored output frame into the screencast target, converting its colour space (HDR output to an sRGB
// recording buffer) and its raw-target transform (image casts have a flipped target). The built-in MapTexture +
// TransformColorspace shader is what KWin uses to composite every surface, so the recording matches the screen.
void MirrorEffect::drawConverted(const Mirror &mirror, const RenderTarget &renderTarget, const RenderViewport &viewport) const
{
    GLFramebuffer *target = renderTarget.framebuffer();
    GLShader *shader = ShaderManager::instance()->shader(ShaderTraits(ShaderTrait::MapTexture) | ShaderTrait::TransformColorspace);
    if (!target || !shader) {
        return;
    }
    const QSize size = renderTarget.size();

    GLint drawBinding = 0;
    GLint readBinding = 0;
    GLint activeTexture = 0;
    GLint textureBinding = 0;
    GLint viewportOld[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawBinding);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readBinding);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    glGetIntegerv(GL_VIEWPORT, viewportOld);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    const GLboolean blend = glIsEnabled(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glViewport(0, 0, size.width(), size.height());
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->handle());

    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &textureBinding);
    mirror.texture->bind();

    {
        ShaderBinder binder(shader);
        shader->setUniform(GLShader::IntUniform::Sampler, 0);
        shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, viewport.projectionMatrix() * mirror.projection.inverted());
        shader->setColorspaceUniforms(mirror.color, renderTarget.colorDescription(), RenderingIntent::Perceptual);

        static constexpr std::array<GLVertex2D, 6> vertices = {{
            {QVector2D(-1.0f, -1.0f), QVector2D(0.0f, 0.0f)},
            {QVector2D(1.0f, -1.0f), QVector2D(1.0f, 0.0f)},
            {QVector2D(1.0f, 1.0f), QVector2D(1.0f, 1.0f)},
            {QVector2D(-1.0f, -1.0f), QVector2D(0.0f, 0.0f)},
            {QVector2D(1.0f, 1.0f), QVector2D(1.0f, 1.0f)},
            {QVector2D(-1.0f, 1.0f), QVector2D(0.0f, 1.0f)},
        }};
        GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
        vbo->reset();
        vbo->setVertices(vertices);
        vbo->bindArrays();
        vbo->render(GL_TRIANGLES);
        vbo->unbindArrays();
    }

    glBindTexture(GL_TEXTURE_2D, textureBinding);
    glActiveTexture(activeTexture);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readBinding);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawBinding);
    glViewport(viewportOld[0], viewportOld[1], viewportOld[2], viewportOld[3]);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    if (blend) {
        glEnable(GL_BLEND);
    }
}

static double nowMs()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void MirrorEffect::probeBegin(Probe &p, int kind)
{
    if (!p.begin) {
        glGenQueries(1, &p.begin);
        glGenQueries(1, &p.end);
    }
    p.kind = kind;
    p.start = nowMs();
    glQueryCounter(p.begin, GL_TIMESTAMP);
}

void MirrorEffect::probeEnd(Probe &p)
{
    glQueryCounter(p.end, GL_TIMESTAMP);
    p.cpu = nowMs() - p.start;
    p.pending = true;
}

void MirrorEffect::probeResolve()
{
    for (Probe &p : m_probes) {
        GLint ready = 0;
        if (!p.pending) {
            continue;
        }
        glGetQueryObjectiv(p.end, GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!ready) {
            continue;
        }
        GLuint64 a = 0, b = 0;
        glGetQueryObjectui64v(p.begin, GL_QUERY_RESULT, &a);
        glGetQueryObjectui64v(p.end, GL_QUERY_RESULT, &b);
        p.pending = false;
        fprintf(stderr, "FT pass kind=%d t=%.2f gpu=%.3f cpu=%.3f\n", p.kind, p.start, (b - a) / 1e6, p.cpu);
    }
}

KLASS_PAINT_RET MirrorEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    if (!m_log) {
        return paintMirrored(renderTarget, viewport, mask, deviceRegion, screen);
    }
    probeResolve();
    Probe &probe = m_probes[m_probeNext++ % 32];
    if (probe.pending) {
        probe.pending = false;
    }
    const quint64 mirroredBefore = m_mirrored;
    probeBegin(probe, isOutputView(m_view) ? 0 : 1);
    const bool result = KLASS_CALL(paintMirrored(renderTarget, viewport, mask, deviceRegion, screen));
    if (m_mirrored != mirroredBefore) {
        probe.kind = 2;
    }
    probeEnd(probe);
    KLASS_RET(result);
}

KLASS_PAINT_RET MirrorEffect::paintMirrored(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    RenderView *view = m_view;
    if (!m_enabled || !view || !qobject_cast<SceneView *>(view)) {
        return Effect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
    }
    if (isOutputView(view)) {
        const bool result = KLASS_CALL(Effect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen));
        if (result && !m_casts.isEmpty()) {
            capture(m_mirrors[screen], renderTarget, viewport, view);
        }
        KLASS_RET(result);
    }
    if (!m_casts.contains(view)) {
        if (m_casts.isEmpty()) {
            // nothing was copied while no recording ran: what is there is old
            for (auto &[s, mirror] : m_mirrors) {
                mirror.generation = 0;
            }
            // the output may be in direct scanout now: repaint it, so it composites and gives a frame to copy
            effects->addRepaintFull();
        }
        m_casts.insert(view);
    }
    auto it = m_mirrors.find(screen);
    auto *cast = qobject_cast<SceneView *>(view);
    if (it != m_mirrors.end() && mayMirror(it->second, cast, renderTarget, screen)) {
        Mirror &mirror = it->second;
        GLFramebuffer *target = renderTarget.framebuffer();
        if (mirror.transform == renderTarget.transform() && mirror.color == renderTarget.colorDescription()) {
            GLint drawBinding = 0;
            GLint readBinding = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawBinding);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readBinding);
            const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
            glDisable(GL_SCISSOR_TEST);
            const QSize size = renderTarget.size();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, mirror.framebuffer->handle());
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target->handle());
            glBlitFramebuffer(0, 0, size.width(), size.height(), 0, 0, size.width(), size.height(), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, readBinding);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawBinding);
            if (scissor) {
                glEnable(GL_SCISSOR_TEST);
            }
        } else {
            drawConverted(mirror, renderTarget, viewport);
        }
        mirror.given[view] = mirror.generation;
        m_mirrored++;
        if (m_log && (m_mirrored + m_fallback) % 120 == 0) {
            qCWarning(KLASS_MIRROR) << "mirrored" << m_mirrored << "fallback" << m_fallback << "follow-ups" << m_followUps << m_why;
        }
        KLASS_RET(true);
    }
    m_fallback++;
    if (m_log && (m_mirrored + m_fallback) % 120 == 0) {
        qCWarning(KLASS_MIRROR) << "mirrored" << m_mirrored << "fallback" << m_fallback << "follow-ups" << m_followUps << m_why;
    }
    if (m_skippedView) {
        // prePaintScreen and prePaintWindow were skipped for a copy that could still not be taken (a target that is
        // not the whole output after all, or a different GPU): painting the scene normally now would run its effects
        // without their prePaint pass, which is not safe. Keep the copy unavailable and let the next frame fall back.
        KLASS_RET(false);
    }
    return Effect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
}

void MirrorEffect::postPaintScreen()
{
    if (m_skippedView) {
        m_skippedView = false;
        return;
    }
    RenderView *view = m_view;
    if (m_enabled && isOutputView(view)) {
        auto it = m_mirrors.find(view->logicalOutput());
        if (it != m_mirrors.end() && it->second.generation) {
            // a screencast that painted before this frame has the older one and no damage left: paint it again
            for (auto g = it->second.given.begin(); g != it->second.given.end(); ++g) {
                RenderView *cast = g.key();
                if (g.value() < it->second.generation && cast->layer() && !cast->layer()->needsRepaint()) {
                    cast->addDeviceRepaint(Region::infinite());
                    g.value() = it->second.generation;
                    m_followUps++;
                }
            }
        }
    }
    Effect::postPaintScreen();
}

} // namespace KWin
