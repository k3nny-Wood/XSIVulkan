// Instanced items (mesh_placed.vert, velocity_placed.vert): the places of an item's instances, one after the other, found by the
// instance index. Matches GpuPlace in interop.cpp: the rows of the matrix taking the mesh into the item's own space now and a little
// later (motion blur), and the number of the item among all of the frame's (its extra material values).
struct Place { vec4 rows[3]; vec4 later[3]; uvec4 item; };
#ifndef PLACE_SET
#define PLACE_SET 2   // (3 with the ray tracing set: mesh_placed_rt.vert)
#endif
layout(std430, set = PLACE_SET, binding = 0) readonly buffer Places { Place places[]; };
vec3 placed(vec4 rows[3], vec3 p) { return vec4(p, 1.0) * mat3x4(rows[0], rows[1], rows[2]); }
