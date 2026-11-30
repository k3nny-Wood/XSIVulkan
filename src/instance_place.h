// Where a Softimage model instance shows its model's objects.
#pragma once
#include <xsi_matrix3.h>
#include <xsi_matrix4.h>
#include <xsi_transformation.h>
#include <xsi_vector3.h>

// A world transform both ways Softimage uses it: as a matrix, and as the scaling, rotation and translation it is made of.
struct Placed {
    XSI::MATH::CTransformation parts;
    XSI::MATH::CMatrix4 matrix;
};

Placed PlacedAt(const XSI::MATH::CTransformation& world);

// Where an instance standing at `instance` shows an object of its model: `member` is that object's world transform and
// `model` the model's. `softimageScaling` is the object's own setting: scales then multiply axis by axis and nothing
// shears; without it the transforms are plain matrices. (Both checked against Softimage's renderer.)
Placed PlacedWithin(const XSI::MATH::CTransformation& member, bool softimageScaling, const XSI::MATH::CTransformation& model,
                    const Placed& instance);
