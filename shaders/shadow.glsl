// Shadow maps (after ISX's realtime display): one layer for a spot or infinite light, six for a point light, those in an array of
// their own whose layers are numbered on from the other's eight.
layout(set = 1, binding = 4) uniform sampler2DArrayShadow shadowMaps;
layout(set = 1, binding = 14) uniform sampler2DArrayShadow pointShadowMaps;
#if defined(RAY_TRACED) || defined(RAY_SHADOWS)
float tracedShadow(int i, vec3 p, vec3 n);   // (rt.glsl) a light shadowed by rays instead of maps
#endif

float shadowOf(int i, vec3 p, vec3 n) {
    const Light light = lightAt(i);
    const int base = int(floor(light.color.w + 0.5));
#if defined(RAY_TRACED) || defined(RAY_SHADOWS)
    if (base == -2) return mix(1.0, tracedShadow(i, p, n), scene.shadowing.y);
#endif
    if (base < 0) return 1.0;   // (a pass without rays: a light shadowed by rays has no shadow there)
    const int type = int(light.positionType.w + 0.5);
    int layer = base;
    const vec3 from = p - light.positionType.xyz;
    if (type == 0) {   // the cube face along the world axis the point lies towards
        const vec3 d = mat3(scene.inverseView) * from, a = abs(d);
        layer += (a.x >= a.y && a.x >= a.z) ? (d.x > 0.0 ? 0 : 1) : (a.y >= a.z ? (d.y > 0.0 ? 2 : 3) : (d.z > 0.0 ? 4 : 5));
    }
    const float texel = scene.shadowInfo[layer].x * (scene.shadowInfo[layer].y > 0.5 ? length(from) : 1.0);
    const vec4 c = scene.shadows[layer] * vec4(p + n * texel * 1.5, 1.0);   // offset along the normal by a texel or so: no acne without detached shadows
    if (c.w <= 1e-5) return 1.0;
    const vec3 at = c.xyz / c.w * 0.5 + 0.5;
    if (at.x < 0.0 || at.x > 1.0 || at.y < 0.0 || at.y > 1.0 || at.z > 1.0) return 1.0;
    const float spread = scene.shadowing.x / scene.shadowing.z, angle = 6.2831853 * noise(gl_FragCoord.xy);
    float sum = 0.0;
    for (int k = 0; k < 12; ++k) {
        const float a = float(k) * 2.399963 + angle, r = sqrt((float(k) + 0.5) / 12.0) * spread;
        const vec2 uv = at.xy + vec2(cos(a), sin(a)) * r;
        sum += layer < 8 ? texture(shadowMaps, vec4(uv, float(layer), at.z - 0.0006)) : texture(pointShadowMaps, vec4(uv, float(layer - 8), at.z - 0.0006));
    }
    return mix(1.0, sum / 12.0, scene.shadowing.y);
}
