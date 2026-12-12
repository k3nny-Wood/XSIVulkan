#version 450
// Temporal anti-aliasing: a frame of a moving view (shifted by a part of a pixel, a different part each frame) blended into the view's
// average, which is first moved to where it is seen now (by the depth of what this pixel shows and the matrix of the frame the average
// was made in) and kept within the colours this frame has around the pixel. As in the refinement (fx_accumulate.frag), light and colours
// shown as they are stay apart, each times its coverage; fx_resolve.frag makes the picture of them.
// inputs: 0 the frame, 1 and 2 the average (light, shown; filtered), 3 the frame's depth, 4 the depth beside the average.
// p0..p3: this frame's view space -> the average's clip space, shifted as this frame is; p4: size, this frame's share (1: the average is
// not used), 1 when the depth beside the average is there.
#include "fx.glsl"
layout(location = 1) out vec4 oShown;
layout(location = 2) out float oDepth;

// a pixel of the frame as its two layers, each times its coverage
void layers(ivec2 p, out vec4 light, out vec4 shown) {
    const vec4 now = texelFetch(inputs[0], p, 0);
    const bool plain = now.a > 1.5;
    const float cover = clamp(plain ? now.a - 2.0 : now.a, 0.0, 1.0);
    vec4 value = vec4(max(now.rgb, vec3(0.0)) * cover, cover);
    if (any(isnan(value)) || any(isinf(value))) value = vec4(0.0);
    light = plain ? vec4(0.0) : value;
    shown = plain ? value : vec4(0.0);
}

// light squeezed into 0..1 and back, so that a few very bright pixels do not decide the blend
vec4 squeezed(vec4 v) { const vec3 c = v.rgb / max(v.a, 1e-4); return vec4(c / (1.0 + max(c.r, max(c.g, c.b))) * v.a, v.a); }
vec4 unsqueezed(vec4 v) { const vec3 c = v.rgb / max(v.a, 1e-4); return vec4(c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-3) * v.a, v.a); }

// brightness and two colour differences: the box below fits a picture's colours more closely in them than in red, green and blue
vec4 toYCoCg(vec4 v) { return vec4(dot(v.rgb, vec3(0.25, 0.5, 0.25)), dot(v.rgb, vec3(0.5, 0.0, -0.5)), dot(v.rgb, vec3(-0.25, 0.5, -0.25)), v.a); }
vec4 fromYCoCg(vec4 v) { return vec4(v.x + v.y - v.z, v.x + v.z, v.x - v.y - v.z, v.a); }

// the average moved toward the middle of the box until it is inside (a clamp of each channel on its own would change its hue)
vec4 clipped(vec4 v, vec4 low, vec4 high) {
    const vec4 middle = 0.5 * (low + high), half_ = max(0.5 * (high - low), vec4(1e-5));
    const vec4 d = abs(v - middle) / half_;
    const float most = max(max(d.x, d.y), max(d.z, d.w));
    return most > 1.0 ? middle + (v - middle) / most : v;
}

// the average at uv, kept sharp: Catmull-Rom from five bilinear taps (the four corners left out)
vec4 averageAt(int which, vec2 uv, vec2 size) {
    const vec2 at_ = uv * size, centre = floor(at_ - 0.5) + 0.5, f = at_ - centre;
    const vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    const vec2 w12 = w1 + w2, t0 = (centre - 1.0) / size, t3 = (centre + 2.0) / size, t12 = (centre + w2 / w12) / size;
    const vec4 sum = textureLod(inputs[which], vec2(t12.x, t0.y), 0.0) * (w12.x * w0.y) + textureLod(inputs[which], vec2(t0.x, t12.y), 0.0) * (w0.x * w12.y) +
                     textureLod(inputs[which], t12, 0.0) * (w12.x * w12.y) +
                     textureLod(inputs[which], vec2(t3.x, t12.y), 0.0) * (w3.x * w12.y) + textureLod(inputs[which], vec2(t12.x, t3.y), 0.0) * (w12.x * w3.y);
    const float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / weight, vec4(0.0));
}

float distanceAt(float depth) { return -viewAt(vec2(0.5), depth).z; }   // (the same anywhere on the screen)

void main() {
    const vec2 size = fx.p[4].xy, uv = gl_FragCoord.xy / size;
    const ivec2 pixel = ivec2(gl_FragCoord.xy), last = ivec2(size) - 1;
    const mat4 then = mat4(fx.p[0], fx.p[1], fx.p[2], fx.p[3]);
    // this frame around the pixel: the box the average has to stay in (its colours' spread, within their extremes), and the nearest
    // surface, whose movement the pixel takes (an edge moving over what is behind it carries its own history along)
    vec4 own[2], low[2], high[2], sum[2], squares[2];
    for (int k = 0; k < 2; ++k) { low[k] = vec4(1e9); high[k] = vec4(-1e9); sum[k] = squares[k] = vec4(0.0); }
    float nearest = 2.0;
    ivec2 front = pixel;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            const ivec2 q = clamp(pixel + ivec2(x, y), ivec2(0), last);
            vec4 light, shown;
            layers(q, light, shown);
            if (x == 0 && y == 0) { own[0] = light; own[1] = shown; }
            const vec4 v[2] = vec4[2](toYCoCg(squeezed(light)), toYCoCg(shown));
            for (int k = 0; k < 2; ++k) { low[k] = min(low[k], v[k]); high[k] = max(high[k], v[k]); sum[k] += v[k]; squares[k] += v[k] * v[k]; }
            const float d = texelFetch(inputs[3], q, 0).r;
            if (d < nearest) { nearest = d; front = q; }
        }
    for (int k = 0; k < 2; ++k) {
        const vec4 mean = sum[k] / 9.0, spread = sqrt(max(squares[k] / 9.0 - mean * mean, vec4(0.0)));
        low[k] = max(low[k], mean - 1.25 * spread);
        high[k] = min(high[k], mean + 1.25 * spread);
    }
    oDepth = texelFetch(inputs[3], pixel, 0).r;
    oColor = own[0];
    oShown = own[1];
    const float share = fx.p[4].z;
    if (share >= 1.0) return;
    // where the nearest surface was in the average's frame, and so where this pixel's history is
    const vec2 frontUv = (vec2(front) + 0.5) / size;
    const vec4 c = then * vec4(viewAt(frontUv, nearest), 1.0);
    if (c.w <= 1e-6) return;   // behind the eye then
    const vec2 was = uv + (c.xy / c.w * 0.5 + 0.5 - frontUv);
    if (any(lessThan(was, vec2(0.0))) || any(greaterThan(was, vec2(1.0)))) return;   // off the screen then: nothing to carry on from
    if (fx.p[4].w > 0.5) {   // hidden then: the average there is of what was in front of it. Even the farthest of the four depths
        const ivec2 corner = ivec2(floor(was * size - 0.5));   // around the place has to be clearly nearer (one of them may be its own edge)
        float farthest = 0.0;
        for (int k = 0; k < 4; ++k) farthest = max(farthest, texelFetch(inputs[4], clamp(corner + ivec2(k & 1, k >> 1), ivec2(0), last), 0).r);
        const float expected = distanceAt(clamp(c.z / c.w * 0.5 + 0.5, 0.0, 1.0)), stored = distanceAt(farthest);
        if (expected - stored > 0.02 * (abs(expected) + scene.sizes.x)) return;
    }
    const vec4 average[2] = vec4[2](toYCoCg(squeezed(averageAt(1, was, size))), toYCoCg(averageAt(2, was, size)));
    const vec4 now[2] = vec4[2](toYCoCg(squeezed(own[0])), toYCoCg(own[1]));
    vec4 blended[2];
    for (int k = 0; k < 2; ++k) blended[k] = fromYCoCg(mix(clipped(average[k], low[k], high[k]), now[k], share));
    oColor = max(unsqueezed(blended[0]), vec4(0.0));
    oShown = max(blended[1], vec4(0.0));
}
