#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string_view>
using GLuint=unsigned; using GLfloat=float; using GLubyte=unsigned char;
#define VEXA_GL_GUEST_EXPORT extern "C"
static GLuint current_index; static float current[4]; static unsigned calls;
static void fexfn_pack_glVertexAttrib4f(GLuint index,float x,float y,float z,float w) {
 current_index=index; current[0]=x; current[1]=y; current[2]=z; current[3]=w; ++calls;
}
#include "../../third_party/FEX/ThunkLibs/libGL/unsigned_byte_attrib_guest.inc"
int main() {
 // Every byte must retain its integer magnitude for the non-normalized API.
 for (unsigned n=0;n<256;++n) {
  GLubyte v[]={GLubyte(n),0,128,255}; glVertexAttrib4ubv(7,v);
  assert(current_index==7 && current[0]==float(n) && current[1]==0 && current[2]==128 && current[3]==255);
  glVertexAttrib4Nubv(3,v);
  assert(current_index==3 && std::abs(current[0]-float(n)/255)<1e-7f && current[1]==0 && current[3]==1);
 }
 const GLubyte v[]={1,2,3,255}; glVertexAttrib4ubvARB(4,v); assert(current[3]==255);
 glVertexAttrib4NubARB(5,0,255,0,255); assert(current_index==5&&current[1]==1);
 glVertexAttrib4NubvARB(6,v); assert(current_index==6&&current[3]==1);
 for (auto name : {"glVertexAttrib4ubv", "glVertexAttrib4ubvARB"}) {
  auto fn=reinterpret_cast<void(*)(GLuint,const GLubyte*)>(VexaUnsignedByteAttribProc(name)); assert(fn); fn(9,v);
  assert(current_index==9&&current[3]==255);
 }
 for (auto name : {"glVertexAttrib4Nubv", "glVertexAttrib4NubvARB"}) {
  auto fn=reinterpret_cast<void(*)(GLuint,const GLubyte*)>(VexaUnsignedByteAttribProc(name)); assert(fn); fn(9,v); assert(current[3]==1);
 }
 for (auto name : {"glVertexAttrib4Nub", "glVertexAttrib4NubARB"}) {
  auto fn=reinterpret_cast<void(*)(GLuint,GLubyte,GLubyte,GLubyte,GLubyte)>(VexaUnsignedByteAttribProc(name)); assert(fn); fn(9,0,255,0,255); assert(current[1]==1);
 }
 assert(!VexaUnsignedByteAttribProc("glVertexAttrib4ubvNV")); // NV semantics differ.
 assert(calls==521); puts("unsigned byte attributes: all 256 values and core/ARB lookup OK");
}
