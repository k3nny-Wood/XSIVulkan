// IES light profiles, as Cycles reads them: the file parsing and the angle conversions are Cycles' (util/ies.cpp, Apache-2.0,
// copied with only the names changed), and Lookup follows its kernel (kernel/util/ies.h) so the viewport's light gives
// what a render gives in every direction. The profile is evaluated once for a picture the shader looks up.
#pragma once
#include <string>
#include <vector>

class IESFile {
 public:
  // Reads the text of an .ies file; false when it is not one Cycles accepts.
  bool load(const std::string &ies);
  void clear();
  // Cycles' IES Texture without its Strength: candela in Cycles' watts. h_angle 0..2 pi, v_angle 0 (straight down the light's
  // -Z axis) .. pi, both in radians, as the kernel takes them.
  float lookup(float h_angle, float v_angle) const;
  // The profile for a light's local direction (x, y, z): what the IES Texture node makes of its Vector.
  float lookupDirection(float x, float y, float z) const;
  // width x height values of lookupDirection's angles (columns: the horizontal angle over 0..2 pi; rows: the vertical angle
  // over 0..pi), each the middle of its cell, times the scale.
  void bake(int width, int height, float scale, float *out) const;

 protected:
  bool parse(const std::string &ies);
  bool process();
  void process_type_a();
  void process_type_b();
  void process_type_c();

  std::vector<float> v_angles, h_angles;
  std::vector<std::vector<float>> intensity;
  enum IESType { TYPE_A = 3, TYPE_B = 2, TYPE_C = 1 } type = TYPE_C;
};
