// Volumes (fog, clouds, beams): boxes ray-marched through, lit by the scene's lights and the sky. Included by final.glsl, so the
// result is laid over the finished pixel. Matches WriteVolumes in interop.cpp: binding 10 holds the count (vec4 0), then twelve vec4s
// for each box: the view -> unit box matrix (4), colour + density, emission, (anisotropy, grid offset, nx, ny), (nz, size xyz) ...;
// binding 11 holds the density grids.
layout(std430, set = 1, binding = 10) readonly buffer VolumeBoxes { vec4 v[]; } volumeBoxes;
layout(std430, set = 1, binding = 11) readonly buffer VolumeGrids { float g[]; } volumeGrids;

const int kVolumeVec4 = 12;

float gridValue(int offset, ivec3 dim, ivec3 c) {
    c = clamp(c, ivec3(0), dim - 1);
    return volumeGrids.g[offset + (c.z * dim.y + c.y) * dim.x + c.x];
}
// the density at a point of the unit box, trilinear between the grid's cells (an even 1 without a grid)
float volumeDensity(int offset, ivec3 dim, vec3 u) {
    if (dim.x == 0) return 1.0;
    const vec3 q = u * vec3(dim) - 0.5;
    const ivec3 i = ivec3(floor(q));
    const vec3 f = q - vec3(i);
    const float x00 = mix(gridValue(offset, dim, i), gridValue(offset, dim, i + ivec3(1, 0, 0)), f.x);
    const float x10 = mix(gridValue(offset, dim, i + ivec3(0, 1, 0)), gridValue(offset, dim, i + ivec3(1, 1, 0)), f.x);
    const float x01 = mix(gridValue(offset, dim, i + ivec3(0, 0, 1)), gridValue(offset, dim, i + ivec3(1, 0, 1)), f.x);
    const float x11 = mix(gridValue(offset, dim, i + ivec3(0, 1, 1)), gridValue(offset, dim, i + ivec3(1, 1, 1)), f.x);
    return mix(mix(x00, x10, f.y), mix(x01, x11, f.y), f.z);
}
// the same for a grid of three values a cell (colours)
vec3 gridColour(int offset, ivec3 dim, ivec3 c) {
    c = clamp(c, ivec3(0), dim - 1);
    const int at = offset + 3 * ((c.z * dim.y + c.y) * dim.x + c.x);
    return vec3(volumeGrids.g[at], volumeGrids.g[at + 1], volumeGrids.g[at + 2]);
}
vec3 volumeColour(int offset, ivec3 dim, vec3 u) {
    const vec3 q = u * vec3(dim) - 0.5;
    const ivec3 i = ivec3(floor(q));
    const vec3 f = q - vec3(i);
    const vec3 x00 = mix(gridColour(offset, dim, i), gridColour(offset, dim, i + ivec3(1, 0, 0)), f.x);
    const vec3 x10 = mix(gridColour(offset, dim, i + ivec3(0, 1, 0)), gridColour(offset, dim, i + ivec3(1, 1, 0)), f.x);
    const vec3 x01 = mix(gridColour(offset, dim, i + ivec3(0, 0, 1)), gridColour(offset, dim, i + ivec3(1, 0, 1)), f.x);
    const vec3 x11 = mix(gridColour(offset, dim, i + ivec3(0, 1, 1)), gridColour(offset, dim, i + ivec3(1, 1, 1)), f.x);
    return mix(mix(x00, x10, f.y), mix(x01, x11, f.y), f.z);
}
// Henyey-Greenstein, scaled so that g = 0 gives 1
float volumePhase(float g, float c) {
    const float k = 1.0 + g * g - 2.0 * g * c;
    return (1.0 - g * g) / (k * sqrt(k) + 1e-5);
}
// the sky's light as seen from inside a medium: the same all round
vec3 volumeAmbient() {
    if (scene.environment.x < 0.5) return vec3(kAmbient);
    vec3 sum = vec3(0.0);
    for (int a = 0; a < 3; ++a) {
        vec3 d = vec3(0.0);
        d[a] = 1.0;
        sum += restIrradiance(d) + restIrradiance(-d);
    }
    return sum / 6.0;
}

const float kMultiPower = 3.0, kMultiShare = 0.24;   // light that scatters again and again in a medium of albedo w is left after w^this many scatters

// How much of a light reaches p through the medium itself: the optical depth along the way to the light (or out of the box), a few
// samples, for each colour separately. `sigma` is the density's multiplier, `scatter` and `absorbs` give each colour its extinction.
vec3 volumeLightPath(int i, vec3 p, vec3 l, mat4 toUnit, int offset, ivec3 dim, float densityScale, vec3 colourScale) {
    const Light light = lightAt(i);
    const int type = int(light.positionType.w + 0.5);
    float far = 1e30;
    if (type != 1) far = length(light.positionType.xyz - p);   // placed lights and area lights: stop at the light
    const vec3 o = (toUnit * vec4(p, 1.0)).xyz, d = (toUnit * vec4(l, 0.0)).xyz;
    const vec3 inv = 1.0 / (d + vec3(equal(d, vec3(0.0))) * 1e-9);
    const vec3 t1 = (vec3(1.0) - o) * inv, t0 = -o * inv;
    far = min(far, min(min(max(t0.x, t1.x), max(t0.y, t1.y)), max(t0.z, t1.z)));
    if (far <= 1e-5) return vec3(1.0);
    const int n = 5;
    const float dt = far / float(n);
    float depth = 0.0;
    for (int s = 0; s < n; ++s) depth += volumeDensity(offset, dim, (toUnit * vec4(p + l * ((float(s) + 0.5) * dt), 1.0)).xyz);
    const vec3 tau = depth * dt * densityScale * colourScale;
    return exp(-tau);
}

// Marches the view ray through the volumes in front of `farthest`; returns the light added (rgb) and how much of what is behind
// still shows (a).
vec4 volumesAlong(vec3 origin, vec3 ray, float farthest, out vec3 throughRGB) {
    const int count = min(int(volumeBoxes.v[0].x + 0.5), 4);
    float enter[4], leave[4];
    int order[4];
    int found = 0;
    for (int k = 0; k < count; ++k) {
        const int b = 1 + k * kVolumeVec4;
        const mat4 toUnit = mat4(volumeBoxes.v[b], volumeBoxes.v[b + 1], volumeBoxes.v[b + 2], volumeBoxes.v[b + 3]);
        const vec3 o = (toUnit * vec4(origin, 1.0)).xyz, d = (toUnit * vec4(ray, 0.0)).xyz;
        const vec3 inv = 1.0 / (d + vec3(equal(d, vec3(0.0))) * 1e-9);
        const vec3 t0 = -o * inv, t1 = (vec3(1.0) - o) * inv;
        const float a = max(max(min(t0.x, t1.x), min(t0.y, t1.y)), max(min(t0.z, t1.z), 0.0)), z = min(min(max(t0.x, t1.x), max(t0.y, t1.y)), min(max(t0.z, t1.z), farthest));
        enter[k] = a; leave[k] = z;
        if (z > a) { order[found] = k; ++found; }
    }
    for (int i = 1; i < found; ++i) {   // nearest first
        const int k = order[i];
        int j = i - 1;
        while (j >= 0 && enter[order[j]] > enter[k]) { order[j + 1] = order[j]; --j; }
        order[j + 1] = k;
    }
    vec3 light = vec3(0.0);
    vec3 through3 = vec3(1.0), throughE = vec3(1.0);   // what shows of what is behind, and of the glow behind
    const vec3 ambient = volumeAmbient();
    const int lights = min(lightsNear(gl_FragCoord.xy / scene.info.xy), 4);   // the first of those that may reach the pixel
    const float jitter = noise(gl_FragCoord.xy);
    const int steps = clamp(int(volumeBoxes.v[0].y + 0.5), 8, 128);
    for (int n = 0; n < found && max(through3.x, max(through3.y, through3.z)) > 0.01; ++n) {
        const int k = order[n], b = 1 + k * kVolumeVec4;
        const mat4 toUnit = mat4(volumeBoxes.v[b], volumeBoxes.v[b + 1], volumeBoxes.v[b + 2], volumeBoxes.v[b + 3]);
        const vec4 colourDensity = volumeBoxes.v[b + 4], emission = volumeBoxes.v[b + 5], shape = volumeBoxes.v[b + 6], more = volumeBoxes.v[b + 7];
        const int offset = int(shape.y + 0.5);
        const ivec3 dim = ivec3(int(shape.z + 0.5), int(shape.w + 0.5), int(more.x + 0.5));
        const vec4 extra = volumeBoxes.v[b + 8];   // x: where the colour grid starts (0: none), y: the emission grid
        const int colourAt = int(extra.x + 0.5), emissionAt = int(extra.y + 0.5), addedAt = int(extra.z + 0.5);
        const vec3 absorbs = volumeBoxes.v[b + 9].xyz, glows = volumeBoxes.v[b + 10].xyz;   // extra extinction share, blackbody light
        const float t0 = enter[k], t1 = leave[k], dt = (t1 - t0) / float(steps);
        // Light scattered again and again fills a medium that mostly scatters: what goes in comes out of its surface as a diffuse glow,
        // radiance flux / (pi * area). Counted for the lights inside the box, and a sun's light through its cross-section.
        vec3 glow = vec3(0.0);
        {
            const vec3 size = vec3(more.y, more.z, more.w);
            const float surface = 2.0 * (size.x * size.y + size.y * size.z + size.z * size.x);
            for (int j = 0; j < lights; ++j) {
                const Light light = lightAt(lightNear(j));
                const int type = int(light.positionType.w + 0.5);
                if (type == 1) { glow += light.color.rgb * (kPi * surface * 0.25); continue; }   // irradiance * the box's cross-section
                const vec3 at = (toUnit * vec4(light.positionType.xyz, 1.0)).xyz;
                if (any(lessThan(at, vec3(0.0))) || any(greaterThan(at, vec3(1.0)))) continue;
                glow += light.color.rgb * (type == 3 ? kPi : 4.0 * kPi * kPi);   // the light's watts
            }
            glow /= kPi * surface;
        }
        for (int s = 0; s < steps && max(through3.x, max(through3.y, through3.z)) > 0.01; ++s) {
            const float t = t0 + (float(s) + jitter) * dt;
            const vec3 p = origin + ray * t;
            const float sigma = volumeDensity(offset, dim, (toUnit * vec4(p, 1.0)).xyz) * colourDensity.w;
            if (sigma <= 1e-5) continue;
            const vec3 unit = (toUnit * vec4(p, 1.0)).xyz;
            const vec3 emitted = (emissionAt > 0 && dim.x > 0 ? volumeColour(emissionAt, dim, unit) : emission.rgb) + glows;   // light given out per unit of length, as in Cycles
            vec3 source = vec3(0.0);
            const vec3 scatter = colourAt > 0 && dim.x > 0 ? volumeColour(colourAt, dim, unit) : colourDensity.rgb;
            vec3 lit = ambient;
            const vec3 added = addedAt > 0 && dim.x > 0 ? volumeColour(addedAt, dim, unit) : volumeBoxes.v[b + 11].xyz;   // Volume Absorption and Scatter
            const vec3 extinction = scatter + max(vec3(1.0) - scatter, vec3(0.0)) * absorbs + added;   // per colour: scattering plus absorption, in units of the density
            const vec3 albedo = scatter / max(extinction, vec3(1e-4));   // the share of what is lost that is scattered, not absorbed
            for (int j = 0; j < lights; ++j) {
                const int i = lightNear(j);
                float reach;
                const vec3 l = towardsLight(i, p, reach);
                if (reach <= 0.0) continue;
                lit += lightAt(i).color.rgb * (reach * shadowOf(i, p, vec3(0.0)) * volumePhase(shape.x, dot(l, ray))) * volumeLightPath(i, p, l, toUnit, offset, dim, colourDensity.w, extinction);
            }
            // light scattered more than once, which a bright medium holds a lot of (fitted to Cycles renders)
            source += albedo * lit * 0.25 + glow * kMultiShare * pow(albedo, vec3(kMultiPower));
            const vec3 step3 = exp(-sigma * extinction * dt);
            light += through3 * (1.0 - step3) * source;
            // Emitted light scatters on its way like any other, so that a medium that mostly scatters lets it through much better than it
            // lets a view through: it is held back less (fitted to Cycles)
            const vec3 held = max(sigma * extinction * (vec3(0.67) - 0.22 * albedo), vec3(1e-6));
            const vec3 stepE = exp(-held * dt);
            light += throughE * (1.0 - stepE) * emitted / held;   // E (1 - exp(-held dt)) / held
            throughE *= stepE;
            through3 *= step3;
        }
    }
    throughRGB = through3;
    return vec4(light * scene.exposure.x, dot(through3, vec3(1.0 / 3.0)));
}
