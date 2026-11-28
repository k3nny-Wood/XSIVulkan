#version 450
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;
layout(set = 0, binding = 0) uniform sampler2D baseMap;   // a white pixel when the material has no image
layout(set = 2, binding = 0) uniform sampler2D normalMap;   // used when color.a says so
layout(set = 3, binding = 0) uniform sampler2D specularMap;   // a white pixel when the material has none
struct Light { vec4 positionType; vec4 directionCone; vec4 color; };   // view space; w: type, cosine of half the cone
layout(std140, set = 1, binding = 0) uniform Scene {
    mat4 inverseProjection;
    vec4 info;   // viewport width, height, number of lights, 1 when the projection is orthographic
    Light lights[16];
} scene;
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUV;
layout(location = 0) out vec4 oColor;
layout(location = 1) out float oDepth;   // depth travels to OpenGL as an ordinary R32F colour image

const float kAmbient = 0.15;   // stands in for the scene's ambient light

// this pixel's position in view space; the stored depth is GL window depth
vec3 viewPosition() {
    const vec4 h = scene.inverseProjection * vec4(gl_FragCoord.xy / scene.info.xy * 2.0 - 1.0, gl_FragCoord.z * 2.0 - 1.0, 1.0);
    return h.xyz / h.w;
}

// Tilts the normal by the map. The tangents come from how position and UV change across the screen (per triangle),
// so no tangent data is needed and mirrored UVs work by themselves.
vec3 mapped(vec3 n, vec3 p) {
    vec3 m = texture(normalMap, vUV).xyz * 2.0 - 1.0;
    if (mod(pc.color.a, 4.0) > 2.5) m.y = -m.y;
    const vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    const vec2 duv1 = dFdx(vUV), duv2 = dFdy(vUV);
    const vec3 across2 = cross(dp2, n), across1 = cross(n, dp1);
    const float side = dot(cross(dp1, dp2), n) < 0.0 ? -1.0 : 1.0;
    const vec3 t = side * (across2 * duv1.x + across1 * duv2.x), b = side * (across2 * duv1.y + across1 * duv2.y);
    const float longest = max(dot(t, t), dot(b, b));
    if (longest <= 0.0) return n;   // no UVs here
    return normalize(mat3(t * inversesqrt(longest), b * inversesqrt(longest), n) * m);
}

// Phong highlight of light coming from direction l, seen from direction v
float highlight(vec3 n, vec3 l, vec3 v, float exponent) {
    if (dot(n, l) <= 0.0) return 0.0;
    return pow(max(dot(reflect(-l, n), v), 1e-6), max(exponent, 1.0));
}

// returns the diffuse light and adds the highlights' light to `shine`
vec3 lighting(vec3 n, vec3 p, float exponent, inout vec3 shine) {
    vec3 sum = vec3(kAmbient);
    const vec3 v = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    for (int i = 0; i < int(scene.info.z); ++i) {
        const Light light = scene.lights[i];
        const int type = int(light.positionType.w + 0.5);
        const bool local = type == 0 || type == 2;
        const vec3 l = local ? normalize(light.positionType.xyz - p) : -light.directionCone.xyz;
        float reach = 1.0;   // what a spot's cone lets through
        if (type == 2) {   // a soft rim over the outer part of the cone, however narrow it is
            const float edge = light.directionCone.w;
            reach = smoothstep(edge, edge + max((1.0 - edge) * 0.15, 1e-5), dot(-l, light.directionCone.xyz));
        }
        sum += light.color.rgb * (max(dot(n, l), 0.0) * reach);
        shine += light.color.rgb * (highlight(n, l, v, exponent) * reach);
    }
    return sum;
}

void main() {
    const float len = length(vNormal);
    vec3 n = len > 1e-12 ? vNormal / len : vec3(0.0, 0.0, 1.0);
    vec3 light = vec3(1.0);   // constant materials
    vec3 shine = vec3(0.0);
    const float mode = mod(pc.color.a, 4.0), exponent = floor(pc.color.a / 4.0);
    if (mode > 0.5) {   // 1 lit, 2 lit with a normal map, 3 the same with its green channel turned over
        const vec3 p = viewPosition();
        const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
        vec3 face = cross(dFdx(p), dFdy(p));   // the triangle's own normal, turned towards the eye
        if (dot(face, toEye) < 0.0) face = -face;
        if (dot(n, face) < 0.0) n = -n;        // two sided
        if (mode > 1.5) n = mapped(n, p);
        if (scene.info.z < 0.5) {   // headlight
            light = vec3(0.25 + 0.75 * abs(n.z));
            shine = vec3(highlight(n, toEye, toEye, exponent));
        } else light = lighting(n, p, exponent, shine);
    }
    const vec3 specular = vec3(pc.n0.w, pc.n1.w, pc.n2.w) * texture(specularMap, vUV).rgb;
    oColor = vec4(texture(baseMap, vUV).rgb * pc.color.rgb * light + specular * shine, 1.0);
    // pushed back a little (more on steep surfaces) so the host's wireframe lying on the surface stays on top
    oDepth = gl_FragCoord.z + 1.5 * fwidth(gl_FragCoord.z) + 1.2e-7;
}
