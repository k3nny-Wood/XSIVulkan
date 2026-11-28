#version 450
// The HDR panorama behind everything: it is written at the far depth, so whatever the host drew (the grid) stays.
layout(std140, set = 1, binding = 0) uniform Scene {   // the start of mesh.frag's block
    mat4 inverseProjection;
    mat4 inverseView;
    vec4 info;          // viewport width, height, number of lights, 1 when the projection is orthographic
    vec4 environment;   // 1 when there is one, intensity, rotation, last mip level
    vec4 exposure;      // x: PBR multiplier, y: background blur 0..1
} scene;
layout(set = 1, binding = 1) uniform sampler2D blurredMap;   // the lighting's mip chain
layout(set = 1, binding = 2) uniform sampler2D panorama;     // full resolution
layout(location = 0) out vec4 oColor;
layout(location = 1) out float oDepth;
const float kPi = 3.14159265358979;
vec3 unproject(vec2 ndc, float z) { const vec4 h = scene.inverseProjection * vec4(ndc, z, 1.0); return h.xyz / h.w; }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec3 filmic(vec3 c) { return clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0); }
void main() {
    const vec2 ndc = gl_FragCoord.xy / scene.info.xy * 2.0 - 1.0;
    const vec3 view = normalize(unproject(ndc, 1.0) - unproject(ndc, -1.0));
    const vec3 w = normalize(mat3(scene.inverseView) * view);
    const float c = cos(scene.environment.z), s = sin(scene.environment.z);
    const vec3 d = vec3(c * w.x + s * w.z, w.y, c * w.z - s * w.x);
    const vec2 uv = vec2(atan(d.x, -d.z) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi);
    const vec3 sky = scene.exposure.y > 0.0 ? textureLod(blurredMap, uv, scene.exposure.y * scene.environment.w).rgb : textureLod(panorama, uv, 0.0).rgb;
    oColor = vec4(toScreen(filmic(sky * scene.environment.y * scene.exposure.x)), 1.0);
    oDepth = 1.0;
}
