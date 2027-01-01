#include <cassert>
#include <cmath>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_lighting_state.h"

using namespace vexa_legacy_lighting;
static bool close(float a, float b) { return std::fabs(a-b) < 0.0001f; }

int main() {
  State s;
  assert(s.fog.mode == vexa_legacy_lighting::exp && s.fog.density == 1 && s.fog.color[3] == 0);
  const float fog[] = {1.2f, -.2f, .5f, 1.f};
  assert(s.fog.set(fog_color, fog) == no_error);
  assert(s.fog.color[0] == 1 && s.fog.color[1] == 0 && s.fog.color[2] == .5f);
  const float negative = -1;
  assert(s.fog.set(fog_density, &negative) == invalid_value && s.fog.density == 1);
  const float bad_mode = 123;
  assert(s.fog.set(fog_mode, &bad_mode) == invalid_enum && s.fog.mode == vexa_legacy_lighting::exp);
  assert(s.lights[0].diffuse_value[0] == 1 && s.lights[1].diffuse_value[0] == 0);
  auto model = identity(); model[0] = 2; model[5] = 4; model[10] = 8; model[12] = 10;
  const float pos[] = {1,2,3,1};
  assert(s.lights[0].set(position, pos, model) == no_error);
  assert(s.lights[0].position_value == (Vec4{12,8,24,1}));
  const float direction[] = {2,4,8};
  assert(s.lights[0].set(spot_direction, direction, model) == no_error);
  auto d = s.lights[0].direction_value;
  assert(close(d[0],4) && close(d[1],16) && close(d[2],64));
  const float cutoff = 91;
  assert(s.lights[0].set(spot_cutoff, &cutoff, model) == invalid_value && s.lights[0].cutoff == 180);
  unsigned count=0;
  assert(s.lights[0].get(spot_direction, count) && count == 3);
  assert(!s.lights[0].get(999, count) && count == 0);
  const float mat[] = {.1f,.3f,.7f,.9f};
  assert(s.set_material(front, ambient_diffuse, mat) == no_error);
  assert(s.materials[0].ambient_value == s.materials[0].diffuse_value);
  assert(s.materials[1].diffuse_value[0] == .8f);
  const float too_shiny=129;
  assert(s.set_material(front_and_back, shininess, &too_shiny) == invalid_value);
  assert(s.materials[0].shiny == 0 && s.materials[1].shiny == 0);
  const float plane[] = {2,4,8,1};
  assert(s.texgen[0][0].set(0, eye_plane, plane, model) == no_error);
  const auto eye = s.texgen[0][0].eye;
  assert(close(eye[0],1) && close(eye[1],1) && close(eye[2],1) && close(eye[3],-9));
  Mat4 singular{};
  assert(s.texgen[0][0].set(0, eye_plane, plane, singular) == invalid_value);
  assert(s.texgen[0][0].eye == eye);
  const float sphere=float(sphere_map);
  assert(s.texgen[0][2].set(2, texture_gen_mode, &sphere, model) == invalid_enum);
  assert(s.texgen[0][0].set(0, texture_gen_mode, &sphere, model) == no_error);
  assert(s.texenv[0].set(texture_env, texture_env_color, fog) == no_error);
  assert(s.texenv[0].color == s.fog.color);
  assert(s.set_color_material(front_and_back, ambient_diffuse) == no_error);
  assert(s.set_color_material(front, shininess) == invalid_enum);
  assert(s.update_color_material(mat) == no_error);
  assert(s.materials[1].diffuse_value == s.materials[0].diffuse_value);
  float output[4]{};
  assert(s.fog.get(fog_color, output, count) == no_error && count == 4 && output[2] == .5f);
  assert(s.texgen[0][0].get(eye_plane, output, count) == no_error && count == 4 && close(output[3], -9));
  assert(s.texenv[0].get(texture_env, texture_env_mode, output, count) == no_error && count == 1 && output[0] == float(modulate));
  puts("legacy lighting state OK");
}
