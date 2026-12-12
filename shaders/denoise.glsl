// What the two passes of the bounce light's denoiser share (after SVGF, Schied et al. 2017). They run at the traced
// light's half resolution with the post effects' inputs and values (fx.glsl); the full size depth is one of the inputs.

float brightness(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// The full size pixel a half resolution pixel's light was traced at (as in rtgi.frag), as a place on the screen.
vec2 tracedAt(vec2 halfPixel, vec2 full) { return (floor(halfPixel / floor(full * 0.5) * full) + 0.5) / full; }

// The surface's normal from the depth around the point (view space, facing the eye), as rtgi.frag finds it; `slope`: how
// much the depth changes from one full size pixel to the next on that surface.
vec3 normalFromDepth(sampler2D depthMap, vec2 uv, vec3 p, out float slope) {
    const vec2 texel = 1.0 / vec2(textureSize(depthMap, 0));
    const vec3 right = viewAt(uv + vec2(texel.x, 0.0), textureLod(depthMap, uv + vec2(texel.x, 0.0), 0.0).r) - p;
    const vec3 left = p - viewAt(uv - vec2(texel.x, 0.0), textureLod(depthMap, uv - vec2(texel.x, 0.0), 0.0).r);
    const vec3 up = viewAt(uv + vec2(0.0, texel.y), textureLod(depthMap, uv + vec2(0.0, texel.y), 0.0).r) - p;
    const vec3 down = p - viewAt(uv - vec2(0.0, texel.y), textureLod(depthMap, uv - vec2(0.0, texel.y), 0.0).r);
    const vec3 across = abs(right.z) < abs(left.z) ? right : left, along = abs(up.z) < abs(down.z) ? up : down;
    slope = max(abs(across.z), abs(along.z));
    vec3 n = normalize(cross(across, along));
    const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    return dot(n, toEye) < 0.0 ? -n : n;
}
