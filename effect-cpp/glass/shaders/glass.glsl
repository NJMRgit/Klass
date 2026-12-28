uniform vec3 tintColor;
uniform float tintGray;
uniform float tintStrength;
uniform vec2 autoTintAlphaRange;
uniform int autoTintAlpha;

uniform float edgeSizePixels;
uniform float refractionStrength;
uniform float refractionNormalPow;
uniform float refractionRGBFringing;
uniform int physicallyBasedRefraction;

float roundedRectangleDist(vec2 p, vec2 b, vec4 cornerRadius)
{
    float r = p.x > 0.0
        ? (p.y > 0.0 ? cornerRadius.y : cornerRadius.w)
        : (p.y > 0.0 ? cornerRadius.x : cornerRadius.z);
    vec2 q = abs(p) - b + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

struct GlassFragment {
    vec4 color;
    float dist;
    float concaveFactor;
};

#include "snells-glass.glsl"
#include "rim.glsl"


GlassFragment glassRefraction(vec2 position, vec2 halfBlurSize, vec4 cornerRadius, float dist, float concaveFactor)
{
    const float h = 1.0;
    vec2 gradient = vec2(
            roundedRectangleDist(position + vec2(h, 0), halfBlurSize, cornerRadius) - roundedRectangleDist(position - vec2(h, 0), halfBlurSize, cornerRadius),
            roundedRectangleDist(position + vec2(0, h), halfBlurSize, cornerRadius) - roundedRectangleDist(position - vec2(0, h), halfBlurSize, cornerRadius)
    );

    vec2 normal = length(gradient) > 0.0 ? -normalize(gradient) : vec2(0.0, 1.0);

    float finalStrength = min(0.4 * concaveFactor * refractionStrength, 1.0);

    vec2 refractOffsetG = -normal.xy * finalStrength;
    vec2 refractOffsetR = -normal.xy * finalStrength;
    vec2 refractOffsetB = -normal.xy * finalStrength;

    // Different refraction offsets for each color channel
    float fringingFactor = refractionRGBFringing * 0.3;
    if (fringingFactor > 0.0) {
        // Red bends most
        refractOffsetR = -normal.xy * (finalStrength * (1.0 + fringingFactor));
        // Blue bends least
        refractOffsetB = -normal.xy * (finalStrength * (1.0 - fringingFactor));
    }

    vec2 coordR = clamp(uv - refractOffsetR, 0.0, 1.0);
    vec2 coordG = clamp(uv - refractOffsetG, 0.0, 1.0);
    vec2 coordB = clamp(uv - refractOffsetB, 0.0, 1.0);

    vec4 color = vec4(
        texture(texUnit, coordR).r,
        texture(texUnit, coordG).g,
        texture(texUnit, coordB).b,
        texture(texUnit, coordG).a
    );
    return GlassFragment(color, dist, concaveFactor);
}

float adjustedTintStrength(float baseTintStrength, vec3 backgroundColor)
{
    float strength = clamp(baseTintStrength, 0.0, 1.0);

    const vec3 grayscaleWeights = vec3(0.299, 0.587, 0.114);
    float backgroundGray = dot(backgroundColor, grayscaleWeights);

    float finalScale = clamp(abs(backgroundGray - tintGray), 0.0, 1.0);
    float rangedScale = mix(autoTintAlphaRange.x, autoTintAlphaRange.y, finalScale);

    float localStrength = strength * rangedScale;
    float useLocal = step(0.5, float(autoTintAlpha)) * step(0.001, strength);

    return mix(strength, localStrength, useLocal);
}

vec4 glass(vec4 sum, vec4 cornerRadius)
{
    vec2 halfBlurSize = blurSize * 0.5;
    float minHalfSize = min(halfBlurSize.x, halfBlurSize.y);

    vec2 position = uv * blurSize - halfBlurSize.xy;
    float dist = roundedRectangleDist(position, halfBlurSize, cornerRadius);

    // Let the sub-pixel antialias band outside the shape sample the glass too;
    // the final onscreen pass applies the analytic coverage mask.  Staying
    // inside dist <= 0 lost the outer half of the coverage ramp (jaggies).
    if (dist >= 0.75) {
        return sum;
    }

    float minEsp = max(0.1, min(edgeSizePixels, minHalfSize * 0.9));
    float edgeFactor = 1.0 - clamp(abs(dist) / minEsp, 0.0, 1.0);
    float refractionExponent = clamp(refractionNormalPow, 1.0, 16.0);
    float refractionBase = clamp(smoothstep(0.0, 1.0, edgeFactor), 0.0, 1.0);
    float concaveFactor = 1.0 - sqrt(clamp(1.0 - pow(refractionBase, refractionExponent), 0.0, 1.0));

    float edgeDist = min(dist, 0.0);
    GlassFragment s;
    if (refractionStrength > 0.0) {
        vec4 r = clamp(cornerRadius * 2.0, min(64.0, minHalfSize), min(128.0, minHalfSize));
        s = physicallyBasedRefraction == 0
            ? glassRefraction(position, halfBlurSize, r, edgeDist, concaveFactor)
            : snellsRefraction(position, halfBlurSize, r, minHalfSize, edgeDist, concaveFactor);
    } else {
        s = GlassFragment(sum, edgeDist, concaveFactor);
    }

    vec3 rgb = s.concaveFactor < 1.0 ? glassGlow(position, s) : s.color.rgb;
    vec3 untinted = rgb;
    s.color.rgb = mix(rgb, tintColor, adjustedTintStrength(tintStrength, rgb));
    vec3 final = glassOutline(position, s, untinted);
    // The final onscreen pass clips to the rounded box with analytic SDF coverage;
    // doing a second alpha mask here was dead work inside dist <= 0 and doubled the
    // alpha transition on the edge.
    return vec4(final, 1.0);
}
