#include <cassert>
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_array_decode.h"
int main(){
  float out[4];uint8_t color[]={0,128,255,255};
  assert(vexa_array::decode(color,0x1401,4,true,true,out));assert(out[0]==1&&out[2]==0&&out[3]==1);
  int8_t normal[]={-128,127,0};assert(vexa_array::decode(reinterpret_cast<uint8_t*>(normal),0x1400,3,true,false,out));
  assert(out[0]==-1&&out[1]==1&&out[2]==0);
  uint8_t unaligned[17];double data[]={2.5,-8};std::memcpy(unaligned+1,data,sizeof(data));
  assert(vexa_array::decode(unaligned+1,0x140A,2,false,false,out));assert(out[0]==2.5&&out[1]==-8&&out[2]==0&&out[3]==1);
  assert(!vexa_array::decode(color,0xffff,4,false,false,out));
}
