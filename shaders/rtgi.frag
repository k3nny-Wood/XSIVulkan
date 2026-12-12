#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require
// Bounce light, at half resolution: the light arriving over the hemisphere above each point, traced.
#include "scene.glsl"
#include "rt.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(location = 0) out vec4 oColor;
vec3 at(vec2 uv) { return viewAt(uv, textureLod(depthMap, uv, 0.0).r); }
void main() {
    // The point is placed at the middle of the full size pixel its depth is read from: between two pixels the depth would
    // belong to a neighbour, putting the point above or below a sloping surface, in bands.
    const vec2 size = vec2(textureSize(depthMap, 0)), texel = 1.0 / size, uv = (floor(gl_FragCoord.xy / floor(size * 0.5) * size) + 0.5) * texel;
    const float depth = textureLod(depthMap, uv, 0.0).r;
    const bool bouncing = scene.trace.x > 0.5;
    if (depth >= 0.999999) { oColor = vec4(bouncing ? skyAlong(vec3(0.0, 1.0, 0.0), 1.0) : vec3(0.0), 1.0); return; }
    const vec3 p = viewAt(uv, depth);
    const vec3 right = at(uv + vec2(texel.x, 0.0)) - p, left = p - at(uv - vec2(texel.x, 0.0));
    const vec3 up = at(uv + vec2(0.0, texel.y)) - p, down = p - at(uv - vec2(0.0, texel.y));
    vec3 n = normalize(cross(abs(right.z) < abs(left.z) ? right : left, abs(up.z) < abs(down.z) ? up : down));
    const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    if (dot(n, toEye) < 0.0) n = -n;
    // The rays start a little above the surface, as far as the position read from the depth may be off. That grows with the
    // distance from the eye; going by the scene's size alone it lifted them over everything small in a large scene.
    const float lift = scene.info.w > 0.5 ? scene.sizes.x * 0.003 : min(scene.sizes.x * 0.003, max(length(p) * 0.0015, scene.sizes.x * 2e-5));
    const vec3 wn = toWorld(n), from = (scene.inverseView * vec4(p, 1.0)).xyz + wn * lift;
    const int rays = max(int(scene.trace.z), 1);
    // (denoised, the rays turn from frame to frame even while the view moves, so that the frames averaged differ)
    const float turn = fract(noise(gl_FragCoord.xy) + scene.denoise.y);
    // The share of the sky's bright parts that is in sight: a shadow ray towards each light made of them, aimed at a
    // different place within it from pixel to pixel (the filter after this pass evens that out).
    float share = 1.0;
    const int lamps = int(scene.skyInfo.x);
    if (lamps > 0) {
        float all = 0.0, open = 0.0;
        for (int i = 0; i < lamps; ++i) {
            vec3 direction = unturned(scene.skyLamps[2 * i].xyz);
            const float w = max(dot(wn, direction), 0.0) * dot(scene.skyLamps[2 * i + 1].rgb, vec3(0.2126, 0.7152, 0.0722));
            if (w <= 0.0) continue;
            const float f = sqrt(fract(turn * 7.31 + float(i) * 0.618034)), a = float(i) * 2.399963 + turn * 6.2831853;
            const vec3 across = normalize(cross(abs(direction.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), direction)), down = cross(direction, across);
            const vec3 aimed = normalize(direction + (across * cos(a) + down * sin(a)) * (scene.skyLamps[2 * i].w * f));
            if (dot(wn, aimed) > 0.0) direction = aimed;
            all += w;
            if (!blocked(from, direction, 1e30)) open += w;
        }
        if (all > 0.0) share = open / all;
    }
    if (!bouncing) { oColor = vec4(0.0, 0.0, 0.0, share); return; }
    // The sky's light is not added up ray by ray: a few rays cannot measure a small bright lamp or sun. Its whole
    // amount is known (the irradiance), and the rays tell which share of it is in sight, going by a blurred sky.
    // (With lights made of the bright parts, this is about the rest of the sky.)
    const bool environment = scene.environment.x > 0.5;
    vec3 sum = vec3(0.0), skySeen = vec3(0.0), skyAll = vec3(0.0);
    for (int i = 0; i < rays; ++i) {
        const vec3 direction = spread(wn, i, rays, turn);
        const vec3 arriving = radianceAlong(from, direction, 0.75);
        if (environment) {
            vec3 sky = metSky ? arriving : skyAlong(direction, 0.75);
            if (lamps > 0) sky *= min(1.0, scene.skyInfo.y * scene.environment.y / max(dot(sky, vec3(0.2126, 0.7152, 0.0722)), 1e-6));
            skyAll += sky;
            if (metSky) { skySeen += sky; continue; }
        }
        sum += min(arriving, vec3(8.0));   // clamped: one bright spot must not speckle
    }
    vec3 light = sum / float(rays);
    if (environment) light += restIrradiance(n) * (skySeen / max(skyAll, vec3(1e-6)));
    oColor = vec4(light * scene.trace2.x, share);
}
