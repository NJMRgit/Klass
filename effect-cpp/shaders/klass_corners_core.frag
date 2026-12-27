#version 140

// Rounds the corners of a window by making the pixels outside the rounded frame transparent.
// The offscreen texture setup (position0, y inversion) follows the Rounded Corners effect by
// Robert Metsaranta and Matin Lotfaliei (https://github.com/matinlotfali/KDE-Rounded-Corners, GPL).

in vec2 texcoord0;
out vec4 fragColor;

#ifdef TRAIT_ROUNDED_CORNERS
#if TRAIT_ROUNDED_CORNERS && (__VERSION__ >= 300 || defined(GL_OES_standard_derivatives))
in vec2 position0; // vertex position relative to the window's top-left, growing downward
#define HAS_POSITION0
#endif
#endif

#include "colormanagement.glsl"
#include "saturation.glsl"

uniform sampler2D sampler;
uniform sampler2D oldSampler;   // the picture the window had (cross-fade), laid out like sampler
uniform mat4 oldMatrix;         // the old texture's matrix for normalized (top-left origin) coordinates
uniform float mixEnabled;       // 1: the output is mix(old, new, mixProgress), premultiplied
uniform float mixProgress;
uniform vec4 modulation;
uniform float radius;
uniform vec2 windowSize;         // frame geometry size
uniform vec2 windowExpandedSize; // expanded geometry size (frame plus shadow)
uniform vec2 windowTopLeft;      // offset of the frame inside the expanded geometry
uniform float outlineWidth;      // device pixels of the decoration's outline, just outside the frame
uniform vec4 opaqueRect;         // x, y, width, height of the area the client declared opaque, relative to the frame (empty: none)
uniform float windowOpacity;     // the window's own opacity in KWin, already in the texture
uniform float hideShadow;        // 1: Klass draws its own shadow, so the one in the texture (decoration's, client's) is dropped
uniform float grow;              // device pixels the corner reaches past the frame's rounded edge, under an opaque border or ring drawn over it
uniform vec2 square;             // 1: the left (x) or top (y) corners stay square: an attached tab bar there is rounded instead
uniform float opaqueMaskRadius;  // device pixels of the corners Rounded Corners cut into this texture (0: square frame)
uniform float opaqueMaskSquircle; // 0..1 blend of Rounded Corners' corner shape toward a superellipse
uniform vec4 veilActiveRect;      // anchor window frame in global device pixels: x, y, w, h
uniform vec2 veilWindowOrigin;    // this window frame origin in global device pixels
uniform float veilRadius;         // radial falloff radius in device pixels (0 = off)
uniform float veilBlurPx;         // max blur sigma (device pixels) at and beyond veilRadius
uniform float veilDesat;          // max desaturation at and beyond veilRadius (0..1)
uniform float veilBright;         // max brightness drop at and beyond veilRadius (0..1)
uniform float veilTint;           // 1: tint the desaturated areas with veilTintColor
uniform vec3 veilTintColor;       // theme dominant colour (sRGB 0..1)

#ifdef HAS_POSITION0
bool yInverted = true;
bool detect_y_inverted()
{
    return dFdx(texcoord0.y) * dFdx(position0.y) + dFdy(texcoord0.y) * dFdy(position0.y) > 0.0;
}
#else
const bool yInverted = false;
#endif

// Whether p (frame pixels) is inside the shape Rounded Corners cut the window to. Matches its circle/superellipse
// blended corner metric, so pixels it cut away are never restored to opaque by the opaqueRect alpha override below.
bool insideOpaqueShape(vec2 p)
{
    if (opaqueMaskRadius <= 0.001) {
        return true;
    }
    if (p.x < 0.0 || p.y < 0.0 || p.x >= windowSize.x || p.y >= windowSize.y) {
        return false;
    }
    vec2 half_size = windowSize * 0.5;
    vec2 rel = abs(p - half_size) - (half_size - vec2(opaqueMaskRadius));
    vec2 d = max(rel, 0.0);
    float metric = length(d);
    if (opaqueMaskSquircle > 0.0 && rel.x > 0.0 && rel.y > 0.0) {
        float squircle = pow(pow(d.x, 4.0) + pow(d.y, 4.0), 0.25);
        metric = mix(metric, squircle, opaqueMaskSquircle);
    }
    // Rounded Corners starts its outer antialiasing band at its shape distance radius - 0.5. Its gradient
    // normalization means that can reach up to ~0.5 px inside the plain metric boundary, so stay 0.5 px inside it:
    // restoring alpha on those antialiased outline pixels turned them into dark specs.
    return metric + min(max(rel.x, rel.y), 0.0) - opaqueMaskRadius <= -0.5;
}

void main(void)
{
#ifdef HAS_POSITION0
    yInverted = detect_y_inverted();
#endif
    vec4 tex = texture(sampler, texcoord0);

    // pixel position relative to the top-left of the window frame
    float y = yInverted ? texcoord0.y : 1.0 - texcoord0.y;
    vec2 p = vec2(texcoord0.x * windowExpandedSize.x - windowTopLeft.x, y * windowExpandedSize.y - windowTopLeft.y);

    // distance to the rounded frame, negative inside
    vec2 half_size = windowSize * 0.5;
    float rad = (square.x > 0.5 && p.x < half_size.x) || (square.y > 0.5 && p.y < half_size.y) ? 0.0 : radius;
    vec2 d = abs(p - half_size) - (half_size - vec2(rad));
    float dist = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - rad;
    bool inFrame = p.x >= 0.0 && p.y >= 0.0 && p.x < windowSize.x && p.y < windowSize.y;

    // what the client declared opaque is opaque, as in KWin's own painting: the alpha a client leaves in it (a GL window that
    // clears to alpha 0 in some frames) is not shown, which would let the wallpaper through. Rounded Corners already cut
    // the corners of this texture transparent, so only restore alpha inside that shape, not in the cut-away corners.
    bool inOpaque = p.x >= opaqueRect.x && p.y >= opaqueRect.y && p.x < opaqueRect.x + opaqueRect.z && p.y < opaqueRect.y + opaqueRect.w
        && insideOpaqueShape(p);
    if (inOpaque) {
        tex.a = windowOpacity;
    }
    if (mixEnabled > 0.5) {
        vec4 old = texture(oldSampler, (oldMatrix * vec4(texcoord0.x, y, 0.0, 1.0)).xy); // through the old texture's own matrix, as KWin samples a texture
        if (inOpaque) {
            old.a = windowOpacity;
        }
        tex = mix(old, tex, mixProgress);
    }

    // Focus blur: while a trigger window (KRunner, polkit prompt or child
    // popup) is active, the other surfaces on the screen are veiled radially
    // around its anchor frame. Blur, desaturation and brightness ramp up
    // gradually from the anchor edge and reach their maxima at veilRadius and beyond.
    bool veilOn = veilRadius > 0.001 && veilActiveRect.z > 0.0;
    float veil = 0.0;
    if (veilOn) {
        vec2 screenPos = veilWindowOrigin + p;
        vec2 d = max(max(veilActiveRect.xy - screenPos, screenPos - (veilActiveRect.xy + veilActiveRect.zw)), vec2(0.0));
        float t = clamp(length(d) / veilRadius, 0.0, 1.0);
        veil = t * t * (3.0 - 2.0 * t);
    }

    // Smooth 7x7 Gaussian blur, scaled by the same radial veil factor as the
    // desaturation. Samples are spaced 0.66 sigma apart (±2 sigma) with
    // Gaussian weights so high-contrast detail blurs cleanly without the
    // sparse-grid ringing of the old 5x5 kernel.
    float blurSigma = veilBlurPx * veil;
    if (veilOn && blurSigma > 0.001) {
        const float weights[7] = float[7](0.1409, 0.4194, 0.8035, 1.0, 0.8035, 0.4194, 0.1409);
        const float total = 3.7276;
        vec2 stepUv = vec2(blurSigma * 0.66) / vec2(textureSize(sampler, 0));
        vec4 sum = vec4(0.0);
        for (int iy = -3; iy <= 3; ++iy) {
            float wy = weights[iy + 3];
            for (int ix = -3; ix <= 3; ++ix) {
                float wx = weights[ix + 3];
                sum += texture(sampler, texcoord0 + vec2(float(ix), float(iy)) * stepUv) * (wx * wy);
            }
        }
        tex = sum / (total * total);
    }

    if (!inFrame || dist > grow - 0.5) {
        // Outside the rounded shape (the cut corners of the frame, and everything around it: the decoration's shadow
        // and its 1px outline, both drawn for the decoration's own small radius). niri has no outline, and its shadow
        // follows the corner radius. Paint what lies outside the shape as the shadow's profile a straight edge has at that
        // distance, taken past the outline, so the shadow wraps the rounded corner and the outline is gone.
        vec2 c = clamp(p, vec2(rad), max(windowSize - vec2(rad), vec2(rad)));
        vec2 n = p - c;
        float len = length(n);
        n = len > 0.0001 ? n / len : vec2(0.0, -1.0);
        float want = max(dist, 0.0) + outlineWidth;
        float t = 1e9;
        for (int a = 0; a < 2; ++a) {
            float na = a == 0 ? n.x : n.y;
            float ca = a == 0 ? c.x : c.y;
            float sa = a == 0 ? windowSize.x : windowSize.y;
            if (na < -0.0001) {
                t = min(t, (want + ca) / -na);
            } else if (na > 0.0001) {
                t = min(t, (want + sa - ca) / na);
            }
        }
        vec2 ps = c + n * min(t, 1e5);
        vec2 uv = (ps + windowTopLeft) / windowExpandedSize;
        // past the texture there is nothing (a window without a decoration has no shadow): clamping would smear the
        // window's own edge pixels into the cut corner
        vec4 behind = vec4(0.0);
        if (hideShadow < 0.5 && uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0) {
            behind = texture(sampler, vec2(uv.x, yInverted ? uv.y : 1.0 - uv.y));
        }
        float cover = inFrame ? clamp(0.5 - dist + grow, 0.0, 1.0) : 0.0;
        tex = tex * cover + behind * (1.0 - cover);
    }

    tex = sourceEncodingToNitsInDestinationColorspace(tex);
    tex = adjustSaturation(tex);
    if (veilOn) {
        float Y = dot(tex.rgb, primaryBrightness);
        float desat = clamp(veilDesat * veil, 0.0, 1.0);
        tex.rgb = mix(vec3(Y), tex.rgb, clamp(1.0 - desat, 0.0, 1.0));
        if (veilTint > 0.0 && desat > 0.0) {
            // Tint as much as the area is desaturated, keeping the pixel's luminance and detail.
            // The tint is converted to the output colour space and normalised to luma 1, so
            // only its hue and saturation colourise the desaturated pixels.
            vec3 tint = max(sourceEncodingToNitsInDestinationColorspace(vec4(veilTintColor, 1.0)).rgb, vec3(0.0));
            float tintY = max(dot(tint, primaryBrightness), 1e-4);
            vec3 tintHue = tint / tintY;
            float amount = clamp(desat * veilTint, 0.0, 1.0);
            tex.rgb = mix(tex.rgb, vec3(Y) * tintHue, amount);
        }
        tex.rgb *= clamp(1.0 - veilBright * veil, 0.0, 1.0);
    }
    tex *= modulation;
    fragColor = nitsToDestinationEncoding(tex);
}
