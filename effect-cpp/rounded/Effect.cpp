/*
 *   Copyright © 2015 Robert Metsäranta <therealestrob@gmail.com>
 *
 *   This program is free software; you can redistribute it and/or modify
 *   it under the terms of the GNU General Public License as published by
 *   the Free Software Foundation; either version 2 of the License, or
 *   (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 *   General Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License
 *   along with this program; see the file COPYING.  if not, write to
 *   the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 *   Boston, MA 02110-1301, USA.
 */

#include "Effect.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDebug>
#include <core/output.h>
#include <core/renderviewport.h>
#include <effect/effecthandler.h>
#include <effect/effectwindow.h>
#include <kconfig_version.h>
#include <opengl/glutils.h>
#include <ranges>
#include "Animation.h"
#include "Config.h"
#include "Window.h"
#include "WindowManager.h"
#include "../common/KlassRoles.h"

#if KWIN_PLUGIN_VERSION_NUM < QT_VERSION_CHECK(6, 6, 80)
#include "Utils.h"
#endif

void ShapeCorners::Effect::WriteBreezeConfig(bool set_disabled)
{
    // Ignore if the last change was less than 10 seconds ago.
    // This is a workaround to prevent infinite loops in X11
    const auto now  = std::chrono::system_clock::now();
    const auto diff = std::chrono::duration_cast<std::chrono::seconds>(now - lastConfigReloadTime).count();
    if (std::abs(diff) < 10) {
        qWarning() << "ShapeCorners: Skipped writing Breeze config"
                   << "because the last change was" << diff << "seconds ago.";
        return;
    }

    const auto cfg      = KSharedConfig::openConfig(QStringLiteral("breezerc"), KConfig::NoGlobals);
    auto       cfgGroup = cfg->group(QStringLiteral("Common"));

    const static auto keyOutlineIntensity     = QStringLiteral("OutlineIntensity");
    const static auto keyRoundedCorners       = QStringLiteral("RoundedCorners");
    const static auto keyOutlineEnabled       = QStringLiteral("OutlineEnabled");
    const static auto defaultOutlineIntensity = QStringLiteral("OutlineMedium");
    const static auto defaultRoundedCorners   = QStringLiteral("true");
    const static auto defaultOutlineEnabled   = QStringLiteral("true");
    const auto        valueOutlineIntensity   = set_disabled ? QStringLiteral("OutlineOff") : defaultOutlineIntensity;
    const auto        valueRoundedCorners     = set_disabled ? QStringLiteral("false") : defaultRoundedCorners;
    const auto        valueOutlineEnabled     = set_disabled ? QStringLiteral("false") : defaultOutlineEnabled;
    const auto        entryOutlineIntensity   = cfgGroup.readEntry(keyOutlineIntensity, defaultOutlineIntensity);
    const auto        entryRoundedCorners     = cfgGroup.readEntry(keyRoundedCorners, defaultRoundedCorners);
    const auto        entryOutlineEnabled     = cfgGroup.readEntry(keyOutlineEnabled, defaultOutlineIntensity);

    if (entryOutlineIntensity == valueOutlineIntensity && entryRoundedCorners == valueRoundedCorners &&
        entryOutlineEnabled == valueOutlineEnabled) {
        qWarning() << "ShapeCorners: Skipped writing Breeze config"
                   << "because it is already set.";
        return;
    }

    qInfo() << "ShapeCorners: Writing Breeze config";
    cfgGroup.writeEntry(keyOutlineIntensity, valueOutlineIntensity);
    cfgGroup.writeEntry(keyRoundedCorners, valueRoundedCorners);
    cfgGroup.writeEntry(keyOutlineEnabled, valueOutlineEnabled);
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    cfg->syncNow();
#else
    cfg->sync();
#endif

    QDBusConnection::sessionBus().send(QDBusMessage::createSignal(
            QStringLiteral("/KWin"), QStringLiteral("org.kde.KWin"), QStringLiteral("reloadConfig")));
    lastConfigReloadTime = now;
}

ShapeCorners::Effect::Effect()
{
    // Bind the generated config singleton to kwinrc before reading it.
    Config::instance(KSharedConfig::openConfig(QStringLiteral("kwinrc")));
    // Read configuration and initialize the effect.
    reconfigure(ReconfigureAll);
    connect(Config::self(), &Config::configChanged, this, [this]() {
        ++m_configRevision;
    });
    connect(KWin::effects, &KWin::EffectsHandler::windowDataChanged, this, [this](KWin::EffectWindow *, int role) {
        if (role == KlassRoles::UrgentWindow) {
            ++m_configRevision;
        }
    });

    // If the shader is valid, create the window manager and connect the windowAdded signal.
    if (m_shaderManager.IsValid()) {
        // Disable Breeze window outline when this effect loads:
        WriteBreezeConfig(true);
        // Create the window manager with the inactive configuration.
        m_windowManager = std::make_unique<WindowManager>();
        // Connect the windowAdded signal to handle new windows.
        connect(KWin::effects, &KWin::EffectsHandler::windowAdded, this, &Effect::windowAdded);
        // Focus transitions start even when both clients are idle.
        connect(KWin::effects, &KWin::EffectsHandler::windowActivated, this, [this](KWin::EffectWindow *kwindow) {
            auto *const window = m_windowManager->findWindow(kwindow);
            m_animation->setActiveWindowChanged(window);
        });
        m_animation->setActiveWindowChanged(m_windowManager->findWindow(KWin::effects->activeWindow()));
    }
}

ShapeCorners::Effect::~Effect()
{
    // The tracked windows belong to m_windowManager, which is destroyed after these containers.
    const QSet<Window *> tracked = m_trackedWindows;
    for (Window *window : tracked) {
        QObject::disconnect(window, nullptr, this, nullptr);
    }
    m_trackedWindows.clear();
    m_animatingWindows.clear();
    m_configRevisionSeen.clear();

    // If the shader manager is valid, then the effect has been active, so some cleanup is needed.
    if (m_shaderManager.IsValid()) {
        // Restore Breeze outline setting when effect is unloaded:
        WriteBreezeConfig(false);
        for (KWin::EffectWindow *window : KWin::effects->stackingOrder()) {
            if (window->data(KlassRoles::RoundedCornerRadius).isValid()) {
                window->setData(KlassRoles::RoundedCornerRadius, QVariant());
            }
        }
    }
};

void ShapeCorners::Effect::reconfigure(const ReconfigureFlags flags)
{
    Q_UNUSED(flags)

    // Reload configuration settings.
    Config::self()->read();
    ++m_configRevision;

    if (!m_animation) {
        m_animation = std::make_unique<Animation>();
    }
}

#if KWIN_EFFECT_API_VERSION >= 237
#if KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 80)
void ShapeCorners::Effect::prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *kwindow,
                                          KWin::WindowPrePaintData &data)
#else
void ShapeCorners::Effect::prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *kwindow,
                                          KWin::WindowPrePaintData &data, std::chrono::milliseconds time)
#endif // KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 80)
#else
void ShapeCorners::Effect::prePaintWindow(KWin::EffectWindow *kwindow, KWin::WindowPrePaintData &data,
                                          std::chrono::milliseconds time)
#endif // KWIN_EFFECT_API_VERSION >= 237
{
    if (m_windowManager) {
        m_windowManager->flushPendingTiledCheck();
    }
    // Find the managed window structure.
    auto *window = m_windowManager->findWindow(kwindow);

    // If the shader is not valid or the window is not managed or doesn't need the effect, fall back to default.
    if (!m_shaderManager.IsValid() || window == nullptr || !window->hasEffect(true)) {
        if (window != nullptr) {
            if (kwindow->data(KlassRoles::RoundedCornerRadius).isValid()) {
                kwindow->setData(KlassRoles::RoundedCornerRadius, QVariant());
            }
            // A window that lost the effect must not stay marked as animating and keep requesting frames.
            window->isAnimating = false;
            window->lastAnimationDuration = 0;
            m_configRevisionSeen.remove(window);
        }
        if (!m_animatingWindows.isEmpty()) {
            for (auto it = m_animatingWindows.begin(); it != m_animatingWindows.end();) {
                if (it->isNull() || it->data() == window) {
                    it = m_animatingWindows.erase(it);
                } else {
                    ++it;
                }
            }
        }
#if KWIN_EFFECT_API_VERSION >= 237
#if KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 80)
        OffscreenEffect::prePaintWindow(view, kwindow, data);
#else
        OffscreenEffect::prePaintWindow(view, kwindow, data, time);
#endif // KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 80)
#else
        OffscreenEffect::prePaintWindow(kwindow, data, time);
#endif // KWIN_EFFECT_API_VERSION >= 237
        return;
    }

    // The config of a resting window only changes with configuration/palette/urgent changes;
    // refresh all of them at a low frequency as a safety net for palette changes that send no signal.
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastConfigRefresh > std::chrono::milliseconds(500)) {
        m_lastConfigRefresh = now;
        ++m_configRevision;
    }
    if (!m_trackedWindows.contains(window)) {
        m_trackedWindows.insert(window);
        connect(window, &QObject::destroyed, this, [this, window]() {
            m_trackedWindows.remove(window);
            m_configRevisionSeen.remove(window);
            for (auto it = m_animatingWindows.begin(); it != m_animatingWindows.end();) {
                if (it->isNull() || it->data() == window) {
                    it = m_animatingWindows.erase(it);
                } else {
                    ++it;
                }
            }
        });
    }

    // Animate window properties for smooth transitions; resting windows skip the config rebuild unless stale.
    if (window->isAnimating || m_configRevisionSeen.value(window, 0) != m_configRevision) {
        m_animation->update(*window);
        m_configRevisionSeen.insert(window, m_configRevision);
    }
    if (window->isAnimating) {
        const QPointer<Window> ptr(window);
        if (!m_animatingWindows.contains(ptr)) {
            m_animatingWindows.append(ptr);
        }
        kwindow->addRepaint(kwindow->expandedGeometry());
    } else if (!m_animatingWindows.isEmpty()) {
        m_animatingWindows.removeAll(QPointer<Window>(window));
    }

    // Tell Klass decorations (painted after this effect) the shape cut into the window, so its opaque-region
    // alpha restore only runs inside that shape and leaves the cut-away corners transparent.
    const double roundedRadius = window->hasRoundCorners() ? window->currentConfig.cornerRadius : 0.0;
    const QVariant roundedRole = kwindow->data(KlassRoles::RoundedCornerRadius);
    if (!roundedRole.isValid() || roundedRole.toDouble() != roundedRadius) {
        kwindow->setData(KlassRoles::RoundedCornerRadius, roundedRadius);
    }

    // If the window should have rounded corners, adjust the paint and opaque regions.
    if (window->hasRoundCorners()) {

#if KWIN_PLUGIN_VERSION_NUM < QT_VERSION_CHECK(6, 6, 80)
        // Calculate geometry and corner size.
        const auto geo  = (kwindow->frameGeometry() * kwindow->screen()->scale()).toRect();
        const auto size = (int) (window->currentConfig.cornerRadius * kwindow->screen()->scale());

        // Create a region for each rounded corner.
#if KWIN_EFFECT_API_VERSION >= 237
        KWin::Region reg{};
#else
        QRegion reg{};
#endif // KWIN_EFFECT_API_VERSION >= 237
        reg += QRect(geo.x(), geo.y(), size, size);
        reg += QRect(geo.x() + geo.width() - size, geo.y(), size, size);
        reg += QRect(geo.x(), geo.y() + geo.height() - size, size, size);
        reg += QRect(geo.x() + geo.width() - size, geo.y() + geo.height() - size, size, size);

// Remove the rounded corners from the opaque region and add them to the paint region.
#if KWIN_EFFECT_API_VERSION >= 237
        data.deviceOpaque -= reg;
        data.devicePaint += reg;
#else
        data.opaque -= reg;
        data.paint += reg;
#endif // KWIN_EFFECT_API_VERSION >= 237
#endif // KWIN_PLUGIN_VERSION_NUM < QT_VERSION_CHECK(6, 6, 80)

        // Reporting the window as translucent empties its opaque region, so KWin repaints
        // everything behind it. Optional because that costs GPU time, see issue #207.
        if (Config::markWindowsTranslucent()) {
            data.setTranslucent();
        }
    }

    // Call the base implementation.
#if KWIN_EFFECT_API_VERSION >= 237
#if KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 80)
    OffscreenEffect::prePaintWindow(view, kwindow, data);
#else
    OffscreenEffect::prePaintWindow(view, kwindow, data, time);
#endif // KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 6, 80)
#else
    OffscreenEffect::prePaintWindow(kwindow, data, time);
#endif // KWIN_EFFECT_API_VERSION >= 237
}

void ShapeCorners::Effect::postPaintScreen()
{
    KWin::effects->postPaintScreen();
    // Focus transitions continue without client content updates.
    for (auto it = m_animatingWindows.begin(); it != m_animatingWindows.end();) {
        if (it->isNull()) {
            it = m_animatingWindows.erase(it);
            continue;
        }
        Window *window = it->data();
        if (!window->isAnimating) {
            it = m_animatingWindows.erase(it);
            continue;
        }
        if (!window->hasEffect(false)) {
            // Invisible or excluded now: stop driving frames; the next paint syncs to the resting config.
            window->isAnimating = false;
            window->lastAnimationDuration = 0;
            m_configRevisionSeen.remove(window);
            it = m_animatingWindows.erase(it);
            continue;
        }
        window->w->addRepaint(window->w->expandedGeometry());
        ++it;
    }
}

bool ShapeCorners::Effect::supported()
{
    // The effect is supported if OpenGL compositing is enabled.
    return KWin::effects->isOpenGLCompositing();
}

#if KWIN_EFFECT_API_VERSION >= 237 && KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 7, 80)
bool ShapeCorners::Effect::drawWindow(
#else
void ShapeCorners::Effect::drawWindow(
#endif // KWIN_EFFECT_API_VERSION >= 237 && KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 7, 80)
        const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *kwindow,
        int mask,
#if KWIN_EFFECT_API_VERSION >= 237
        const KWin::Region &region,
#else
        const QRegion &region,
#endif
        KWin::WindowPaintData &data)
{
    // Find the managed window structure.
    const auto *window = m_windowManager->findWindow(kwindow);

    // If the shader is not valid or the window is not managed or doesn't need the effect, unredirect and use default
    // drawing.
    if (!m_shaderManager.IsValid() || window == nullptr || !window->hasEffect(true)) {
        unredirect(kwindow);
#if KWIN_EFFECT_API_VERSION >= 237 && KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 7, 80)
        return OffscreenEffect::drawWindow(renderTarget, viewport, kwindow, mask, region, data);
#else
        OffscreenEffect::drawWindow(renderTarget, viewport, kwindow, mask, region, data);
        return;
#endif
    }

    // Get the scale factor.
    // KWin renders the offscreen texture at the scale of the screen the window belongs to,
    // which is not the scale of the output being painted.
    const auto scale = kwindow->screen()->scale();

    // Redirect the window for offscreen rendering.
    redirect(kwindow);
    // Set the custom shader for the window.
    setShader(kwindow, m_shaderManager.GetShader().get());
    // Bind the shader with the current window configs and scale.
    m_shaderManager.Bind(*window, scale);
    // Activate the first texture unit which is the window content.
    glActiveTexture(GL_TEXTURE0);

    // Call the base implementation to actually draw the window.
#if KWIN_EFFECT_API_VERSION >= 237 && KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 7, 80)
    const bool result = OffscreenEffect::drawWindow(renderTarget, viewport, kwindow, mask, region, data);
#else
    OffscreenEffect::drawWindow(renderTarget, viewport, kwindow, mask, region, data);
#endif
    // Unbind the shader after drawing.
    m_shaderManager.Unbind();
#if KWIN_EFFECT_API_VERSION >= 237 && KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 7, 80)
    return result;
#endif
}

void ShapeCorners::Effect::windowAdded(KWin::EffectWindow *kwindow)
{
    // Add the new window to the manager.
    if (m_windowManager->addWindow(kwindow)) {
        // Redirect the window and set the shader if it was successfully added.
        redirect(kwindow);
        setShader(kwindow, m_shaderManager.GetShader().get());

        // Windows that KWin activates before adding them start their focus transition here.
        auto *const window = m_windowManager->findWindow(kwindow);
        if (window->isActive()) {
            m_animation->setActiveWindowChanged(window);
        }
    }
}
