// Real-driver coverage of the new guest fixed-function/list/selection path.
#define VEXA_CLIP_PROBE_EMBEDDED
#include "clip_plane_probe.c"
int main(void) {
  CHECK(clip_plane_probe_main()==0);
  void* lib=dlopen("libGL.so.1",RTLD_NOW|RTLD_LOCAL);
  void*(*getproc)(const GLubyte*)=dlsym(lib,"glXGetProcAddress");CHECK(getproc);
  CLIP_FN(MatrixMode,void,(GLenum));CLIP_FN(LoadIdentity,void,(void));CLIP_FN(LoadMatrixf,void,(const GLfloat*));
  CLIP_FN(Begin,void,(GLenum));CLIP_FN(End,void,(void));CLIP_FN(Vertex3f,void,(GLfloat,GLfloat,GLfloat));
  CLIP_FN(Color4f,void,(GLfloat,GLfloat,GLfloat,GLfloat));
  CLIP_FN(GenLists,GLuint,(GLsizei));CLIP_FN(NewList,void,(GLuint,GLenum));CLIP_FN(EndList,void,(void));CLIP_FN(CallList,void,(GLuint));
  CLIP_FN(SelectBuffer,void,(GLsizei,GLuint*));CLIP_FN(RenderMode,GLint,(GLenum));CLIP_FN(InitNames,void,(void));CLIP_FN(PushName,void,(GLuint));
  for(int i=0;i<6;++i)p_Disable(GL_CLIP_PLANE0+i);
  p_Disable(GL_ALPHA_TEST);p_Disable(GL_DEPTH_TEST);p_Disable(GL_STENCIL_TEST);p_Disable(GL_BLEND);p_Disable(GL_SCISSOR_TEST);
  p_UseProgram(0);p_Viewport(0,0,8,8);
  c_MatrixMode(GL_PROJECTION);c_LoadIdentity();c_MatrixMode(GL_MODELVIEW);c_LoadIdentity();
#define TRI() do {c_Begin(GL_TRIANGLES);c_Vertex3f(-1,-1,0);c_Vertex3f(3,-1,0);c_Vertex3f(-1,3,0);c_End();} while(0)
  blue();c_Color4f(1,0,0,1);TRI();pixel(255,0,0);
  GLuint list=c_GenLists(1);CHECK(list);
  GLfloat moved[16]={1,0,0,0,0,1,0,0,0,0,1,0,10,0,0,1};
  c_NewList(list,GL_COMPILE);c_LoadMatrixf(moved);TRI();c_EndList();
  // Compilation does not move the live matrix; replay owns a copy of moved.
  moved[12]=0;blue();TRI();pixel(255,0,0);
  blue();c_CallList(list);pixel(0,0,255);c_LoadIdentity();
  c_NewList(list,GL_COMPILE_AND_EXECUTE);c_Color4f(0,1,0,1);TRI();c_EndList();pixel(0,255,0);
  blue();c_CallList(list);pixel(0,255,0);
  GLuint hits[16]={0};c_SelectBuffer(16,hits);CHECK(c_RenderMode(GL_SELECT)==0);c_InitNames();c_PushName(7);TRI();
  CHECK(c_RenderMode(GL_RENDER)==1);CHECK(hits[0]==1&&hits[3]==7);error_free();
  printf("FIXED_FUNCTION_PASS bits=%u immediate/list/matrix-copy/compile-execute/selection\n",(unsigned)(8*sizeof(void*)));
  return 0;
}
