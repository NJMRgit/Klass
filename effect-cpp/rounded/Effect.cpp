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
#include <KSharedConfig>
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

namespace
{
// KWin 6.6/6.7 only offered addRepaint(int, int, int, int) (with QRectF geometry) while 6.8 takes RectF.
void repaintExpanded(KWin::EffectWindow *window)
{
    if (!window) {
        return;
    }
#ifdef KLASS_KWIN_OLD
    const auto geometry = window->expandedGeometry();
    window->addRepaint(qRound(geometry.x()), qRound(geometry.y()), qRound(geometry.width()), qRound(geometry.height()));
#else
    window->addRepaint(window->expandedGeometry());
#endif
}

struct BreezeOutlineValues
{
    QString outlineIntensity;
    QString roundedCorners;
    QString outlineEnabled;

    bool operator==(const BreezeOutlineValues &other) const = default;
};

struct BreezeModuleState
{
    int activeCount = 0;
    bool captured = false;
    BreezeOutlineValues original;
};

BreezeModuleState &breezeState()
{
    static BreezeModuleState state;
    return state;
}

BreezeOutlineValues readBreezeOutlineValues(KConfigGroup &group)
{
    // Keep the defaults in one place; OutlineEnabled's fallback used to be the intensity string by mistake.
    return BreezeOutlineValues{
        .outlineIntensity = group.readEntry(QStringLiteral("OutlineIntensity"), QStringLiteral("OutlineMedium")),
        .roundedCorners = group.readEntry(QStringLiteral("RoundedCorners"), QStringLiteral("true")),
        .outlineEnabled = group.readEntry(QStringLiteral("OutlineEnabled"), QStringLiteral("true")),
    };
}

bool writeBreezeOutlineValues(BreezeOutlineValues current, const BreezeOutlineValues &desired)
{
    if (current == desired) {
        return false; // nothing to write, and no reload signal to send
    }
    const auto cfg = KSharedConfig::openConfig(QStringLiteral("breezerc"), KConfig::NoGlobals);
    auto cfgGroup = cfg->group(QStringLiteral("Common"));
    if (current.outlineIntensity != desired.outlineIntensity) {
        cfgGroup.writeEntry(QStringLiteral("OutlineIntensity"), desired.outlineIntensity);
    }
    if (current.roundedCorners != desired.roundedCorners) {
        cfgGroup.writeEntry(QStringLiteral("RoundedCorners"), desired.roundedCorners);
    }
    if (current.outlineEnabled != desired.outlineEnabled) {
        cfgGroup.writeEntry(QStringLiteral("OutlineEnabled"), desired.outlineEnabled);
    }
    bool synced = false;
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    synced = cfg->syncNow();
#else
    synced = cfg->sync();
#endif
    if (!synced) {
        qWarning() << "ShapeCorners: failed to write Breeze outline config";
        return false;
    }
    QDBusConnection::sessionBus().send(QDBusMessage::createSignal(
            QStringLiteral("/KWin"), QStringLiteral("org.kde.KWin"), QStringLiteral("reloadConfig")));
    return true;
}
} // namespace

void ShapeCorners::Effect::WriteBreezeConfig(bool set_disabled)
{
    BreezeModuleState &state = breezeState();
    if (set_disabled) {
        if (m_breezeConfigActive) {
            return;
        }
        const auto cfg = KSharedConfig::openConfig(QStringLiteral("breezerc"), KConfig::NoGlobals);
        auto cfgGroup = cfg->group(QStringLiteral("Common"));
        const BreezeOutlineValues current = readBreezeOutlineValues(cfgGroup);
        if (state.activeCount == 0) {
            // Snapshot exactly what the user had before the first ShapeCorners instance disables Breeze's outline.
            state.original = current;
            state.captured = true;
            const BreezeOutlineValues disabled{
                .outlineIntensity = QStringLiteral("OutlineOff"),
                .roundedCorners = QStringLiteral("false"),
                .outlineEnabled = QStringLiteral("false"),
            };
            if (writeBreezeOutlineValues(current, disabled)) {
                qInfo() << "ShapeCorners: disabled Breeze outline while rounded corners are active";
            }
        }
        ++state.activeCount;
        m_breezeConfigActive = true;
        return;
    }

    if (!m_breezeConfigActive) {
        return;
    }
    m_breezeConfigActive = false;
    if (state.activeCount > 0) {
        --state.activeCount;
    }
    // Restore only when the last active instance goes away, so a quick reload (new instance constructed before the
    // old destructor runs) never re-enables the Breeze outline underneath the new effect. Restore ignores any throttle
    // and writes only the values that differ from the snapshot taken on load.
    if (state.activeCount == 0 && state.captured) {
        const auto cfg = KSharedConfig::openConfig(QStringLiteral("breezerc"), KConfig::NoGlobals);
        auto cfgGroup = cfg->group(QStringLiteral("Common"));
        const BreezeOutlineValues current = readBreezeOutlineValues(cfgGroup);
        const BreezeOutlineValues original = state.original;
        state.captured = false;
        if (writeBreezeOutlineValues(current, original)) {
            qInfo() << "ShapeCorners: restored Breeze outline config";
        }
    }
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
            if (!m_windowManager || !m_animation) {
                return;
            }
            auto *const window = m_windowManager->findWindow(kwindow);
            m_animation->setActiveWindowChanged(window);
        });
        if (m_animation) {
            m_animation->setActiveWindowChanged(m_windowManager ? m_windowManager->findWindow(KWin::effects->activeWindow()) : nullptr);
        }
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

    // Restore the Breeze outline setting when the last active effect instance is unloaded.
    if (m_breezeConfigActive) {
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
    // Find the managed window structure; without a valid shader the manager is not constructed.
    auto *window = m_windowManager ? m_windowManager->findWindow(kwindow) : nullptr;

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
    if (m_animation && (window->isAnimating || m_configRevisionSeen.value(window, 0) != m_configRevision)) {
        m_animation->update(*window);
        m_configRevisionSeen.insert(window, m_configRevision);
    }
    if (window->isAnimating) {
        const QPointer<Window> ptr(window);
        if (!m_animatingWindows.contains(ptr)) {
            m_animatingWindows.append(ptr);
        }
        repaintExpanded(kwindow);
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
        // Calculate geometry and corner size. The screen can disappear while an output is being removed.
        const auto *screen = kwindow ? kwindow->screen() : nullptr;
        if (screen) {
            const auto geo  = (kwindow->frameGeometry() * screen->scale()).toRect();
            const auto size = (int) (window->currentConfig.cornerRadius * screen->scale());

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
        }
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
        repaintExpanded(window->w);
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
    // Find the managed window structure; without a valid shader the manager is not constructed.
    const auto *window = m_windowManager ? m_windowManager->findWindow(kwindow) : nullptr;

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
    // which is not the scale of the output being painted. During output teardown the window can have no screen.
    const auto *screen = kwindow ? kwindow->screen() : nullptr;
    if (!screen) {
        unredirect(kwindow);
#if KWIN_EFFECT_API_VERSION >= 237 && KWIN_PLUGIN_VERSION_NUM >= QT_VERSION_CHECK(6, 7, 80)
        return OffscreenEffect::drawWindow(renderTarget, viewport, kwindow, mask, region, data);
#else
        OffscreenEffect::drawWindow(renderTarget, viewport, kwindow, mask, region, data);
        return;
#endif
    }
    const auto scale = screen->scale();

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
    if (!m_windowManager || !m_shaderManager.IsValid()) {
        return;
    }
    // Add the new window to the manager.
    if (m_windowManager->addWindow(kwindow)) {
        // Redirect the window and set the shader if it was successfully added.
        redirect(kwindow);
        setShader(kwindow, m_shaderManager.GetShader().get());

        // Windows that KWin activates before adding them start their focus transition here.
        auto *const window = m_windowManager->findWindow(kwindow);
        if (window && window->isActive() && m_animation) {
            m_animation->setActiveWindowChanged(window);
        }
    }
}
