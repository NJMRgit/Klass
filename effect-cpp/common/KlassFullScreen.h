// A window that is full screen on its output, X11 or Wayland (Proton, Wine, gamescope, SDL, a browser's F11). Klass's effects leave it alone:
// no animation, ring, shadow, rounding, backdrop or offscreen redirect, so KWin can hand it to the display plane directly (no extra latency)
// and a game never sees a Klass frame. It is a normal window again the moment it leaves full screen.
#pragma once
#include "effect/effectwindow.h"
#include "core/output.h"

namespace KlassFullScreen
{
inline bool covers(const KWin::EffectWindow *w)
{
    const auto *output = w->screen();
    if (!output) {
        return false;
    }
    const auto frame = w->frameGeometry();
    const auto screen = output->geometry();
    return frame.width() >= screen.width() - 0.5 && frame.height() >= screen.height() - 0.5;
}

inline bool active(const KWin::EffectWindow *w)
{
    return w && w->isFullScreen() && !w->isDeleted() && covers(w);
}
} // namespace KlassFullScreen
