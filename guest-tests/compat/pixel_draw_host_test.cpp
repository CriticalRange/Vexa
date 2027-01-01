#include <cassert>
#include <cstdio>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include "../../third_party/FEX/ThunkLibs/libGL/pixel_draw_host.h"

int main() {
  EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  assert(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr));
  const EGLint config_attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                 EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
  EGLConfig config; EGLint count = 0;
  assert(eglChooseConfig(display, config_attrs, &config, 1, &count) && count == 1);
  const EGLint surface_attrs[] = {EGL_WIDTH,8,EGL_HEIGHT,8,EGL_NONE};
  EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attrs);
  const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
  EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attrs);
  assert(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display,surface,surface,context));
  glViewport(0, 0, 8, 8); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 8); glPixelStorei(GL_UNPACK_ROW_LENGTH, 5);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 1); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 2);
  glActiveTexture(GL_TEXTURE2); glEnable(GL_CULL_FACE);
  const float colors[] = {1,0,0,1, 0,1,0,1, 0,0,1,1, 1,1,1,1};
  assert(vexa_pixel::draw_rgba_float(colors, 2, 2, 2, 2, 0.5f, 1, 1));
  unsigned char pixels[4*4]{}; glReadPixels(2,2,2,2,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
  assert(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 0);
  assert(pixels[4] == 0 && pixels[5] == 255 && pixels[6] == 0);
  assert(pixels[8] == 0 && pixels[9] == 0 && pixels[10] == 255);
  assert(vexa_pixel::draw_rgba_float(colors, 2, 2, 6, 6, 0.5f, -1, -1));
  unsigned char reversed[4*4]{}; glReadPixels(4,4,2,2,GL_RGBA,GL_UNSIGNED_BYTE,reversed);
  assert(reversed[0] == 255 && reversed[1] == 255 && reversed[2] == 255);
  assert(reversed[12] == 255 && reversed[13] == 0 && reversed[14] == 0);
  const float mask[] = {1,0,0,0, 0,0,0,0};
  const float magenta[] = {1,0,1,1};
  assert(vexa_pixel::draw_rgba_float(mask, 2, 1, 0, 0, 0.5f, 1, 1, magenta));
  unsigned char mask_result[8]{}; glReadPixels(0,0,2,1,GL_RGBA,GL_UNSIGNED_BYTE,mask_result);
  assert(mask_result[0] == 255 && mask_result[1] == 0 && mask_result[2] == 255);
  assert(mask_result[4] == 0 && mask_result[5] == 0 && mask_result[6] == 0);
  GLint active, align, row_length, skip_rows, skip_pixels;
  glGetIntegerv(GL_ACTIVE_TEXTURE,&active); glGetIntegerv(GL_UNPACK_ALIGNMENT,&align);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH,&row_length); glGetIntegerv(GL_UNPACK_SKIP_ROWS,&skip_rows);
  glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&skip_pixels);
  assert(active == GL_TEXTURE2 && align == 8 && row_length == 5 && skip_rows == 1 && skip_pixels == 2 && glIsEnabled(GL_CULL_FACE));
  assert(glGetError() == GL_NO_ERROR);
  eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
  eglDestroyContext(display,context); eglDestroySurface(display,surface); eglTerminate(display);
  puts("restricted pixel draw OK");
}
