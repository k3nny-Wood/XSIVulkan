#version 450
// The instanced vertex shader for the shading pass with lights shadowed by rays (mesh_rt.frag): the ray tracing set is set 2 there,
// so the places are at set 3.
#define PLACE_SET 3
#include "mesh_placed.vert"
