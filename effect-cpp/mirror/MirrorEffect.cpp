/*
    Kiri screencast mirror. License: GPL-3.0-or-later. See MirrorEffect.h.
*/
#include "MirrorEffect.h"
#include "FullScreenGame.h"

#include "core/outputlayer.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "effect/effectwindow.h"
#include "scene/scene.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "scene/workspacescene.h"
#include "window.h"

#include <QLoggingCategory>
#include <epoxy/gl.h>

Q_LOGGING_CATEGORY(KIRI_MIRROR, "kwin_effect_kiri_mirror", QtWarningMsg)

namespace KWin
{

MirrorEffect::MirrorEffect()
{
    m_enabled = qEnvironmentVariableIsEmpty("KIRI_NO_MIRROR");
    m_log = !qEnvironmentVariableIsEmpty("KIRI_MIRROR_LOG");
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
    return !m_casts.isEmpty() && !KiriFullScreen::active(effects->activeWindow());
}

void MirrorEffect::prePaintScreen(ScreenPrePaintData &data KIRI_PT_DECL)
{
    // paintScreen gets no view, only this call does
    m_view = data.view;
    Effect::prePaintScreen(data KIRI_PT_ARG);
}

static bool isOutputView(RenderView *view)
{
    // the view of the output itself has a backend output; a screencast's has none
    return view && view->backendOutput() && qobject_cast<SceneView *>(view);
}

void MirrorEffect::capture(Mirror &mirror, const RenderTarget &renderTarget, RenderView *view)
{
    GLFramebuffer *source = renderTarget.framebuffer();
    if (!source) {
        mirror.generation = 0;
        return;
    }
    const QSize size = renderTarget.size();
    const bool fresh = !mirror.texture || mirror.texture->size() != size || mirror.context != static_cast<const void *>(source->context())
        || mirror.transform != renderTarget.transform() || !(mirror.color == renderTarget.colorDescription());
    if (fresh) {
        mirror.framebuffer.reset();
        GLenum format = GL_RGBA8;
        if (GLTexture *t = renderTarget.texture()) {
            format = t->internalFormat();
        }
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
        mirror.transform = renderTarget.transform();
        mirror.color = renderTarget.colorDescription();
        mirror.given.clear();
    }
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

bool MirrorEffect::mayMirror(const Mirror &mirror, SceneView *cast, const RenderTarget &renderTarget, LogicalOutput *screen) const
{
    auto no = [this](const char *why) {
        // each reason once in the journal, so a recording that is not mirrored on real hardware says why
        if (const_cast<MirrorEffect *>(this)->m_why[QLatin1String(why)]++ == 0 && qstrcmp(why, "no output frame") != 0) {
            qCWarning(KIRI_MIRROR) << "screencast painted normally:" << why;
        }
        return false;
    };
    auto *primary = qobject_cast<SceneView *>(mirror.primary.data());
    if (!primary || !mirror.generation || !mirror.framebuffer) {
        return no("no output frame");
    }
    GLFramebuffer *target = renderTarget.framebuffer();
    if (!target) {
        return no("not a GL target");
    }
    if (cast->logicalOutput() != screen || cast->viewport() != screen->geometryF() || cast->scale() != screen->scale()) {
        return no("not the whole output");
    }
#ifndef KIRI_KWIN_OLD
    if (cast->renderDevice() != primary->renderDevice()) {
        return no("other GPU context");
    }
#endif
    // KWin 6.7 has no render device per view: the GL context alone tells the GPU apart there
    if (static_cast<const void *>(target->context()) != mirror.context) {
        return no("other GPU context");
    }
    if (renderTarget.size() != mirror.texture->size() || renderTarget.transform() != mirror.transform) {
        return no("size or transform differs");
    }
    if (!(renderTarget.colorDescription() == mirror.color)) {
        return no("colour differs");
    }
    // how old the copy may be: the output paints on damage only, so an old copy is fine while nothing waits to be painted,
    // but a repaint pending for longer than a few frames means the output is not painting (direct scanout, DPMS)
    if (primary->layer() && primary->layer()->needsRepaint()) {
        const auto frame = std::chrono::nanoseconds(1'000'000'000'000LL / std::max<int64_t>(screen->refreshRate(), 1000));
        if (std::chrono::steady_clock::now() - mirror.time > 3 * frame) {
            return no("copy too old");
        }
    }
    if (WorkspaceScene *scene = effects->scene()) {
        // a hidden cursor is drawn by neither, whichever view has the item on its list
        if (Item *cursor = scene->cursorItem(); cursor && cursor->isVisible() && !effects->isCursorHidden() && primary->shouldRenderItem(cursor) != cast->shouldRenderItem(cursor)) {
            return no(primary->shouldRenderItem(cursor) ? "cursor in the output view only" : "cursor in the screencast only");
        }
    }
    const auto windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        // the output may be scanning a full-screen window out, so the copy would be a stale one
        if (KiriFullScreen::active(w) && w->screen() == screen && w->isOnCurrentDesktop() && !w->isMinimized() && screen->geometryF().intersects(w->frameGeometry())) {
            return no("full-screen window");
        }
        Window *window = w->window();
        if (window && primary->shouldHideWindow(window) != cast->shouldHideWindow(window)) {
            return no("window hidden in one view");
        }
        WindowItem *item = w->windowItem();
        SurfaceItem *surface = item ? item->surfaceItem() : nullptr;
        if (surface && primary->shouldRenderItem(surface) != cast->shouldRenderItem(surface)) {
            return no("window on a plane in one view");
        }
    }
    return true;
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

KIRI_PAINT_RET MirrorEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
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
    const bool result = KIRI_CALL(paintMirrored(renderTarget, viewport, mask, deviceRegion, screen));
    if (m_mirrored != mirroredBefore) {
        probe.kind = 2;
    }
    probeEnd(probe);
    KIRI_RET(result);
}

KIRI_PAINT_RET MirrorEffect::paintMirrored(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    RenderView *view = m_view;
    if (!m_enabled || !view || !qobject_cast<SceneView *>(view)) {
        return Effect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
    }
    if (isOutputView(view)) {
        const bool result = KIRI_CALL(Effect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen));
        if (result && !m_casts.isEmpty()) {
            capture(m_mirrors[screen], renderTarget, view);
        }
        KIRI_RET(result);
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
        mirror.given[view] = mirror.generation;
        m_mirrored++;
        if (m_log && (m_mirrored + m_fallback) % 120 == 0) {
            qCWarning(KIRI_MIRROR) << "mirrored" << m_mirrored << "fallback" << m_fallback << "follow-ups" << m_followUps << m_why;
        }
        KIRI_RET(true);
    }
    m_fallback++;
    if (m_log && (m_mirrored + m_fallback) % 120 == 0) {
        qCWarning(KIRI_MIRROR) << "mirrored" << m_mirrored << "fallback" << m_fallback << "follow-ups" << m_followUps << m_why;
    }
    return Effect::paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
}

void MirrorEffect::postPaintScreen()
{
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
