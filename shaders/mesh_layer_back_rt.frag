#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require
// The shading pass with the lights' shadows found by rays (scene.shadowRays) instead of shadow maps.
#define RAY_SHADOWS
#define LAYER 0
#include "mesh.frag"
