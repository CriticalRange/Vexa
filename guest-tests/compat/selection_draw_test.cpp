#include <cassert>
#include "../../third_party/FEX/ThunkLibs/libGL/selection_draw_core.h"
static std::vector<float> vertices(std::initializer_list<std::array<float,3>> points) {
  std::vector<float> out;
  for(auto p:points){float v[]={p[0],p[1],p[2],1,0,0,1,1,0,0,1,0,0,0,1};out.insert(out.end(),v,v+15);}return out;
}
int main(){
  using namespace vexa_select;
  vexa_raster::Input input;input.viewport={0,0,100,100};
  for(int i=0;i<4;++i)input.modelview[i*5]=input.projection[i*5]=1;
  State s;uint32_t buffer[32]{};int count;
  assert(!s.selectBuffer(32,buffer));assert(!s.renderMode(kSelect,count));s.pushName(42);
  draw(s,vertices({{2,0,0},{3,0,0}}),1,input);assert(!s.hit_pending);
  draw(s,vertices({{-2,0,-.5},{0,0,.5}}),1,input);assert(s.hit_pending);
  s.renderMode(kRender,count);assert(count==1&&buffer[0]==1&&buffer[3]==42);
  assert(buffer[1]==State::depth(.5)&&buffer[2]==State::depth(.75));
  s.renderMode(kSelect,count);
  draw(s,vertices({{0,0,0},{0,1,0},{1,0,0}}),4,input,true);assert(!s.hit_pending);
  draw(s,vertices({{0,0,0},{1,0,0},{0,1,0}}),4,input,true);assert(s.hit_pending);
  s.renderMode(kRender,count);
  float feedback[32]{};s.feedbackBuffer(32,0x0600,feedback);s.renderMode(kFeedback,count);
  draw(s,vertices({{-2,0,0},{0,0,0}}),1,input);s.renderMode(kRender,count);
  assert(count==5&&feedback[0]==0x0707&&feedback[1]==0&&feedback[2]==50&&feedback[3]==50);
  s.feedbackBuffer(1,0x0600,feedback);s.renderMode(kFeedback,count);
  draw(s,vertices({{0,0,0}}),0,input);s.renderMode(kRender,count);assert(count==-1);
}
