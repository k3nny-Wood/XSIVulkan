// What every pass knows about the view (included by tools/mkshaders.py). Matches SceneBlock in interop.cpp.
// view space; w: type, cosine of half the cone; color.w: first shadow layer, -1 none, -2 shadows by rays. shape: 1 for light measured as
// a path tracer does, spot blend, tan of half the spread, spread scale (0: none). axisU, axisV: half sides of an area
// light; their w: radius of a point light, area of an area light
struct Light { vec4 positionType; vec4 directionCone; vec4 color; vec4 shape; vec4 axisU; vec4 axisV; };
layout(std140, set = 1, binding = 0) uniform Scene {
    mat4 projection;
    mat4 inverseProjection;
    mat4 inverseView;
    vec4 info;          // viewport width, height, number of lights, 1 when the projection is orthographic
    vec4 environment;   // 1 when there is one, intensity, rotation, last mip level
    vec4 exposure;      // x: PBR multiplier, y: background blur 0..1, z: 1 to draw the background
    vec4 effects;       // ambient occlusion on, reflections on, ground shadow on, ground height
    vec4 sizes;         // scene radius, occlusion radius, occlusion strength, share of occlusion on direct light
    vec4 shadowing;     // softness in texels, strength, map size; w: 1 when post effects follow
    vec4 harmonics[9];
    Light lights[16];
    mat4 shadows[56];    // view space -> a shadow map's clip space
    vec4 shadowInfo[56]; // x: size of a texel in world units (1: at distance one), y: 1 when it grows with distance
    mat4 view;
    vec4 trace;         // bounce light on, ray traced reflections on, rays per pixel for each
    vec4 trace2;        // x: bounce light strength
    vec4 skyInfo;       // x: lights made of the sky's bright parts (0: no sky shadows), y: where "bright" begins,
                        // z: 1 when the reflections come smoothed, w: frame of a still view's average, 0 the first
    vec4 skyLamps[128]; // pairs: direction in the panorama and angular radius; irradiance / pi
    vec4 contact;       // contact shadows on, the two scene lights that get them (-1: none)
    vec4 sun;           // the sky's sun, if it has one: direction in the panorama, its share of the bright parts' light
    vec4 debug;         // x: the debug view, 0 none (mesh.frag: debugView)
    vec4 denoise;       // y: how far the bounce light's rays turn this frame while they are denoised (0..1)
    vec4 shadowRays;    // lights shadowed by rays (Light.color.w -2): rays to each, tan of half the size of a light that has
                        // none (degrees seen from the point lit), how far the rays turn this frame (0..1)
    vec4 tiling;        // x: 1 when the lights are in manyLights, y: 1 when they are culled by tiles, z: tile size in pixels,
                        // w: the cut-off level of a culled light (towardsLight)
} scene;
layout(set = 1, binding = 1) uniform sampler2D environmentMap;   // latitude-longitude, mips blurred by roughness
layout(set = 1, binding = 2) uniform sampler2D panorama;         // full resolution
layout(set = 1, binding = 16) uniform sampler2D iesMap;          // the lights' IES profiles, 256 x 128 each, one under another (Light.axisV.w)
// Up to 16 lights are in the block above, and every pixel takes all of them. More are all here, and when they are culled a
// pixel takes the ones that reach everywhere and those of its tile of the screen (CullLights in interop.cpp): lightTiles
// holds how many reach everywhere and their indices, then the first entry and count of each tile's list, then the lists.
layout(std430, set = 1, binding = 12) readonly buffer ManyLights { Light all[]; } manyLights;
layout(std430, set = 1, binding = 13) readonly buffer LightTiles { uint t[]; } lightTiles;
Light lightAt(int i) {
    if (scene.tiling.x > 0.5) return manyLights.all[i];
    return scene.lights[i];
}
int gTileFirst = 0, gEverywhere = 0;   // of the last lightsNear
// how many lights may reach the pixel at uv (0..1 across the view); lightNear(k) is the index of the k-th
int lightsNear(vec2 uv) {
    if (scene.tiling.y < 0.5) return int(scene.info.z);
    const ivec2 tiles = ivec2(ceil(scene.info.xy / scene.tiling.z)), tile = clamp(ivec2(uv * scene.info.xy / scene.tiling.z), ivec2(0), tiles - 1);
    gEverywhere = int(lightTiles.t[0]);
    const int k = 1 + gEverywhere + 2 * (tile.y * tiles.x + tile.x);
    gTileFirst = int(lightTiles.t[k]);
    return gEverywhere + int(lightTiles.t[k + 1]);
}
int lightNear(int k) {
    if (scene.tiling.y < 0.5) return k;
    return int(k < gEverywhere ? lightTiles.t[1 + k] : lightTiles.t[gTileFirst + k - gEverywhere]);
}

const float kAmbient = 0.15;   // stands in for the scene's ambient light when there is no environment
// set while a Softimage material's Reflectivity is worked out: as XSI's renderer, its mirror shows black where there is
// nothing (no ambient level) and no lamps
bool plainMirror = false;
const float kPi = 3.14159265358979;

// view space position of a point of the screen (uv 0..1) with the given window depth
vec3 viewAt(vec2 uv, float depth) {
    const vec4 h = scene.inverseProjection * vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    return h.xyz / h.w;
}
vec2 screenOf(vec3 p) {
    const vec4 c = scene.projection * vec4(p, 1.0);
    return c.xy / c.w * 0.5 + 0.5;
}
// Half resolution reflections (scene.skyInfo.z is 2): the full size pixel that the traced pixel h stands for, one of the
// four it covers; while a still view is refined, another of them each frame. Surfaces smoother than kSharp are mirrors:
// half resolution would show on them, so the last pass traces those itself.
const float kSharp = 0.1;
ivec2 tracedAt(ivec2 h) {
    const int k = int(mod(scene.skyInfo.w, 4.0));
    return min(h * 2 + ivec2(k == 1 || k == 2 ? 1 : 0, k == 1 || k == 3 ? 1 : 0), ivec2(scene.info.xy) - 1);
}

float stillNoise(vec2 pixel) { return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))); }
// while a still view is refined each frame takes other samples (scene.skyInfo.w: which frame of the average this is)
float noise(vec2 pixel) { return fract(stillNoise(pixel) + scene.skyInfo.w * 0.61803398875); }

vec3 toWorld(vec3 d) { return normalize(mat3(scene.inverseView) * d); }
vec3 turned(vec3 d) {
    const float c = cos(scene.environment.z), s = sin(scene.environment.z);
    return vec3(c * d.x + s * d.z, d.y, c * d.z - s * d.x);
}
vec2 panoramaAt(vec3 d) { return vec2(atan(d.x, -d.z) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi); }
vec3 unturned(vec3 d) {   // from the panorama back to the world
    const float c = cos(scene.environment.z), s = sin(scene.environment.z);
    return vec3(c * d.x - s * d.z, d.y, c * d.z + s * d.x);
}
// diffuse light from the smooth sky for this normal, divided by pi: all of the environment, but for the bright parts
// when those are lights of their own
vec3 restIrradiance(vec3 n) {
    const vec3 d = turned(toWorld(n));
    const float x = d.x, y = d.y, z = d.z;
    float basis[9] = float[9](0.282095, 0.488603 * y, 0.488603 * z, 0.488603 * x, 1.092548 * x * y, 1.092548 * y * z,
                              0.315392 * (3.0 * z * z - 1.0), 1.092548 * x * z, 0.546274 * (x * x - y * y));
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 9; ++i) sum += scene.harmonics[i].rgb * basis[i];
    return max(sum, vec3(0.0)) * scene.environment.y;
}
vec3 lampLight(vec3 n) {   // the same from the lights made of the bright parts, with nothing in their way
    const int count = int(scene.skyInfo.x);
    if (count == 0) return vec3(0.0);
    const vec3 d = turned(toWorld(n));
    vec3 sum = vec3(0.0);
    for (int i = 0; i < count; ++i) sum += scene.skyLamps[2 * i + 1].rgb * max(dot(d, scene.skyLamps[2 * i].xyz), 0.0);
    return sum * scene.environment.y;
}
vec3 irradiance(vec3 n) { return restIrradiance(n) + lampLight(n); }   // the whole environment
vec3 reflected(vec3 r, float roughness) {
    return textureLod(environmentMap, panoramaAt(turned(toWorld(r))), roughness * scene.environment.w).rgb * scene.environment.y;
}

vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 filmic(vec3 c) { return clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); }

// A glowing rectangle, one sided. Exact for light falling on a surface that sees all of it (Lambert's formula for a
// polygon): the direction it effectively comes from, and `reach` such that color * reach * dot(n, l) is what arrives.
vec3 towardsArea(Light light, vec3 p, out float reach) {
    const vec3 centre = light.positionType.xyz, d = light.directionCone.xyz, u = light.axisU.xyz, v = light.axisV.xyz;
    const vec3 to = centre - p;
    reach = 0.0;
    if (dot(-to, d) <= 0.0 || light.axisV.w <= 0.0) return -d;   // behind it
    const vec3 corners[4] = vec3[4](normalize(to - u - v), normalize(to + u - v), normalize(to + u + v), normalize(to - u + v));
    vec3 sum = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        const vec3 a = corners[k], b = corners[(k + 1) % 4], c = cross(a, b);
        const float s = length(c);
        if (s > 1e-7) sum += c * (atan(s, dot(a, b)) / s);
    }
    if (dot(sum, to) < 0.0) sum = -sum;
    const float size = length(sum);
    if (size <= 1e-9) return normalize(to);
    reach = size / (2.0 * kPi * light.axisV.w);
    if (light.shape.w > 0.0) {   // a narrower spread: the share that comes this way, averaged over the surface
        float weights = 0.0, kept = 0.0;
        for (int k = 0; k < 16; ++k) {
            const vec3 from = centre + u * (float(k % 4) * 0.5 - 0.75) + v * (float(k / 4) * 0.5 - 0.75) - p;
            const float far = dot(from, from), along = clamp(dot(-from, d) / sqrt(far), 0.0, 1.0), w = along / far;
            weights += w;
            kept += w * max((light.shape.z - sqrt(max(1.0 - along * along, 0.0)) / max(along, 1e-4)) * light.shape.w, 0.0);
        }
        reach *= weights > 0.0 ? kept / weights : 0.0;
    }
    return sum / size;
}

// A smooth surface shows an area light as it is, a sharp rectangle where the mirrored ray meets it, as a path tracer
// does; the highlight formula, good for rough surfaces, spreads it into a wide glow there. The share shown that way:
float lampShare(float roughness) {
    return scene.trace.y > 0.5 ? 1.0 - smoothstep(0.08, 0.2, roughness) : 1.0 - smoothstep(0.05, 0.09, roughness);
}
// the light of the area lights (as rendered) met along a ray in view space, no farther than `farthest`; lights do not
// block each other or anything else
vec3 lampsAlong(vec3 p, vec3 r, float farthest) {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < int(scene.info.z); ++i) {
        const Light light = lightAt(i);
        if (int(light.positionType.w + 0.5) != 3 || light.shape.x < 0.5 || light.axisV.w <= 0.0) continue;
        const vec3 centre = light.positionType.xyz, d = light.directionCone.xyz, u = light.axisU.xyz, v = light.axisV.xyz;
        const float facing = dot(r, d);
        if (facing > -1e-5) continue;   // from behind or along it
        const float t = dot(centre - p, d) / facing;
        if (t <= 0.0 || t >= farthest) continue;
        const vec3 met = p + r * t - centre;
        if (abs(dot(met, u)) > dot(u, u) || abs(dot(met, v)) > dot(v, v)) continue;
        float spreadKept = 1.0;
        if (light.shape.w > 0.0) {
            const float along = clamp(-facing, 0.0, 1.0);
            spreadKept = max((light.shape.z - sqrt(max(1.0 - along * along, 0.0)) / max(along, 1e-4)) * light.shape.w, 0.0);
        }
        sum += light.color.rgb * (spreadKept / light.axisV.w);
    }
    return sum;
}

// direction to light i from p, and how much of it arrives (distance, a spot's cone)
vec3 towardsLight(int i, vec3 p, out float reach) {
    const Light light = lightAt(i);
    const int type = int(light.positionType.w + 0.5);
    if (type == 3) return towardsArea(light, p, reach);
    const bool placed = type == 0 || type == 2, physical = light.shape.x > 0.5;
    const vec3 to = light.positionType.xyz - p;
    const vec3 l = placed ? normalize(to) : -light.directionCone.xyz;
    reach = 1.0;
    if (type == 2) {   // a soft rim over the outer part of the cone, however narrow it is
        const float edge = light.directionCone.w;
        reach = smoothstep(edge, edge + max((1.0 - edge) * (physical ? light.shape.y : 0.15), 1e-5), dot(-l, light.directionCone.xyz));
    }
    // Softimage's own Light Falloff (axisU: mode, start, end, exponent), as its renderer does it
    if (!physical && placed && light.axisU.x > 0.5) {
        const float far = length(to), start = light.axisU.y, end = light.axisU.z;
        if (light.axisU.x < 1.5) reach *= clamp((end - far) / max(end - start, 1e-5), 0.0, 1.0);
        else reach *= far > end ? 0.0 : pow(1.0 + max(far - start, 0.0), -light.axisU.w);
    }
    // an IES profile (axisU, axisV: the light's X and Y axes; axisV.w: 1 + its picture): its brightness in this direction, as Cycles'
    // IES Texture finds it for the vector from the light, in the light's own space
    if (physical && placed && light.axisV.w > 0.5) {
        const vec3 away = normalize(-to), local = vec3(dot(away, light.axisU.xyz), dot(away, light.axisV.xyz), -dot(away, light.directionCone.xyz));
        const float h = (atan(local.x, local.y) + 3.14159265) * (0.5 / 3.14159265) * 256.0 - 0.5, v = acos(clamp(-local.z, -1.0, 1.0)) * (1.0 / 3.14159265) * 128.0 - 0.5;
        const int row = (int(light.axisV.w + 0.5) - 1) * 128, h0 = int(floor(h)), v0 = int(floor(v));
        const float fh = h - float(h0), fv = v - float(v0);
        const int x0 = (h0 % 256 + 256) % 256, x1 = (h0 + 1) % 256, y0 = clamp(v0, 0, 127), y1 = clamp(v0 + 1, 0, 127);
        reach *= mix(mix(texelFetch(iesMap, ivec2(x0, row + y0), 0).r, texelFetch(iesMap, ivec2(x1, row + y0), 0).r, fh),
                     mix(texelFetch(iesMap, ivec2(x0, row + y1), 0).r, texelFetch(iesMap, ivec2(x1, row + y1), 0).r, fh), fv);
    }
    if (physical && placed) {
        const float shaped = reach;
        reach /= max(dot(to, to), max(light.axisU.w * light.axisU.w, 1e-8));   // inverse square
        // culled: less by the level where it is left out, so that it fades to nothing there (CullLights)
        if (scene.tiling.y > 0.5) reach = max(reach - shaped * scene.tiling.w / max(max(abs(light.color.r), max(abs(light.color.g), abs(light.color.b))), 1e-20), 0.0);
    }
    return l;
}
