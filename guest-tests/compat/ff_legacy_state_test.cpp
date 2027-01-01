#include <cassert>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/android_fixed_function.h"

static unsigned draws;
static unsigned last_mode;
static float captured_w;
extern "C" unsigned fexfn_pack_VEXA_FFUpload(const float*, int, unsigned) { return 1; }
extern "C" void fexfn_pack_VEXA_FFDrawList(const unsigned*, const int*, const float*, int count, const float*) { draws += count; }
extern "C" void fexfn_pack_VEXA_FFDrawImmediate(const float* verts, int count, const float*, const float*, unsigned mode) {
  assert(count >= 15 && count % 15 == 0);
  last_mode = mode;
  captured_w = verts[3];
  ++draws;
}
extern "C" void fexfn_pack_VEXA_FFDelete(unsigned) {}
extern "C" void fexfn_pack_VEXA_SetClipMatrices(const float*, const float*, unsigned) {}

int main() {
  using namespace vexa_ff;
  setenv("VEXA_REAL_X11", "1", 1);
  select_context(1);
  begin(kTriangles);
  vertex4(1, 2, 3, 2); vertex(0, 0, 0); vertex(1, 1, 1);
  end();
  assert(draws == 1 && captured_w == 2 && last_mode == 4);
  begin(0); vertex(0, 0, 0); end();
  assert(draws == 2 && last_mode == 0);
  begin(3); vertex(0, 0, 0); vertex(1, 1, 0); end();
  assert(draws == 3 && last_mode == 3);

  const unsigned list = gen_lists(1);
  assert(!is_list(list));
  new_list(list, kCompile);
  begin(kTriangles); vertex(0, 0, 0); vertex(1, 0, 0); vertex(0, 1, 0); end();
  end_list();
  assert(is_list(list));
  list_base(list);
  call_offset(0);
  assert(draws == 4);
  unsigned selected=0;
  S().selection.mode=vexa_select::kSelect;
  S().selection_draw=[&](const std::vector<float>& data,unsigned mode){assert(mode==4&&data.size()==45);++selected;};
  call_list(list);assert(selected==1&&draws==4);
  S().selection.mode=vexa_select::kRender;
  S().stipple.polygon=true;
  S().stipple_draw=[&](const std::vector<float>& data,const float*,unsigned mode){assert(mode==4&&data.size()==45);++selected;};
  call_list(list);assert(selected==2&&draws==4);
  S().stipple.polygon=false;S().stipple_draw={};
  // Compile-and-execute must execute once now and once on each later call.
  const unsigned executeList=gen_lists(1);
  int executions=0;
  new_list(executeList,0x1301);
  run_or_record_callback([&]{++executions;});
  assert(executions==1);
  end_list();call_list(executeList);assert(executions==2);
  // Self-recursion must stop at the implementation's nesting limit.
  const unsigned recursive=gen_lists(1);
  new_list(recursive,kCompile);call_list(recursive);end_list();
  call_list(recursive);assert(S().list_depth==0);
  assert(gen_lists(0)==0);
  // Lighting uses the current normal when no list command supplies one.
  normal(1,0,0);S().lighting.lighting_enabled=true;
  S().stipple_draw=[&](const std::vector<float>& data,const float*,unsigned){assert(data[4]==1&&data[5]==0&&data[6]==0);};
  call_list(list);S().lighting.lighting_enabled=false;S().stipple_draw={};
  // Matrix data is copied into the list and executed only when called.
  const unsigned matrixList=gen_lists(1);
  float transform[16];identity(transform);transform[12]=7;
  new_list(matrixList,kCompile);matrix(transform,false);matrix(transform,true);end_list();
  assert(S().model[12]==0);transform[12]=99;
  call_list(matrixList);assert(S().model[12]==14);
  load_identity();matrix_mode(kTexture);translate(3,0,0);
  assert(S().model[12]==0 && S().texture[12]==3);
  push_matrix();translate(4,0,0);pop_matrix();assert(S().texture[12]==3);
  matrix_mode(kModelView);
  const unsigned parent = gen_lists(1);
  int callback_result = 0;
  new_list(parent, kCompile);
  list_base(list);
  call_offset(0);
  run_or_record_callback([&callback_result] { ++callback_result; });
  end_list();
  assert(callback_result == 0);
  list_base(0);
  call_list(parent);
  assert(draws == 5 && callback_result == 1);
  delete_lists(list, 1);
  assert(!is_list(list));
  select_context(2);
  assert(!is_list(parent));
  select_context(1);
  assert(is_list(parent));
  select_context(0);
  assert(!active_state());
  forget_context(1);
  forget_context(2);
  puts("legacy state OK");
}
