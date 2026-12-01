#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require
// The traced reflections on their own, to be smoothed before the last pass uses them.
#define RAY_TRACED
#define REFLECT_ONLY
#include "final.glsl"
