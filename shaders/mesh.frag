#version 450
// color.a >= 0: XSI's Phong-style materials, 4 * exponent + mode (0 constant, 1 lit, 2 and 3 with a normal map).
// color.a < 0: PBR, -(1 + 1 normal map + 2 green turned over + 4 height map); n0.w roughness, n1.w metallic, n2.w depth.
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;
layout(set = 0, binding = 0) uniform sampler2D baseMap;        // white pixels stand in for missing maps
layout(set = 0, binding = 1) uniform sampler2D normalMap;
layout(set = 0, binding = 2) uniform sampler2D specularMap;
layout(set = 0, binding = 3) uniform sampler2D roughnessMap;
layout(set = 0, binding = 4) uniform sampler2D metallicMap;
layout(set = 0, binding = 5) uniform sampler2D aoMap;
layout(set = 0, binding = 6) uniform sampler2D heightMap;
struct Light { vec4 positionType; vec4 directionCone; vec4 color; };   // view space; w: type, cosine of half the cone
layout(std140, set = 1, binding = 0) uniform Scene {
    mat4 inverseProjection;
    mat4 inverseView;
    vec4 info;          // viewport width, height, number of lights, 1 when the projection is orthographic
    vec4 environment;   // 1 when there is one, intensity, rotation, last mip level
    vec4 exposure;      // x: PBR multiplier
    vec4 harmonics[9];
    Light lights[16];
} scene;
layout(set = 1, binding = 1) uniform sampler2D environmentMap;   // latitude-longitude, mips blurred by roughness
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUV;
layout(location = 0) out vec4 oColor;
layout(location = 1) out float oDepth;   // depth travels to OpenGL as an ordinary R32F colour image

const float kAmbient = 0.15;   // stands in for the scene's ambient light when there is no environment
const float kPi = 3.14159265358979;

// this pixel's position in view space; the stored depth is GL window depth
vec3 viewPosition() {
    const vec4 h = scene.inverseProjection * vec4(gl_FragCoord.xy / scene.info.xy * 2.0 - 1.0, gl_FragCoord.z * 2.0 - 1.0, 1.0);
    return h.xyz / h.w;
}

// Directions of +u and +v on the surface, from how position and UV change across the screen (per triangle), so no
// tangent data is needed and mirrored UVs work by themselves. Both come out zero where there are no UVs.
void tangents(vec3 n, vec3 p, out vec3 t, out vec3 b) {
    const vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    const vec2 duv1 = dFdx(vUV), duv2 = dFdy(vUV);
    const vec3 across2 = cross(dp2, n), across1 = cross(n, dp1);
    const float side = dot(cross(dp1, dp2), n) < 0.0 ? -1.0 : 1.0;
    t = side * (across2 * duv1.x + across1 * duv2.x);
    b = side * (across2 * duv1.y + across1 * duv2.y);
}

vec3 tilt(vec3 n, vec3 t, vec3 b, vec3 m, bool invertGreen) {
    if (invertGreen) m.y = -m.y;
    const float longest = max(dot(t, t), dot(b, b));
    if (longest <= 0.0) return n;
    return normalize(mat3(t * inversesqrt(longest), b * inversesqrt(longest), n) * m);
}

// view space direction -> panorama coordinates
vec3 toWorld(vec3 d) { return normalize(mat3(scene.inverseView) * d); }
vec3 turned(vec3 d) {
    const float c = cos(scene.environment.z), s = sin(scene.environment.z);
    return vec3(c * d.x + s * d.z, d.y, c * d.z - s * d.x);
}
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
    const vec3 d = turned(toWorld(r));
    const vec2 uv = vec2(atan(d.x, -d.z) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi);
    return textureLod(environmentMap, uv, roughness * scene.environment.w).rgb * scene.environment.y;
}

vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 filmic(vec3 c) { return clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); }

// Phong highlight of light coming from direction l, seen from direction v
float highlight(vec3 n, vec3 l, vec3 v, float exponent) {
    if (dot(n, l) <= 0.0) return 0.0;
    return pow(max(dot(reflect(-l, n), v), 1e-6), max(exponent, 1.0));
}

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

// metallic-roughness: GGX highlight and Lambert diffuse for light of strength `radiance` from l
vec3 reflectance(vec3 n, vec3 v, vec3 l, vec3 radiance, vec3 albedo, vec3 f0, float roughness, float metallic) {
    const float nl = dot(n, l);
    if (nl <= 0.0) return vec3(0.0);
    const vec3 h = normalize(l + v);
    const float nv = max(dot(n, v), 1e-4), nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);
    const float a = roughness * roughness, a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0, k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    const vec3 f = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    const float distribution = a2 / (kPi * d * d), shadowing = 1.0 / ((nv * (1.0 - k) + k) * (nl * (1.0 - k) + k)) * 0.25;
    return ((1.0 - f) * (1.0 - metallic) * albedo / kPi + f * distribution * shadowing) * radiance * nl;
}

vec3 pbr(vec3 n, vec3 p, vec3 v, vec3 albedo, float roughness, float metallic, float ao) {
    const vec3 f0 = mix(vec3(0.04), albedo, metallic);
    vec3 colour = vec3(0.0);
    const int count = int(scene.info.z);
    // light strengths are XSI's colours times pi, so a white matt surface facing a white light comes out white
    for (int i = 0; i < count; ++i) {
        float reach;
        const vec3 l = towardsLight(i, p, reach);
        colour += reflectance(n, v, l, scene.lights[i].color.rgb * kPi * reach, albedo, f0, roughness, metallic);
    }
    if (scene.environment.x > 0.5) {
        const float nv = max(dot(n, v), 0.0);
        // Karis' fit of the split-sum BRDF table
        const vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
        const float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
        const vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
        const vec3 f = f0 * ab.x + ab.y;
        colour += (irradiance(n) * albedo * (1.0 - metallic) * (1.0 - f) + reflected(reflect(-v, n), roughness) * f) * ao;
    } else {
        if (count == 0) colour += reflectance(n, v, v, vec3(0.75 * kPi), albedo, f0, roughness, metallic);   // headlight
        colour += (albedo * (1.0 - metallic) + f0) * kAmbient * ao;
    }
    return colour;
}

// Shifts the UVs as if the height map had depth: the view ray is followed down into it (parallax occlusion).
vec2 parallax(vec3 n, vec3 t, vec3 b, vec3 v, float depth, vec2 dx, vec2 dy) {
    if (dot(t, t) <= 0.0 || dot(b, b) <= 0.0) return vUV;
    const vec3 view = vec3(dot(v, normalize(t)), dot(v, normalize(b)), max(dot(v, n), 0.2));
    const int steps = int(mix(40.0, 12.0, clamp(view.z, 0.0, 1.0)));
    const vec2 stride = -view.xy / view.z * depth / float(steps);
    vec2 uv = vUV;
    float layer = 0.0, here = 1.0 - textureGrad(heightMap, uv, dx, dy).r, before = here;
    for (int i = 0; i < steps && layer < here; ++i) {
        uv += stride;
        layer += 1.0 / float(steps);
        before = here;
        here = 1.0 - textureGrad(heightMap, uv, dx, dy).r;
    }
    if (layer <= 0.0) return uv;
    const float over = here - layer, under = before - (layer - 1.0 / float(steps));   // meet between the last two steps
    return uv - stride * clamp(over / (over - under - 1e-6), 0.0, 1.0);
}

void main() {
    const float len = length(vNormal);
    vec3 n = len > 1e-12 ? vNormal / len : vec3(0.0, 0.0, 1.0);
    // pushed back a little (more on steep surfaces) so the host's wireframe lying on the surface stays on top
    oDepth = gl_FragCoord.z + 1.5 * fwidth(gl_FragCoord.z) + 1.2e-7;
    const bool physical = pc.color.a < 0.0;
    const float flags = -pc.color.a - 1.0;
    const float mode = physical ? 0.0 : mod(pc.color.a, 4.0), exponent = physical ? 0.0 : floor(pc.color.a / 4.0);
    const vec3 specular = vec3(pc.n0.w, pc.n1.w, pc.n2.w);
    if (!physical && mode <= 0.5) {   // constant materials
        oColor = vec4(texture(baseMap, vUV).rgb * pc.color.rgb + specular * 0.0, 1.0);
        return;
    }
    const vec3 p = viewPosition();
    const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    vec3 face = cross(dFdx(p), dFdy(p));   // the triangle's own normal, turned towards the eye
    if (dot(face, toEye) < 0.0) face = -face;
    if (dot(n, face) < 0.0) n = -n;        // two sided
    vec3 t, b;
    tangents(n, p, t, b);
    if (physical) {
        const vec2 dx = dFdx(vUV), dy = dFdy(vUV);
        const bool hasNormal = mod(flags, 2.0) > 0.5, invert = mod(flags, 4.0) > 1.5, hasHeight = flags > 3.5;
        const vec2 uv = hasHeight && pc.n2.w > 0.0 ? parallax(n, t, b, toEye, pc.n2.w, dx, dy) : vUV;
        if (hasNormal) n = tilt(n, t, b, textureGrad(normalMap, uv, dx, dy).xyz * 2.0 - 1.0, invert);
        const vec3 albedo = toLinear(clamp(textureGrad(baseMap, uv, dx, dy).rgb * pc.color.rgb, 0.0, 1.0));
        const float roughness = clamp(pc.n0.w * textureGrad(roughnessMap, uv, dx, dy).r, 0.045, 1.0);
        const float metallic = clamp(pc.n1.w * textureGrad(metallicMap, uv, dx, dy).r, 0.0, 1.0);
        const float ao = textureGrad(aoMap, uv, dx, dy).r;
        oColor = vec4(toScreen(filmic(pbr(n, p, toEye, albedo, roughness, metallic, ao) * scene.exposure.x)), 1.0);
        return;
    }
    if (mode > 1.5) n = tilt(n, t, b, texture(normalMap, vUV).xyz * 2.0 - 1.0, mode > 2.5);
    vec3 light, shine = vec3(0.0);
    // the environment, when there is one, replaces the fixed ambient level
    const vec3 ambient = scene.environment.x > 0.5 ? toScreen(clamp(irradiance(n), 0.0, 1.0)) : vec3(kAmbient);
    const int count = int(scene.info.z);
    if (count == 0 && scene.environment.x < 0.5) {   // headlight
        light = vec3(0.25 + 0.75 * abs(n.z));
        shine = vec3(highlight(n, toEye, toEye, exponent));
    } else {
        light = ambient;
        for (int i = 0; i < count; ++i) {
            float reach;
            const vec3 l = towardsLight(i, p, reach);
            light += scene.lights[i].color.rgb * (max(dot(n, l), 0.0) * reach);
            shine += scene.lights[i].color.rgb * (highlight(n, l, toEye, exponent) * reach);
        }
    }
    oColor = vec4(texture(baseMap, vUV).rgb * pc.color.rgb * light + specular * texture(specularMap, vUV).rgb * shine, 1.0);
}
