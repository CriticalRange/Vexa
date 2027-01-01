/* Guest libXrender.so.1. A null picture format means the window stays opaque. */
#include <X11/Xlib.h>

void* XRenderFindVisualFormat(Display* dpy, Visual* visual) {
  (void)dpy;
  (void)visual;
  return NULL;
}

Bool XRenderQueryExtension(Display* dpy, int* event_base, int* error_base) {
  (void)dpy;
  (void)event_base;
  (void)error_base;
  return False;
}

Status XRenderQueryVersion(Display* dpy, int* major, int* minor) {
  (void)dpy;
  if (major) *major = 0;
  if (minor) *minor = 0;
  return 0;
}
