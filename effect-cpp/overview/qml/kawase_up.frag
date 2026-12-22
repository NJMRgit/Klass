#version 440
// The upsample pass of KWin's blur (plugins/blur/shaders/upsample.frag, dual Kawase), as a Qt Quick shader.
// kawase_up.frag.qsb is built from it: qsb --qt6 --qsbversion 64 -o kawase_up.frag.qsb kawase_up.frag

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

void main()
{
    vec2 uv = qt_TexCoord0;
    vec4 sum;
    if (glassKernel > 0.5) {
        // kwin-effects-glass upsample.glsl (center tap included, /16)
        sum = texture(src, uv) * 4.0;
        sum += texture(src, uv + vec2(-halfpixel.x * 2.0, 0.0) * offset);
        sum += texture(src, uv + vec2(-halfpixel.x, halfpixel.y) * offset) * 2.0;
        sum += texture(src, uv + vec2(0.0, halfpixel.y * 2.0) * offset);
        sum += texture(src, uv + vec2(halfpixel.x, halfpixel.y) * offset) * 2.0;
        sum += texture(src, uv + vec2(halfpixel.x * 2.0, 0.0) * offset);
        sum += texture(src, uv + vec2(halfpixel.x, -halfpixel.y) * offset) * 2.0;
        sum += texture(src, uv + vec2(0.0, -halfpixel.y * 2.0) * offset);
        sum += texture(src, uv + vec2(-halfpixel.x, -halfpixel.y) * offset) * 2.0;
        sum /= 16.0;
    } else {
        sum = texture(src, uv + vec2(-halfpixel.x * 2.0, 0.0) * offset);
        sum += texture(src, uv + vec2(-halfpixel.x, halfpixel.y) * offset) * 2.0;
        sum += texture(src, uv + vec2(0.0, halfpixel.y * 2.0) * offset);
        sum += texture(src, uv + vec2(halfpixel.x, halfpixel.y) * offset) * 2.0;
        sum += texture(src, uv + vec2(halfpixel.x * 2.0, 0.0) * offset);
        sum += texture(src, uv + vec2(halfpixel.x, -halfpixel.y) * offset) * 2.0;
        sum += texture(src, uv + vec2(0.0, -halfpixel.y * 2.0) * offset);
        sum += texture(src, uv + vec2(-halfpixel.x, -halfpixel.y) * offset) * 2.0;
        sum /= 12.0;
    }
    // kwin-effects-glass upsample.glsl: keep saturated colors vivid after the blur
    if (saturationCompensation > 1.001) {
        float luma = dot(sum.rgb, vec3(0.2126, 0.7152, 0.0722));
        float lumaWeight = smoothstep(0.04, 0.25, luma);
        float effectiveBoost = mix(1.0, saturationCompensation, lumaWeight);
        sum.rgb = mix(vec3(luma), sum.rgb, effectiveBoost);
    }
    fragColor = sum;
}
