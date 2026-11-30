#include "instance_place.h"
#include <cmath>

using namespace XSI;

Placed PlacedAt(const MATH::CTransformation& world) { return {world, world.GetMatrix4()}; }

Placed PlacedWithin(const MATH::CTransformation& member, bool softimageScaling, const MATH::CTransformation& model, const Placed& instance) {
    Placed out;
    if (!softimageScaling) {   // out of the model's space, into the instance's
        MATH::CMatrix4 back;
        back.Invert(model.GetMatrix4());
        MATH::CMatrix4 relative;
        relative.Mul(member.GetMatrix4(), back);
        out.matrix.Mul(relative, instance.matrix);
        out.parts.SetMatrix4(out.matrix);
        return out;
    }
    const MATH::CVector3 s = member.GetScaling(), sm = model.GetScaling(), si = instance.parts.GetScaling();
    const MATH::CVector3 t = member.GetTranslation(), tm = model.GetTranslation(), ti = instance.parts.GetTranslation();
    auto over = [](double a, double b) { return std::fabs(b) > 1e-12 ? a / b : 0.0; };
    const MATH::CMatrix3 ri = instance.parts.GetRotationMatrix3();
    MATH::CMatrix3 back;
    back.Transpose(model.GetRotationMatrix3());
    MATH::CMatrix3 turn;
    turn.Mul(member.GetRotationMatrix3(), back);
    turn.Mul(turn, ri);
    MATH::CVector3 offset(t.GetX() - tm.GetX(), t.GetY() - tm.GetY(), t.GetZ() - tm.GetZ());
    offset.MulByMatrix3InPlace(back);
    offset.Set(over(offset.GetX(), sm.GetX()) * si.GetX(), over(offset.GetY(), sm.GetY()) * si.GetY(), over(offset.GetZ(), sm.GetZ()) * si.GetZ());
    offset.MulByMatrix3InPlace(ri);
    offset.Set(offset.GetX() + ti.GetX(), offset.GetY() + ti.GetY(), offset.GetZ() + ti.GetZ());
    out.parts.SetScaling(MATH::CVector3(over(s.GetX(), sm.GetX()) * si.GetX(), over(s.GetY(), sm.GetY()) * si.GetY(), over(s.GetZ(), sm.GetZ()) * si.GetZ()));
    out.parts.SetRotationFromMatrix3(turn);
    out.parts.SetTranslation(offset);
    out.matrix = out.parts.GetMatrix4();
    return out;
}
