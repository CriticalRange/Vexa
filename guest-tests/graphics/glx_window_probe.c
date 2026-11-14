// Real X11 regression: use GLX's visual to create a window, leave Xlib's
// creation request buffered, then bind via the host's separate connection.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"GLX_WINDOW_FAIL %d: %s\n",__LINE__,#x); return 1; } } while(0)
#define LOAD(lib,n,r,args) r (*p_##n) args = (void*)dlsym(lib,#n); CHECK(p_##n)
int main(void) {
 void* x=dlopen("libX11.so.6",RTLD_NOW); CHECK(x);
 void* gl=dlopen("libGL.so.1",RTLD_NOW); CHECK(gl);
 LOAD(x,XOpenDisplay,Display*,(const char*)); LOAD(x,XDefaultScreen,int,(Display*));
 LOAD(x,XRootWindow,Window,(Display*,int)); LOAD(x,XCreateColormap,Colormap,(Display*,Window,Visual*,int));
 LOAD(x,XCreateWindow,Window,(Display*,Window,int,int,unsigned,unsigned,unsigned,int,unsigned,Visual*,unsigned long,XSetWindowAttributes*));
 LOAD(x,XDestroyWindow,int,(Display*,Window)); LOAD(x,XFreeColormap,int,(Display*,Colormap)); LOAD(x,XFree,int,(void*)); LOAD(x,XCloseDisplay,int,(Display*));
 LOAD(gl,glXChooseVisual,XVisualInfo*,(Display*,int,int*));
 LOAD(gl,glXCreateContext,void*,(Display*,XVisualInfo*,void*,int));
 LOAD(gl,glXMakeCurrent,int,(Display*,Window,void*)); LOAD(gl,glXDestroyContext,void,(Display*,void*));
 LOAD(gl,glXGetFBConfigs,void**,(Display*,int,int*)); LOAD(gl,glXGetFBConfigAttrib,int,(Display*,void*,int,int*));
 LOAD(gl,glXGetVisualFromFBConfig,XVisualInfo*,(Display*,void*));
 LOAD(gl,glClearColor,void,(float,float,float,float)); LOAD(gl,glClear,void,(unsigned));
 LOAD(gl,glReadPixels,void,(int,int,int,int,unsigned,unsigned,void*));
 Display* d=p_XOpenDisplay(NULL); CHECK(d); int screen=p_XDefaultScreen(d);
 XVisualInfo* vi=p_glXChooseVisual(d,screen,NULL); CHECK(vi&&vi->visual);
 int count=0,id=0; void** configs=p_glXGetFBConfigs(d,screen,&count); CHECK(configs&&count);
 CHECK(!p_glXGetFBConfigAttrib(d,configs[0],0x800B,&id)); CHECK((unsigned long)id==vi->visualid);
 XVisualInfo* fv=p_glXGetVisualFromFBConfig(d,configs[0]); CHECK(fv&&fv->visualid==vi->visualid);
 Window root=p_XRootWindow(d,screen); Colormap cm=p_XCreateColormap(d,root,vi->visual,AllocNone);
 void* ctx=p_glXCreateContext(d,vi,NULL,1); CHECK(ctx);
 XSetWindowAttributes a={0}; a.colormap=cm; a.border_pixel=0;
 Window w=p_XCreateWindow(d,root,0,0,64,64,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBorderPixel,&a);
 // Intentionally no XFlush/XSync here. GLX must order the two connections.
 CHECK(p_glXMakeCurrent(d,w,ctx));
 p_glClearColor(1,0,0,1); p_glClear(0x4000); unsigned char pixel[4]={0};
 p_glReadPixels(0,0,1,1,0x1908,0x1401,pixel); CHECK(pixel[0]>240&&pixel[1]<10&&pixel[2]<10);
 CHECK(p_glXMakeCurrent(d,0,NULL)); p_glXDestroyContext(d,ctx);
 p_XDestroyWindow(d,w); p_XFreeColormap(d,cm); p_XFree(vi); p_XFree(fv); p_XFree(configs); p_XCloseDisplay(d);
 printf("GLX_WINDOW_PASS bits=%u visual=%d red=%u\n",(unsigned)(sizeof(void*)*8),id,pixel[0]); return 0;
}
