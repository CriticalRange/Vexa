#include <cassert>
#include <cstdio>
#include <functional>
#include <vector>
#include "../../third_party/FEX/ThunkLibs/libGL/vexa_evaluator_state.h"
using GLenum = unsigned; using GLdouble = double; using GLfloat = float; using GLint = int;
#define VEXA_GL_GUEST_EXPORT
static unsigned last_error;
static void fexfn_pack_VEXA_CompatError(unsigned error) { last_error=error; }
namespace vexa_ff {
struct State { vexa_eval::State evaluator; bool compiling=false, inside=false; std::vector<std::function<void()>> commands; };
State& S() { static State state; return state; }
bool in_begin() { return S().inside; }
void run_or_record_callback(std::function<void()> fn) { if(S().compiling) S().commands.push_back(std::move(fn)); else fn(); }
}
#include "../../third_party/FEX/ThunkLibs/libGL/vexa_evaluator_guest.inc"

int main() {
  using namespace vexa_eval;
  auto& state=vexa_ff::S();
  double points[]={0,0,0, 1,2,3};
  glMap1d(kMap1+7,0,1,3,2,points);
  double output[6]{}; glGetMapdv(kMap1+7,0x0a00,output);
  assert(output[3]==1 && output[4]==2 && output[5]==3);
  last_error=0; glMap1d(kMap1+7,1,1,3,2,points);
  assert(last_error==kInvalidValue);
  // Display-list captures the map at compile time and changes state at replay.
  state.compiling=true;
  double later[]={4,5,6, 7,8,9};
  glMap1d(kMap1+7,0,2,3,2,later);
  later[0]=99;
  glMapGrid1d(4,2,6);
  state.compiling=false;
  glGetMapdv(kMap1+7,0x0a00,output); assert(output[0]==0);
  for(auto& action:state.commands) action();
  glGetMapdv(kMap1+7,0x0a00,output); assert(output[0]==4 && output[3]==7);
  assert(state.evaluator.grid1.un==4 && state.evaluator.grid1.u1==2);
  state.inside=true; last_error=0;
  glMapGrid1d(8,0,1); assert(last_error==0x0502 && state.evaluator.grid1.un==4);
  std::puts("evaluator glue OK");
}
