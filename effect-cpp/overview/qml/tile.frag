#version 440
// The tile shader: corner mask, blurred wallpaper behind the window and the rounded-corners outline.
// tile.frag.qsb is built from it, so building Klass needs no Qt ShaderTools:
//   qsb --qt6 --qsbversion 64 -o tile.frag.qsb tile.frag

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    // the tile's size and corner radius in px
    vec2 tileSize;
    float radius;
    // where the tile starts in this item and the item's size: the item is larger than the tile when the window's own shadow
    // (the decoration's, in the thumbnail's texture) is drawn around it
    vec2 pad;
    vec2 itemSize;
    // 1 when that shadow is drawn, and the decoration's outline width in tile px (see klass_corners_core.frag)
    float nativeShadow;
    float outlineWidth;
    // 1 when the blurred wallpaper shows behind the window; its rect is where this tile is in that texture (0..1)
    float blurMix;
    vec4 blurRect;
    // where the window's frame is in the source texture, which also holds its shadow (0..1)
    vec4 crop;
    // KWin's / Glass's onscreen blur pass: half a pixel of level 1, the offset, the saturation and the noise strength
    vec2 halfpixel;
    float offset;
    float saturation;
    float noise;
    // Glass's colour grading and glass rim
    float brightness;
    float contrast;
    float oklabSaturation;
    vec3 tintColor;
    float tintStrength;
    float tintGray;
    float autoTintAlpha;
    vec2 autoTintAlphaRange;
    float edgeLighting;
    float edgeSize;
    float refractionNormalPow;
    // 1 while the compositor renders into an SDR/sRGB target (screencast, screenshot): paint in sRGB directly
    float targetSrgb;
    // KDE-Rounded-Corners (ShapeCorners) corner shape and its two inner outlines
    float shapeSquircle;
    float shapeSquircleBlend;
    float outline1Thickness;
    vec4 outline1Color1;
    vec4 outline1Color2;
    float outline1Angle;
    float outline2Thickness;
    vec4 outline2Color1;
    vec4 outline2Color2;
    float outline2Angle;
    // KWin's output blending color space (HDR / wide gamut) conversion, matching ItemRenderer / Glass
    vec4 toBlend0;
    vec4 toBlend1;
    vec4 toBlend2;
    vec4 toBlend3;
    vec4 toScreen0;
    vec4 toScreen1;
    vec4 toScreen2;
    vec4 toScreen3;
    float srcOffset;
    float srcScale;
    float dstOffset;
    float dstScale;
    float maxWhite;
};

layout(binding = 1) uniform sampler2D source;
layout(binding = 2) uniform sampler2D blurred;

#extension GL_GOOGLE_include_directive : require
#include "rounded.glsl"

float squircleLength(vec2 d, float blend)
{
    float circle = length(d);
    float squircle = pow(pow(d.x, 4.0) + pow(d.y, 4.0), 0.25);
    return mix(circle, squircle, blend);
}

float squircleGradient(vec2 d, float blend)
{
    float circle = length(d);
    float squircle = pow(pow(d.x, 4.0) + pow(d.y, 4.0), 0.25);
    vec2 circleGradient = circle > 0.0 ? d / circle : vec2(0.0);
    vec2 squircleGradient = squircle > 0.0 ? pow(d / squircle, vec2(3.0)) : vec2(0.0);
    return length(mix(circleGradient, squircleGradient, blend));
}

// signed distance to the tile's rounded shape (negative inside): circular, or ShapeCorners' squircle blend
float tileShapeDist(vec2 p)
{
    vec2 halfSize = tileSize * 0.5;
    vec2 pos = p - halfSize;
    float r = min(radius, min(halfSize.x, halfSize.y));
    vec2 q = halfSize - abs(pos);
    vec2 qv = vec2(r) - q;
    if (shapeSquircle > 0.5 && qv.x > 0.0 && qv.y > 0.0) {
        float dist = squircleLength(qv, shapeSquircleBlend);
        float grad = squircleGradient(qv, shapeSquircleBlend);
        return (dist - r) / max(grad, 1e-4);
    }
    return length(max(qv, vec2(0.0))) + min(max(qv.x, qv.y), 0.0) - r;
}

vec4 outlineColor(vec4 c1, vec4 c2, float angleDeg, vec2 p)
{
    vec2 dir = vec2(cos(radians(angleDeg)), sin(radians(angleDeg)));
    float t = dot(p / tileSize - 0.5, dir) + 0.5;
    return mix(c1, c2, clamp(t, 0.0, 1.0));
}

vec3 srgbToLinear(vec3 c)
{
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
}

vec3 linearToSrgb(vec3 c)
{
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
}

vec3 linearToOklab(vec3 c)
{
    float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
    float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
    float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
    float l_ = pow(max(l, 0.0), 1.0 / 3.0);
    float m_ = pow(max(m, 0.0), 1.0 / 3.0);
    float s_ = pow(max(s, 0.0), 1.0 / 3.0);
    return vec3(
        0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_,
        1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_,
        0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_);
}

vec3 oklabToLinear(vec3 c)
{
    float l_ = c.r + 0.3963377774 * c.g + 0.2158037573 * c.b;
    float m_ = c.r - 0.1055613458 * c.g - 0.0638541728 * c.b;
    float s_ = c.r - 0.0894841775 * c.g - 1.2914855480 * c.b;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return vec3(
        4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
}

vec3 oklabSaturate(vec3 srgb, float sat)
{
    if (abs(sat - 1.0) < 0.001) {
        return srgb;
    }
    vec3 lab = linearToOklab(srgbToLinear(clamp(srgb, 0.0, 1.0)));
    lab.gb *= sat;
    return linearToSrgb(clamp(oklabToLinear(lab), 0.0, 1.0));
}

vec3 applyColorRows(vec4 r0, vec4 r1, vec4 r2, vec3 x)
{
    vec4 v = vec4(x, 1.0);
    return vec3(dot(r0, v), dot(r1, v), dot(r2, v));
}

// KWin's colormanagement.glsl, for the gamma22 transfer functions of ColorDescription::sRGB and the output blending space
vec4 toBlendSpace(vec4 c)
{
    if (targetSrgb > 0.5 || c.a <= 0.0001) {
        return c;
    }
    // Mirrors KWin's fixed-point item shader for a window surface (base.frag + colormanagement.glsl):
    // the texture is premultiplied, and KWin decodes, multiplies back by alpha, applies BPC colourimetry
    // (including its luminance offset), clamps, then divides by alpha again before encoding.  That last
    // detail differs from converting the straight colour and only matters for translucent window backgrounds
    // (dark overlays), where it darkens the desktop's content layer relative to a mathematically straight
    // conversion.  Match KWin exactly so overview tiles composite like the real desktop.
    const float a = c.a;
    const float inv = max(a, 0.001);
    vec3 rgb = c.rgb / inv;
    vec3 nits = pow(max(rgb, vec3(0.0)), vec3(2.2)) * srcScale + srcOffset;
    nits *= a;
    nits = applyColorRows(toBlend0, toBlend1, toBlend2, nits);
    nits = clamp(nits, vec3(0.0), vec3(maxWhite));
    rgb = pow(max((nits / inv - dstOffset) / max(dstScale, 1e-5), vec3(0.0)), vec3(1.0 / 2.2));
    return vec4(rgb * a, a);
}

// A straight (unpremultiplied) colour authored in the QML scene's sRGB encoding, converted the way KWin converts an
// effect's sRGB output into the output's blending color space (ShapeCorners runs the same colormanagement.glsl path).
vec4 straightToBlendSpace(vec4 c)
{
    if (targetSrgb > 0.5 || c.a <= 0.0001) {
        return c;
    }
    vec4 premul = toBlendSpace(vec4(c.rgb * c.a, c.a));
    return vec4(premul.rgb / c.a, c.a);
}

vec4 toScreenSpace(vec4 c)
{
    if (c.a <= 0.0001) {
        return c;
    }
    vec3 rgb = c.rgb / c.a;
    vec3 nits = pow(max(rgb, vec3(0.0)), vec3(2.2)) * dstScale + dstOffset;
    nits = applyColorRows(toScreen0, toScreen1, toScreen2, nits);
    rgb = pow(max((nits - srcOffset) / max(srcScale, 1e-5), vec3(0.0)), vec3(1.0 / 2.2));
    return vec4(clamp(rgb, vec3(0.0), vec3(1.0)) * c.a, c.a);
}

// the last upsample pass of KWin's blur on level 1
vec3 blurSample(vec2 uv)
{
    vec4 sum = texture(blurred, uv + vec2(-halfpixel.x * 2.0, 0.0) * offset);
    sum += texture(blurred, uv + vec2(-halfpixel.x, halfpixel.y) * offset) * 2.0;
    sum += texture(blurred, uv + vec2(0.0, halfpixel.y * 2.0) * offset);
    sum += texture(blurred, uv + vec2(halfpixel.x, halfpixel.y) * offset) * 2.0;
    sum += texture(blurred, uv + vec2(halfpixel.x * 2.0, 0.0) * offset);
    sum += texture(blurred, uv + vec2(halfpixel.x, -halfpixel.y) * offset) * 2.0;
    sum += texture(blurred, uv + vec2(0.0, -halfpixel.y * 2.0) * offset);
    sum += texture(blurred, uv + vec2(-halfpixel.x, -halfpixel.y) * offset) * 2.0;
    return sum.rgb / 12.0;
}

// kwin-effects-glass onscreen_rounded.glsl: edge lighting, tint, OKLab/RGB saturation, then contrast and brightness
vec3 glassLook(vec3 c, vec2 p, float sd)
{
    if (sd <= 0.0 && (edgeLighting > 0.5 || tintStrength > 0.0)) {
        float minHalf = min(tileSize.x, tileSize.y) * 0.5;
        float edgeBand = max(clamp(edgeSize, 0.1, minHalf * 0.9), 0.1);
        float edgeFactor = 1.0 - clamp(abs(sd) / edgeBand, 0.0, 1.0);
        float concave = 1.0 - sqrt(max(1.0 - pow(smoothstep(0.0, 1.0, edgeFactor), max(refractionNormalPow, 0.0001)), 0.0));
        if (edgeLighting > 0.5) {
            c += c * concave;
        }
        float strength = clamp(tintStrength, 0.0, 1.0);
        if (autoTintAlpha > 0.5 && strength > 0.001) {
            float bgGray = dot(c, vec3(0.299, 0.587, 0.114));
            float finalScale = clamp(abs(bgGray - tintGray), 0.0, 1.0);
            float ranged = mix(autoTintAlphaRange.x, autoTintAlphaRange.y, finalScale);
            strength *= ranged;
        }
        c = mix(c, tintColor, strength);
    }
    // KWin's glass shader does `sum * colorMatrix` (row-vector matrix multiplication) with
    // colorMatrix = contrastMatrix * saturationMatrix * brightnessMatrix: contrast is applied first, then the RGB
    // saturation matrix (identity when OKLab saturation is on, since that ran above), then brightness last.
    if (oklabSaturation > 0.5) {
        c = oklabSaturate(c, saturation);
    }
    c = c * contrast + vec3((1.0 - contrast) * 0.5);
    if (oklabSaturation <= 0.5) {
        float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
        c = mix(vec3(l), c, saturation);
    }
    c *= brightness;
    return clamp(c, 0.0, 1.0);
}

// the window's own shadow around the rounded frame, as klass_corners_core.frag reshapes it: what lies outside the rounded
// shape is the profile a straight edge has at that distance (taken past the outline), so the shadow wraps the corner
vec4 shadowAt(vec2 p, float dist)
{
    float shadowRadius = min(radius, min(tileSize.x, tileSize.y) * 0.5);
    vec2 uv;
    if (shadowRadius <= 0.0) {
        uv = p / tileSize;
    } else {
        vec2 c = clamp(p, vec2(shadowRadius), max(tileSize - vec2(shadowRadius), vec2(shadowRadius)));
        vec2 n = p - c;
        float len = length(n);
        n = len > 0.0001 ? n / len : vec2(0.0, -1.0);
        float want = max(dist, 0.0) + outlineWidth;
        float t = 1e9;
        for (int a = 0; a < 2; ++a) {
            float na = a == 0 ? n.x : n.y;
            float ca = a == 0 ? c.x : c.y;
            float sa = a == 0 ? tileSize.x : tileSize.y;
            if (na < -0.0001) {
                t = min(t, (want + ca) / -na);
            } else if (na > 0.0001) {
                t = min(t, (want + sa - ca) / na);
            }
        }
        uv = (c + n * min(t, 1e5)) / tileSize;
    }
    vec2 tc = crop.xy + uv * crop.zw;
    if (tc.x < 0.0 || tc.x > 1.0 || tc.y < 0.0 || tc.y > 1.0) {
        return vec4(0.0);
    }
    return texture(source, tc);
}

void main()
{
    // P in the tile's px, f 0..1 in the tile
    vec2 P = qt_TexCoord0 * itemSize - pad;
    vec2 f = P / tileSize;
    bool inFrame = P.x >= 0.0 && P.y >= 0.0 && P.x < tileSize.x && P.y < tileSize.y;
    float sd = tileShapeDist(P);
    float cover = inFrame ? clamp(0.5 - sd, 0.0, 1.0) : 0.0;
    vec4 behind = vec4(0.0);
    if (nativeShadow > 0.5 && sd > -0.5) {
        behind = toBlendSpace(shadowAt(P, sd) * (1.0 - cover) * qt_Opacity);
    }
    f = clamp(f, vec2(0.0), vec2(1.0));

    vec4 c = texture(source, crop.xy + f * crop.zw);
    vec4 col;
    if (blurMix > 0.0) {
        // The QML view's surface is declared as the output's blending color space (the compositor treats the view as HDR
        // blend space directly), so the tile shader paints in that space exactly as KWin's Glass effect does on the desktop,
        // including wide-gamut colors the sRGB surface could not hold.
        vec4 cBlend = toBlendSpace(c);
        float o = qt_Opacity;
        float m = o * o;
        vec2 raw = blurRect.xy + f * blurRect.zw;
        vec2 uv = clamp(raw, vec2(0.0), vec2(1.0));
        // the blur texture is the desktop's wallpaper: where the tile lies past the desktop's edge (a dragged window over the
        // gap between desktops, a column hanging out sideways) there is nothing to blur, and the clamped edge pixel would
        // show as a strip; the window shows over what is behind it there, and the blur fades out over 16 px past the edge
        vec2 outside = max(-raw, raw - 1.0) * (tileSize / blurRect.zw);
        float edge = 1.0 - clamp(max(outside.x, outside.y) / 16.0, 0.0, 1.0);
        vec3 bc = glassLook(blurSample(uv), P, sd);
        vec2 cell = floor(gl_FragCoord.xy);
        float n = floor(fract(sin(dot(cell, vec2(12.9898, 78.233))) * 43758.5453) * noise) / 255.0;
        float mm = m * edge;
        vec3 b = (bc + vec3(n)) * mm;
        float under = 1.0 - cBlend.a * o;
        col = vec4(cBlend.rgb * o + b * under, 1.0 - under * (1.0 - mm));
    } else {
        col = toBlendSpace(c) * qt_Opacity;
    }

    // The inner outlines of KDE-Rounded-Corners (ShapeCorners): primary outermost, then the second one inward.
    // ShapeCorners draws them in sRGB and then converts the result to the output's blending color space (its
    // shapecorners_qt6.frag calls sourceEncodingToNitsInDestinationColorspace / nitsToDestinationEncoding), so the
    // outline colours have to go through the same conversion here; painting them straight into blend space made
    // them much more saturated than on the desktop.
    if (inFrame && cover > 0.0) {
        vec4 oc1 = straightToBlendSpace(outlineColor(outline1Color1, outline1Color2, outline1Angle, P));
        vec4 oc2 = straightToBlendSpace(outlineColor(outline2Color1, outline2Color2, outline2Angle, P));
        float depth = -sd;
        float t1 = max(outline1Thickness, 0.0);
        float t2 = max(outline2Thickness, 0.0);
        float m1 = (t1 > 0.0 && oc1.a > 0.0) ? clamp(t1 - depth + 0.5, 0.0, 1.0) : 0.0;
        float m2 = 0.0;
        if (t2 > 0.0 && oc2.a > 0.0) {
            m2 = clamp(t2 - (depth - t1) + 0.5, 0.0, 1.0);
            if (t1 > 0.0) {
                m2 *= clamp(depth - t1 + 0.5, 0.0, 1.0);
            }
        }
        float mask = max(m1, m2);
        if (mask > 0.0) {
            float fade = qt_Opacity;
            float a = max(col.a, 0.0001);
            vec3 base = col.rgb / a;
            if (m2 > 0.0) {
                base = mix(base, mix(base, oc2.rgb, oc2.a * fade), m2);
            }
            if (m1 > 0.0) {
                base = mix(base, mix(base, oc1.rgb, oc1.a * fade), m1);
            }
            float newA = mix(col.a, fade, mask);
            col = vec4(base * newA, newA);
        }
    }

    fragColor = col * cover + behind;
}
