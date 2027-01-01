#include <cassert>
#include "../../third_party/FEX/ThunkLibs/libGL/stipple_core.h"
int main(){
  float mvp[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
  std::vector<float> line(30);line[0]=-1;line[3]=1;line[15]=1;line[18]=1;
  auto out=vexa_stipple::lines(line,1,mvp,16,16,1,0x5555);
  assert(out.size()==8*2*15);assert(out[0]==-1&&out[15]==-.875);
  assert(vexa_stipple::lines(line,1,mvp,16,16,1,0).empty());
  out=vexa_stipple::lines(line,1,mvp,16384,16384,1,65535);assert(out.size()==30);
  out=vexa_stipple::lines(line,1,mvp,16,16,2,1);assert(out.size()==30&&out[15]==-.75);
  line[0]=-2;out=vexa_stipple::lines(line,1,mvp,16,16,1,1);assert(out.size()==30&&out[0]==-1);
  line[0]=2;line[15]=3;assert(vexa_stipple::lines(line,1,mvp,16,16,1,65535).empty());
}
