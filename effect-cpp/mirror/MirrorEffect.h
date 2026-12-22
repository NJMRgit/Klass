/*
    Klass screencast mirror. License: GPL-3.0-or-later.

    A whole-output screencast (OBS, the portal) makes KWin render the whole scene a second time, in a view of its own
    (FilteredSceneView) and into the PipeWire buffer. With blur that second pass costs as much as the one for the screen,
    and two of them no longer fit in one frame. This effect renders nothing twice: when the output's own view has painted
    the screen, it copies the finished framebuffer into a texture (one GPU blit); when a screencast view of the same whole
    output then paints, it blits that texture into the PipeWire buffer and does not call the rest of the effect chain,
    which would paint the scene again.

    It sits first in the chain (position 0), so the copy is taken after every other effect has painted, and the screencast
    skips all of them. It falls back to the normal painting whenever the two views would not show the same picture: a
    region or window recording, another size, scale, transform or colour description, a window hidden from the recording
    or drawn on a hardware plane in only one of the views, a cursor drawn in only one of them, or a copy older than a
    few frames while the screen is repainting.

    The screencast is timed by its own timer, so it can paint before or after the output's frame. Before: it shows the
    previous frame, and as it has no damage left when the output's frame comes, the effect schedules one more screencast
    repaint then, so the recording never stays one frame behind.
*/
#pragma once
#include "KwinCompat.h"

#include "effect/effect.h"
#include "opengl/glframebuffer.h"
#include "opengl/gltexture.h"
#include "core/colorspace.h"
#include "core/output.h"

#include <QHash>
#include <QSet>
#include <map>
#include <QPointer>
#include <chrono>
#include <memory>

namespace KWin
{

class SceneView;

class MirrorEffect : public Effect
{
    Q_OBJECT
public:
    MirrorEffect();

    void prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL) override;
    KLASS_PAINT_RET paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen) override;
    void postPaintScreen() override;
    int requestedEffectChainPosition() const override { return 0; }
    // only a recording needs the composited frame; otherwise fullscreen windows may go straight to the plane
    bool blocksDirectScanout() const override { return !m_casts.isEmpty(); }

private:
    struct Mirror
    {
        std::unique_ptr<GLTexture> texture;
        std::unique_ptr<GLFramebuffer> framebuffer;
        QPointer<RenderView> primary;
        std::shared_ptr<ColorDescription> color;
        OutputTransform transform = OutputTransform::Normal;
        const void *context = nullptr;
        quint64 generation = 0;
        std::chrono::steady_clock::time_point time;
        // the newest generation each screencast view of this output has been given
        QHash<RenderView *, quint64> given;
    };

    struct Probe
    {
        GLuint begin = 0;
        GLuint end = 0;
        int kind = 0; // 0 output view, 1 screencast painted normally, 2 screencast mirrored
        double start = 0;
        double cpu = 0;
        bool pending = false;
    };
    void probeBegin(Probe &p, int kind);
    void probeEnd(Probe &p);
    void probeResolve();
    Probe m_probes[32];
    int m_probeNext = 0;
    Probe *m_probe = nullptr;

    KLASS_PAINT_RET paintMirrored(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen);
    void capture(Mirror &mirror, const RenderTarget &renderTarget, RenderView *view);
    bool mayMirror(const Mirror &mirror, SceneView *cast, const RenderTarget &renderTarget, LogicalOutput *screen) const;

    RenderView *m_view = nullptr;
    std::map<LogicalOutput *, Mirror> m_mirrors;
    bool m_enabled = true;
    bool m_log = false;
    quint64 m_mirrored = 0;
    quint64 m_fallback = 0;
    quint64 m_followUps = 0;
    QHash<QString, quint64> m_why;
    // screencast views alive now: the output frame is copied only while there is one
    QSet<RenderView *> m_casts;
};

} // namespace KWin
