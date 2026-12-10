// Volumes (fog, clouds, beams): boxes ray-marched through, lit by the scene's lights and the sky. Included by final.glsl, so the
// result is laid over the finished pixel. Matches WriteVolumes in interop.cpp: binding 10 holds the count (vec4 0), then ten vec4s
// for each box: the view -> unit box matrix (4), colour + density, emission, (anisotropy, grid offset, nx, ny), (nz, size xyz) ...;
// binding 11 holds the density grids.
layout(std430, set = 1, binding = 10) readonly buffer VolumeBoxes { vec4 v[]; } volumeBoxes;
layout(std430, set = 1, binding = 11) readonly buffer VolumeGrids { float g[]; } volumeGrids;

const int kVolumeVec4 = 10;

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

// Marches the view ray through the volumes in front of `farthest`; returns the light added (rgb) and how much of what is behind
// still shows (a).
vec4 volumesAlong(vec3 origin, vec3 ray, float farthest) {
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
    float through = 1.0;
    const vec3 ambient = volumeAmbient();
    const int lights = min(int(scene.info.z + 0.5), 4);
    const float jitter = noise(gl_FragCoord.xy);
    const int steps = clamp(int(volumeBoxes.v[0].y + 0.5), 8, 128);
    for (int n = 0; n < found && through > 0.01; ++n) {
        const int k = order[n], b = 1 + k * kVolumeVec4;
        const mat4 toUnit = mat4(volumeBoxes.v[b], volumeBoxes.v[b + 1], volumeBoxes.v[b + 2], volumeBoxes.v[b + 3]);
        const vec4 colourDensity = volumeBoxes.v[b + 4], emission = volumeBoxes.v[b + 5], shape = volumeBoxes.v[b + 6], more = volumeBoxes.v[b + 7];
        const int offset = int(shape.y + 0.5);
        const ivec3 dim = ivec3(int(shape.z + 0.5), int(shape.w + 0.5), int(more.x + 0.5));
        const vec4 extra = volumeBoxes.v[b + 8];   // x: where the colour grid starts (0: none), y: the emission grid
        const int colourAt = int(extra.x + 0.5), emissionAt = int(extra.y + 0.5);
        const float t0 = enter[k], t1 = leave[k], dt = (t1 - t0) / float(steps);
        for (int s = 0; s < steps && through > 0.01; ++s) {
            const float t = t0 + (float(s) + jitter) * dt;
            const vec3 p = origin + ray * t;
            const float sigma = volumeDensity(offset, dim, (toUnit * vec4(p, 1.0)).xyz) * colourDensity.w;
            if (sigma <= 1e-5) continue;
            const vec3 unit = (toUnit * vec4(p, 1.0)).xyz;
            vec3 source = emissionAt > 0 && dim.x > 0 ? volumeColour(emissionAt, dim, unit) : emission.rgb;
            vec3 lit = ambient;
            for (int i = 0; i < lights; ++i) {
                float reach;
                const vec3 l = towardsLight(i, p, reach);
                if (reach <= 0.0) continue;
                lit += scene.lights[i].color.rgb * (reach * shadowOf(i, p, vec3(0.0)) * volumePhase(shape.x, dot(l, ray)));
            }
            source += (colourAt > 0 && dim.x > 0 ? volumeColour(colourAt, dim, unit) : colourDensity.rgb) * lit * 0.25;
            const float step_ = exp(-sigma * dt);
            light += through * (1.0 - step_) * source;
            through *= step_;
        }
    }
    return vec4(light * scene.exposure.x, through);
}
