#include "shapecorners_shadows.glsl"

bool is_within(float point, float a, float b) { return (point >= min(a, b) && point <= max(a, b)); }
bool is_within(vec2 point, vec2 corner_a, vec2 corner_b)
{
    return is_within(point.x, corner_a.x, corner_b.x) && is_within(point.y, corner_a.y, corner_b.y);
}

/*
 *  \brief Distance from a point to a corner center, as a circular arc or a squircle curve.
 *  \param point: The XY point being shaded.
 *  \param center: The XY center of the corner roundness.
 *  \param radius: The corner radius in pixels.
 *  \return A field whose value equals `radius` on the corner boundary.
 */
float shape_distance(vec2 point, vec2 center, float radius)
{
    if (!useSquircleShape) {
        return distance(point, center);
    }

    // Pure circle/superellipse blend: on a straight edge the offset is axis-aligned, so this
    // equals distance(point, center) and leaves the edge undistorted; only the corners curve.
    float dist = squircle_distance(point, center);

    // Renormalize to ~unit gradient so the outline and antialiasing bands keep a uniform
    // width at the corners, where the raw superellipse gradient would otherwise dip below 1.
    float grad = squircle_gradient(point, center);
    return radius + (dist - radius) / max(grad, 1e-4);
}

/*
 *  \brief Linear gradient color sampled along an axis across the window frame.
 *  \param c1: The color at the start of the gradient.
 *  \param c2: The color at the end of the gradient. When equal to c1 this returns a solid color.
 *  \param angleDeg: The gradient direction in degrees. 0 = left->right, 90 = top->bottom.
 *  \param coord0: The XY pixel being shaded, in window-frame pixels (see tex_to_pixel).
 *  \return The interpolated RGBA color at that pixel.
 */
vec4 gradientColor(vec4 c1, vec4 c2, float angleDeg, vec2 coord0)
{
    vec2  dir = vec2(cos(radians(angleDeg)), sin(radians(angleDeg)));
    float t   = dot(coord0 / windowSize - 0.5, dir) + 0.5;
    return mix(c1, c2, clamp(t, 0.0, 1.0));
}

/*
 *  \brief This function is used to choose the pixel color based on its distance to the center input.
 *  \param coord0: The XY point
 *  \param tex: The RGBA color of the pixel in XY
 *  \param start: The reference XY point to determine the center of the corner roundness.
 *  \param angle: The angle in radians to move away from the start point to determine the center of the corner roundness.
 *  \param is_corner: Boolean to know if its a corner or an edge
 *  \param coord_shadowColor: The RGBA color of the shadow of the pixel behind the window.
 *  \return The RGBA color to be used instead of tex input.
 */
vec4 shapeCorner(vec2 coord0, vec4 tex, vec2 start, float angle, vec4 coord_shadowColor)
{
    // Resolve each outline's gradient once; the logic below then treats them as solid colors.
    // When an outline is not a gradient its two stops are equal, so these collapse to plain solids.
    vec4 outlineColor       = gradientColor(outlineColor1, outlineColor2, outlineAngle, coord0);
    vec4 secondOutlineColor = gradientColor(secondOutlineColor1, secondOutlineColor2, secondOutlineAngle, coord0);
    vec4 outerOutlineColor  = gradientColor(outerOutlineColor1, outerOutlineColor2, outerOutlineAngle, coord0);

    vec2  angle_vector     = vec2(cos(angle), sin(angle));
    bool  isStraight       = abs(angle_vector.x) < 0.1 || abs(angle_vector.y) < 0.1;
    float corner_length    = isStraight ? 1.0 : sqrt(2.0);
    vec2  roundness_center = start + radius * angle_vector * corner_length;

    // Distance field whose value equals `radius` on the window's outer edge, is smaller
    // inside the frame (outline bands) and larger outside it (outer outline/shadow).
    float distance_from_center;
    if (isStraight) {
        float local_distance = abs(angle_vector.x) > abs(angle_vector.y)
                ? (angle_vector.x >= 0.0 ? 1.0 : -1.0) * (coord0.x - start.x)
                : (angle_vector.y >= 0.0 ? 1.0 : -1.0) * (coord0.y - start.y);
        distance_from_center = radius - local_distance;
    } else {
        vec2 local = vec2((angle_vector.x >= 0.0 ? 1.0 : -1.0) * (coord0.x - start.x),
                          (angle_vector.y >= 0.0 ? 1.0 : -1.0) * (coord0.y - start.y));
        if (local.x < radius && local.y < radius) {
            distance_from_center = shape_distance(coord0, roundness_center, radius);
        } else {
            // Beyond the rounded corner arc the nearest boundary is the adjacent straight edge.
            distance_from_center = radius - min(local.x, local.y);
        }
    }

    vec4 outlineOverlay       = vec4(mix(tex.rgb, outlineColor.rgb, outlineColor.a), 1.0);
    vec4 secondOutlineOverlay = vec4(mix(tex.rgb, secondOutlineColor.rgb, secondOutlineColor.a), 1.0);
    vec4 outerOutlineOverlay  = mix(coord_shadowColor, outerOutlineColor, outerOutlineColor.a);

    // Resolve the window edge and outer outline before any inner outline band, so inner
    // outlines never paint outside the rounded frame or into the shadow.
    if (distance_from_center > radius - 0.5) {
        vec4 innerColor;
        if (hasPrimaryOutline()) {
            innerColor = outlineOverlay;
        } else if (hasSecondOutline()) {
            innerColor = secondOutlineOverlay;
        } else {
            innerColor = tex;
        }

        if (hasOuterOutline()) {
            if (distance_from_center > radius + outerOutlineThickness - 0.5) {
                // antialiasing for the outer outline to shadow
                float antialiasing =
                        clamp(distance_from_center - radius - outerOutlineThickness + 0.5, 0.0, 1.0);
                return mix(outerOutlineOverlay, coord_shadowColor, antialiasing);
            }
            // antialiasing for the outer outline to the window edge / inner outline
            float antialiasing = clamp(distance_from_center - radius + 0.5, 0.0, 1.0);
            return mix(innerColor, outerOutlineOverlay, antialiasing);
        }

        // antialiasing from the window edge / inner outline to the shadow
        float antialiasing = clamp(distance_from_center - radius + 0.5, 0.0, 1.0);
        return mix(innerColor, coord_shadowColor, antialiasing);
    }

    if (hasPrimaryOutline() && distance_from_center > radius - outlineThickness - 0.5) {
        // from the window (or second outline) to the primary outline
        float antialiasing = clamp(distance_from_center - radius + outlineThickness + 0.5, 0.0, 1.0);
        vec4  innerColor   = hasSecondOutline() ? secondOutlineOverlay : tex;
        return mix(innerColor, outlineOverlay, antialiasing);
    }

    if (hasSecondOutline() && distance_from_center > radius - outlineThickness - secondOutlineThickness - 0.5) {
        // from the window to the second outline
        float antialiasing =
                clamp(distance_from_center - radius + outlineThickness + secondOutlineThickness + 0.5, 0.0, 1.0);
        return mix(tex, secondOutlineOverlay, antialiasing);
    }

    // if other conditions don't apply, just don't draw an outline, from the window to the shadow
    float antialiasing = clamp(radius - distance_from_center + 0.5, 0.0, 1.0);
    return mix(coord_shadowColor, tex, antialiasing);
}

vec4 run(vec2 texcoord0, vec4 tex)
{
    float r = max(max(radius, outlineThickness + secondOutlineThickness), outerOutlineThickness);

    /* Since `texcoord0` is ranging from {0.0, 0.0} to {1.0, 1.0} is not pixel intuitive,
     * I am changing the range to become from {0.0, 0.0} to {width, height}
     * in a way that {0,0} is the top-left of the window and not its shadow.
     * This means areas with negative numbers and areas beyond windowSize is considered part of the shadow. */
    vec2 coord0 = tex_to_pixel(texcoord0);
    bool insideFrame = coord0.x >= 0.0 && coord0.x < windowSize.x && coord0.y >= 0.0 && coord0.y < windowSize.y;
    // Transparent client pixels outside the frame carry no content, but shadows and outer
    // outlines still need to be drawn there. Inside the frame they still need the rounded edge.
    if (tex.a == 0.0 && !insideFrame && !isDrawingShadows() && !hasOuterOutline()) {
        return tex;
    }

    vec4 coord_shadowColor = getShadow(coord0, r, tex);

    // Distance to each straight edge; negative values lie outside the frame.
    float left   = coord0.x;
    float right  = windowSize.x - coord0.x;
    float top    = coord0.y;
    float bottom = windowSize.y - coord0.y;

    /*
        Corners are only rounded inside the radius-sized corner squares. Thick outlines can
        reach further inward (and outward into the shadow), so straight edges use the nearest
        edge distance below instead of a thickness-sized corner square.

        TL  T   T   TR
        L   x   x   R
        L   x   x   R
        BL  B   B   BR
    */
    if (top < radius && left < radius) {
        return shapeCorner(coord0, tex, vec2(0.0, 0.0), radians(45.0), coord_shadowColor); // Section TL
    }
    if (top < radius && right < radius) {
        return shapeCorner(coord0, tex, vec2(windowSize.x, 0.0), radians(135.0), coord_shadowColor); // Section TR
    }
    if (bottom < radius && left < radius) {
        return shapeCorner(coord0, tex, vec2(0.0, windowSize.y), radians(315.0), coord_shadowColor); // Section BL
    }
    if (bottom < radius && right < radius) {
        return shapeCorner(coord0, tex, vec2(windowSize.x, windowSize.y), radians(225.0),
                           coord_shadowColor); // Section BR
    }

    // Straight edges: inner outlines reach `outlineThickness + secondOutlineThickness` inward
    // (plus 0.5 px for antialiasing); outer outlines and shadows lie outside the frame.
    float edge_distance = min(min(left, right), min(top, bottom));
    if (edge_distance < outlineThickness + secondOutlineThickness + 0.5) {
        if (top <= left && top <= right && top <= bottom) {
            return shapeCorner(coord0, tex, vec2(coord0.x, 0.0), radians(90.0), coord_shadowColor); // Section T
        }
        if (bottom <= left && bottom <= right && bottom <= top) {
            return shapeCorner(coord0, tex, vec2(coord0.x, windowSize.y), radians(270.0),
                               coord_shadowColor); // Section B
        }
        if (left <= right && left <= top && left <= bottom) {
            return shapeCorner(coord0, tex, vec2(0.0, coord0.y), radians(0.0), coord_shadowColor); // Section L
        }
        return shapeCorner(coord0, tex, vec2(windowSize.x, coord0.y), radians(180.0),
                           coord_shadowColor); // Section R
    }

    // For section x, the tex is not changing
    return tex;
}
