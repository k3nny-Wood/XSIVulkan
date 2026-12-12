// The dither before the picture is rounded to the steps of the image the host takes (specialization constants: a step of its format for
// the colour and for the alpha, 0: none; see kHandoffFormats). A triangular noise of one step either way, fixed to the pixel so that a
// still picture stays still: a slow gradient (a dark ramp, an HDR sky) shows an even fine grain instead of bands, and its average is
// the colour before rounding. The alpha (the coverage the host blends by) only inside 0..1 and only where it would not round to 0,
// so what the host's picture keeps entirely and where the picture covers it whole stay as they were.
layout(constant_id = 0) const float kDitherColour = 0.0;
layout(constant_id = 1) const float kDitherAlpha = 0.0;
uvec4 ditherHash(uvec4 v) {   // Jarzynski and Olano's pcg4d
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    return v;
}
vec4 dithered(vec4 c) {
    if (kDitherColour <= 0.0) return c;
    const uvec2 p = uvec2(gl_FragCoord.xy);
    const vec4 n = vec4(ditherHash(uvec4(p, 0u, 1u)) >> 8u) / 16777216.0 + vec4(ditherHash(uvec4(p, 2u, 3u)) >> 8u) / 16777216.0 - 1.0;   // -1..1, most often near 0
    c.rgb = clamp(c.rgb + n.rgb * kDitherColour, 0.0, 1.0);
    if (kDitherAlpha > 0.0 && c.a >= 0.5 * kDitherAlpha && c.a < 1.0) c.a = clamp(c.a + n.a * kDitherAlpha, kDitherAlpha, 1.0);
    return c;
}
