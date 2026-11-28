// The last pass: screen space reflections (after ISX's), tone mapping of PBR pixels, the HDR background and the
// ground shadow, written into the two images the host takes over.
#include "scene.glsl"
#include "shadow.glsl"
#ifdef RAY_TRACED
#include "rt.glsl"
#endif
layout(set = 0, binding = 0) uniform sampler2D depthMap;
layout(set = 0, binding = 2) uniform sampler2D litMap;
layout(set = 0, binding = 3) uniform sampler2D reflectMap;
layout(set = 0, binding = 4) uniform sampler2D normalsMap;
layout(set = 0, binding = 5) uniform sampler2D hostDepthMap;
layout(location = 0) out vec4 oColor;
layout(location = 1) out float oDepth;

vec3 at(vec2 uv) { return viewAt(uv, textureLod(depthMap, uv, 0.0).r); }

// what the surroundings show in direction r: the environment, or the fixed ambient level
vec3 surroundings(vec3 r, float roughness) { return scene.environment.x > 0.5 ? reflected(r, roughness) : vec3(kAmbient); }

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
        sum += min(radianceAlong(from, r, roughness), vec3(16.0));
    }
    return sum / float(rays);
}
#endif

// how dark the shadow catcher is here: the share of the light falling on level ground that is shadowed
float groundDarkness(vec3 p, vec3 up) {
    float total = 0.0, blocked = 0.0;
    for (int i = 0; i < int(scene.info.z); ++i) {
        float reach;
        const vec3 l = towardsLight(i, p, reach);
        const float amount = dot(scene.lights[i].color.rgb, vec3(0.333)) * max(dot(up, l), 0.0) * reach;
        total += amount;
        if (amount > 0.0) blocked += amount * (1.0 - shadowOf(i, p, up));
    }
    return total > 0.0 ? blocked / total * 0.75 : 0.0;
}

void main() {
    const vec2 uv = gl_FragCoord.xy / scene.info.xy;
    const vec4 lit = textureLod(litMap, uv, 0.0);
    if (lit.a > 0.5) {   // a mesh
        oDepth = textureLod(hostDepthMap, uv, 0.0).r;
        if (lit.a < 1.5) { oColor = vec4(lit.rgb, 1.0); return; }
        const vec3 p = at(uv), n = normalize(textureLod(normalsMap, uv, 0.0).xyz);
        const vec3 v = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
        const vec4 gloss = textureLod(reflectMap, uv, 0.0);
        const vec3 r = reflect(-v, n);
        vec3 seen = surroundings(r, gloss.a);
        const float sharp = 1.0 - smoothstep(0.35, 0.7, gloss.a);
        bool traced = false;
#ifdef RAY_TRACED
        if (scene.trace.y > 0.5) {
            const float worth = 1.0 - smoothstep(0.65, 0.9, gloss.a);   // very rough surfaces take the blurred environment
            if (worth > 0.0) seen = mix(seen, tracedReflection(p, n, v, gloss.a), worth);
            traced = true;
        }
#endif
        if (!traced && scene.effects.y > 0.5 && sharp > 0.0 && (scene.info.w > 0.5 || r.z < 0.9)) {
            const vec4 hit = screenTrace(p, n, r, gloss.a);
            seen = mix(seen, hit.rgb, hit.a * sharp);
        }
        oColor = vec4(toScreen(filmic((lit.rgb + gloss.rgb * seen) * scene.exposure.x)), 1.0);
        return;
    }
    oDepth = 1.0;   // the far end: whatever the host drew stays in front
    const vec3 near = viewAt(uv, 0.0), ray = normalize(viewAt(uv, 1.0) - near);
    vec4 colour = vec4(0.0);
    if (scene.exposure.z > 0.5) {
        const vec2 sky = panoramaAt(turned(toWorld(ray)));
        const vec3 c = scene.exposure.y > 0.0 ? textureLod(environmentMap, sky, scene.exposure.y * scene.environment.w).rgb : textureLod(panorama, sky, 0.0).rgb;
        colour = vec4(toScreen(filmic(c * scene.environment.y * scene.exposure.x)), 1.0);
    }
    if (scene.effects.z > 0.5) {
        const vec3 origin = (scene.inverseView * vec4(near, 1.0)).xyz, heading = mat3(scene.inverseView) * ray;
        const float t = abs(heading.y) > 1e-6 ? (scene.effects.w - origin.y) / heading.y : -1.0;
        if (t > 0.0) {
            const vec3 p = near + ray * t, up = normalize(transpose(mat3(scene.inverseView)) * vec3(0.0, 1.0, 0.0));
            const float dark = groundDarkness(p, up);
            if (colour.a > 0.5) colour.rgb *= 1.0 - dark;
            else if (dark > 0.004) colour = vec4(0.0, 0.0, 0.0, dark);   // darkens the host's own background
        }
    }
    oColor = colour;
}
