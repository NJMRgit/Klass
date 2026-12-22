#version 440
// Converts a QML layer rendered in the scene's sRGB encoding into the output's blending color space (the space KWin's
// scene and effects paint in on HDR / wide-gamut outputs). The overview view's surface is declared as that blending space,
// so ordinary QML content goes through this once while the tile shader already computes directly in blend space.
// dst.frag.qsb is built from it: qsb --qt6 --qsbversion 64 -o dst.frag.qsb dst.frag

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 toBlend0;
    vec4 toBlend1;
    vec4 toBlend2;
    vec4 toBlend3;
    float srcOffset;
    float srcScale;
    float dstOffset;
    float dstScale;
    float maxWhite;
};

layout(binding = 1) uniform sampler2D source;

vec3 applyColorRows(vec4 r0, vec4 r1, vec4 r2, vec3 x)
{
    vec4 v = vec4(x, 1.0);
    return vec3(dot(r0, v), dot(r1, v), dot(r2, v));
}

void main()
{
    vec4 c = texture(source, qt_TexCoord0);
    if (c.a > 0.0001) {
        vec3 rgb = c.rgb / c.a;
        vec3 nits = pow(max(rgb, vec3(0.0)), vec3(2.2)) * srcScale + srcOffset;
        nits = applyColorRows(toBlend0, toBlend1, toBlend2, nits);
        nits = clamp(nits, vec3(0.0), vec3(maxWhite));
        rgb = pow(max((nits - dstOffset) / max(dstScale, 1e-5), vec3(0.0)), vec3(1.0 / 2.2));
        c = vec4(rgb * c.a, c.a);
    }
    fragColor = c * qt_Opacity;
}
