// The last pass: screen space reflections (after ISX's), tone mapping of PBR pixels, the HDR background and the
// ground shadow, written into the two images the host takes over.
#include "scene.glsl"
#include "shadow.glsl"
#include "volume.glsl"
#ifdef RAY_TRACED
#include "rt.glsl"
#endif
#include "dither.glsl"
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(set = 0, binding = 2) uniform sampler2D litMap;
layout(set = 0, binding = 3) uniform sampler2D reflectMap;
layout(set = 0, binding = 4) uniform sampler2D normalsMap;
layout(set = 0, binding = 5) uniform sampler2D hostDepthMap;
// the see-through surfaces nearest to the eye, drawn apart (white pixels while there are none: scene.trace2.y is 0)
layout(set = 0, binding = 6) uniform sampler2D glassDepthMap;
layout(set = 0, binding = 7) uniform sampler2D glassLitMap;
layout(set = 0, binding = 8) uniform sampler2D glassReflectMap;
layout(set = 0, binding = 9) uniform sampler2D glassNormalsMap;   // a: index of refraction, negative seen from inside
layout(set = 0, binding = 10) uniform sampler2D glassTintMap;     // colour, how much comes through
layout(set = 0, binding = 11) uniform sampler2D glassHostDepthMap;
layout(set = 0, binding = 12) uniform sampler2D layersMap;        // the see-through surfaces behind the nearest, premultiplied
#ifndef REFLECT_ONLY
layout(set = 1, binding = 8) uniform sampler2D reflectionMap;   // the smoothed reflections (when scene.skyInfo.z)
#endif
layout(location = 0) out vec4 oColor;
layout(location = 1) out float oDepth;

vec3 at(vec2 uv) { return viewAt(uv, textureLod(depthMap, uv, 0.0).r); }

// what the surroundings show in direction r: the environment, or the fixed ambient level
vec3 surroundings(vec3 r, float roughness) { return scene.environment.x > 0.5 ? reflected(r, roughness) : vec3(plainMirror ? 0.0 : kAmbient); }

// linear light leaving the surface at a pixel, for reflections that hit it
vec3 radianceAt(vec2 uv, vec3 r) {
    const vec4 lit = textureLod(litMap, uv, 0.0);
    if (lit.a < 1.5) return toLinear(clamp(lit.rgb, 0.0, 1.0)) / scene.exposure.x;
    const vec4 gloss = textureLod(reflectMap, uv, 0.0);
    return lit.rgb + gloss.rgb * surroundings(reflect(r, normalize(textureLod(normalsMap, uv, 0.0).xyz)), gloss.a);
}

// follows the mirrored view ray across the screen; rgb: what it hits, a: how far to trust it
vec4 screenTrace(vec3 p, vec3 n, vec3 r, float roughness) {
    const float reachable = scene.sizes.x * 2.0;
    const int steps = 80;
    const float stride = reachable / float(steps);
    float t = stride * (0.5 + noise(gl_FragCoord.xy));
    const vec3 from = p + n * stride * 0.25;
    float last = 0.0;
    for (int i = 0; i < steps; ++i) {
        const vec3 q = from + r * t;
        if (scene.info.w < 0.5 && q.z > -1e-5) break;
        const vec2 uv = screenOf(q);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) break;
        const float depth = textureLod(depthMap, uv, 0.0).r;
        const float behind = depth >= 0.999999 ? -1.0 : viewAt(uv, depth).z - q.z;   // > 0: the ray is behind what is seen there
        if (behind > 0.0 && behind < stride * (2.0 + float(i) * 0.08)) {
            float low = last, high = t;
            for (int j = 0; j < 6; ++j) {
                const float middle = (low + high) * 0.5;
                const vec3 m = from + r * middle;
                if (at(screenOf(m)).z - m.z > 0.0) high = middle; else low = middle;
            }
            const vec2 hit = screenOf(from + r * high);
            if (dot(normalize(textureLod(normalsMap, hit, 0.0).xyz), r) > 0.35) break;   // the back of something: not a reflection
            const vec2 e = abs(hit * 2.0 - 1.0);
            const float trust = (1.0 - smoothstep(0.75, 1.0, max(e.x, e.y))) * (1.0 - smoothstep(0.6, 1.0, high / reachable));
            vec3 colour = radianceAt(hit, r);
            const float blur = roughness * roughness * 48.0;   // rougher surfaces see a softer picture
            if (blur > 0.5) {
                for (int k = 0; k < 8; ++k) {
                    const float a = float(k) * 2.399963 + noise(gl_FragCoord.xy) * 6.2831853, d = sqrt((float(k) + 0.5) / 8.0) * blur;
                    const vec2 near = hit + vec2(cos(a), sin(a)) * d / scene.info.xy;
                    colour += textureLod(litMap, near, 0.0).a > 0.5 ? radianceAt(near, r) : surroundings(r, roughness);
                }
                colour /= 9.0;
            }
            return vec4(colour, trust);
        }
        last = t;
        t += stride * (1.0 + float(i) * 0.04);
    }
    return vec4(0.0);
}

#ifdef RAY_TRACED
// what a reflected ray shows: a surface that is also on the screen is taken from there, with all its shading (what
// scatters under it included); others are shaded at the ray's end, more simply
vec3 reflectedAlong(vec3 from, vec3 direction, float roughness) {
    const vec3 traced = radianceAlong(from, direction, roughness);
    if (!metSurface) return traced;
    const vec3 seen = (scene.view * vec4(metPoint, 1.0)).xyz;
    if (scene.info.w < 0.5 && seen.z > -1e-5) return traced;   // behind the eye
    const vec2 uv = screenOf(seen);
    if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0 || textureLod(litMap, uv, 0.0).a < 1.5) return traced;
    if (abs(at(uv).z - seen.z) > scene.sizes.x * 0.004) return traced;   // hidden there
    return metLamps + metKept * min(radianceAt(uv, normalize(mat3(scene.view) * metDirection)), vec3(16.0));
}

// traced reflections: one mirrored ray, or several spread by the roughness (a GGX lobe)
vec3 tracedReflection(vec3 p, vec3 n, vec3 v, float roughness) {
    const vec3 wn = toWorld(n), wv = toWorld(v), from = (scene.inverseView * vec4(p, 1.0)).xyz + wn * scene.sizes.x * 0.002;
    const int rays = roughness < 0.08 ? 1 : max(int(scene.trace.w), 1);
    const float turn = noise(gl_FragCoord.xy), a = roughness * roughness;
    const vec3 t = normalize(cross(abs(wn.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), wn)), b = cross(wn, t);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < rays; ++i) {
        vec3 h = wn;
        if (rays > 1) {
            const float u = (float(i) + fract(turn * 5.17)) / float(rays), angle = float(i) * 2.399963 + turn * 6.2831853;
            const float cosT = sqrt((1.0 - u) / (1.0 + (a * a - 1.0) * u)), sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
            h = normalize(t * (cos(angle) * sinT) + b * (sin(angle) * sinT) + wn * cosT);
        }
        vec3 r = reflect(-wv, h);
        if (dot(r, wn) <= 0.0) r = reflect(-wv, wn);
        showLamps = plainMirror ? 0.0 : lampShare(roughness);
        sum += reflectedAlong(from, r, roughness);
        showLamps = 0.0;
    }
    return sum / float(rays);
}
#endif

// The pixel, either finished for the screen or, when post effects follow, in linear light: a is then the coverage, plus 2
// for colours shown as they are. `shown` is such a colour already made for the screen.
void leaveShown(vec3 shown, float cover) { oColor = scene.shadowing.w > 0.5 ? vec4(toLinear(clamp(shown, 0.0, 1.0)), cover + 2.0) : vec4(shown, cover); }
void leave(vec3 light, float cover) { oColor = scene.shadowing.w > 0.5 ? vec4(light, cover) : vec4(clamp(toScreen(filmic(light)) , 0.0, 1.0), cover); }

// what a surface at p mirrors: traced, found on the screen, or the surroundings
vec3 mirrored(vec3 p, vec3 n, vec3 v, float roughness) {
    const vec3 r = reflect(-v, n);
    vec3 seen = surroundings(r, roughness);
    const float sharp = 1.0 - smoothstep(0.35, 0.7, roughness);
#ifdef RAY_TRACED
    if (scene.trace.y > 0.5) {
        // very rough surfaces take the blurred environment (a Softimage mirror has nothing to take in its place)
        const float worth = plainMirror ? 1.0 : 1.0 - smoothstep(0.65, 0.9, roughness);
        if (worth > 0.0) seen = mix(seen, tracedReflection(p, n, v, roughness), worth);
        return seen;
    }
#endif
    float hidden = 0.0;
    if (scene.effects.y > 0.5 && sharp > 0.0 && (scene.info.w > 0.5 || r.z < 0.9)) {
        const vec4 hit = screenTrace(p, n, r, roughness);
        seen = mix(seen, hit.rgb, hit.a * sharp);
        hidden = hit.a;
    }
    const float lamps = plainMirror ? 0.0 : lampShare(roughness) * (1.0 - hidden);
    return lamps > 0.0 ? seen + lampsAlong(p, r, 1e30) * lamps : seen;
}

// ---- refraction (after ISX's): what comes through a see-through surface. rgb: the light, a: how much of it is something
// rather than the empty background, which then shows through
vec4 emptyAlong(vec3 viewDirection, float roughness) {
    if (scene.exposure.z < 0.5) return vec4(0.0);   // no background of our own here: the host's shows
    const vec2 at_ = panoramaAt(turned(toWorld(viewDirection)));
    const float blur = max(scene.exposure.y, roughness);
    const vec3 c = blur > 0.0 ? textureLod(environmentMap, at_, blur * scene.environment.w).rgb : textureLod(panorama, at_, 0.0).rgb;
    return vec4(c * scene.environment.y, 1.0);
}

// from the picture: what the bent ray reaches at about the distance of what is behind
vec4 throughScreen(vec3 p, vec3 r, float roughness) {
    const vec2 straight = screenOf(p);
    const float radius = scene.sizes.x;
    const float behind = textureLod(depthMap, straight, 0.0).r;
    const float reach = behind >= 0.999999 ? radius * 0.5 : clamp(length(at(straight) - p), radius * 0.02, radius * 0.5);
    vec2 uv = clamp(screenOf(p + r * reach), vec2(0.002), vec2(0.998));
    if (textureLod(litMap, uv, 0.0).a > 0.5 && at(uv).z > p.z + 1e-3 * abs(p.z)) uv = straight;   // in front of the glass
    const float spread = roughness * roughness * 64.0;   // pixels
    const int taps = spread > 0.5 ? 12 : 1;
    vec4 sum = vec4(0.0);
    for (int i = 0; i < taps; ++i) {
        const float a = float(i) * 2.399963 + noise(gl_FragCoord.xy) * 6.2831853, d = taps > 1 ? sqrt((float(i) + 0.5) / float(taps)) * spread : 0.0;
        const vec2 q = uv + vec2(cos(a), sin(a)) * d / scene.info.xy;
        sum += textureLod(litMap, q, 0.0).a > 0.5 ? vec4(radianceAt(q, r), 1.0) : emptyAlong(r, roughness);
    }
    return sum / float(taps);
}

#ifdef RAY_TRACED
vec3 scattered(vec3 n, float roughness, vec2 random) {   // a microfacet normal of a rough surface
    const float a = roughness * roughness, angle = 6.2831853 * random.x;
    const float cosT = sqrt((1.0 - random.y) / (1.0 + (a * a - 1.0) * random.y)), sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
    const vec3 t = normalize(cross(abs(n.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n)), b = cross(n, t);
    return normalize(t * (cos(angle) * sinT) + b * (sin(angle) * sinT) + n * cosT);
}

// follows a ray that went into glass (world space) through any further glass until it finds something
vec4 throughRays(vec3 from, vec3 direction, bool inside, float roughness) {
    vec3 o = from, d = direction, kept = vec3(1.0);
    const float step_ = scene.sizes.x * 0.0005;
    for (int bounce = 0; bounce < 8; ++bounce) {
        const Nearest hit = nearestAlong(o, d);
        if (!hit.hit) break;
        const vec3 q = o + d * hit.t;
        if (hit.glass) {   // bent again where it leaves (or enters another piece); light that cannot leave is mirrored inside
            vec3 turn = reflect(d, hit.normal);
            const vec3 bent = refract(d, hit.normal, inside ? max(hit.ior, 1.0) : 1.0 / max(hit.ior, 1.0));
            if (dot(bent, bent) > 1e-6) {
                if (!inside || hit.everyTime) kept *= hit.colour;   // a piece's colour is taken where the ray goes into it
                inside = !inside;
                turn = bent;
            }
            d = normalize(turn);
            o = q + d * step_;
            continue;
        }
        const vec3 seen = (scene.view * vec4(q, 1.0)).xyz;
        const vec2 uv = screenOf(seen);
        // on the screen and not hidden there: that pixel, with all its lighting
        if (uv.x > 0.0 && uv.y > 0.0 && uv.x < 1.0 && uv.y < 1.0 && textureLod(litMap, uv, 0.0).a > 0.5 && abs(at(uv).z - seen.z) < scene.sizes.x * 0.01)
            return vec4(kept * radianceAt(uv, normalize(mat3(scene.view) * d)), 1.0);
        return vec4(kept * radianceAlong(o, d, roughness), 1.0);
    }
    const vec4 empty = emptyAlong(normalize(mat3(scene.view) * d), roughness);
    return vec4(kept * empty.rgb, empty.a);
}
#endif

// what is seen through a surface at p that bends the view (`seen`: what it mirrors, for light that cannot get out)
vec4 bentThrough(vec3 p, vec3 n, vec3 v, float eta, bool front, float roughness, vec3 seen) {
    vec4 behind = vec4(0.0);
    bool byRays = false;
#ifdef RAY_TRACED
    // (a view that is not bent looks straight on, as the picture has it: a ray would stop at the surface's own far side)
    if (scene.trace2.z > 0.5 && abs(eta - 1.0) > 1e-4) {
        byRays = true;
        const int rays = roughness > 0.08 ? max(int(scene.trace2.w), 1) : 1;
        const vec3 wn = toWorld(n), wv = toWorld(v), from = (scene.inverseView * vec4(p, 1.0)).xyz;
        const float turn = noise(gl_FragCoord.xy);
        for (int i = 0; i < rays; ++i) {
            vec3 h = rays > 1 ? scattered(wn, roughness, fract(vec2((float(i) + turn) / float(rays), float(i) * 0.618034 + turn * 7.31))) : wn;
            if (dot(h, wv) <= 0.0) h = wn;
            const vec3 r = refract(-wv, h, eta);
            if (dot(r, r) < 1e-6) { behind += vec4(seen, 1.0); continue; }   // no way out: mirrored inside
            const vec3 d = normalize(r);
            behind += min(throughRays(from + d * scene.sizes.x * 0.0005, d, front, roughness), vec4(16.0));
        }
        behind /= float(rays);
    }
#endif
    if (!byRays) {
        const vec3 r = refract(-v, n, eta);
        behind = dot(r, r) < 1e-6 ? vec4(seen, 1.0) : throughScreen(p, normalize(r), roughness);
    }
    return behind;
}

// What a mesh's pixel mirrors: from the smoothed reflections where there are any (below)
vec3 reflectionHere(vec3 p, vec3 n, vec3 v, float roughness);

// What is straight behind an alpha blended surface (its index of refraction is 1: nothing is bent): the pixel itself, with the same
// reflection it has beside that surface. Taking the plain surroundings instead showed the outline of a blended card, however clear,
// over a wet road.
vec4 straightBehind(vec2 uv, vec3 v) {
    const vec4 lit = textureLod(litMap, uv, 0.0);
    if (lit.a < 0.5) return emptyAlong(-v, 0.0);
    if (lit.a < 1.5) return vec4(radianceAt(uv, -v), 1.0);
    const vec4 gloss = textureLod(reflectMap, uv, 0.0);
    const bool plain = plainMirror;
    plainMirror = false;
    const vec3 p = at(uv), n = normalize(textureLod(normalsMap, uv, 0.0).xyz);
    const vec3 seen = reflectionHere(p, n, scene.info.w > 0.5 ? v : normalize(-p), gloss.a);
    plainMirror = plain;
    return vec4(lit.rgb + gloss.rgb * seen, 1.0);
}

void glass(vec2 uv, float depth) {
    oDepth = textureLod(glassHostDepthMap, uv, 0.0).r;
    const vec3 p = viewAt(uv, depth);
    const vec4 normal = textureLod(glassNormalsMap, uv, 0.0), gloss = textureLod(glassReflectMap, uv, 0.0), tint = textureLod(glassTintMap, uv, 0.0);
    const vec3 n = normalize(normal.xyz), v = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    const float ior = max(abs(normal.a), 1.0), roughness = gloss.a, f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
    const bool front = normal.a > 0.0;
    const float eta = front ? 1.0 / ior : ior;
    const float fresnel = ior < 1.0001 ? 0.0 : f0 + (1.0 - f0) * pow(1.0 - max(dot(n, v), 0.0), 5.0);   // an index of 1 is alpha blending: no reflection of its own
    const vec4 own = textureLod(glassLitMap, uv, 0.0);
    if (own.a < 1.5) {   // a plain material: mixed with what is straight behind, in the colours shown, as XSI's renderer does
        plainMirror = true;
        const bool mirrors = max(gloss.r, max(gloss.g, gloss.b)) > 0.0, bends = ior > 1.0001;
        const vec3 seen = mirrors || bends ? mirrored(p, n, v, roughness) : vec3(0.0);
        // (the index of refraction bends what is behind; the roughness here is the mirror's, not the glass's)
        const vec4 behind = bends ? bentThrough(p, n, v, eta, front, 0.0, seen) : straightBehind(uv, v);
        const vec3 back = max(behind.rgb, vec3(0.0)) * scene.exposure.x;
        const vec3 shown = clamp(textureLod(litMap, uv, 0.0).a < 1.5 ? toScreen(back) : toScreen(filmic(back)), 0.0, 1.0);
        // the other see-through surfaces lie between (where the view is bent they are not where they are on the screen)
        vec4 between = bends ? vec4(0.0) : textureLod(layersMap, uv, 0.0);
        if (scene.trace2.y > 1.5 && between.a > 0.0) between.rgb = toScreen(clamp(between.rgb / between.a, 0.0, 1.0)) * between.a;
        const vec3 under = between.rgb + (1.0 - between.a) * shown * behind.a;
        const float there = between.a + (1.0 - between.a) * behind.a;
        const float cover = clamp(1.0 - tint.a * (1.0 - there), 0.005, 1.0);
        const vec3 reflection = mirrors ? gloss.rgb * clamp(toScreen(max(seen, vec3(0.0)) * scene.exposure.x), 0.0, 1.0) : vec3(0.0);
        leaveShown((own.rgb * (1.0 - tint.a) + under * tint.a + reflection) / cover, cover);
        return;
    }
    const vec3 passes = tint.a * (1.0 - fresnel) * tint.rgb;   // the share of what is behind that comes through
    const vec3 seen = mirrored(p, n, v, roughness);
    vec4 behind = ior > 1.0001 ? bentThrough(p, n, v, eta, front, roughness, seen) : straightBehind(uv, v);
    if (!(scene.trace2.z > 0.5 && ior > 1.0001)) {   // the other see-through surfaces in between
        const vec4 between = textureLod(layersMap, uv, 0.0);
        if (between.a > 0.0) {
            // (this surface is a PBR one, so the layers were added up as light: see mesh.frag)
            behind = vec4(between.rgb / scene.exposure.x + (1.0 - between.a) * behind.rgb, between.a + (1.0 - between.a) * behind.a);
        }
    }
    const vec3 colour = textureLod(glassLitMap, uv, 0.0).rgb + gloss.rgb * seen + passes * behind.rgb;
    // where the empty background is behind, the host's own picture shows through by that much
    const float cover = 1.0 - clamp(dot(passes, vec3(1.0 / 3.0)) * (1.0 - behind.a), 0.0, 0.995);
    if (scene.shadowing.w > 0.5) oColor = vec4(colour * scene.exposure.x / cover, cover);
    else oColor = vec4(clamp(toScreen(filmic(colour * scene.exposure.x)) / cover, 0.0, 1.0), cover);
}

// how dark the shadow catcher is here: the share of the light falling on level ground that is shadowed
float groundDarkness(vec3 p, vec3 up) {
    float total = 0.0, blocked = 0.0;
    const int near = lightsNear(gl_FragCoord.xy / scene.info.xy);   // (the ground point is along the pixel's ray)
    for (int k = 0; k < near; ++k) {
        const int i = lightNear(k);
        float reach;
        const vec3 l = towardsLight(i, p, reach);
        const float amount = dot(lightAt(i).color.rgb, vec3(0.333)) * max(dot(up, l), 0.0) * reach;
        total += amount;
        if (amount > 0.0) blocked += amount * (1.0 - shadowOf(i, p, up));
    }
    return total > 0.0 ? blocked / total * 0.75 : 0.0;
}

#ifndef REFLECT_ONLY
// The reflection for this pixel from the half resolution picture: of the four traced pixels around it, those on the same
// surface, facing the same way and about as rough. Where none is (a thin part, an edge) the pixel traces its own.
vec3 fromHalf(vec3 p, vec3 n, vec3 v, float roughness) {
    if (roughness < kSharp) return mirrored(p, n, v, roughness);
    const ivec2 pixel = ivec2(gl_FragCoord.xy), size = (ivec2(scene.info.xy) + 1) / 2;
    const vec2 grid = vec2(pixel - tracedAt(ivec2(0))) * 0.5, part = fract(grid);
    const float wide = length(at(gl_FragCoord.xy / scene.info.xy + vec2(1.0 / scene.info.x, 0.0)) - p);   // about a pixel's size here
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int k = 0; k < 4; ++k) {
        const ivec2 corner = ivec2(k & 1, k >> 1), h = clamp(ivec2(floor(grid)) + corner, ivec2(0), size - 1);
        const vec4 value = texelFetch(reflectionMap, h, 0);
        if (value.a <= 0.0) continue;
        const ivec2 q = tracedAt(h);
        const vec3 there = viewAt((vec2(q) + 0.5) / scene.info.xy, texelFetch(depthMap, q, 0).r);
        const float off = abs(dot(there - p, n)) / max(wide, 1e-9);
        const float facing = max(dot(n, normalize(texelFetch(normalsMap, q, 0).xyz)), 0.0);
        const vec2 near = mix(1.0 - part, part, vec2(corner));
        const float w = (near.x * near.y + 0.02) * exp(-off * 0.5 - abs(value.a - roughness) * 12.0) * pow(facing, 24.0);
        sum += value.rgb * w;
        weights += w;
    }
    return weights > 0.004 ? sum / weights : mirrored(p, n, v, roughness);
}
#endif

vec3 reflectionHere(vec3 p, vec3 n, vec3 v, float roughness) {
#ifndef REFLECT_ONLY
    if (scene.skyInfo.z > 1.5) return fromHalf(p, n, v, roughness);
    if (scene.skyInfo.z > 0.5) return texelFetch(reflectionMap, ivec2(gl_FragCoord.xy), 0).rgb;
#endif
    return mirrored(p, n, v, roughness);
}

void shadePixel() {
#ifdef REFLECT_ONLY
    const bool halved = scene.skyInfo.z > 1.5;
    const vec2 uv = (halved ? vec2(tracedAt(ivec2(gl_FragCoord.xy))) + 0.5 : gl_FragCoord.xy) / scene.info.xy;
#else
    const vec2 uv = gl_FragCoord.xy / scene.info.xy;
#endif
    const vec4 lit = textureLod(litMap, uv, 0.0);
    const vec4 gloss = textureLod(reflectMap, uv, 0.0);
    const bool plain = lit.a < 1.5, reflective = !plain || max(gloss.r, max(gloss.g, gloss.b)) > 0.0;
#ifdef REFLECT_ONLY
    if (!reflective || (halved && gloss.a < kSharp)) { oColor = vec4(0.0); return; }
#endif
    if (scene.trace2.y > 0.5) {
        const float front = textureLod(glassDepthMap, uv, 0.0).r;
        if (front < 0.999999 && front <= textureLod(depthMap, uv, 0.0).r) {
#ifdef REFLECT_ONLY
            // the last pass works out a pixel of glass as a whole; behind an alpha blended surface it wants the mesh's reflection
            if (abs(textureLod(glassNormalsMap, uv, 0.0).a) > 1.0001) { oColor = vec4(0.0); return; }
#else
            glass(uv, front);
            return;
#endif
        }
    }
    if (lit.a > 0.5) {   // a mesh
        oDepth = textureLod(hostDepthMap, uv, 0.0).r;
        if (!reflective) { leaveShown(lit.rgb, 1.0); return; }
        plainMirror = plain;
        const vec3 p = at(uv), n = normalize(textureLod(normalsMap, uv, 0.0).xyz);
        const vec3 v = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
#ifdef REFLECT_ONLY
        oColor = vec4(mirrored(p, n, v, gloss.a), gloss.a);
#else
        const vec3 seen = reflectionHere(p, n, v, gloss.a);
        // (a Softimage material is shown in its own colours, what it mirrors added to them)
        if (plain) leaveShown(lit.rgb + gloss.rgb * clamp(toScreen(max(seen, vec3(0.0)) * scene.exposure.x), 0.0, 1.0), 1.0);
        else leave((lit.rgb + gloss.rgb * seen) * scene.exposure.x, 1.0);
#endif
        return;
    }
#ifdef REFLECT_ONLY
    oColor = vec4(0.0);
    return;
#endif
    oDepth = 1.0;   // the far end: whatever the host drew stays in front
    const vec3 near = viewAt(uv, 0.0), ray = normalize(viewAt(uv, 1.0) - near);
    vec3 behind = vec3(0.0);
    float cover = 0.0;
    if (scene.exposure.z > 0.5) {
        const vec2 sky = panoramaAt(turned(toWorld(ray)));
        const vec3 c = scene.exposure.y > 0.0 ? textureLod(environmentMap, sky, scene.exposure.y * scene.environment.w).rgb : textureLod(panorama, sky, 0.0).rgb;
        behind = c * scene.environment.y * scene.exposure.x;
        cover = 1.0;
    }
    float dark = 0.0;
    if (scene.effects.z > 0.5) {
        const vec3 origin = (scene.inverseView * vec4(near, 1.0)).xyz, heading = mat3(scene.inverseView) * ray;
        const float t = abs(heading.y) > 1e-6 ? (scene.effects.w - origin.y) / heading.y : -1.0;
        if (t > 0.0) {
            const vec3 p = near + ray * t, up = normalize(transpose(mat3(scene.inverseView)) * vec3(0.0, 1.0, 0.0));
            dark = groundDarkness(p, up);
        }
    }
    if (cover > 0.5) {   // the HDR picture, darkened on the screen's scale by the ground shadow
        if (scene.shadowing.w > 0.5) leave(behind * (1.0 - dark), 1.0);   // the view transform comes after: darkened as light
        else if (dark > 0.0) leaveShown(toScreen(filmic(behind)) * (1.0 - dark), 1.0);
        else leave(behind, 1.0);
    } else leaveShown(vec3(0.0), dark > 0.004 ? dark : 0.0);   // darkens the host's own background
}

// The pixel, then the volumes in front of it: what they add and how much of the pixel still shows. The colour is not premultiplied:
// the host blends it by its alpha, the coverage.
void shadeWithVolumes() {
    shadePixel();
#ifndef REFLECT_ONLY
    if (volumeBoxes.v[0].x < 0.5) return;
    const vec2 uv = gl_FragCoord.xy / scene.info.xy;
    const vec3 near = viewAt(uv, 0.0), ray = normalize(viewAt(uv, 1.0) - near);
    const float depth = textureLod(depthMap, uv, 0.0).r;
    const float farthest = depth >= 0.999999 ? 1e30 : dot(viewAt(uv, depth) - near, ray);
    vec3 fogRGB;
    const vec4 fog = volumesAlong(near, ray, farthest, fogRGB);
    if (fog.a >= 0.99999 && dot(fog.rgb, fog.rgb) <= 0.0) return;
    const bool post = scene.shadowing.w > 0.5, plain = post && oColor.a >= 1.5;
    const float cover = clamp(plain ? oColor.a - 2.0 : oColor.a, 0.0, 1.0);
    const float seen = 1.0 - fog.a * (1.0 - cover);   // the coverage with the volumes in front
    const vec3 added = post ? fog.rgb : toScreen(filmic(fog.rgb / max(1.0 - fog.a, 1e-4))) * (1.0 - fog.a);
    oColor = vec4((added + fogRGB * cover * oColor.rgb) / max(seen, 1e-4), seen + (plain ? 2.0 : 0.0));
#endif
}

// Into the shared image: dithered when it is rounded to 8 or 10 bits here (without post effects; with them the last step dithers)
void main() {
    shadeWithVolumes();
    if (scene.shadowing.w < 0.5) oColor = dithered(oColor);
}
