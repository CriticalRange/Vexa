#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <cstdio>
#include <cstdlib>
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_lighting_shader.h"
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_lighting_uniforms.h"

static void check(bool ok, const char *why) { if (!ok) { fprintf(stderr,"FAIL %s EGL=0x%x GL=0x%x\n",why,eglGetError(),glGetError()); std::exit(1); } }
static GLuint shader(GLenum type,const char *source) {
  GLuint s=glCreateShader(type); glShaderSource(s,1,&source,nullptr); glCompileShader(s);
  GLint ok=0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
  if (!ok) { char log[4096]{}; glGetShaderInfoLog(s,sizeof(log),nullptr,log); fprintf(stderr,"shader: %s\n",log); std::exit(1); }
  return s;
}
static void seti(GLuint p,const char *name,int v) { auto loc=glGetUniformLocation(p,name); if(loc>=0) glUniform1i(loc,v); }
static void setf(GLuint p,const char *name,float v) { auto loc=glGetUniformLocation(p,name); if(loc>=0) glUniform1f(loc,v); }
static void set4(GLuint p,const char *name,float a,float b,float c,float d) { auto loc=glGetUniformLocation(p,name); if(loc>=0) glUniform4f(loc,a,b,c,d); }
static void pixel(GLuint p, unsigned char *v) {
  const GLfloat vertices[]={-1,-1,0,1, 3,-1,0,1, -1,3,0,1};
  const GLfloat normals[]={0,0,1, 0,0,1, 0,0,1};
  glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,0,vertices); glEnableVertexAttribArray(0);
  glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,0,normals); glEnableVertexAttribArray(1);
  glDrawArrays(GL_TRIANGLES,0,3); glFinish(); glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,v);
  check(glGetError()==GL_NO_ERROR,"draw");
}
int main() {
  EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY); check(d!=EGL_NO_DISPLAY && eglInitialize(d,nullptr,nullptr),"eglInitialize");
  const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_DEPTH_SIZE,24,EGL_STENCIL_SIZE,8,EGL_NONE};
  EGLConfig cfg{}; EGLint n=0; check(eglChooseConfig(d,attrs,&cfg,1,&n) && n,"config");
  const EGLint pb[]={EGL_WIDTH,4,EGL_HEIGHT,4,EGL_NONE};
  EGLSurface surface=eglCreatePbufferSurface(d,cfg,pb);
  const EGLint ca[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE}; EGLContext ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ca);
  check(surface!=EGL_NO_SURFACE && ctx!=EGL_NO_CONTEXT && eglMakeCurrent(d,surface,surface,ctx),"context");
  printf("renderer: %s\n",glGetString(GL_RENDERER));
  GLint depth=0,stencil=0; glGetIntegerv(GL_DEPTH_BITS,&depth); glGetIntegerv(GL_STENCIL_BITS,&stencil);
  check(depth>=24 && stencil>=8,"D24S8 default framebuffer");
  GLuint vs=shader(GL_VERTEX_SHADER,vexa_legacy_lighting::untextured_vertex_shader);
  GLuint fs=shader(GL_FRAGMENT_SHADER,vexa_legacy_lighting::untextured_fragment_shader);
  GLuint p=glCreateProgram(); glAttachShader(p,vs); glAttachShader(p,fs); glBindAttribLocation(p,0,"aPos"); glBindAttribLocation(p,1,"aNrm"); glLinkProgram(p);
  GLint linked=0; glGetProgramiv(p,GL_LINK_STATUS,&linked);
  if (!linked) { char log[4096]{}; glGetProgramInfoLog(p,sizeof(log),nullptr,log); fprintf(stderr,"link: %s\n",log); return 1; }
  glUseProgram(p); const float id[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}; const float id3[]={1,0,0,0,1,0,0,0,1};
  glUniformMatrix4fv(glGetUniformLocation(p,"uMvp"),1,GL_FALSE,id); glUniformMatrix4fv(glGetUniformLocation(p,"uModelView"),1,GL_FALSE,id);
  glUniformMatrix3fv(glGetUniformLocation(p,"uNormalMatrix"),1,GL_FALSE,id3); glViewport(0,0,4,4);
  set4(p,"uColor",1,0,0,1); seti(p,"uLightingEnabled",0); seti(p,"uFogEnabled",0); unsigned char v[4]{};
  pixel(p,v); check(v[0]>=250 && v[1]<=2 && v[3]>=250,"unlit red");
  seti(p,"uFogEnabled",1); seti(p,"uFogMode",0x2601); set4(p,"uFogColor",0,0,1,1); setf(p,"uFogStart",-1); setf(p,"uFogEnd",0);
  pixel(p,v); check(v[2]>=250 && v[0]<=2 && v[3]>=250,"linear fog blue");
  seti(p,"uFogEnabled",0); seti(p,"uLightingEnabled",1); set4(p,"uMaterialEmission[0]",0,.25f,0,1); set4(p,"uMaterialDiffuse[0]",0,0,0,1);
  pixel(p,v); check(v[1]>=62 && v[1]<=66 && v[0]<=2 && v[3]>=250,"material emission");
  set4(p,"uMaterialEmission[0]",0,0,0,1); set4(p,"uMaterialDiffuse[0]",1,0,0,1);
  seti(p,"uLightEnabled[0]",1); set4(p,"uLightPosition[0]",0,0,1,0); set4(p,"uLightDiffuse[0]",1,1,1,1);
  setf(p,"uLightCutoff[0]",180);
  pixel(p,v); check(v[0]>=250 && v[1]<=2 && v[3]>=250,"directional diffuse");
  vexa_legacy_lighting::State state; state.lighting_enabled=true; state.light_enabled[0]=true;
  state.materials[0].ambient_value={0,0,0,1}; state.materials[0].diffuse_value={0,1,0,1};
  state.lights[0].position_value={0,0,1,0};
  vexa_legacy_lighting::Wire wire{};
  check(vexa_legacy_lighting::build_wire(state,vexa_legacy_lighting::identity(),wire),"wire build");
  check(vexa_legacy_lighting::upload_wire(p,wire),"wire upload");
  pixel(p,v); check(v[1]>=250 && v[0]<=2 && v[3]>=250,"wire directional diffuse");
  state.lighting_enabled=false; state.texture_2d_enabled[0]=true;
  check(vexa_legacy_lighting::build_wire(state,vexa_legacy_lighting::identity(),wire),"textured wire");
  check(wire.version==2 && sizeof(wire)==1200,"texture packet ABI");
  check(vexa_legacy_lighting::upload_wire(p,wire),"texture uniforms");
  set4(p,"uColor",1,.5f,.25f,.5f);
  GLuint texture=0; glGenTextures(1,&texture); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,texture);
  const unsigned char mask[]={255,255,255,0, 255,255,255,255};
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,2,1,0,GL_RGBA,GL_UNSIGNED_BYTE,mask);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
  const auto tex=glGetAttribLocation(p,"aTexCoord"); check(tex>=0,"texture coordinate attribute");
  glDisableVertexAttribArray(tex); glVertexAttrib4f(tex,.25f,.5f,0,1);
  pixel(p,v); check(v[3]<=2,"transparent glyph texel");
  glVertexAttrib4f(tex,.75f,.5f,0,1);
  pixel(p,v); check(v[0]>=250 && v[1]>=126 && v[1]<=130 && v[3]>=126 && v[3]<=130,"modulated glyph texel");
  seti(p,"uTextureEnvMode",0x1e01);
  pixel(p,v); check(v[0]>=250 && v[1]>=250 && v[3]>=250,"replace texture mode");
  seti(p,"uTextureEnvMode",0x2101);
  pixel(p,v); check(v[0]>=250 && v[1]>=250 && v[3]>=126 && v[3]<=130,"decal preserves primary alpha");
  glDeleteTextures(1,&texture);
  wire.version=0; check(!vexa_legacy_lighting::upload_wire(p,wire),"wire version");
  puts("legacy lighting shader OK");
  eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); eglDestroyContext(d,ctx); eglDestroySurface(d,surface); eglTerminate(d);
}
