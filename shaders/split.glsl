// What the two compute shaders of the displacement on the graphics card share (as in gpu_split.inc).
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

layout(local_size_x = 256) in;

// n: the normal it is lit with; d: the direction it moves in, which all that meet in the point agree on (both packed);
// density: texels of the height picture per unit of length around the point, agreed on in the same way
struct Corner { vec3 p; vec2 uv; uint n, d; float density; };
struct Triangle { Corner v[3]; uint base; };                 // base: the triangle of the mesh it is part of
struct Groups { uint x, y, z, count; };                      // a list's length, and the dispatch that goes through it

// A side of a mesh's triangle with another triangle on it that has other UVs or another material there. Both ends are
// in an order the two sides share.
struct Seam {
    vec3 a, b;
    vec2 ownA, ownB, otherA, otherB;
    uint own, other;                                         // the settings of the two sides
};
// What is known about a triangle of the mesh: how u and v change over it, its seams (~0: none), and what its corners
// move by, which every triangle meeting there agrees on (by the number of the point).
struct Base { vec3 u, v; uint seam[3]; vec3 corner[3]; uint point[3]; };

layout(buffer_reference, scalar) buffer Triangles { Triangle t[]; };
layout(buffer_reference, scalar) readonly buffer Bases { Base b[]; };
layout(buffer_reference, scalar) readonly buffer Seams { Seam s[]; };
layout(buffer_reference, scalar) readonly buffer Moves { float m[]; };
layout(buffer_reference, scalar) readonly buffer Heights { float h[]; };
layout(buffer_reference, scalar) buffer Counts { Groups list[3]; uint nearest; uint overflow; };   // two to split, one done
layout(buffer_reference, scalar) writeonly buffer Vertices { float f[]; };
layout(buffer_reference, scalar) writeonly buffer Indices { uint i[]; };

// a picture of heights as it lies on the mesh
struct Picture {
    Heights heights;
    uint levels;
    float bias;           // added to a level asked for in the finer layer's texels
    vec4 tile;            // uv * tile.xy + tile.zw
    uvec4 level[16];      // width, height, first value
};
// how the triangles of one material move
struct Material {
    float scale, midlevel;
    uint picture, blended;
    vec2 texels;          // across one unit of UV, in the finer layer
    uvec2 spare;
    Picture layer[3];     // below, above, and the mask between them
};
layout(buffer_reference, scalar) readonly buffer Settings {
    mat4 clip;            // from the mesh's own space to clip space
    float across, upward, height, pixels;
    uint viewOn, capacity;
    float coarse;         // 1, or more when the budget would not hold what is wanted
    uint spare;
    Material material[];
};

layout(push_constant, scalar) uniform Push {
    Settings settings;
    Triangles from, to, done;
    Counts counts;
    Bases bases;
    Seams seams;
    Vertices vertices;
    Indices indices;
    Moves moves;
    uint list;            // which of the two lists is read
    uint last;            // the last pass: nothing more is split
    uint first, count;    // the finished triangles to move
    uint material;        // ... and which material they are of
} push;

// how far the point is from the eye, and whether it is in sight (with room for `reach` around it)
float Distance(vec3 p, float reach, out bool seen) {
    vec4 c = push.settings.clip * vec4(p, 1.0);
    float across = push.settings.across, upward = push.settings.upward;
    seen = c.w > -reach && abs(c.x) < 1.2 * c.w + reach * across && abs(c.y) < 1.2 * c.w + reach * upward;
    float ex = across > 0.0 ? c.x / across : 0.0, ey = upward > 0.0 ? c.y / upward : 0.0;
    return sqrt(ex * ex + ey * ey + c.w * c.w);
}

// a direction in one number (octahedral)
uint Pack(vec3 n) {
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-20);
    vec2 o = n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(n.xy, vec2(0.0)));
    return packSnorm2x16(o);
}
vec3 Unpack(uint packed) {
    vec2 o = unpackSnorm2x16(packed);
    vec3 n = vec3(o, 1.0 - abs(o.x) - abs(o.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(n.xy, vec2(0.0)));
    return normalize(n);
}
