#include <cassert>
#include <cstdio>
#include <functional>
#include <vector>
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_lighting_state.h"
using GLenum=unsigned; using GLboolean=unsigned char; using GLint=int; using GLfloat=float; using GLdouble=double;
constexpr GLboolean GL_TRUE=1, GL_FALSE=0;
static unsigned gl_error;
static int current_unit=0;
void fexfn_pack_VEXA_CompatError(unsigned e) { gl_error=e; }
void glGetIntegerv(unsigned p, int *v) { assert(p==0x84e0); *v=0x84c0+current_unit; }
namespace vexa_ff {
struct State { vexa_legacy_lighting::State lighting; float model[16] {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}; };
State state;
bool recording=false;
std::vector<std::function<void()>> commands;
State &S() { return state; }
void run_or_record_callback(std::function<void()> f) { if(recording) commands.push_back(std::move(f)); else f(); }
}
#define VEXA_GL_GUEST_EXPORT
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_lighting_guest.inc"
int main() {
  {
  vexa_lighting_guest::set_cap(0x0de1,true);
  GLboolean enabled=0;
  assert(vexa_lighting_guest::get_cap(0x0de1,enabled) && enabled);
  current_unit=1;
  assert(vexa_lighting_guest::get_cap(0x0de1,enabled) && !enabled);
  current_unit=0;
  vexa_lighting_guest::set_cap(0x0de1,false);
  }

  float color[] = {.25f,.5f,.75f,1};
  glFogfv(0x0b66,color);
  assert(vexa_ff::S().lighting.fog.color[2] == .75f);
  gl_error=0; glFogf(0x0b66,1);
  assert(gl_error==0x0500);
  gl_error=0; glLightf(0x4000,0x1205,129);
  assert(gl_error==0x0501 && vexa_ff::S().lighting.lights[0].exponent==0);
  vexa_ff::recording=true;
  float position[] = {1,2,3,1}; glLightfv(0x4000,0x1203,position);
  position[0]=99;
  vexa_ff::recording=false;
  vexa_ff::state.model[12]=10;
  vexa_ff::commands[0]();
  float got[4]{}; glGetLightfv(0x4000,0x1203,got);
  assert(got[0]==11 && got[1]==2 && got[3]==1);
  float plane[] = {1,0,0,0}; glTexGenfv(0x2000,0x2501,plane);
  current_unit=1;
  float got_plane[4]{}; glGetTexGenfv(0x2000,0x2501,got_plane);
  assert(got_plane[0]==1);
  plane[0]=2; glTexGenfv(0x2000,0x2501,plane);
  current_unit=0; glGetTexGenfv(0x2000,0x2501,got_plane);
  assert(got_plane[0]==1);
  current_unit=1; glGetTexGenfv(0x2000,0x2501,got_plane);
  assert(got_plane[0]==2);
  assert(vexa_lighting_guest::set_cap(0x0b60,true));
  GLboolean enabled=0; assert(vexa_lighting_guest::get_cap(0x0b60,enabled) && enabled==GL_TRUE);
  assert(!vexa_lighting_guest::set_cap(0x0b71,true));
  puts("legacy lighting guest glue OK");
}
