// Ray queries against the scene (after ISX's ray traced display): what is seen from a point along a direction.
// Needs scene.glsl, GL_EXT_ray_query, GL_EXT_buffer_reference(_uvec2), GL_EXT_scalar_block_layout, GL_EXT_nonuniform_qualifier.
layout(buffer_reference, scalar) readonly buffer Floats { float v[]; };
layout(buffer_reference, scalar) readonly buffer Indices { uint i[]; };
struct Surface {          // one drawn item, in the order of the instances (interop.cpp: GpuSurface)
    uvec2 vertices, indices;
    vec4 color;           // rgb; w: 0 constant, 1 Phong, 2 PBR
    uvec4 range;          // first index, texture slot; of the upper layer and of the mask (0: one layer)
    vec4 values;          // roughness, metallic, index of refraction, 1 for glass
    vec4 tile, tileB, tileMask;   // uv * xy + zw
};
layout(set = 2, binding = 0) uniform accelerationStructureEXT world;
layout(set = 2, binding = 1, std430) readonly buffer Surfaces { Surface surfaces[]; };
layout(set = 2, binding = 2) uniform sampler2D maps[256];

// a surface's picture (screen colours) where a ray met it
vec3 pictured(Surface s, vec2 uv, float level) {
    const vec3 below = textureLod(maps[nonuniformEXT(s.range.y)], uv * s.tile.xy + s.tile.zw, level).rgb;
    if (s.range.w == 0u) return below;
    const vec3 above = textureLod(maps[nonuniformEXT(s.range.z)], uv * s.tileB.xy + s.tileB.zw, level).rgb;
    const float where = textureLod(maps[nonuniformEXT(s.range.w)], uv * s.tileMask.xy + s.tileMask.zw, level).r;
    return toScreen(mix(toLinear(below), toLinear(above), where));
}

bool blocked(vec3 from, vec3 direction, float farthest) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, world, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT, 0x01, from, 0.0, direction, farthest);
    while (rayQueryProceedEXT(query)) {}
    return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

vec3 skyAlong(vec3 direction, float blur) {
    if (scene.environment.x < 0.5) return vec3(kAmbient);
    return textureLod(environmentMap, panoramaAt(turned(direction)), blur * scene.environment.w).rgb * scene.environment.y;
}

bool metSky;   // whether the last radianceAlong left the scene without meeting anything
float showLamps = 0.0;   // reflections: how much of the area lights a ray shows (lampShare)
// of the last radianceAlong, when it ended on a lit surface: where and from which direction, how much of its light
// comes back through the mirrors on the way, and what the lamps gave
bool metSurface;
vec3 metPoint, metDirection, metKept, metLamps;

// linear light arriving from `direction`: what the ray hits, lit by the scene's lights (with shadow rays), or the sky.
// Smooth metal sends the ray on, a few times, as a mirror does.
vec3 radianceAlong(vec3 from, vec3 direction, float skyBlur) {
    vec3 lamps_ = vec3(0.0), kept = vec3(1.0);
    metSurface = false;
    for (int bounce = 0; ; ++bounce) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, world, gl_RayFlagsOpaqueEXT, 0x01, from, 0.0, direction, 1e30);   // (glass: mask 2, unseen here)
    while (rayQueryProceedEXT(query)) {}
    const bool missed = rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT;
    metSky = missed && bounce == 0;
    if (showLamps > 0.0) {
        const float farthest = missed ? 1e30 : rayQueryGetIntersectionTEXT(query, true);
        lamps_ += kept * lampsAlong((scene.view * vec4(from, 1.0)).xyz, normalize(mat3(scene.view) * direction), farthest) * showLamps;
    }
    if (missed) return lamps_ + kept * min(skyAlong(direction, skyBlur), vec3(16.0));
    const Surface s = surfaces[rayQueryGetIntersectionInstanceCustomIndexEXT(query, true)];
    const uint first = s.range.x + 3u * uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true));
    const vec2 bary = rayQueryGetIntersectionBarycentricsEXT(query, true);
    const vec3 weight = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
    Floats vertices = Floats(s.vertices);
    Indices indices = Indices(s.indices);
    vec3 normal = vec3(0.0);
    vec2 uv = vec2(0.0);
    for (int k = 0; k < 3; ++k) {
        const uint v = indices.i[first + uint(k)] * 8u;
        normal += weight[k] * vec3(vertices.v[v + 3u], vertices.v[v + 4u], vertices.v[v + 5u]);
        uv += weight[k] * vec2(vertices.v[v + 6u], vertices.v[v + 7u]);
    }
    vec3 n = normalize(normal * mat3(rayQueryGetIntersectionWorldToObjectEXT(query, true)));
    if (dot(n, direction) > 0.0) n = -n;
    const vec3 colour = clamp(pictured(s, uv, 2.0) * s.color.rgb, 0.0, 1.0);
    if (s.color.w < 0.5) return lamps_ + kept * (toLinear(colour) / scene.exposure.x);   // constant materials give off their colour
    if (s.color.w > 1.5 && s.values.y > 0.5 && s.values.x < 0.15 && bounce < 3) {   // a mirror
        kept *= toLinear(colour);
        from += direction * rayQueryGetIntersectionTEXT(query, true) + n * scene.sizes.x * 0.0015;
        direction = reflect(direction, n);
        continue;
    }
    const vec3 albedo = toLinear(colour) * (1.0 - 0.5 * s.values.y);
    const float t = rayQueryGetIntersectionTEXT(query, true);
    metSurface = true;
    metPoint = from + direction * t;
    metDirection = direction;
    metKept = kept;
    metLamps = lamps_;
    const vec3 p = from + direction * t + n * scene.sizes.x * 0.0015;
    const vec3 seen = (scene.view * vec4(p, 1.0)).xyz, viewNormal = normalize(mat3(scene.view) * n);
    vec3 light = scene.environment.x > 0.5 ? restIrradiance(viewNormal) : vec3(kAmbient);
    const int lamps = scene.environment.x > 0.5 ? int(scene.skyInfo.x) : 0;
    if (lamps > 0) {   // the share of the sky's bright parts in sight, judged by a few of them
        float all = 0.0, open = 0.0;
        for (int k = 0; k < 4; ++k) {
            const int i = (k * lamps + lamps / 2) / 4;
            const vec3 d = unturned(scene.skyLamps[2 * i].xyz);
            const float w = max(dot(n, d), 0.0) * dot(scene.skyLamps[2 * i + 1].rgb, vec3(0.2126, 0.7152, 0.0722));
            if (w <= 0.0) continue;
            all += w;
            if (!blocked(p, d, 1e30)) open += w;
        }
        light += lampLight(viewNormal) * (all > 0.0 ? open / all : 1.0);
    }
    // (every light: the point met may be anywhere; culled lights reach nothing beyond their cut-off, see towardsLight)
    const int count = int(scene.info.z);
    for (int i = 0; i < count; ++i) {
        float reach;
        const vec3 l = towardsLight(i, seen, reach);
        const float facing = dot(viewNormal, l);
        if (facing <= 0.0 || reach <= 0.0) continue;
        const Light lamp = lightAt(i);
        const int type = int(lamp.positionType.w + 0.5);
        const float distance_ = type == 0 || type == 2 || type == 3 ? length(lamp.positionType.xyz - seen) : 1e30;
        if (!blocked(p, toWorld(l), distance_)) light += lamp.color.rgb * (facing * reach);
    }
    if (count == 0 && scene.environment.x < 0.5) light += vec3(0.5 * max(dot(n, -direction), 0.0));
    return lamps_ + kept * min(albedo * light, vec3(16.0));
    }
}

// the i-th of `count` directions spread over a hemisphere around n, more of them near n (cosine weighted)
vec3 spread(vec3 n, int i, int count, float turn) {
    const float f = (float(i) + fract(turn * 7.31)) / float(count), r = sqrt(f), a = float(i) * 2.399963 + turn * 6.2831853;
    const vec3 t = normalize(cross(abs(n.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n)), b = cross(n, t);
    return normalize(t * (cos(a) * r) + b * (sin(a) * r) + n * sqrt(max(0.0, 1.0 - f)));
}

// The nearest surface, glass included: for the rays that go through glass.
struct Nearest { bool hit; float t; vec3 normal; vec3 colour; float ior; bool glass; };   // normal: world, facing the ray; colour: linear
Nearest nearestAlong(vec3 from, vec3 direction) {
    Nearest found = Nearest(false, 0.0, vec3(0.0), vec3(1.0), 1.0, false);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, world, gl_RayFlagsOpaqueEXT, 0xFF, from, 0.0, direction, 1e30);
    while (rayQueryProceedEXT(query)) {}
    if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT) return found;
    const Surface s = surfaces[rayQueryGetIntersectionInstanceCustomIndexEXT(query, true)];
    found.hit = true;
    found.t = rayQueryGetIntersectionTEXT(query, true);
    found.glass = s.values.w > 0.5;
    found.ior = s.values.z;
    if (!found.glass) return found;
    const uint first = s.range.x + 3u * uint(rayQueryGetIntersectionPrimitiveIndexEXT(query, true));
    const vec2 bary = rayQueryGetIntersectionBarycentricsEXT(query, true);
    const vec3 weight = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
    Floats vertices = Floats(s.vertices);
    Indices indices = Indices(s.indices);
    vec3 normal = vec3(0.0);
    vec2 uv = vec2(0.0);
    for (int k = 0; k < 3; ++k) {
        const uint v = indices.i[first + uint(k)] * 8u;
        normal += weight[k] * vec3(vertices.v[v + 3u], vertices.v[v + 4u], vertices.v[v + 5u]);
        uv += weight[k] * vec2(vertices.v[v + 6u], vertices.v[v + 7u]);
    }
    found.normal = normalize(normal * mat3(rayQueryGetIntersectionWorldToObjectEXT(query, true)));
    if (dot(found.normal, direction) > 0.0) found.normal = -found.normal;
    found.colour = toLinear(clamp(pictured(s, uv, 0.0) * s.color.rgb, 0.0, 1.0));
    return found;
}
