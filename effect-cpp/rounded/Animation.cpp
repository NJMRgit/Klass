//
// Created by matin on 8/3/25.
//

#include "Animation.h"
#include <algorithm>
#include <QDebug>
#include <effect/effectwindow.h>
#include "Config.h"
#include "Window.h"
#include "WindowConfig.h"

using namespace std::chrono;

namespace
{
bool sameColor(const ShapeCorners::FloatColor &a, const ShapeCorners::FloatColor &b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

bool sameOutline(const ShapeCorners::OutlineConfig &a, const ShapeCorners::OutlineConfig &b)
{
    return a.size == b.size && a.angle == b.angle && sameColor(a.color1, b.color1) && sameColor(a.color2, b.color2);
}

bool sameConfig(const ShapeCorners::WindowConfig &a, const ShapeCorners::WindowConfig &b)
{
    return a.cornerRadius == b.cornerRadius && a.shadowSize == b.shadowSize && sameColor(a.shadowColor, b.shadowColor)
           && sameOutline(a.outline, b.outline) && sameOutline(a.secondOutline, b.secondOutline)
           && sameOutline(a.outerOutline, b.outerOutline);
}
} // namespace

ShapeCorners::Animation::Animation() = default;

void ShapeCorners::Animation::update(Window &window)
{
    // Fetch the current active and inactive configs from the palette once per update.
    const bool urgent = window.isUrgent();
    const auto activeConfig = WindowConfig::activeWindowConfig(urgent);
    const auto inactiveConfig = WindowConfig::inactiveWindowConfig(urgent);
    const WindowConfig &targetConfig = window.isActive() ? activeConfig : inactiveConfig;

    // If not animating, skip interpolation and keep the resting config in sync.
    if (!window.isAnimating) {
        window.currentConfig = targetConfig;
        return;
    }

    // The duration is captured when the cycle starts: a settings change must not change a running one.
    const auto durationMs = static_cast<double>(window.lastAnimationDuration);
    if (durationMs <= 0.0) {
        window.currentConfig = targetConfig;
        window.animationFrom = targetConfig;
        window.lastAnimationDuration = 0;
        window.isAnimating = false;
        return;
    }

    // Calculate progress on a monotonic clock so wall-clock changes cannot jump or freeze an animation.
    const auto elapsedMs = duration<double, std::milli>(steady_clock::now() - window.lastActiveChangedTime).count();
    if (elapsedMs >= durationMs) {
        window.currentConfig = targetConfig;
        window.animationFrom = targetConfig;
        window.lastAnimationDuration = 0;
        window.isAnimating = false;
        return;
    }

    const auto progress = static_cast<float>(std::clamp(elapsedMs / durationMs, 0.0, 1.0));
    window.currentConfig = window.animationFrom + (targetConfig - window.animationFrom) * progress;
}

void ShapeCorners::Animation::setActiveWindowChanged(Window *window)
{
#ifdef QT_DEBUG
    if (window != nullptr) {
        qDebug() << "ShapeCorners: Window activated" << *window;
    } else {
        qDebug() << "ShapeCorners: No window activated";
    }
#endif

    if (window == currentActiveWindow) {
        return;
    }

    lastActiveWindow = currentActiveWindow;
    currentActiveWindow = window;

    // Both sides of the focus transition update even when the clients are idle.
    if (currentActiveWindow != nullptr) {
        currentActiveWindow->w->addRepaintFull();
    }
    if (lastActiveWindow != nullptr) {
        lastActiveWindow->w->addRepaintFull();
    }

    const auto duration = static_cast<long>(Config::animationDuration());
    auto begin = [duration](Window *w, bool active) {
        if (w == nullptr) {
            return;
        }
        const bool urgent = w->isUrgent();
        const auto targetConfig = active ? WindowConfig::activeWindowConfig(urgent)
                                         : WindowConfig::inactiveWindowConfig(urgent);
        w->lastActiveChangedTime = steady_clock::now();
        w->lastAnimationDuration = duration;
        if (duration <= 0 || sameConfig(w->currentConfig, targetConfig)) {
            // Disabled animations use the final configs; a transition with nothing to change is already at rest.
            w->currentConfig = targetConfig;
            w->animationFrom = targetConfig;
            w->lastAnimationDuration = 0;
            w->isAnimating = false;
            return;
        }
        // Start from what is painted now, so a focus flip in the middle of a transition continues smoothly from there.
        w->animationFrom = w->currentConfig;
        w->isAnimating = true;
    };
    begin(currentActiveWindow, true);
    begin(lastActiveWindow, false);
}
