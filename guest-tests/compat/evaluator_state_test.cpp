#include <cassert>
#include <cmath>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/vexa_evaluator_state.h"
#include "../../third_party/FEX/ThunkLibs/libGL/vexa_evaluator_emit.h"

static bool near(double a, double b) { return std::abs(a-b)<1e-9; }
struct Sink {
  unsigned primitive=~0u; int vertices=0, normals=0, begun=0, ended=0;
  void color(const std::array<double,4>&) {}
  void index(double) {}
  void normal(const std::array<double,3>&) { ++normals; }
  void texcoord(const std::array<double,4>&, int) {}
  void vertex(const std::array<double,4>&, int) { ++vertices; }
  void begin(unsigned mode) { primitive=mode; ++begun; }
  void end() { ++ended; }
};

int main() {
  using namespace vexa_eval;
  State state;
  std::vector<double> result;
  assert(state.query(kMap1+8, 0x0a00, result)==0 && result.size()==4 && result[3]==1);
  assert(state.query(kMap1+8, 0x0a01, result)==0 && result.size()==1 && result[0]==1);
  const double curve_data[] = {0,0,0,99, 1,2,3,99, 2,0,0,99};
  assert(state.set1(kMap1+7, 0, 0, 4, 3, curve_data)==kInvalidValue);
  assert(state.set1(kMap1+7, -1, 1, 2, 3, curve_data)==kInvalidValue);
  assert(state.set1(kMap1+7, -1, 1, 4, 3, curve_data)==0);
  auto point=evaluate1(state.map1[7],0);
  assert(near(point[0],1) && near(point[1],1) && near(point[2],1.5));
  point=evaluate1(state.map1[7],3); // extrapolation, not clamped
  assert(near(point[0],4) && near(point[1],-8) && near(point[2],-12));
  assert(state.query(kMap1+7,0x0a00,result)==0 && result.size()==9 && result[3]==1);
  assert(state.query(kMap1+7,0x0a02,result)==0 && result[0]==-1 && result[1]==1);

  // Strides are measured in elements; exercise both directions and padding.
  const float surface[]={0,0,0,99, 0,2,0,99, 1,0,0,99, 1,2,0,99};
  assert(state.set2(kMap2+7,0,1,8,2,0,1,4,2,surface)==0);
  point=evaluate2(state.map2[7],0.25,0.75);
  assert(near(point[0],0.25) && near(point[1],1.5) && near(point[2],0));
  auto normal=automatic_normal(state.map2[7],0.25,0.75);
  assert(near(normal[0],0) && near(normal[1],0) && near(normal[2],1));
  assert(state.query(kMap2+7,0x0a01,result)==0 && result.size()==2 && result[0]==2 && result[1]==2);
  assert(state.set_grid2(4,0,1,0,0,1)==kInvalidValue);
  assert(state.set_grid2(4,1,-1,2,2,4)==0 && state.grid2.un==4 && state.grid2.vn==2);
  assert(state.query(0,0x0a00,result)==kInvalidEnum);
  state.enabled2[7]=true; state.auto_normal=true;
  Sink sink;
  assert(mesh2(state,0x1b02,0,2,0,1,sink)==0);
  assert(sink.primitive==0x0008 && sink.begun==1 && sink.ended==1);
  assert(sink.vertices==6 && sink.normals==6);
  assert(mesh1(state,0x1b02,0,1,sink)==kInvalidEnum);
  Vertex current; current.color={.2,.3,.4,.5}; current.texcoord={8,9,10,11};
  Capture captured(current);
  assert(mesh2(state,0x1b02,0,2,0,1,captured)==0);
  assert(captured.primitives().size()==1 && captured.primitives()[0].vertices.size()==6);
  const auto& first=captured.primitives()[0].vertices[0];
  assert(first.color==current.color && first.texcoord==current.texcoord && near(first.normal[2],1));
  // A per-vertex evaluated color must not overwrite the saved current color.
  captured.color({1,0,0,1}); captured.vertex({0,0,0,1},3);
  captured.vertex({0,0,0,1},3);
  assert(captured.standalone()[0].color[0]==1 && captured.standalone()[1].color==current.color);
  std::puts("evaluator state OK");
}
