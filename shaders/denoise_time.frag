#version 450
// The bounce light's denoiser, over time (half resolution): each point is looked for where it was in the view's previous
// frame, and this frame's traced light is added to the light kept there. A point that was not there (it was hidden,
// off the screen, or something else is there now: another depth or facing) starts again from this frame.
// inputs: 0 the traced light (a: the share of the sky's bright parts in sight), 1 depth (full size), 2 the light kept,
// 3 its moments, 4 its surfaces. p[0..3]: the previous frame's projection * view (columns); p[4]: the row of its view
// that gives the depth; p[5].x: 1 when the history holds the view's previous frame.
// Out: 0 the light kept (the traced light's average over the last frames), 1 its moments (mean brightness, mean square
// brightness, frames averaged; w: how grainy the light kept is, the variance of the traced brightness less as more frames
// are averaged), 2 the surface (world normal, depth; a normal of 0: none).
#include "fx.glsl"
#include "denoise.glsl"
layout(location = 1) out vec4 oMoments;
layout(location = 2) out vec4 oSurface;

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy), size = textureSize(inputs[0], 0);
    vec4 now = texelFetch(inputs[0], pixel, 0);
    if (any(isnan(now)) || any(isinf(now))) now = vec4(0.0, 0.0, 0.0, 1.0);
    const vec2 full = vec2(textureSize(inputs[1], 0)), uv = tracedAt(gl_FragCoord.xy, full);
    const float depth = textureLod(inputs[1], uv, 0.0).r;
    if (depth >= 0.999999) { oColor = now; oMoments = vec4(0.0); oSurface = vec4(0.0); return; }
    const vec3 p = viewAt(uv, depth);
    float slope;
    const vec3 n = normalFromDepth(inputs[1], uv, p, slope), world = (scene.inverseView * vec4(p, 1.0)).xyz, wn = toWorld(n);
    if (any(isnan(wn))) { oColor = now; oMoments = vec4(0.0); oSurface = vec4(0.0); return; }   // (no surface to tell)
    oSurface = vec4(wn, min(-p.z, 60000.0));   // (kept in half floats)
    const float bright = brightness(now.rgb);
    // the previous frame: the four pixels around where the point was, each counting only when the same surface was there
    vec4 kept = vec4(0.0), moments = vec4(0.0);
    float found = 0.0;
    if (fx.p[5].x > 0.5) {
        const vec4 clip = mat4(fx.p[0], fx.p[1], fx.p[2], fx.p[3]) * vec4(world, 1.0);
        if (clip.w > 0.0) {
            const vec2 at = (clip.xy / clip.w * 0.5 + 0.5) * vec2(size) - 0.5;
            const float was = min(-dot(fx.p[4], vec4(world, 1.0)), 60000.0);
            // its depth may differ by as much as the surface slopes over the pixels between, and a little for the half floats
            const float leeway = 0.01 * abs(was) + 6.0 * slope;
            const ivec2 base = ivec2(floor(at));
            const vec2 f = at - vec2(base);
            for (int k = 0; k < 4; ++k) {
                const ivec2 q = base + ivec2(k & 1, k >> 1);
                if (q.x < 0 || q.y < 0 || q.x >= size.x || q.y >= size.y) continue;
                const vec4 there = texelFetch(inputs[4], q, 0);
                if (dot(there.xyz, there.xyz) < 0.5 || abs(there.w - was) > leeway || dot(there.xyz, wn) < 0.9) continue;
                const float w = ((k & 1) != 0 ? f.x : 1.0 - f.x) * ((k >> 1) != 0 ? f.y : 1.0 - f.y);
                kept += texelFetch(inputs[2], q, 0) * w;
                moments += texelFetch(inputs[3], q, 0) * w;
                found += w;
            }
        }
    }
    if (found > 0.01) { kept /= found; moments /= found; }
    if (found <= 0.01 || any(isnan(kept)) || any(isnan(moments))) found = 0.0;
    // the newest frame counts for 1 / frames, and never less than a tenth (a fifth for the moments): light that changes
    // (a light or an object moved) is followed within a few frames
    const float frames = found > 0.0 ? min(moments.z + 1.0, 32.0) : 1.0;
    oColor = found > 0.0 ? mix(kept, now, max(1.0 / frames, 0.1)) : now;
    const vec2 m = found > 0.0 ? mix(moments.xy, vec2(bright, bright * bright), max(1.0 / frames, 0.2)) : vec2(bright, bright * bright);
    float variance = max(m.y - m.x * m.x, 0.0);
    if (frames < 4.0) {   // too few frames to tell: the spread of the neighbours on the same surface instead
        vec2 near = vec2(0.0);
        float count = 0.0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const ivec2 q = pixel + ivec2(x, y);
                if (q.x < 0 || q.y < 0 || q.x >= size.x || q.y >= size.y) continue;
                const vec2 qv = tracedAt(vec2(q) + 0.5, full);
                const float qd = textureLod(inputs[1], qv, 0.0).r;
                if (qd >= 0.999999 || abs(viewAt(qv, qd).z - p.z) > 0.05 * abs(p.z) + 4.0 * slope) continue;
                const float b = brightness(texelFetch(inputs[0], q, 0).rgb);
                near += vec2(b, b * b);
                count += 1.0;
            }
        near /= max(count, 1.0);
        variance = max(near.y - near.x * near.x, variance);
    }
    // (an average of n frames: a share 1 / n of the variance; with the newest at a tenth, never below about a nineteenth)
    oMoments = vec4(m, frames, variance * max(1.0 / frames, 0.0526));
}
