/* Guest libXi.so.6. XInput2 is reported missing so Godot stays on core X events. */
#include <X11/Xlib.h>

Status XIQueryVersion(Display* dpy, int* major, int* minor) {
  (void)dpy;
  if (major) {
    *major = 2;
  }
  if (minor) {
    *minor = 0;
  }
  return Success;
}

int XISelectEvents(Display* dpy, Window window, void* masks, int num_masks) {
  (void)dpy;
  (void)window;
  (void)masks;
  (void)num_masks;
  return BadRequest;
}

void* XIQueryDevice(Display* dpy, int deviceid, int* ndevices) {
  (void)dpy;
  (void)deviceid;
  if (ndevices) {
    *ndevices = 0;
  }
  return NULL;
}

void XIFreeDeviceInfo(void* info) {
  (void)info;
}

/* Provided by libX11, which every caller has loaded; this shim links only libc. */
extern int XWarpPointer(Display*, Window, Window, int, int, unsigned int, unsigned int, int, int) __attribute__((weak));

/* The core pointer is the only one; SDL asks for it before warping. */
Bool XIGetClientPointer(Display* dpy, Window window, int* deviceid) {
  (void)dpy; (void)window;
  if (deviceid) *deviceid = 2;
  return True;
}
int XIWarpPointer(Display* dpy, int deviceid, Window source, Window destination, double source_x, double source_y,
                  unsigned int source_width, unsigned int source_height, double x, double y) {
  (void)deviceid;
  if (!XWarpPointer) return BadRequest;
  return XWarpPointer(dpy, source, destination, (int)source_x, (int)source_y, source_width, source_height, (int)x, (int)y);
}
