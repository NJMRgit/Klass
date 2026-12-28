/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2011 Philipp Knechtges <philipp-dev@knechtges.com>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "blur.h"
#include "KlassRoles.h"
// KConfigSkeleton
#include "blurconfig.h"
#include "settings.h"

#include "core/graphicsbuffer.h"
#include "core/pixelgrid.h"
#ifndef GLASS_X11
#include "core/region.h"
#endif
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "opengl/glplatform.h"
#include "scene/decorationitem.h"
#include "scene/scene.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#if defined(GLASS_X11) || !defined(GLASS_KWIN_67)
#include "wayland/blur.h"
#include "wayland/contrast.h"
#endif
#include "wayland/display.h"
#include "wayland/surface.h"
#include "window.h"

#ifdef GLASS_KWIN_67
#include "wayland/backgroundeffect_v1.h"
#include "wayland_server.h"
#endif

#if PLASMA_VERSION >= 0x060404 && !defined(GLASS_X11)
#include <scene/backgroundeffectitem.h>
#endif

#if KWIN_BUILD_X11
#include "utils/xcbutils.h"
#endif

#include <QGuiApplication>
#include <QMatrix4x4>
#include <QPalette>
#include <QRandomGenerator>
#include <QScreen>
#include <QTime>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <cmath> // for ceil()
#include <cstdlib>

#include <KConfigGroup>
#include <KSharedConfig>

#include <KDecoration3/Decoration>

Q_LOGGING_CATEGORY(KWIN_BLUR, "kwin_effect_blur", QtWarningMsg)

static void ensureResources()
{
    // Must initialize resources manually because the effect is a static lib.
    Q_INIT_RESOURCE(blur);
}

namespace KWin
{

static const QByteArray s_blurAtomName = QByteArrayLiteral("_KDE_NET_WM_BLUR_BEHIND_REGION");

#ifdef GLASS_KWIN_67
static int s_blurCapabilityRefCount = 0;
#endif

namespace
{
void replaceConnection(QMap<EffectWindow *, QMetaObject::Connection> &connections, EffectWindow *window,
                       const QMetaObject::Connection &connection)
{
    if (auto it = connections.find(window); it != connections.end()) {
        QObject::disconnect(it.value());
        connections.erase(it);
    }
    if (connection) {
        connections.insert(window, connection);
    }
}

void disconnectConnection(QMap<EffectWindow *, QMetaObject::Connection> &connections, EffectWindow *window)
{
    if (auto it = connections.find(window); it != connections.end()) {
        QObject::disconnect(it.value());
        connections.erase(it);
    }
}
} // namespace

#if !defined(GLASS_X11) && !defined(GLASS_KWIN_67)
BlurManagerInterface *BlurEffect::s_blurManager = nullptr;
QTimer *BlurEffect::s_blurManagerRemoveTimer = nullptr;

ContrastManagerInterface *BlurEffect::s_contrastManager = nullptr;
QTimer *BlurEffect::s_contrastManagerRemoveTimer = nullptr;
#endif

static QMatrix4x4 colorTransformMatrix(qreal saturation, qreal contrast, qreal brightness)
{
    QMatrix4x4 saturationMatrix;
    QMatrix4x4 contrastMatrix;
    QMatrix4x4 brightnessMatrix;

    if (!qFuzzyCompare(saturation, 1.0)) {
        const qreal rval = (1.0 - saturation) * 0.2126;
        const qreal gval = (1.0 - saturation) * 0.7152;
        const qreal bval = (1.0 - saturation) * 0.0722;

        saturationMatrix = QMatrix4x4(rval + saturation, rval, rval, 0.0,
                                      gval, gval + saturation, gval, 0.0,
                                      bval, bval, bval + saturation, 0.0,
                                      0.0, 0.0, 0.0, 1.0);
    }

    if (!qFuzzyCompare(contrast, 1.0)) {
        const float transl = (1.0 - contrast) / 2.0;

        contrastMatrix = QMatrix4x4(contrast, 0.0, 0.0, 0.0,
                                    0.0, contrast, 0.0, 0.0,
                                    0.0, 0.0, contrast, 0.0,
                                    transl, transl, transl, 1.0);
    }

    if (!qFuzzyCompare(brightness, 1.0)) {
        brightnessMatrix.scale(brightness, brightness, brightness);
    }

    return contrastMatrix * saturationMatrix * brightnessMatrix;
}

BlurEffect::BlurEffect()
{
    BlurConfig::instance(effects->config());
    ensureResources();

    // Build this before shader loading so later reconfigure calls cannot index
    // an empty table if a shader fails and the constructor returns early.
    initBlurStrengthValues();

    m_roundedOnscreenPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                     QStringLiteral(":/effects/glassfix/generated/onscreen_rounded.vert"),
                                                                                     QStringLiteral(":/effects/glassfix/generated/onscreen_rounded.frag"));
    if (!m_roundedOnscreenPass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load onscreen pass shader";
        return;
    } else {
        m_roundedOnscreenPass.mvpMatrixLocation = m_roundedOnscreenPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_roundedOnscreenPass.colorMatrixLocation = m_roundedOnscreenPass.shader->uniformLocation("colorMatrix");
        m_roundedOnscreenPass.useOklabSaturationLocation = m_roundedOnscreenPass.shader->uniformLocation("useOklabSaturation");
        m_roundedOnscreenPass.saturationLocation = m_roundedOnscreenPass.shader->uniformLocation("saturation");
        m_roundedOnscreenPass.offsetLocation = m_roundedOnscreenPass.shader->uniformLocation("offset");
        m_roundedOnscreenPass.halfpixelLocation = m_roundedOnscreenPass.shader->uniformLocation("halfpixel");
        m_roundedOnscreenPass.boxLocation = m_roundedOnscreenPass.shader->uniformLocation("box");
        m_roundedOnscreenPass.cornerRadiusLocation = m_roundedOnscreenPass.shader->uniformLocation("cornerRadius");
        m_roundedOnscreenPass.opacityLocation = m_roundedOnscreenPass.shader->uniformLocation("opacity");
        m_roundedOnscreenPass.texUnitLocation = m_roundedOnscreenPass.shader->uniformLocation("texUnit");
        m_roundedOnscreenPass.blurSizeLocation = m_roundedOnscreenPass.shader->uniformLocation("blurSize");
        m_roundedOnscreenPass.edgeSizePixelsLocation = m_roundedOnscreenPass.shader->uniformLocation("edgeSizePixels");
        m_roundedOnscreenPass.refractionStrengthLocation = m_roundedOnscreenPass.shader->uniformLocation("refractionStrength");
        m_roundedOnscreenPass.refractionNormalPowLocation = m_roundedOnscreenPass.shader->uniformLocation("refractionNormalPow");
        m_roundedOnscreenPass.refractionRGBFringingLocation = m_roundedOnscreenPass.shader->uniformLocation("refractionRGBFringing");
        m_roundedOnscreenPass.refractionOffsetStrengthLocation = m_roundedOnscreenPass.shader->uniformLocation("refractionOffsetStrength");
        m_roundedOnscreenPass.refractionBevelIntensityLocation = m_roundedOnscreenPass.shader->uniformLocation("refractionBevelIntensity");
        m_roundedOnscreenPass.physicallyBasedRefractionLocation = m_roundedOnscreenPass.shader->uniformLocation("physicallyBasedRefraction");
        m_roundedOnscreenPass.bodyRefractionLocation = m_roundedOnscreenPass.shader->uniformLocation("bodyRefraction");
        m_roundedOnscreenPass.bodyRefractionReachLocation = m_roundedOnscreenPass.shader->uniformLocation("bodyRefractionReach");
        m_roundedOnscreenPass.bodyRefractionStrengthLocation = m_roundedOnscreenPass.shader->uniformLocation("bodyRefractionStrength");
        m_roundedOnscreenPass.tintColorLocation = m_roundedOnscreenPass.shader->uniformLocation("tintColor");
        m_roundedOnscreenPass.tintGrayLocation = m_roundedOnscreenPass.shader->uniformLocation("tintGray");
        m_roundedOnscreenPass.tintStrengthLocation = m_roundedOnscreenPass.shader->uniformLocation("tintStrength");
        m_roundedOnscreenPass.autoTintAlphaRangeLocation = m_roundedOnscreenPass.shader->uniformLocation("autoTintAlphaRange");
        m_roundedOnscreenPass.autoTintAlphaLocation = m_roundedOnscreenPass.shader->uniformLocation("autoTintAlpha");
        m_roundedOnscreenPass.glowColorLocation = m_roundedOnscreenPass.shader->uniformLocation("glowColor");
        m_roundedOnscreenPass.glowStrengthLocation = m_roundedOnscreenPass.shader->uniformLocation("glowStrength");
        m_roundedOnscreenPass.edgeLightingLocation = m_roundedOnscreenPass.shader->uniformLocation("edgeLighting");
        m_roundedOnscreenPass.rimGlowLocation = m_roundedOnscreenPass.shader->uniformLocation("rimGlow");
        m_roundedOnscreenPass.glowOffsetLocation = m_roundedOnscreenPass.shader->uniformLocation("glowOffset");
        m_roundedOnscreenPass.rimGlowColorMixLocation = m_roundedOnscreenPass.shader->uniformLocation("rimGlowColorMix");
        m_roundedOnscreenPass.rimSpecularLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecular");
        m_roundedOnscreenPass.rimSpecularScaleLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularScale");
        m_roundedOnscreenPass.rimWidthLocation = m_roundedOnscreenPass.shader->uniformLocation("rimWidth");
        m_roundedOnscreenPass.rimSpecularTopLeftLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularTopLeft");
        m_roundedOnscreenPass.rimSpecularTopRightLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularTopRight");
        m_roundedOnscreenPass.rimSpecularBottomLeftLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularBottomLeft");
        m_roundedOnscreenPass.rimSpecularBottomRightLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularBottomRight");
        m_roundedOnscreenPass.rimSpecularTopLeftColorLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularTopLeftColor");
        m_roundedOnscreenPass.rimSpecularTopRightColorLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularTopRightColor");
        m_roundedOnscreenPass.rimSpecularBottomLeftColorLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularBottomLeftColor");
        m_roundedOnscreenPass.rimSpecularBottomRightColorLocation = m_roundedOnscreenPass.shader->uniformLocation("rimSpecularBottomRightColor");
        m_roundedOnscreenPass.rimAdaptToRefractionLocation = m_roundedOnscreenPass.shader->uniformLocation("rimAdaptToRefraction");
        m_roundedOnscreenPass.rimAdaptMultiplierLocation = m_roundedOnscreenPass.shader->uniformLocation("rimAdaptMultiplier");
    }

    m_downsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                QStringLiteral(":/effects/glassfix/generated/vertex.vert"),
                                                                                QStringLiteral(":/effects/glassfix/generated/downsample.frag"));
    if (!m_downsamplePass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load downsampling pass shader";
        return;
    } else {
        m_downsamplePass.mvpMatrixLocation = m_downsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_downsamplePass.offsetLocation = m_downsamplePass.shader->uniformLocation("offset");
        m_downsamplePass.halfpixelLocation = m_downsamplePass.shader->uniformLocation("halfpixel");
    }

    m_upsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(":/effects/glassfix/generated/vertex.vert"),
                                                                              QStringLiteral(":/effects/glassfix/generated/upsample.frag"));
    if (!m_upsamplePass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load upsampling pass shader";
        return;
    } else {
        m_upsamplePass.mvpMatrixLocation = m_upsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_upsamplePass.offsetLocation = m_upsamplePass.shader->uniformLocation("offset");
        m_upsamplePass.halfpixelLocation = m_upsamplePass.shader->uniformLocation("halfpixel");
        m_upsamplePass.saturationCompensationLocation = m_upsamplePass.shader->uniformLocation("saturationCompensation");
    }

    m_noisePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                           QStringLiteral(":/effects/glassfix/generated/vertex.vert"),
                                                                           QStringLiteral(":/effects/glassfix/generated/noise.frag"));
    if (!m_noisePass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load noise pass shader";
        return;
    } else {
        m_noisePass.mvpMatrixLocation = m_noisePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_noisePass.noiseTextureSizeLocation = m_noisePass.shader->uniformLocation("noiseTextureSize");
    }

    reconfigure(ReconfigureAll);

#if KWIN_BUILD_X11
    if (effects->xcbConnection()) {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    }
#endif

#ifdef GLASS_KWIN_67
    if (auto *server = waylandServer(); server && server->backgroundEffectManager()) {
        if (s_blurCapabilityRefCount++ == 0) {
            server->backgroundEffectManager()->addBlurCapability();
        }
        m_blurCapabilityAdded = true;
    }
#endif

    connect(effects, &EffectsHandler::windowAdded, this, &BlurEffect::slotWindowAdded);
    connect(effects, &EffectsHandler::windowDeleted, this, &BlurEffect::slotWindowDeleted);
#ifdef GLASS_X11
    connect(effects, &EffectsHandler::screenRemoved, this, &BlurEffect::slotOutputRemoved);
#else
    connect(effects, &EffectsHandler::viewRemoved, this, &BlurEffect::slotOutputRemoved);
#endif
#if KWIN_BUILD_X11
    connect(effects, &EffectsHandler::propertyNotify, this, &BlurEffect::slotPropertyNotify);
    connect(effects, &EffectsHandler::xcbConnectionChanged, this, [this]() {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    });
#endif

#if !defined(GLASS_X11) && !defined(GLASS_KWIN_67)
    if (effects->waylandDisplay()) {
        if (!s_blurManagerRemoveTimer) {
            s_blurManagerRemoveTimer = new QTimer(QCoreApplication::instance());
            s_blurManagerRemoveTimer->setSingleShot(true);
            s_blurManagerRemoveTimer->callOnTimeout([]() {
                s_blurManager->remove();
                s_blurManager = nullptr;
            });
        }
        s_blurManagerRemoveTimer->stop();
        if (!s_blurManager) {
            s_blurManager = new BlurManagerInterface(effects->waylandDisplay(), s_blurManagerRemoveTimer);
        }

        if (!s_contrastManagerRemoveTimer) {
            s_contrastManagerRemoveTimer = new QTimer(QCoreApplication::instance());
            s_contrastManagerRemoveTimer->setSingleShot(true);
            s_contrastManagerRemoveTimer->callOnTimeout([]() {
                s_contrastManager->remove();
                s_contrastManager = nullptr;
            });
        }
        s_contrastManagerRemoveTimer->stop();
        if (!s_contrastManager) {
            s_contrastManager = new ContrastManagerInterface(effects->waylandDisplay(), s_contrastManagerRemoveTimer);
        }
    }
#endif

    // Fetch the blur regions for all windows
    const auto stackingOrder = effects->stackingOrder();
    for (EffectWindow *window : stackingOrder) {
        slotWindowAdded(window);
    }

    m_valid = true;
}

BlurEffect::~BlurEffect()
{
#if !defined(GLASS_X11) && !defined(GLASS_KWIN_67)
    // When compositing is restarted, avoid removing the manager immediately.
    if (s_blurManager) {
        s_blurManagerRemoveTimer->start(1000);
    }

    if (s_contrastManager) {
        s_contrastManagerRemoveTimer->start(1000);
    }
#endif

#ifdef GLASS_KWIN_67
    if (m_blurCapabilityAdded) {
        m_blurCapabilityAdded = false;
        if (s_blurCapabilityRefCount > 0 && --s_blurCapabilityRefCount == 0) {
            if (auto *server = waylandServer(); server && server->backgroundEffectManager()) {
                server->backgroundEffectManager()->removeBlurCapability();
            }
        }
    }
#endif

    // Render targets and the noise texture must be destroyed while the compositor's
    // GL context is current, including during effect unload or compositor stop.
    if (effects && effects->makeOpenGLContextCurrent()) {
        m_windows.clear();
        m_noisePass.noiseTextures.clear();
    }
}

void BlurEffect::initBlurStrengthValues()
{
    // This function creates an array of blur strength values that are evenly distributed

    // The range of the slider on the blur settings UI
    int numOfBlurSteps = 15;
    int remainingSteps = numOfBlurSteps;

    /*
     * Explanation for these numbers:
     *
     * The texture blur amount depends on the downsampling iterations and the offset value.
     * By changing the offset we can alter the blur amount without relying on further downsampling.
     * But there is a minimum and maximum value of offset per downsample iteration before we
     * get artifacts.
     *
     * The minOffset variable is the minimum offset value for an iteration before we
     * get blocky artifacts because of the downsampling.
     *
     * The maxOffset value is the maximum offset value for an iteration before we
     * get diagonal line artifacts because of the nature of the dual kawase blur algorithm.
     *
     * The expandSize value is the minimum value for an iteration before we reach the end
     * of a texture in the shader and sample outside of the area that was copied into the
     * texture from the screen.
     */

    // {minOffset, maxOffset, expandSize}
    blurOffsets.append({1.0, 2.0, 10}); // Down sample size / 2
    blurOffsets.append({2.0, 3.0, 20}); // Down sample size / 4
    blurOffsets.append({2.0, 5.0, 50}); // Down sample size / 8
    blurOffsets.append({3.0, 8.0, 150}); // Down sample size / 16
    // blurOffsets.append({5.0, 10.0, 400}); // Down sample size / 32
    // blurOffsets.append({7.0, ?.0});       // Down sample size / 64

    float offsetSum = 0;

    for (int i = 0; i < blurOffsets.size(); i++) {
        offsetSum += blurOffsets[i].maxOffset - blurOffsets[i].minOffset;
    }

    for (int i = 0; i < blurOffsets.size(); i++) {
        int iterationNumber = std::ceil((blurOffsets[i].maxOffset - blurOffsets[i].minOffset) / offsetSum * numOfBlurSteps);
        remainingSteps -= iterationNumber;

        if (remainingSteps < 0) {
            iterationNumber += remainingSteps;
        }

        float offsetDifference = blurOffsets[i].maxOffset - blurOffsets[i].minOffset;

        for (int j = 1; j <= iterationNumber; j++) {
            // {iteration, offset}
            blurStrengthValues.append({i + 1, blurOffsets[i].minOffset + (offsetDifference / iterationNumber) * j});
        }
    }
}

void BlurEffect::reconfigure(ReconfigureFlags flags)
{
    if (const auto config = BlurConfig::self()->config()) {
        config->reparseConfiguration();
    }
    m_settings.read();

    m_contentBlurSettings = pipelineSettingsForStrength(
        m_settings.general.blurStrength,
        m_settings.general.noiseStrength
    );
    m_decorationBlurSettings = pipelineSettingsForStrength(
        m_settings.general.decorationBlurStrength,
        m_settings.general.decorationNoiseStrength
    );
    m_dockBlurSettings = pipelineSettingsForStrength(
        m_settings.general.dockBlurStrength,
        m_settings.general.dockNoiseStrength
    );
    m_maxIterationCount = std::max({
        m_contentBlurSettings.iterationCount,
        m_decorationBlurSettings.iterationCount,
        m_dockBlurSettings.iterationCount,
    });
    m_expandSize = std::max({
        m_contentBlurSettings.expandSize,
        m_decorationBlurSettings.expandSize,
        m_dockBlurSettings.expandSize,
    });
    m_blurRadius = m_settings.general.blurRadius;
    m_upsampleOffset = m_settings.general.upsampleOffset;
    m_dockBlurRadius = m_settings.general.dockBlurRadius;
    m_dockUpsampleOffset = m_settings.general.dockUpsampleOffset;

    // Parse configured colours once per reconfigure instead of once per window per frame.
    const auto toVector = [](const QColor &color) {
        return QVector3D(color.redF(), color.greenF(), color.blueF());
    };
    const auto validColor = [](const QString &value, const QColor &fallback) {
        const QColor color(value);
        return color.isValid() ? color : fallback;
    };
    const QColor configuredTint = validColor(m_settings.general.tintColor, QColor(0, 0, 0, 0));
    m_tintColorVec = toVector(configuredTint);
    m_tintGray = static_cast<float>(0.299 * configuredTint.redF() + 0.587 * configuredTint.greenF() + 0.114 * configuredTint.blueF());
    m_tintAlpha = static_cast<float>(configuredTint.alphaF());
    const QColor configuredGlow = validColor(m_settings.general.glowColor, QColor(Qt::white));
    m_glowColorVec = toVector(configuredGlow);
    m_glowStrength = static_cast<float>(configuredGlow.alphaF());
    m_rimSpecularTopLeftColorVec = toVector(validColor(m_settings.general.rimSpecularTopLeftColor, QColor(Qt::white)));
    m_rimSpecularTopRightColorVec = toVector(validColor(m_settings.general.rimSpecularTopRightColor, QColor(Qt::white)));
    m_rimSpecularBottomLeftColorVec = toVector(validColor(m_settings.general.rimSpecularBottomLeftColor, QColor(Qt::white)));
    m_rimSpecularBottomRightColorVec = toVector(validColor(m_settings.general.rimSpecularBottomRightColor, QColor(Qt::white)));

    m_dynamicCornerCache.clear();
    m_dynamicCornerCacheValid = false;
    for (auto &[window, data] : m_windows) {
        data.roundedContentCache.valid = false;
    }

    // If oklab saturation is enabled, the matrix should have a 
    // saturation value of 1.0 since the saturation is handled by the shader.
    const qreal matrixSaturation = m_settings.general.oklabSaturation ? 1.0 : m_settings.general.saturation;
    m_colorMatrix = colorTransformMatrix(
        matrixSaturation,
        m_settings.general.contrast,
        m_settings.general.brightness
    );
#if PLASMA_VERSION >= 0x060404 && !defined(GLASS_X11)
    for (auto &[window, data] : m_windows) {
        data.blurItem->setPixelsToExpandRepaintsBelowOpaqueRegions(m_expandSize);
    }
#endif

    m_whitelist = (m_settings.forceBlur.windowClassMatchingMode == WindowClassMatchingMode::Whitelist);
    m_windowClasses = m_settings.forceBlur.windowClasses;
    m_decorWhitelist = (m_settings.forceBlur.decorWindowClassMatchingMode == WindowClassMatchingMode::Whitelist);
    m_decorWindowClasses = m_settings.forceBlur.decorWindowClasses;

    if (m_valid) {
        const auto stackingOrder = effects->stackingOrder();
        for (EffectWindow *window : stackingOrder) {
            updateBlurRegion(window);
        }
    }

    // Update all windows for the blur to take effect
    effects->addRepaintFull();
}

void BlurEffect::repaintDynamicCorners()
{
    if (m_settings.roundedCorners.dynamicCorners) {
        effects->addRepaintFull();
    }
}

BlurEffect::BlurPipelineSettings BlurEffect::pipelineSettingsForStrength(int blurStrength, int noiseStrength) const
{
    if (blurStrengthValues.isEmpty() || blurOffsets.isEmpty() ||
        blurStrength < 0 || blurStrength >= blurStrengthValues.size()) {
        return BlurPipelineSettings{
            .iterationCount = 1,
            .offset = 1.0f,
            .expandSize = 10,
            .noiseStrength = noiseStrength,
        };
    }

    const BlurValuesStruct &values = blurStrengthValues[blurStrength];

    return BlurPipelineSettings{
        .iterationCount = static_cast<size_t>(values.iteration),
        .offset = values.offset,
        .expandSize = blurOffsets[values.iteration - 1].expandSize,
        .noiseStrength = noiseStrength,
    };
}

void BlurEffect::updateBlurRegion(EffectWindow *w, BlurRegionUpdateMode mode)
{
    if (!w) {
        return;
    }
    const Window *nativeWindow = w->window();
    if (!nativeWindow) {
        return; // EffectWindow can outlive its native Window during teardown/transient states
    }
    m_dynamicCornerCache.clear();
    m_dynamicCornerCacheValid = false;
    std::optional<BlurRegion> content;
    std::optional<BlurRegion> frame;
    std::optional<qreal> saturation;
    std::optional<qreal> contrast;

#ifdef GLASS_X11
    if (net_wm_blur_region != XCB_ATOM_NONE) {
        const QByteArray value = w->readProperty(net_wm_blur_region, XCB_ATOM_CARDINAL, 32);
        BlurRegion region;
        if (value.size() > 0 && !(value.size() % (4 * sizeof(uint32_t)))) {
            const uint32_t *cardinals = reinterpret_cast<const uint32_t *>(value.constData());
            for (unsigned int i = 0; i < value.size() / sizeof(uint32_t);) {
                int x = cardinals[i++];
                int y = cardinals[i++];
                int w = cardinals[i++];
                int h = cardinals[i++];
#ifdef GLASS_X11
                region += Xcb::fromXNative(QRect(x, y, w, h)).toRect();
#else
                region += Xcb::fromXNative(Rect(x, y, w, h)).toRect();
#endif
            }
        }
        if (!value.isNull()) {
            content = region;
        }
    }
#endif

    if (SurfaceInterface *surface = w->surface()) {
#ifdef GLASS_KWIN_67
        const RegionF surfaceBlurRegion = surface->blurRegion();
        if (!surfaceBlurRegion.isEmpty()) {
            Region region;
            for (const RectF &rect : surfaceBlurRegion.rects()) {
                region += rect.toAlignedRect();
            }
            content = region;
        }
#else
        if (surface->blur()) {
            content = surface->blur()->region();
        }
        if (surface->contrast()) {
            saturation = surface->contrast()->saturation();
            contrast = surface->contrast()->contrast();
        }
#endif
    }

    if (auto internal = w->internalWindow()) {
        const auto property = internal->property("kwin_blur");
        if (property.isValid()) {
            content = property.value<BlurRegion>();
        }
    }

    // A recognized content-blur request disables the opacity-dependent forced-blur
    // fallback, so opacity-only notifications do not require a region update here.
    // Other callers must still refresh the cached blur state.
    if (mode == BlurRegionUpdateMode::IfNoContentBlurRequest && content.has_value()) {
        return;
    }

    if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
        frame = decorationBlurRegion(w);
    }

    const auto windowClass = nativeWindow->resourceClass();
    const auto resourceName = nativeWindow->resourceName();

    const auto matches = m_decorWindowClasses.contains(windowClass) || m_decorWindowClasses.contains(resourceName);

    const bool isPopupWindow = w->isMenu() || w->isDropdownMenu() ||
        w->isPopupMenu() || w->isPopupWindow();

    if (
        (m_decorWhitelist == matches) &&
        !w->isDock() &&
        // Menus and popups without their own blur request (QtQuick/Kirigami menus
        // use the translucent colour-scheme alpha directly) need the same glass
        // backing as normal windows, otherwise they are see-through and unreadable.
        // Popups that request blur themselves keep their requested content region.
        (!isPopupWindow || !content.has_value())
    ) {
#ifdef GLASS_X11
        frame = BlurRegion(w->frameGeometry().translated(-w->x(), -w->y()).toRect());
#else
        BlurRegion glass(Rect(w->frameGeometry().translated(-w->x(), -w->y()).toRect()));
        // The surface opaque region describes buffer opacity before KWin applies
        // window opacity. Some GTK or Electron windows (e.g. Sublime Text) under XWayland
        // and Spectacle's Save Image dialog have no recognized content-blur request.
        // When KWin makes them translucent, subtracting the opaque region would
        // exclude areas that now need forced blur, so retain the full region.
        //
        // An alpha-capable buffer can paint translucent pixels even while its stale
        // wl_surface opaque region still covers the whole window. QtQuick/Kirigami
        // windows created during an opaque theme keep that full opaque region after
        // switching to Klass and keep painting the alpha-1 Window colour; KWin then
        // shows the RGB as opaque (#232323) unless Glass marks the window translucent.
        // Treating the full frame as forced-blur lets the existing pixels composite
        // correctly the moment the palette updates, without restarting the app.
        bool alphaCapableBuffer = false;
        if (SurfaceInterface *surface = w->surface()) {
            if (const GraphicsBuffer *buffer = surface->buffer()) {
                alphaCapableBuffer = buffer->hasAlphaChannel();
            }
        }
        const bool forceTranslucentContent =
            !content.has_value() && (w->opacity() < 1.0 || alphaCapableBuffer);
        if (SurfaceInterface *surface = w->surface(); surface && !forceTranslucentContent) {
#ifdef GLASS_KWIN_67
            const RegionF opaque = surface->opaque();
            if (!opaque.isEmpty()) {
                // Surface coordinates include client-side shadow margins; map them
                // into frame-local coordinates before subtracting.
                const QPoint surfaceOffset = (w->bufferGeometry().topLeft() - w->frameGeometry().topLeft()).toPoint();
                Region opaqueInFrame;
                for (const RectF &rect : opaque.rects()) {
                    opaqueInFrame += rect.toAlignedRect().translated(surfaceOffset);
                }
                glass -= opaqueInFrame;
            }
#else
            const Region opaque = surface->opaque();
            if (!opaque.isEmpty()) {
                const QPoint surfaceOffset = (w->bufferGeometry().topLeft() - w->frameGeometry().topLeft()).toPoint();
                Region opaqueInFrame;
                for (const Rect &rect : opaque.rects()) {
                    opaqueInFrame += rect.translated(surfaceOffset);
                }
                glass -= opaqueInFrame;
            }
#endif
        }
        frame = glass;
#endif
    }

    const BlurRegion previousRegion = blurRegion(w);
    if (content.has_value() || frame.has_value()) {
        BlurEffectData &data = m_windows[w];
        data.content = content;
        data.frame = frame;
        data.colorMatrix = colorTransformMatrix(saturation.value_or(1.0), contrast.value_or(1.0), 1.0);
        const BlurRegion updatedRegion = blurRegion(w);
#if PLASMA_VERSION < 0x060404 || defined(GLASS_X11)
        data.windowEffect = ItemEffect(w->windowItem());
#else
        if (!data.blurItem) {
            data.blurItem = std::make_unique<BackgroundEffectItem>(w->windowItem());
        }
        data.blurItem->setPixelsToExpandRepaintsBelowOpaqueRegions(m_expandSize);
        data.blurItem->setEffectBoundingRect(updatedRegion.boundingRect());
#endif
        // Compose the new region before repainting so opaque-region or blur-request
        // changes are reflected immediately instead of waiting for a resize or an
        // effect reload to schedule a full repaint.
        if (m_valid && updatedRegion != previousRegion) {
            w->addRepaintFull();
        }
    } else {
        if (auto it = m_windows.find(w); it != m_windows.end()) {
            effects->makeOpenGLContextCurrent();
            m_windows.erase(it);
        }
        // Compose the new region before repainting so opaque-region or blur-request
        // changes are reflected immediately instead of waiting for a resize or an
        // effect reload to schedule a full repaint.
        if (m_valid && !previousRegion.isEmpty()) {
            w->addRepaintFull();
        }
    }
}

void BlurEffect::slotWindowAdded(EffectWindow *w)
{
    SurfaceInterface *surf = w->surface();

    if (surf) {
        replaceConnection(windowBlurChangedConnections, w,
                          connect(surf, &SurfaceInterface::blurChanged, this, [this, w]() {
                              if (w) {
                                  updateBlurRegion(w);
                              }
                          }));
        // The force-blur fallback subtracts the surface's opaque region from the
        // window region. Clients such as Zen Browser commit an opaque region when
        // the window is first mapped and then shrink it once the page or theme is
        // ready. Without recomputing here, the cached blur region keeps the old
        // opaque cut-out until the window is resized.
        replaceConnection(windowOpaqueChangedConnections, w,
                          connect(surf, &SurfaceInterface::opaqueChanged, this, [this, w]() {
                              if (w) {
                                  updateBlurRegion(w);
                              }
                          }));
#if !defined(GLASS_X11) && !defined(GLASS_KWIN_67)
        replaceConnection(windowContrastChangedConnections, w,
                          connect(surf, &SurfaceInterface::contrastChanged, this, [this, w]() {
                              if (w) {
                                  updateBlurRegion(w);
                              }
                          }));
#endif
    }

    replaceConnection(windowFrameGeometryChangedConnections, w,
                      connect(w, &EffectWindow::windowFrameGeometryChanged, this, [this, w]() {
                          if (w) {
                              updateBlurRegion(w);
                              repaintDynamicCorners();
                          }
                      }));

#ifndef GLASS_X11
    // For windows without a content-blur request, updateBlurRegion() changes whether
    // it subtracts the surface opaque region when window opacity crosses 1.0.
    // Recompute on that transition in either direction; changes entirely below 1.0
    // do not affect the region.
    replaceConnection(windowOpacityChangedConnections, w,
                      connect(w, &EffectWindow::windowOpacityChanged, this,
                              [this](EffectWindow *window, qreal oldOpacity, qreal newOpacity) {
                                  if ((oldOpacity < 1.0) != (newOpacity < 1.0)) {
                                      updateBlurRegion(window, BlurRegionUpdateMode::IfNoContentBlurRequest);
                                  }
                              }));
#endif

    if (auto internal = w->internalWindow()) {
        internal->installEventFilter(this);
    }

    setupDecorationConnections(w);
    replaceConnection(windowDecorationChangedConnections, w,
                      connect(w, &EffectWindow::windowDecorationChanged, this, [this, w]() {
                          setupDecorationConnections(w);
                          updateBlurRegion(w);
                      }));

    updateBlurRegion(w);
    repaintDynamicCorners();
}

void BlurEffect::slotWindowDeleted(EffectWindow *w)
{
    m_dynamicCornerCache.clear();
    m_dynamicCornerCacheValid = false;
    if (auto it = m_windows.find(w); it != m_windows.end()) {
        effects->makeOpenGLContextCurrent();
        m_windows.erase(it);
    }
    disconnectConnection(windowBlurChangedConnections, w);
    disconnectConnection(windowOpaqueChangedConnections, w);
#if !defined(GLASS_X11) && !defined(GLASS_KWIN_67)
    disconnectConnection(windowContrastChangedConnections, w);
#endif
    disconnectConnection(windowFrameGeometryChangedConnections, w);
    disconnectConnection(windowOpacityChangedConnections, w);
    disconnectConnection(windowDecorationChangedConnections, w);
    disconnectConnection(decorationBlurRegionConnections, w);
    decorationObjects.remove(w);
    repaintDynamicCorners();
}

void BlurEffect::slotOutputRemoved(KWin::BlurOutput *output)
{
    for (auto &[window, data] : m_windows) {
        if (auto it = data.render.find(output); it != data.render.end()) {
            effects->makeOpenGLContextCurrent();
            data.render.erase(it);
        }
    }
}

#if KWIN_BUILD_X11
void BlurEffect::slotPropertyNotify(EffectWindow *w, long atom)
{
    if (w && atom == net_wm_blur_region && net_wm_blur_region != XCB_ATOM_NONE) {
        updateBlurRegion(w);
    }
}
#endif

void BlurEffect::setupDecorationConnections(EffectWindow *w)
{
    if (!w) {
        return;
    }
    auto *decoration = w->decoration();
    const auto existing = decorationObjects.find(w);
    if (existing != decorationObjects.end() && existing.value() == decoration) {
        return; // same decoration: do not duplicate the connection
    }
    if (auto it = decorationBlurRegionConnections.find(w); it != decorationBlurRegionConnections.end()) {
        disconnect(it.value());
        decorationBlurRegionConnections.erase(it);
    }
    decorationObjects.remove(w);
    if (!decoration) {
        return;
    }
    decorationObjects.insert(w, decoration);
    decorationBlurRegionConnections.insert(
        w, connect(decoration, &KDecoration3::Decoration::blurRegionChanged, this, [this, w]() {
               if (w) {
                   updateBlurRegion(w);
               }
           }));
}

bool BlurEffect::eventFilter(QObject *watched, QEvent *event)
{
    auto internal = qobject_cast<QWindow *>(watched);
    if (internal && event->type() == QEvent::DynamicPropertyChange) {
        QDynamicPropertyChangeEvent *pe = static_cast<QDynamicPropertyChangeEvent *>(event);
        if (pe->propertyName() == "kwin_blur") {
            if (auto w = effects->findWindow(internal)) {
                updateBlurRegion(w);
            }
        }
    }
    return false;
}

bool BlurEffect::enabledByDefault()
{
    const auto context = effects->openglContext();
    if (!context || context->isSoftwareRenderer()) {
        return false;
    }
    GLPlatform *gl = context->glPlatform();

    if (gl->isIntel() && gl->chipClass() < SandyBridge) {
        return false;
    }
    if (gl->isPanfrost() && gl->chipClass() <= MaliT8XX) {
        return false;
    }
    // The blur effect works, but is painfully slow (FPS < 5) on Mali and VideoCore
    if (gl->isLima() || gl->isVideoCore4() || gl->isVideoCore3D()) {
        return false;
    }
    return true;
}

bool BlurEffect::supported()
{
    return effects->isOpenGLCompositing();
}

bool BlurEffect::decorationSupportsBlurBehind(const EffectWindow *w) const
{
    return w->decoration() && !w->decoration()->blurRegion().isNull();
}

BorderRadius BlurEffect::effectiveWindowCornerRadius(EffectWindow *w, const BorderRadius &declaredCornerRadius, bool *isOverRounded, bool applyDynamicCorners) const
{
    if (isOverRounded) {
        *isOverRounded = false;
    }

    if (!w) {
        return BorderRadius(0.0, 0.0, 0.0, 0.0);
    }

    if (m_settings.roundedCorners.useDeclaredCornerRadius) {
        return declaredCornerRadius;
    }

    const Window *nativeWindow = w->window();
    const bool maximized = !nativeWindow || nativeWindow->maximizeMode() == MaximizeFull;
    const bool roundWindowCorners = !w->isFullScreen() &&
        (m_settings.roundedCorners.roundMaximized || !maximized);

    float topCornerRadius = 0.0;
    float bottomCornerRadius = 0.0;
    if (w->isOnScreenDisplay() || w->isTooltip()) {
        topCornerRadius = m_settings.roundedCorners.windowTopRadius;
        bottomCornerRadius = m_settings.roundedCorners.windowBottomRadius;
    } else if (w->isDock()) {
        topCornerRadius = m_settings.roundedCorners.dockRadius;
        bottomCornerRadius = m_settings.roundedCorners.dockRadius;
    } else if (w->isMenu() || w->isDropdownMenu() || w->isPopupMenu() || w->isPopupWindow()) {
        topCornerRadius = m_settings.roundedCorners.menuRadius;
        bottomCornerRadius = m_settings.roundedCorners.menuRadius;
    } else if (roundWindowCorners) {
        topCornerRadius = m_settings.roundedCorners.windowTopRadius;
        bottomCornerRadius = m_settings.roundedCorners.windowBottomRadius;
    }

    if (!roundWindowCorners) {
        return BorderRadius(0.0, 0.0, 0.0, 0.0);
    }

    if (topCornerRadius <= 0.0f && bottomCornerRadius <= 0.0f) {
        return BorderRadius(0.0, 0.0, 0.0, 0.0);
    }

    const QRectF frame = w->frameGeometry();
    const float winWidth = frame.width();
    const float winHeight = frame.height();
    const bool overRounded = (topCornerRadius + bottomCornerRadius) > winHeight ||
        (topCornerRadius * 2) > winWidth;

    if (isOverRounded) {
        *isOverRounded = overRounded;
    }

    if (overRounded) {
        if (w->isDock()) {
            topCornerRadius = 0;
            bottomCornerRadius = 0;
        } else {
            const float minRadius = std::min(winWidth, winHeight) / 2.0;
            topCornerRadius = minRadius;
            bottomCornerRadius = minRadius;
        }
    }

    return BorderRadius(
        applyDynamicCorners && shouldFlattenCorner(w, Qt::TopLeftCorner) ? 0.0f : topCornerRadius,
        applyDynamicCorners && shouldFlattenCorner(w, Qt::TopRightCorner) ? 0.0f : topCornerRadius,
        applyDynamicCorners && shouldFlattenCorner(w, Qt::BottomRightCorner) ? 0.0f : bottomCornerRadius,
        applyDynamicCorners && shouldFlattenCorner(w, Qt::BottomLeftCorner) ? 0.0f : bottomCornerRadius
    );
}

BlurRegion BlurEffect::roundedContentRegion(const QRect &rect, const BorderRadius &cornerRadius, qreal leftSideWidth, qreal rightSideWidth, qreal topHeight, qreal bottomHeight) const
{
    const QVector4D radius = cornerRadius.toVector();
    auto contentRadius = [](float windowRadius, qreal sideWidth) {
        if (windowRadius <= 0.0f) {
            return 0.0f;
        }
        return std::max(windowRadius * 0.5f, windowRadius - static_cast<float>(sideWidth));
    };

    const int maxRadius = std::max(0, std::min(rect.width(), rect.height()) / 2);
    const int topLeft = leftSideWidth || topHeight ? std::clamp(static_cast<int>(std::round(contentRadius(radius.x(), leftSideWidth))), 0, maxRadius) : 0;
    const int topRight = rightSideWidth || topHeight ? std::clamp(static_cast<int>(std::round(contentRadius(radius.y(), rightSideWidth))), 0, maxRadius) : 0;
    const int bottomLeft = leftSideWidth || bottomHeight ? std::clamp(static_cast<int>(std::round(contentRadius(radius.z(), leftSideWidth))), 0, maxRadius) : 0;
    const int bottomRight = rightSideWidth || bottomHeight ? std::clamp(static_cast<int>(std::round(contentRadius(radius.w(), rightSideWidth))), 0, maxRadius) : 0;

    if (topLeft == 0 && topRight == 0 && bottomRight == 0 && bottomLeft == 0) {
#ifdef GLASS_X11
        return BlurRegion(rect);
#else
        return Region(Rect(rect));
#endif
    }

    auto insetForRadius = [](int radius, double distanceFromEdge) {
        if (radius <= 0 || distanceFromEdge >= radius) {
            return 0;
        }

        const double clampedDistance = std::max(0.0, distanceFromEdge);
        const double y = radius - clampedDistance;
        return static_cast<int>(std::ceil(radius - std::sqrt(std::max(0.0, radius * radius - y * y))));
    };

    BlurRegion region;
    auto addRect = [&region](const QRect &rect) {
#ifdef GLASS_X11
        region += rect;
#else
        region += Rect(rect);
#endif
    };

    int spanY = -1;
    int spanX = 0;
    int spanWidth = 0;
    for (int y = 0; y < rect.height(); ++y) {
        const double distanceFromTop = y + 0.5;
        const double distanceFromBottom = rect.height() - y - 0.5;
        const int leftInset = std::max(insetForRadius(topLeft, distanceFromTop),
                                       insetForRadius(bottomLeft, distanceFromBottom));
        const int rightInset = std::max(insetForRadius(topRight, distanceFromTop),
                                        insetForRadius(bottomRight, distanceFromBottom));
        const int rowWidth = rect.width() - leftInset - rightInset;
        if (rowWidth <= 0) {
            if (spanY >= 0) {
                addRect(QRect(spanX, rect.top() + spanY, spanWidth, y - spanY));
                spanY = -1;
            }
            continue;
        }

        const int rowX = rect.left() + leftInset;
        if (spanY >= 0 && rowX == spanX && rowWidth == spanWidth) {
            continue;
        }

        if (spanY >= 0) {
            addRect(QRect(spanX, rect.top() + spanY, spanWidth, y - spanY));
        }
        spanY = y;
        spanX = rowX;
        spanWidth = rowWidth;
    }

    if (spanY >= 0) {
        addRect(QRect(spanX, rect.top() + spanY, spanWidth, rect.height() - spanY));
    }

    return region;
}

BlurRegion BlurEffect::decorationBlurRegion(const EffectWindow *w) const
{
    if (!decorationSupportsBlurBehind(w)) {
        return BlurRegion();
    }

#ifdef GLASS_X11
    BlurRegion decorationRegion = BlurRegion(w->decoration()->rect().toAlignedRect()) - w->contentsRect().toRect();
#else
    BlurRegion decorationRegion = BlurRegion(Rect(w->decoration()->rect().toAlignedRect())) - w->contentsRect().toRect();
#endif
    //! we return only blurred regions that belong to decoration region
    return decorationRegion.intersected(BlurRegion(w->decoration()->blurRegion()));
}

BlurRegion BlurEffect::contentRegion(EffectWindow *w, const BorderRadius *fallbackCornerRadius) const
{
    BlurRegion region;
    const Window *nativeWindow = w ? w->window() : nullptr;
    if (!nativeWindow) {
        return region;
    }

    if (auto it = m_windows.find(w); it != m_windows.end()) {
        const std::optional<BlurRegion> &content = it->second.content;
        if (!m_settings.roundedCorners.ignoreContentBlurRegion || w->isDock()) {
            if (content.has_value()) {
                if (content->isEmpty()) {
#ifdef GLASS_X11
                    region = w->contentsRect().toAlignedRect();
#else
                    region = Rect(w->contentsRect().toAlignedRect());
#endif
                } else {
#ifdef GLASS_X11
                    region = content->translated(
                            w->contentsRect().x(),
                            w->contentsRect().y()) & w->contentsRect().toAlignedRect();
#else
                    const QPointF contentOffset = w->decoration()
                        ? w->contentsRect().topLeft()
                        : w->bufferGeometry().topLeft() - w->frameGeometry().topLeft();
                    region = content->translated(contentOffset.toPoint()) & w->contentsRect().toAlignedRect();
#endif
                }
            }
        } else {
            const BorderRadius declaredCornerRadius = it->second.originalCornerRadius.value_or(nativeWindow->borderRadius());
            const BorderRadius cornerRadius = fallbackCornerRadius
                ? *fallbackCornerRadius
                : effectiveWindowCornerRadius(w, declaredCornerRadius, nullptr, false);
            const QRectF contentsRect = w->contentsRect();
            const qreal leftSideWidth = std::max<qreal>(0.0, contentsRect.x());
            const qreal rightSideWidth = std::max<qreal>(0.0, w->frameGeometry().width() - contentsRect.x() - contentsRect.width());
            const qreal topHeight = std::max<qreal>(0.0, contentsRect.y());
            const qreal bottomHeight = std::max<qreal>(0.0, w->frameGeometry().height() - contentsRect.y() - contentsRect.height());
            const QRect contentRect = contentsRect.toRect();
            auto &cache = it->second.roundedContentCache;
            if (cache.valid && cache.contentsRect == contentRect && cache.leftSideWidth == leftSideWidth
                && cache.rightSideWidth == rightSideWidth && cache.topHeight == topHeight && cache.bottomHeight == bottomHeight
                && cache.cornerRadius == cornerRadius) {
                region = cache.region;
            } else {
                region = roundedContentRegion(contentRect, cornerRadius, leftSideWidth, rightSideWidth, topHeight, bottomHeight);
                cache.valid = true;
                cache.contentsRect = contentRect;
                cache.leftSideWidth = leftSideWidth;
                cache.rightSideWidth = rightSideWidth;
                cache.topHeight = topHeight;
                cache.bottomHeight = bottomHeight;
                cache.cornerRadius = cornerRadius;
                cache.region = region;
            }
        }

    }

    return region;
}

BlurRegion BlurEffect::blurRegion(EffectWindow *w, const BorderRadius *fallbackCornerRadius) const
{
    if (!w || !w->window()) {
        return BlurRegion();
    }
    BlurRegion region = contentRegion(w, fallbackCornerRadius);

    if (auto it = m_windows.find(w); it != m_windows.end()) {
        const std::optional<BlurRegion> &frame = it->second.frame;
        if (frame.has_value()) {
            region += frame.value();
        }
    }

    return region;
}

QRectF BlurEffect::dynamicCornerRect(EffectWindow *w) const
{
    if (w->isDock()) {
        const BlurRegion region = blurRegion(w);
        if (!region.isEmpty()) {
            return QRectF(region.boundingRect()).translated(w->pos());
        }
    }

    return w->frameGeometry();
}

#ifdef GLASS_KWIN_67
void BlurEffect::prePaintScreen(ScreenPrePaintData &data)
#else
void BlurEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
#endif
{
    m_paintedDeviceArea = BlurRegion();
    m_currentDeviceBlur = BlurRegion();
    m_dynamicCornerCache.clear();
    m_dynamicCornerCacheValid = false;
#ifdef GLASS_X11
    m_currentOutput = effects->waylandDisplay() ? data.screen : nullptr;
#else
    m_currentOutput = data.view;
#endif

#ifdef GLASS_KWIN_67
    effects->prePaintScreen(data);
#else
    effects->prePaintScreen(data, presentTime);
#endif
}

#ifdef GLASS_X11
#ifdef GLASS_KWIN_67
void BlurEffect::prePaintWindow(EffectWindow *w, WindowPrePaintData &data)
#else
void BlurEffect::prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime)
#endif
{
    // this effect relies on prePaintWindow being called in the bottom to top order
#ifdef GLASS_KWIN_67
    effects->prePaintWindow(w, data);
#else
    effects->prePaintWindow(w, data, presentTime);
#endif

    const QRegion oldOpaque = data.opaque;
    if (data.opaque.intersects(m_currentDeviceBlur)) {
        QRegion newOpaque;
        for (const QRect &rect : data.opaque) {
            newOpaque += rect.adjusted(m_expandSize, m_expandSize, -m_expandSize, -m_expandSize);
        }
        data.opaque = newOpaque;
        m_currentDeviceBlur -= newOpaque;
    }

    if ((data.paint - oldOpaque).intersects(m_currentDeviceBlur)) {
        data.paint += m_currentDeviceBlur;
    }

    const QRegion blurArea = blurRegion(w).boundingRect().translated(w->pos().toPoint());
    if (m_paintedDeviceArea.intersects(blurArea) || data.paint.intersects(blurArea)) {
        data.paint += blurArea;
        if (blurArea.intersects(m_currentDeviceBlur)) {
            data.paint += m_currentDeviceBlur;
        }
    }

    m_currentDeviceBlur += blurArea;
    m_paintedDeviceArea -= data.opaque;
    m_paintedDeviceArea += data.paint;
}
#else
#ifdef GLASS_KWIN_67
void BlurEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data)
{
    effects->prePaintWindow(view, w, data);
    if (!blurRegion(w).isEmpty()) {
        data.setTranslucent();
    }
}
#else
void BlurEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime)
{
    effects->prePaintWindow(view, w, data, presentTime);

    const Region blurArea = view->mapToDeviceCoordinatesAligned(
        QRectF(blurRegion(w).boundingRect()).translated(w->pos())
    );

    if (!blurArea.isEmpty()) {
        data.deviceOpaque -= blurArea;

        Region expandedBlur = blurArea;
        for (const Rect &rect : blurArea.rects()) {
            expandedBlur += rect.adjusted(-m_expandSize, -m_expandSize, m_expandSize, m_expandSize);
        }

        data.devicePaint += (expandedBlur - data.deviceOpaque);
    }

    if (m_paintedDeviceArea.intersects(blurArea) || data.devicePaint.intersects(blurArea)) {
        data.devicePaint += blurArea;
        if (blurArea.intersects(m_currentDeviceBlur)) {
            data.devicePaint += m_currentDeviceBlur;
        }
    }

    m_currentDeviceBlur += blurArea;
    m_paintedDeviceArea -= data.deviceOpaque;
    m_paintedDeviceArea += data.devicePaint;
}
#endif
#endif

bool BlurEffect::shouldBlur(const EffectWindow *w, int mask, const WindowPaintData &data) const
{
    if (!w) {
        return false;
    }
    const Window *nativeWindow = w->window();
    if (!nativeWindow) {
        return false;
    }

    if (effects->activeFullScreenEffect() && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    if (w->isDesktop()) {
        return false;
    }

    const auto windowClass = nativeWindow->resourceClass();
    const auto resourceName = nativeWindow->resourceName();

    // Add the xwaylandvideobridge exclusion without copying the class list per window and frame
    const bool matches = m_windowClasses.contains(windowClass) || m_windowClasses.contains(resourceName)
        || (!m_whitelist && (windowClass == QLatin1String("xwaylandvideobridge") || resourceName == QLatin1String("xwaylandvideobridge")));

    if ((m_whitelist && !matches) || (!m_whitelist && matches)) {
        return false;
    }

    // special condition for spectacle
    if (windowClass.contains("spectacle")) {
        const KWin::Layer layer = nativeWindow->layer();
        if (layer == KWin::Layer::OverlayLayer || layer == KWin::Layer::ActiveLayer) {
            return false;
        }
    }

    bool scaled = !qFuzzyCompare(data.xScale(), 1.0) && !qFuzzyCompare(data.yScale(), 1.0);
    bool translated = data.xTranslation() || data.yTranslation();

    if ((scaled || (translated || (mask & PAINT_WINDOW_TRANSFORMED))) && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    return true;
}

DrawWindowResult BlurEffect::drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const BlurRegion &deviceRegion, WindowPaintData &data)
{
    blur(renderTarget, viewport, w, mask, deviceRegion, data);

    // Draw the window over the blurred area
    return effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
}

bool BlurEffect::ensureBlurRenderTargets(BlurRenderData &renderInfo, const QSize &backgroundSize, GLenum textureFormat)
{
    const size_t targetCount = m_maxIterationCount + 1;
    if (renderInfo.framebuffers.size() == targetCount
        && renderInfo.textures.size() == targetCount
        && !renderInfo.textures.empty()
        && renderInfo.textures[0]->size() == backgroundSize
        && renderInfo.textures[0]->internalFormat() == textureFormat) {
        return true;
    }

    // These shaders sample normalized texture coordinates with GL_CLAMP_TO_EDGE and derive
    // their halfpixel offsets from the actual attachment dimensions. A target of a different
    // size therefore cannot be substituted without changing sampling offsets and edge filtering.
    // Keep targets whose exact size and format still match (including across mip slots), but
    // always clear them when a rebuild is needed to preserve the original clear semantics.
    std::vector<std::unique_ptr<GLTexture>> oldTextures = std::move(renderInfo.textures);
    std::vector<std::unique_ptr<GLFramebuffer>> oldFramebuffers = std::move(renderInfo.framebuffers);
    renderInfo.textures.clear();
    renderInfo.framebuffers.clear();
    if (oldTextures.size() != oldFramebuffers.size()) {
        oldTextures.clear();
        oldFramebuffers.clear();
    }
    std::vector<bool> reused(oldTextures.size(), false);
    std::vector<std::unique_ptr<GLTexture>> newTextures;
    std::vector<std::unique_ptr<GLFramebuffer>> newFramebuffers;
    newTextures.reserve(targetCount);
    newFramebuffers.reserve(targetCount);

    for (size_t i = 0; i < targetCount; ++i) {
        const QSize targetSize = (backgroundSize / (1 << i)).expandedTo(QSize(1, 1));
        std::unique_ptr<GLTexture> texture;
        std::unique_ptr<GLFramebuffer> framebuffer;

        for (size_t j = 0; j < oldTextures.size(); ++j) {
            if (reused[j] || !oldTextures[j] || !oldFramebuffers[j]) {
                continue;
            }
            if (!oldFramebuffers[j]->valid()
                || oldFramebuffers[j]->colorAttachment() != oldTextures[j].get()
                || oldTextures[j]->size() != targetSize
                || oldTextures[j]->internalFormat() != textureFormat) {
                continue;
            }
            reused[j] = true;
            texture = std::move(oldTextures[j]);
            framebuffer = std::move(oldFramebuffers[j]);
            break;
        }

        if (!texture) {
            texture = GLTexture::allocate(textureFormat, targetSize);
            if (!texture) {
                qCWarning(KWIN_BLUR) << "Failed to allocate an offscreen texture";
                return false;
            }
            texture->setFilter(GL_LINEAR);
            texture->setWrapMode(GL_CLAMP_TO_EDGE);

            framebuffer = std::make_unique<GLFramebuffer>(texture.get());
            if (!framebuffer->valid()) {
                qCWarning(KWIN_BLUR) << "Failed to create an offscreen framebuffer";
                return false;
            }
        } else {
            texture->setFilter(GL_LINEAR);
            texture->setWrapMode(GL_CLAMP_TO_EDGE);
        }

        newTextures.push_back(std::move(texture));
        newFramebuffers.push_back(std::move(framebuffer));
    }

    glClearColor(0, 0, 0, 0);
    for (const auto &framebuffer : newFramebuffers) {
#ifdef GLASS_X11
        GLFramebuffer::pushFramebuffer(framebuffer.get());
        glClear(GL_COLOR_BUFFER_BIT);
        GLFramebuffer::popFramebuffer();
#else
        EglContext::currentContext()->pushFramebuffer(framebuffer.get());
        glClear(GL_COLOR_BUFFER_BIT);
        EglContext::currentContext()->popFramebuffer();
#endif
    }

    renderInfo.textures = std::move(newTextures);
    renderInfo.framebuffers = std::move(newFramebuffers);
    return true;
}

GLTexture *BlurEffect::ensureNoiseTexture(int noiseStrength, qreal requestedScale)
{
    if (noiseStrength <= 0) {
        return nullptr;
    }
    const int strength = std::clamp(noiseStrength, 1, 255);
    qreal scale = requestedScale;
    if (!std::isfinite(scale) || scale <= 0.0) {
        const QScreen *screen = QGuiApplication::primaryScreen();
        scale = screen ? std::max(1.0, screen->logicalDotsPerInch() / 96.0) : 1.0;
    }
    const std::pair<int, int> key{static_cast<int>(std::llround(scale * 1000.0)), strength};
    if (auto it = m_noisePass.noiseTextures.find(key); it != m_noisePass.noiseTextures.end()) {
        return it->second.get();
    }

    QImage noiseImage(QSize(256, 256), QImage::Format_Grayscale8);
    for (int y = 0; y < noiseImage.height(); ++y) {
        uint8_t *noiseImageLine = noiseImage.scanLine(y);
        for (int x = 0; x < noiseImage.width(); ++x) {
            noiseImageLine[x] = static_cast<uint8_t>(QRandomGenerator::global()->bounded(static_cast<quint32>(strength)));
        }
    }
    noiseImage = noiseImage.scaled(noiseImage.size() * scale);

    auto texture = GLTexture::upload(noiseImage);
    if (!texture) {
        return nullptr;
    }
    texture->setFilter(GL_NEAREST);
    texture->setWrapMode(GL_REPEAT);
    auto [it, inserted] = m_noisePass.noiseTextures.emplace(key, std::move(texture));
    Q_UNUSED(inserted)
    return it->second.get();
}
void BlurEffect::blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const BlurRegion &deviceRegion, WindowPaintData &data)
{
    if (!w) {
        return;
    }
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }
    Window *window = w->window();
    if (!window || !shouldBlur(w, mask, data)) {
        return;
    }

    BlurEffectData &blurInfo = it->second;
    BlurRenderData &renderInfo = blurInfo.render[m_currentOutput];
    const QString windowClass = window->resourceClass();
    const bool isDock = w->isDock();
    const bool isTooltip = w->isTooltip();
    const bool isOsd = w->isNotification() || w->isOnScreenDisplay();
    const bool isMenuWindow = w->isMenu() || w->isDropdownMenu() || w->isPopupMenu() || w->isPopupWindow();
    const bool isPlasmaShellWindow = windowClass.compare(QStringLiteral("org.kde.plasmashell"), Qt::CaseInsensitive) == 0;

    auto transformShape = [&](BlurRegion shape) {
        shape.translate(w->pos().toPoint());
        if (data.xScale() != 1 || data.yScale() != 1) {
            QPoint pt = shape.boundingRect().topLeft();
            BlurRegion scaledShape;
#ifdef GLASS_X11
            for (const QRect &r : shape) {
#else
            for (const Rect &r : shape.rects()) {
#endif
                const QPointF topLeft(pt.x() + (r.x() - pt.x()) * data.xScale() + data.xTranslation(),
                                      pt.y() + (r.y() - pt.y()) * data.yScale() + data.yTranslation());
                const QPoint bottomRight(std::floor(topLeft.x() + r.width() * data.xScale()) - 1,
                                         std::floor(topLeft.y() + r.height() * data.yScale()) - 1);
                scaledShape += QRect(QPoint(std::floor(topLeft.x()), std::floor(topLeft.y())), bottomRight);
            }
            return scaledShape;
        }
        if (data.xTranslation() || data.yTranslation()) {
            shape.translate(std::round(data.xTranslation()), std::round(data.yTranslation()));
        }
        return shape;
    };

    BorderRadius cornerRadius = window->borderRadius();
    if (!blurInfo.originalCornerRadius.has_value()) {
        blurInfo.originalCornerRadius = cornerRadius;
    }
    bool isOverRounded = false;

    cornerRadius = effectiveWindowCornerRadius(w, blurInfo.originalCornerRadius.value(), &isOverRounded);

    const BlurRegion effectShape = transformShape(blurRegion(w, &cornerRadius));
    const BlurRegion contentShape = transformShape(contentRegion(w, &cornerRadius));
    const BlurRegion frameShape = effectShape - contentShape;
    const BlurPipelineSettings &contentBlurSettings = isDock ? m_dockBlurSettings : m_contentBlurSettings;
    const float blurRadius = isDock ? m_dockBlurRadius : m_blurRadius;
    const float upsampleOffset = isDock ? m_dockUpsampleOffset : m_upsampleOffset;
    const BlurPipelineSettings &combinedBlurSettings =
        (contentShape.isEmpty() && !frameShape.isEmpty()) ? m_decorationBlurSettings : contentBlurSettings;
    const bool splitBlurSettings = !frameShape.isEmpty() &&
        !contentShape.isEmpty();
    const bool splitTintSettings = m_settings.general.excludeDecorations &&
        !frameShape.isEmpty() &&
        !contentShape.isEmpty();
    const bool splitRenderRegions = splitBlurSettings || splitTintSettings;
    const QRect backgroundRect = effectShape.boundingRect();
#ifdef GLASS_X11
    const QRect scaledBackgroundRect = snapToPixelGrid(scaledRect(backgroundRect, viewport.scale()));
    const QRect deviceBackgroundRect = scaledBackgroundRect;
#else
    const QRect scaledBackgroundRect = RectF(backgroundRect).scaled(viewport.scale()).rounded();
    const QRect deviceBackgroundRect = viewport.mapToDeviceCoordinates(Rect(backgroundRect)).rounded();
#endif
    // A popup opening fades its content in while scaling; keep its blurred backing at full strength for that step so
    // the blur does not brighten/flicker as the content opacity changes. Other fades keep the normal modulated blur.
    const auto opacity = w->data(KlassRoles::PopupBlurOpaque).toBool() ? 1.0 : data.opacity();

    // Get the effective shape that will be painted on screen. It's possible that all of it will be clipped.
    auto buildEffectiveShape = [&](const BlurRegion &shape) {
#ifdef GLASS_X11
        QList<QRectF> effectiveShape;
        effectiveShape.reserve(shape.rectCount());
        if (deviceRegion != infiniteRegion()) {
            for (const QRect &clipRect : deviceRegion) {
                const QRectF deviceClipRect = snapToPixelGridF(scaledRect(clipRect, viewport.scale()))
                                                  .translated(-deviceBackgroundRect.topLeft());
                for (const QRect &shapeRect : shape) {
                    const QRectF deviceShapeRect = snapToPixelGridF(scaledRect(shapeRect.translated(-backgroundRect.topLeft()), viewport.scale()));
                    if (const QRectF intersected = deviceClipRect.intersected(deviceShapeRect); !intersected.isEmpty()) {
                        effectiveShape.append(intersected);
                    }
                }
            }
        } else {
            for (const QRect &rect : shape) {
                effectiveShape.append(snapToPixelGridF(scaledRect(rect.translated(-backgroundRect.topLeft()), viewport.scale())));
            }
        }
        return effectiveShape;
#else
        QList<RectF> effectiveShape;
        effectiveShape.reserve(shape.rects().size());
        if (deviceRegion != Region::infinite()) {
            for (const Rect &clipRect : deviceRegion.rects()) {
                const RectF deviceClipRect = clipRect.translated(-deviceBackgroundRect.topLeft());
                for (const Rect &shapeRect : shape.rects()) {
                    const RectF deviceShapeRect = shapeRect.translated(-backgroundRect.topLeft()).scaled(viewport.scale()).rounded();
                    if (const QRectF intersected = deviceClipRect.intersected(deviceShapeRect); !intersected.isEmpty()) {
                        effectiveShape.append(intersected);
                    }
                }
            }
        } else {
            for (const Rect &rect : shape.rects()) {
                effectiveShape.append(rect.translated(-backgroundRect.topLeft()).scaled(viewport.scale()).rounded());
            }
        }
        return effectiveShape;
#endif
    };

    const auto effectiveEffectShape = buildEffectiveShape(effectShape);
    const auto effectiveSplitContentShape = splitRenderRegions ? buildEffectiveShape(contentShape) : decltype(effectiveEffectShape){};
    const auto effectiveFrameShape = splitRenderRegions ? buildEffectiveShape(frameShape) : decltype(effectiveEffectShape){};
    const auto &effectiveContentShape = splitRenderRegions ? effectiveSplitContentShape : effectiveEffectShape;

    if (effectiveEffectShape.isEmpty()) {
        return;
    }

    // Maybe reallocate offscreen render targets. Keep in mind that the first one contains
    // original background behind the window, it's not blurred.
    GLenum textureFormat = GL_RGBA8;
    if (renderTarget.texture()) {
        textureFormat = renderTarget.texture()->internalFormat();
    }

    if (!ensureBlurRenderTargets(renderInfo, backgroundRect.size(), textureFormat)) {
        return;
    }

    // Fetch the pixels behind the shape that is going to be blurred.
#ifdef GLASS_X11
    const QRegion dirtyRegion = deviceRegion & backgroundRect;
    for (const QRect &dirtyRect : dirtyRegion) {
        renderInfo.framebuffers[0]->blitFromRenderTarget(renderTarget, viewport, dirtyRect, dirtyRect.translated(-backgroundRect.topLeft()));
    }
#else
    const Region dirtyRegion = viewport.mapFromDeviceCoordinatesContained(deviceRegion) & backgroundRect;
    for (const Rect &dirtyRect : dirtyRegion.rects()) {
        renderInfo.framebuffers[0]->blitFromRenderTarget(renderTarget, viewport, dirtyRect, dirtyRect.translated(-backgroundRect.topLeft()));
    }
#endif

    // Upload the geometry: the first 6 vertices are used when downsampling and upsampling offscreen,
    // the remaining vertices are used when rendering on the screen.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(std::span(GLVertexBuffer::GLVertex2DLayout), sizeof(GLVertex2D));

    const int contentVertexCount = effectiveContentShape.size() * 6;
    const int frameVertexCount = effectiveFrameShape.size() * 6;
    const int vertexCount = splitRenderRegions ? (contentVertexCount + frameVertexCount) : contentVertexCount;
    if (auto result = vbo->map<GLVertex2D>(6 + vertexCount)) {
        auto map = *result;

        size_t vboIndex = 0;

        // The geometry that will be blurred offscreen, in logical pixels.
        {
            const QRectF localRect = QRectF(0, 0, backgroundRect.width(), backgroundRect.height());

            const float x0 = localRect.left();
            const float y0 = localRect.top();
            const float x1 = localRect.right();
            const float y1 = localRect.bottom();

            const float u0 = x0 / backgroundRect.width();
            const float v0 = 1.0f - y0 / backgroundRect.height();
            const float u1 = x1 / backgroundRect.width();
            const float v1 = 1.0f - y1 / backgroundRect.height();

            // first triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        auto appendScreenGeometry = [&](const auto &shapeRects) {
            for (const auto &rect : shapeRects) {
                const float x0 = rect.left();
                const float y0 = rect.top();
                const float x1 = rect.right();
                const float y1 = rect.bottom();

                const float u0 = x0 / scaledBackgroundRect.width();
                const float v0 = 1.0f - y0 / scaledBackgroundRect.height();
                const float u1 = x1 / scaledBackgroundRect.width();
                const float v1 = 1.0f - y1 / scaledBackgroundRect.height();

                map[vboIndex++] = GLVertex2D{
                    .position = QVector2D(x0, y0),
                    .texcoord = QVector2D(u0, v0),
                };
                map[vboIndex++] = GLVertex2D{
                    .position = QVector2D(x1, y1),
                    .texcoord = QVector2D(u1, v1),
                };
                map[vboIndex++] = GLVertex2D{
                    .position = QVector2D(x0, y1),
                    .texcoord = QVector2D(u0, v1),
                };

                map[vboIndex++] = GLVertex2D{
                    .position = QVector2D(x0, y0),
                    .texcoord = QVector2D(u0, v0),
                };
                map[vboIndex++] = GLVertex2D{
                    .position = QVector2D(x1, y0),
                    .texcoord = QVector2D(u1, v0),
                };
                map[vboIndex++] = GLVertex2D{
                    .position = QVector2D(x1, y1),
                    .texcoord = QVector2D(u1, v1),
                };
            }
        };

        appendScreenGeometry(effectiveContentShape);
        if (splitBlurSettings) {
            appendScreenGeometry(effectiveFrameShape);
        }

        vbo->unmap();
    } else {
        qCWarning(KWIN_BLUR) << "Failed to map vertex buffer";
        return;
    }

    vbo->bindArrays();

    auto runBlurPass = [&](const BlurPipelineSettings &settings) -> GLTexture * {
        glDisable(GL_BLEND);
        ShaderManager::instance()->pushShader(m_downsamplePass.shader.get());

        QMatrix4x4 projectionMatrix;
        projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

        m_downsamplePass.shader->setUniform(m_downsamplePass.mvpMatrixLocation, projectionMatrix);
        m_downsamplePass.shader->setUniform(m_downsamplePass.offsetLocation, settings.offset * blurRadius);

        for (size_t i = 1; i <= settings.iterationCount; ++i) {
            const auto &read = renderInfo.framebuffers[i - 1];
            const auto &draw = renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_downsamplePass.shader->setUniform(m_downsamplePass.halfpixelLocation, halfpixel);

            glActiveTexture(GL_TEXTURE0);
            read->colorAttachment()->bind();

            GLFramebuffer::pushFramebuffer(draw.get());
            vbo->draw(GL_TRIANGLES, 0, 6);
        }

        ShaderManager::instance()->popShader();

        ShaderManager::instance()->pushShader(m_upsamplePass.shader.get());

        m_upsamplePass.shader->setUniform(m_upsamplePass.mvpMatrixLocation, projectionMatrix);
        m_upsamplePass.shader->setUniform(m_upsamplePass.offsetLocation, settings.offset * upsampleOffset);

        const float upsampleSaturationBoost = m_settings.general.saturationCompensation
            ? (1.18f + 0.13f * (blurRadius + upsampleOffset) * 0.5f)
            : 1.0f;

        for (size_t i = settings.iterationCount; i > 1; --i) {
            GLFramebuffer::popFramebuffer();
            const auto &read = renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);
            m_upsamplePass.shader->setUniform(m_upsamplePass.saturationCompensationLocation, i == 2 ? upsampleSaturationBoost : 1.0f);

            glActiveTexture(GL_TEXTURE0);
            read->colorAttachment()->bind();

            vbo->draw(GL_TRIANGLES, 0, 6);
        }

        ShaderManager::instance()->popShader();
        GLFramebuffer::popFramebuffer();

        return renderInfo.framebuffers[1]->colorAttachment();
    };

    const QMatrix4x4 &colorMatrix = m_colorMatrix;
    const float modulation = opacity * opacity;

    if (window->borderRadius() != cornerRadius) {
        window->setBorderRadius(cornerRadius);
    }


    ShaderManager::instance()->pushShader(m_roundedOnscreenPass.shader.get());

    QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
    projectionMatrix.translate(scaledBackgroundRect.x(), scaledBackgroundRect.y());

    const QVector2D halfpixel(0.5 / renderInfo.framebuffers[1]->colorAttachment()->width(),
                              0.5 / renderInfo.framebuffers[1]->colorAttachment()->height());

    const QRectF transformedRect = QRectF{
        w->frameGeometry().x() + data.xTranslation(),
        w->frameGeometry().y() + data.yTranslation(),
        w->frameGeometry().width() * data.xScale(),
        w->frameGeometry().height() * data.yScale(),
    };
#ifdef GLASS_X11
    const QRectF nativeBox = snapToPixelGridF(scaledRect(transformedRect, viewport.scale()))
                                 .translated(-scaledBackgroundRect.topLeft());
#else
    const RectF nativeBox = RectF(transformedRect)
                                .scaled(viewport.scale())
                                .rounded()
                                .translated(-scaledBackgroundRect.topLeft());
#endif
    const BorderRadius nativeCornerRadius = cornerRadius.scaled(viewport.scale()).rounded();
    const bool isRefractionExcluded =
        (m_settings.refraction.excludeDocks && isDock) ||
        (m_settings.refraction.excludeTooltips && isTooltip) ||
        (m_settings.refraction.excludeOSD && isOsd) ||
        (m_settings.refraction.excludeWidgets && isPlasmaShellWindow) ||
        (m_settings.refraction.excludeMenus && !isTooltip && isMenuWindow) ||
        (m_settings.refraction.excludeWindows && w->isNormalWindow() && !isPlasmaShellWindow);

    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.mvpMatrixLocation, projectionMatrix);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.colorMatrixLocation, colorMatrix);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.useOklabSaturationLocation, m_settings.general.oklabSaturation ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.saturationLocation, static_cast<float>(m_settings.general.saturation));
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.halfpixelLocation, halfpixel);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.offsetLocation, combinedBlurSettings.offset * upsampleOffset);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.boxLocation, QVector4D(nativeBox.x() + nativeBox.width() * 0.5, nativeBox.y() + nativeBox.height() * 0.5, nativeBox.width() * 0.5, nativeBox.height() * 0.5));
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.cornerRadiusLocation, nativeCornerRadius.toVector());
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.opacityLocation, modulation);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.texUnitLocation, 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.blurSizeLocation, QVector2D(nativeBox.width(), nativeBox.height()));
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.edgeSizePixelsLocation, m_settings.refraction.edgeSizePixels);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.refractionStrengthLocation, isRefractionExcluded ? 0.0f : m_settings.refraction.refractionStrength);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.refractionNormalPowLocation, m_settings.refraction.refractionNormalPow);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.refractionRGBFringingLocation, m_settings.refraction.refractionRGBFringing);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.refractionOffsetStrengthLocation, m_settings.refraction.refractionOffsetStrength);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.refractionBevelIntensityLocation, m_settings.refraction.refractionBevelIntensity);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.physicallyBasedRefractionLocation, m_settings.refraction.physicallyBased ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.bodyRefractionLocation, m_settings.refraction.bodyRefraction ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.bodyRefractionReachLocation, m_settings.refraction.bodyRefractionReach);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.bodyRefractionStrengthLocation, m_settings.refraction.bodyRefractionStrength);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimGlowLocation, m_settings.general.rimGlow ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.glowOffsetLocation, m_settings.general.glowOffset);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimGlowColorMixLocation, m_settings.general.rimGlowColorMix ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularLocation, m_settings.general.rimSpecular ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularScaleLocation, m_settings.general.rimSpecularScale);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimWidthLocation, m_settings.general.rimWidth);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularTopLeftLocation, m_settings.general.rimSpecularTopLeft ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularTopRightLocation, m_settings.general.rimSpecularTopRight ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularBottomLeftLocation, m_settings.general.rimSpecularBottomLeft ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularBottomRightLocation, m_settings.general.rimSpecularBottomRight ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularTopLeftColorLocation, m_rimSpecularTopLeftColorVec);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularTopRightColorLocation, m_rimSpecularTopRightColorVec);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularBottomLeftColorLocation, m_rimSpecularBottomLeftColorVec);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimSpecularBottomRightColorLocation, m_rimSpecularBottomRightColorVec);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimAdaptToRefractionLocation, m_settings.general.rimAdaptToRefraction ? 1 : 0);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.rimAdaptMultiplierLocation, m_settings.general.rimAdaptMultiplier);

    QVector3D tintVec = m_tintColorVec;
    float tintGray = m_tintGray;
    float tintAlpha = m_tintAlpha;
    if (m_settings.general.useWindowPaletteTint) {
        const QColor tint = window->palette().color(QPalette::Window);
        tintVec = QVector3D(tint.redF(), tint.greenF(), tint.blueF());
        tintGray = static_cast<float>(0.299 * tint.redF() + 0.587 * tint.greenF() + 0.114 * tint.blueF());
        tintAlpha = static_cast<float>(tint.alphaF());
    }
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.tintColorLocation, tintVec);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.tintGrayLocation, tintGray);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.autoTintAlphaRangeLocation, QVector2D(m_settings.general.autoTintAlphaMin, m_settings.general.autoTintAlphaMax));
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.autoTintAlphaLocation, m_settings.general.autoTintAlpha ? 1 : 0);
    auto tintStrengthForRegion = [&](bool decorationRegion) {
        if (m_settings.general.excludeWidgets && isPlasmaShellWindow) {
            return 0.0f;
        }
        if (isDock && m_settings.general.excludeDocks) {
            return 0.0f;
        }
        if (isTooltip && m_settings.general.excludeTooltips) {
            return 0.0f;
        }
        if (isOsd && m_settings.general.excludeOSD) {
            return 0.0f;
        }
        if (m_settings.general.excludeMenus && !isTooltip && isMenuWindow) {
            return 0.0f;
        }
        if (decorationRegion && m_settings.general.excludeDecorations) {
            return 0.0f;
        }
        if (m_settings.general.useWindowPaletteTint && m_settings.general.autoTintAlpha) {
            return 1.0f;
        }
        return tintAlpha;
    };

    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.glowColorLocation, m_glowColorVec);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.glowStrengthLocation, m_glowStrength);
    const bool edgeLightingExcluded = (isOverRounded && isDock) ||
        (m_settings.general.edgeLightingDock && isDock) ||
        (m_settings.general.edgeLightingTooltip && isTooltip);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.edgeLightingLocation, edgeLightingExcluded ? false : m_settings.general.edgeLighting);


    auto drawBlurredRegion = [&](GLTexture *blurredTexture, int vertexOffset, int currentVertexCount, float blurOffset) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.offsetLocation, blurOffset * m_upsampleOffset);
        glActiveTexture(GL_TEXTURE0);
        blurredTexture->bind();
        vbo->draw(GL_TRIANGLES, vertexOffset, currentVertexCount);
    };

    auto drawNoiseRegion = [&](int noiseStrength, int vertexOffset, int currentVertexCount) {
        if (noiseStrength <= 0 || currentVertexCount == 0) {
            return;
        }

        if (GLTexture *noiseTexture = ensureNoiseTexture(noiseStrength, viewport.scale())) {
            ShaderManager::instance()->pushShader(m_noisePass.shader.get());

            QMatrix4x4 noiseProjectionMatrix = viewport.projectionMatrix();
            noiseProjectionMatrix.translate(scaledBackgroundRect.x(), scaledBackgroundRect.y());

            m_noisePass.shader->setUniform(m_noisePass.mvpMatrixLocation, noiseProjectionMatrix);
            m_noisePass.shader->setUniform(m_noisePass.noiseTextureSizeLocation, QVector2D(noiseTexture->width(), noiseTexture->height()));

            glActiveTexture(GL_TEXTURE0);
            noiseTexture->bind();
            vbo->draw(GL_TRIANGLES, vertexOffset, currentVertexCount);

            ShaderManager::instance()->popShader();
        }
    };

    const float contentTintStrength = tintStrengthForRegion(contentShape.isEmpty() && !frameShape.isEmpty());
    const float frameTintStrength = tintStrengthForRegion(true);

    GLTexture *contentBlurredTexture = runBlurPass(splitBlurSettings ? contentBlurSettings : combinedBlurSettings);
    m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.tintStrengthLocation, contentTintStrength);
    drawBlurredRegion(contentBlurredTexture,
                      6,
                      contentVertexCount,
                      splitBlurSettings ? contentBlurSettings.offset : combinedBlurSettings.offset);

    if (splitRenderRegions && frameVertexCount > 0) {
        GLTexture *frameBlurredTexture = splitBlurSettings ? runBlurPass(m_decorationBlurSettings) : contentBlurredTexture;
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.tintStrengthLocation, frameTintStrength);
        drawBlurredRegion(frameBlurredTexture,
                          6 + contentVertexCount,
                          frameVertexCount,
                          splitBlurSettings ? m_decorationBlurSettings.offset : combinedBlurSettings.offset);
    }

    glDisable(GL_BLEND);

    ShaderManager::instance()->popShader();

    if (combinedBlurSettings.noiseStrength > 0 || (splitRenderRegions && m_decorationBlurSettings.noiseStrength > 0)) {
        // Apply an additive noise onto the blurred image. The noise is useful to mask banding
        // artifacts, which often happens due to the smooth color transitions in the blurred image.

        glEnable(GL_BLEND);
        if (opacity < 1.0) {
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE);
        } else {
            glBlendFunc(GL_ONE, GL_ONE);
        }

        drawNoiseRegion(splitBlurSettings ? contentBlurSettings.noiseStrength : combinedBlurSettings.noiseStrength,
                        6,
                        contentVertexCount);
        if (splitRenderRegions) {
            drawNoiseRegion(splitBlurSettings ? m_decorationBlurSettings.noiseStrength : combinedBlurSettings.noiseStrength,
                            6 + contentVertexCount,
                            frameVertexCount);
        }

        glDisable(GL_BLEND);
    }

    vbo->unbindArrays();
}

bool BlurEffect::isActive() const
{
    return m_valid && !effects->isScreenLocked();
}

bool BlurEffect::blocksDirectScanout() const
{
    return false;
}

static inline unsigned char cornerMaskBit(Qt::Corner corner)
{
    switch (corner) {
    case Qt::TopLeftCorner:
        return 1;
    case Qt::TopRightCorner:
        return 2;
    case Qt::BottomRightCorner:
        return 4;
    case Qt::BottomLeftCorner:
        return 8;
    }
    return 0;
}

// Dynamic corners: a corner is flattened when it touches the desktop edge or an edge of another
// managed window. The relation only changes when the scene changes, so it is computed once per
// frame for all windows instead of rescanning every window for each window and corner.
void BlurEffect::rebuildDynamicCornerCache() const
{
    if (m_dynamicCornerCacheBuilding) {
        return;
    }
    m_dynamicCornerCacheBuilding = true;
    m_dynamicCornerCache.clear();
    m_dynamicCornerCacheValid = true;
    if (!m_settings.roundedCorners.dynamicCorners) {
        m_dynamicCornerCacheBuilding = false;
        return;
    }

    struct Entry
    {
        EffectWindow *window;
        QRectF rect;
        bool otherOk;
    };
    std::vector<Entry> entries;
    entries.reserve(m_windows.size());
    for (const auto &[window, data] : m_windows) {
        Q_UNUSED(data)
        if (!window) {
            continue;
        }
        entries.push_back(Entry{window, dynamicCornerRect(window),
            !window->isMinimized() && window->isManaged() && window->isOnCurrentDesktop() && window->isOnCurrentActivity()});
    }

    const double margin = 1.0;
    for (const Entry &self : entries) {
        EffectWindow *w = self.window;
        const bool excluded =
            (m_settings.roundedCorners.dynamicCornersExcludeDocks && w->isDock())
            || (m_settings.roundedCorners.dynamicCornersExcludeTooltips && w->isTooltip())
            || (m_settings.roundedCorners.dynamicCornersExcludeMenus && !w->isTooltip()
                && (w->isMenu() || w->isDropdownMenu() || w->isPopupMenu() || w->isPopupWindow()))
            || (m_settings.roundedCorners.dynamicCornersExcludeWindows && !w->isTooltip()
                && !w->isMenu() && !w->isDropdownMenu() && !w->isPopupMenu() && !w->isPopupWindow() && !w->isDock());
        unsigned char mask = 0;
        if (!excluded) {
            const QRectF &r = self.rect;
            const double left = r.left(), right = r.right(), top = r.top(), bottom = r.bottom();
            const QRectF screenRect = effects->clientArea(KWin::FullScreenArea, w);
            const double screenBottom = screenRect.y() + screenRect.height();
            bool tl = std::abs(left - screenRect.left()) < margin || std::abs(top - screenRect.top()) < margin;
            bool tr = std::abs(right - screenRect.right()) < margin || std::abs(top - screenRect.top()) < margin;
            bool bl = std::abs(left - screenRect.left()) < margin || std::abs(bottom - screenBottom) < margin;
            bool br = std::abs(right - screenRect.right()) < margin || std::abs(bottom - screenBottom) < margin;
            if (!(tl && tr && bl && br)) {
                for (const Entry &other : entries) {
                    if (other.window == w || !other.otherOk) {
                        continue;
                    }
                    const QRectF &o = other.rect;
                    if (!tl) {
                        tl = (std::abs(left - o.right()) < margin && top >= o.top() - margin && top <= o.bottom() + margin)
                            || (std::abs(top - o.bottom()) < margin && left >= o.left() - margin && left <= o.right() + margin);
                    }
                    if (!tr) {
                        tr = (std::abs(right - o.left()) < margin && top >= o.top() - margin && top <= o.bottom() + margin)
                            || (std::abs(top - o.bottom()) < margin && right >= o.left() - margin && right <= o.right() + margin);
                    }
                    if (!bl) {
                        bl = (std::abs(left - o.right()) < margin && bottom >= o.top() - margin && bottom <= o.bottom() + margin)
                            || (std::abs(bottom - o.top()) < margin && left >= o.left() - margin && left <= o.right() + margin);
                    }
                    if (!br) {
                        br = (std::abs(right - o.left()) < margin && bottom >= o.top() - margin && bottom <= o.bottom() + margin)
                            || (std::abs(bottom - o.top()) < margin && right >= o.left() - margin && right <= o.right() + margin);
                    }
                    if (tl && tr && bl && br) {
                        break;
                    }
                }
            }
            if (tl) {
                mask |= 1;
            }
            if (tr) {
                mask |= 2;
            }
            if (br) {
                mask |= 4;
            }
            if (bl) {
                mask |= 8;
            }
        }
        m_dynamicCornerCache.emplace(w, mask);
    }
    m_dynamicCornerCacheBuilding = false;
}

bool BlurEffect::shouldFlattenCorner(KWin::EffectWindow *w, Qt::Corner corner) const
{
    if (!w || !m_settings.roundedCorners.dynamicCorners) {
        return false;
    }
    if (!m_dynamicCornerCacheValid && !m_dynamicCornerCacheBuilding) {
        rebuildDynamicCornerCache();
    }
    if (m_dynamicCornerCacheValid && !m_dynamicCornerCacheBuilding) {
        const auto it = m_dynamicCornerCache.find(w);
        if (it != m_dynamicCornerCache.end()) {
            return (it->second & cornerMaskBit(corner)) != 0;
        }
    }
    return shouldFlattenCornerUncached(w, corner);
}

bool BlurEffect::shouldFlattenCornerUncached(KWin::EffectWindow *w, Qt::Corner corner) const {
    if (!w || !m_settings.roundedCorners.dynamicCorners) {
        return false;
    } else if (m_settings.roundedCorners.dynamicCornersExcludeDocks && w->isDock()) {
        return false;
    } else if (m_settings.roundedCorners.dynamicCornersExcludeTooltips && w->isTooltip()) {
        return false;
    } else if (
        m_settings.roundedCorners.dynamicCornersExcludeMenus &&
        !w->isTooltip() &&
        (w->isMenu() || w->isDropdownMenu() || w->isPopupMenu() || w->isPopupWindow())
    ) {
        return false;
    } else if (
        m_settings.roundedCorners.dynamicCornersExcludeWindows &&
        !w->isTooltip() &&
        !w->isMenu() &&
        !w->isDropdownMenu() &&
        !w->isPopupMenu() &&
        !w->isPopupWindow() &&
        !w->isDock()
    ) {
        return false;
    }

    const QRectF rect = dynamicCornerRect(w);
    const double margin = 1.0; // Tolerance in pixels

    QPointF cornerPos;
    bool isLeft = corner == Qt::TopLeftCorner || corner == Qt::BottomLeftCorner;
    bool isRight = corner == Qt::TopRightCorner || corner == Qt::BottomRightCorner;
    bool isTop = corner == Qt::TopLeftCorner || corner == Qt::TopRightCorner;
    bool isBottom = corner == Qt::BottomLeftCorner || corner == Qt::BottomRightCorner;

    switch (corner) {
        case Qt::TopLeftCorner:     cornerPos = rect.topLeft(); break;
        case Qt::TopRightCorner:    cornerPos = rect.topRight(); break;
        case Qt::BottomLeftCorner:  cornerPos = rect.bottomLeft(); break;
        case Qt::BottomRightCorner: cornerPos = rect.bottomRight(); break;
    }

    const QRectF screenRect = effects->clientArea(KWin::FullScreenArea, w);

    bool touchesDesktopLeft   = isLeft   && std::abs(cornerPos.x() - screenRect.left())   < margin;
    bool touchesDesktopRight  = isRight  && std::abs(cornerPos.x() - screenRect.right())  < margin;
    bool touchesDesktopTop    = isTop    && std::abs(cornerPos.y() - screenRect.top())    < margin;
    bool touchesDesktopBottom = isBottom && std::abs(cornerPos.y() - (screenRect.y() + screenRect.height())) < margin;

    if (touchesDesktopLeft ||
        touchesDesktopRight ||
        touchesDesktopTop ||
        touchesDesktopBottom) return true;

    for (auto it = m_windows.begin(); it != m_windows.end(); ++it) {
        KWin::EffectWindow *other = it->first;
        if (other == w ||
            other->isMinimized() ||
            !other->isManaged() ||
            !other->isOnCurrentDesktop() ||
            !other->isOnCurrentActivity()
        ) continue;

        const QRectF otherRect = dynamicCornerRect(other);

        bool onLeft   = isRight  && std::abs(cornerPos.x() - otherRect.left())   < margin;
        bool onRight  = isLeft   && std::abs(cornerPos.x() - otherRect.right())  < margin;
        bool onTop    = isBottom && std::abs(cornerPos.y() - otherRect.top())    < margin;
        bool onBottom = isTop    && std::abs(cornerPos.y() - otherRect.bottom()) < margin;

        if (onLeft || onRight) {
            if (cornerPos.y() >= (otherRect.top() - margin) && cornerPos.y() <= (otherRect.bottom() + margin)) {
                return true;
            }
        }

        if (onTop || onBottom) {
            if (cornerPos.x() >= (otherRect.left() - margin) && cornerPos.x() <= (otherRect.right() + margin)) {
                return true;
            }
        }
    }

    return false;
}

} // namespace KWin

#include "moc_blur.cpp"
