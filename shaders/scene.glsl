// What every pass knows about the view (included by tools/mkshaders.py). Matches SceneBlock in interop.cpp.
struct Light { vec4 positionType; vec4 directionCone; vec4 color; };   // view space; w: type, cosine of half the cone; color.w: first shadow layer, -1 none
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
    mat4 shadows[8];    // view space -> a shadow map's clip space
    vec4 shadowInfo[8]; // x: size of a texel in world units (1: at distance one), y: 1 when it grows with distance
    mat4 view;
    vec4 trace;         // bounce light on, ray traced reflections on, rays per pixel for each
    vec4 trace2;        // x: bounce light strength
} scene;
layout(set = 1, binding = 1) uniform sampler2D environmentMap;   // latitude-longitude, mips blurred by roughness
layout(set = 1, binding = 2) uniform sampler2D panorama;         // full resolution

const float kAmbient = 0.15;   // stands in for the scene's ambient light when there is no environment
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
float noise(vec2 pixel) { return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))); }

vec3 toWorld(vec3 d) { return normalize(mat3(scene.inverseView) * d); }
vec3 turned(vec3 d) {
    const float c = cos(scene.environment.z), s = sin(scene.environment.z);
    return vec3(c * d.x + s * d.z, d.y, c * d.z - s * d.x);
}
vec2 panoramaAt(vec3 d) { return vec2(atan(d.x, -d.z) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi); }
vec3 irradiance(vec3 n) {   // diffuse light from the environment for this normal, divided by pi
    const vec3 d = turned(toWorld(n));
    const float x = d.x, y = d.y, z = d.z;
    float basis[9] = float[9](0.282095, 0.488603 * y, 0.488603 * z, 0.488603 * x, 1.092548 * x * y, 1.092548 * y * z,
                              0.315392 * (3.0 * z * z - 1.0), 1.092548 * x * z, 0.546274 * (x * x - y * y));
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 9; ++i) sum += scene.harmonics[i].rgb * basis[i];
    return max(sum, vec3(0.0)) * scene.environment.y;
}
vec3 reflected(vec3 r, float roughness) {
    return textureLod(environmentMap, panoramaAt(turned(toWorld(r))), roughness * scene.environment.w).rgb * scene.environment.y;
}

vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 filmic(vec3 c) { return clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); }

// direction to light i from p, and how much of it arrives (a spot's cone)
vec3 towardsLight(int i, vec3 p, out float reach) {
    const Light light = scene.lights[i];
    const int type = int(light.positionType.w + 0.5);
    const vec3 l = type == 0 || type == 2 ? normalize(light.positionType.xyz - p) : -light.directionCone.xyz;
    reach = 1.0;
    if (type == 2) {   // a soft rim over the outer part of the cone, however narrow it is
        const float edge = light.directionCone.w;
        reach = smoothstep(edge, edge + max((1.0 - edge) * 0.15, 1e-5), dot(-l, light.directionCone.xyz));
    }
    return l;
}
