#include <cassert>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/vexa_selection_state.h"
#include "../../third_party/FEX/ThunkLibs/libGL/vexa_selection_clip.h"

int main() {
  using namespace vexa_select;
  State s; int result=0;
  assert(s.renderMode(kSelect,result)==kInvalidOperation);
  uint32_t buffer[32]{};
  assert(s.selectBuffer(32,buffer)==0);
  assert(s.renderMode(kSelect,result)==0 && result==0);
  assert(s.loadName(1)==kInvalidOperation && s.popName()==kStackUnderflow);
  assert(s.pushName(42)==0);
  s.hit(.25,.5); s.hit(.1,.75);
  assert(s.pushName(7)==0); // flush the first hit with its original stack
  s.hit(0,1);
  assert(s.renderMode(kRender,result)==0 && result==2);
  assert(buffer[0]==1 && buffer[3]==42 && buffer[4]==2 && buffer[7]==42 && buffer[8]==7);
  assert(buffer[1]<buffer[2] && buffer[5]==0 && buffer[6]==0xffffffffu);
  assert(s.names.empty() && State::depth(.5)==0x80000000u);
  uint32_t too_small[2]{};
  assert(s.selectBuffer(2,too_small)==0 && s.renderMode(kSelect,result)==0);
  s.hit(0,1); assert(s.renderMode(kRender,result)==0 && result==-1);
  assert(too_small[0]==0 && too_small[1]==0); // prefix of overflowing hit is retained
  float feedback[2]{};
  assert(s.feedbackBuffer(2,0x600,feedback)==0 && s.renderMode(kFeedback,result)==0);
  s.passThrough(12.5f);
  assert(s.renderMode(kRender,result)==0 && result==2);
  assert(feedback[0]==static_cast<float>(kPassThroughToken) && feedback[1]==12.5f);
  float rich[32]{};
  assert(s.feedbackBuffer(32,0x0603,rich)==0 && s.renderMode(kFeedback,result)==0);
  FeedbackVertex vertex{{1,2,3,4},{.1f,.2f,.3f,.4f},{5,6,7,8},9};
  s.feedbackPrimitive(0x0701,&vertex,1,false);
  assert(s.renderMode(kRender,result)==0 && result==12);
  assert(rich[0]==0x0701 && rich[1]==1 && rich[3]==3 && rich[4]==.1f && rich[11]==8);
  assert(clipPoint({0,0,0,1}) && !clipPoint({2,0,0,1}));
  ClipVertex a{-2,0,-2,1}, b{0,0,0,1};
  assert(clipLine(a,b) && a.x==-1 && a.z==-1);
  auto polygon=clipPolygon({{-2,-1,0,1},{1,-1,0,1},{0,1,0,1}});
  assert(polygon.size()>=3);
  double low=0,high=0;
  assert(depthInterval(polygon,.2,.8,low,high));
  assert(std::abs(low-.5)<1e-9 && std::abs(high-.5)<1e-9);
  assert(clipPolygon({{2,0,0,1},{3,1,0,1},{3,-1,0,1}}).empty());
  std::puts("selection state OK");
}
