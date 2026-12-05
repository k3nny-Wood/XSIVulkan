// The tone maps. fx.p[0].z: which one (0 ACES, 1 AgX, 2 standard, 3 the table in inputs[5], 4 raw).
vec3 agxContrast(vec3 x) { const vec3 x2 = x * x, x4 = x2 * x2; return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232; }
vec3 agx(vec3 v) {
    const mat3 into = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336, 0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 back = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417, -0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    v = clamp(log2(into * max(v, vec3(1e-10))), -12.47393, 4.026069);
    return clamp(back * agxContrast((v + 12.47393) / 16.499999), 0.0, 1.0);   // already encoded for the screen
}
// a renderer's view transform from a table (color_lut.h): logarithmic axes, one slice per blue, side by side
vec3 entry(ivec3 i) { return texelFetch(inputs[5], ivec2(i.b * 65 + i.r, i.g), 0).rgb; }
vec3 looked(vec3 c) {
    const float n = 65.0, floor_ = 1.0 / 1024.0, top = 256.0;
    const vec3 at_ = clamp(log2((max(c, vec3(0.0)) + floor_) / floor_) / log2((top + floor_) / floor_), 0.0, 1.0) * (n - 1.0);
    const ivec3 low = ivec3(min(floor(at_), vec3(n - 2.0)));
    const vec3 f = at_ - vec3(low);
    // between the four corners of the tetrahedron around the point, so that greys are made from greys alone
    const ivec3 first = f.r >= f.g ? (f.r >= f.b ? ivec3(1, 0, 0) : ivec3(0, 0, 1)) : (f.g >= f.b ? ivec3(0, 1, 0) : ivec3(0, 0, 1));
    const ivec3 last = f.r < f.g ? (f.r < f.b ? ivec3(1, 0, 0) : ivec3(0, 0, 1)) : (f.g < f.b ? ivec3(0, 1, 0) : ivec3(0, 0, 1));   // the axis of the smallest part
    const float most = max(f.r, max(f.g, f.b)), least = min(f.r, min(f.g, f.b)), middle = f.r + f.g + f.b - most - least;
    return (1.0 - most) * entry(low) + (most - middle) * entry(low + first) + (middle - least) * entry(low + ivec3(1) - last) + least * entry(low + ivec3(1));
}
vec3 toneMapped(vec3 c) {
    const int which = int(fx.p[0].z + 0.5);
    if (which == 1) return agx(c);
    if (which == 3) return looked(c);
    if (which == 4 || which == 5) return clamp(c, 0.0, 1.0);
    return toScreen(which == 0 ? filmic(c) : clamp(c, 0.0, 1.0));
}
