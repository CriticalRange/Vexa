#include <cassert>
#include <cstdio>
#include <vector>
#include "../../third_party/FEX/ThunkLibs/libGL/android_fixed_function.h"
using GLenum=unsigned; using GLint=int; using GLfloat=float; using GLdouble=double;
constexpr GLenum GL_INVALID_OPERATION=0x0502, GL_INVALID_ENUM=0x0500;
static unsigned error;
static std::vector<float> captured;
static void fexfn_pack_VEXA_CompatError(unsigned value) { error=value; }
extern "C" unsigned fexfn_pack_VEXA_FFUpload(const float*,int,unsigned) { return 1; }
extern "C" void fexfn_pack_VEXA_FFDrawList(const unsigned*,const int*,const float*,int,const float*) {}
extern "C" void fexfn_pack_VEXA_FFDrawImmediate(const float* vertices,int count,const float*,const float*,unsigned) {
  captured.assign(vertices,vertices+count);
}
extern "C" void fexfn_pack_VEXA_FFDelete(unsigned) {}
extern "C" void fexfn_pack_VEXA_SetClipMatrices(const float*,const float*,unsigned) {}
#define VEXA_GL_GUEST_EXPORT
#include "../../third_party/FEX/ThunkLibs/libGL/evaluator_draw_guest.inc"

int main() {
  auto& state=vexa_ff::S();
  const float positions[]{0,0,0, 2,0,0};
  const float colors[]{1,0,0,1, 0,1,0,1};
  assert(!state.evaluator.set1(0x0D97,0,1,3,2,positions));
  assert(!state.evaluator.set1(0x0D90,0,1,4,2,colors));
  state.evaluator.enabled1[7]=state.evaluator.enabled1[0]=true;
  state.color[0]=.2f; state.color[1]=.3f;
  vexa_ff::begin(0);
  glEvalCoord1f(.25f); glEvalCoord1f(.75f);
  assert(state.color[0]==.2f && state.color[1]==.3f);
  vexa_ff::end();
  assert(captured.size()==30);
  assert(captured[0]==.5f && captured[15]==1.5f);
  assert(captured[7]==.75f && captured[8]==.25f);
  assert(captured[22]==.25f && captured[23]==.75f);
  const auto list=vexa_ff::gen_lists(1);
  vexa_ff::new_list(list,vexa_ff::kCompile);
  vexa_ff::begin(0); glEvalCoord1f(.5f); vexa_ff::end();
  vexa_ff::end_list();
  const float changed[]{0,0,0, 4,0,0};
  assert(!state.evaluator.set1(0x0D97,0,1,3,2,changed));
  vexa_ff::call_list(list);
  assert(captured[0]==2.f); // evaluator state is sampled at replay, not compile.
  vexa_ff::begin(0); glEvalMesh1(0x1B00,0,1); vexa_ff::end();
  assert(error==GL_INVALID_OPERATION);
  puts("evaluator drawing, per-vertex color and list replay OK");
}
