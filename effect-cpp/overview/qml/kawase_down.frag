#version 440
// The downsample pass of KWin's blur (plugins/blur/shaders/downsample.frag, dual Kawase), as a Qt Quick shader.
// The first pass converts the wallpaper from the QML scene's sRGB into the output's blending color space, the space
// KWin's Glass effect blurs and tints in (on HDR outputs this is wide gamut).
// kawase_down.frag.qsb is built from it: qsb --qt6 --qsbversion 64 -o kawase_down.frag.qsb kawase_down.frag

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float offset;
    float saturationCompensation;
    float convertToBlend;
    float glassKernel;
    vec4 toBlend0;
    vec4 toBlend1;
    vec4 toBlend2;
    vec4 toBlend3;
    float srcOffset;
    float srcScale;
    float dstOffset;
    float dstScale;
    float maxWhite;
    // half a pixel of the texture read, 0..1
    vec2 halfpixel;
};

layout(binding = 1) uniform sampler2D src;

vec4 sampleSrc(vec2 uv)
{
    vec4 c = texture(src, uv);
    if (convertToBlend > 0.5 && c.a > 0.0001) {
        vec3 rgb = c.rgb / c.a;
        vec3 nits = pow(max(rgb, vec3(0.0)), vec3(2.2)) * srcScale + srcOffset;
        vec4 v = vec4(nits, 1.0);
        nits = vec3(dot(toBlend0, v), dot(toBlend1, v), dot(toBlend2, v));
        nits = clamp(nits, vec3(0.0), vec3(maxWhite));
        rgb = pow(max((nits - dstOffset) / max(dstScale, 1e-5), vec3(0.0)), vec3(1.0 / 2.2));
        c = vec4(rgb * c.a, c.a);
    }
    return c;
}

void main()
{
    vec2 uv = qt_TexCoord0;
    if (glassKernel > 0.5) {
        // kwin-effects-glass downsample.glsl
        vec4 sum = sampleSrc(uv) * 4.0;
        sum += sampleSrc(uv + vec2(-halfpixel.x * 2.0, 0.0) * offset);
        sum += sampleSrc(uv + vec2(-halfpixel.x, halfpixel.y) * offset) * 2.0;
        sum += sampleSrc(uv + vec2(0.0, halfpixel.y * 2.0) * offset);
        sum += sampleSrc(uv + vec2(halfpixel.x, halfpixel.y) * offset) * 2.0;
        sum += sampleSrc(uv + vec2(halfpixel.x * 2.0, 0.0) * offset);
        sum += sampleSrc(uv + vec2(halfpixel.x, -halfpixel.y) * offset) * 2.0;
        sum += sampleSrc(uv + vec2(0.0, -halfpixel.y * 2.0) * offset);
        sum += sampleSrc(uv + vec2(-halfpixel.x, -halfpixel.y) * offset) * 2.0;
        fragColor = sum / 16.0;
        return;
    }
    vec4 sum = sampleSrc(uv) * 4.0;
    sum += sampleSrc(uv - halfpixel.xy * offset);
    sum += sampleSrc(uv + halfpixel.xy * offset);
    sum += sampleSrc(uv + vec2(halfpixel.x, -halfpixel.y) * offset);
    sum += sampleSrc(uv - vec2(halfpixel.x, -halfpixel.y) * offset);
    fragColor = sum / 8.0;
}
