// The cross-fade of a translucent window: klass_motion keeps the picture the window had (a texture) and the progress in a data
// role on the window; klass_decorations mixes it into the window's own pixels in its shader (one quad, mix(old, new, p), so the
// cover is the window's own alpha at every pixel instead of two layers stacked over each other).
#pragma once

namespace KWin
{
class GLTexture;
}

namespace KlassMix
{
constexpr int Role = 0x4B4D4958;

struct Info
{
    KWin::GLTexture *old = nullptr; // the old picture, laid out like the window's offscreen texture (the expanded geometry)
    double progress = 0; // 0: old, 1: new
};
}
