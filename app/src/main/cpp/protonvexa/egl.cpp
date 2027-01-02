// libEGL.so.1 for Wine: desktop OpenGL windows on Android, whose driver only knows OpenGL ES and has
// no idea of X11. Contexts and all gl* functions are those of the GL translator (native_guest.cpp);
// windows are shown by x11/gl_present.cpp.
//
// Wine must load this library with RTLD_LOCAL. Its names are the driver's own, which the translator's
// host half calls in libEGL.so (scripts/patches/proton/0011-win32u-egl-local.patch).
#include "frame_pace.h"
#include "../x11/gl_present.h"
#include "../x11/performance_hints.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <utility>

namespace {
struct Surface {
    uint32_t drawable = 0;
    EGLint width = 0, height = 0;
};
struct Translator {
    void *(*create)(void *, void *, void *, int, const int *) = nullptr;
    void (*destroy)(void *, void *) = nullptr;
    int (*makeCurrent)(void *, unsigned long, void *) = nullptr;
    void (*swap)(void *, unsigned long) = nullptr;
    void *(*find)(const char *) = nullptr;
};

thread_local EGLint lastError = EGL_SUCCESS;
thread_local EGLContext currentContext = EGL_NO_CONTEXT;
thread_local Surface *currentDraw = nullptr, *currentRead = nullptr;
int swapInterval = 1;
void *xDisplay = nullptr;
int dummy; // the address of the only display and the only config
const EGLDisplay kDisplay = &dummy;
const EGLConfig kConfig = &dummy;

EGLBoolean Fail(EGLint error) {
    lastError = error;
    return EGL_FALSE;
}
EGLBoolean Done() {
    lastError = EGL_SUCCESS;
    return EGL_TRUE;
}

template <class T> bool Load(void *library, const char *name, T &out) {
    if ((out = reinterpret_cast<T>(dlsym(library, name)))) return true;
    std::fprintf(stderr, "[VEXA][GL] %s\n", dlerror());
    return false;
}
/// Null when the translator cannot be loaded.
const Translator *Gl() {
    static const Translator *const loaded = []() -> const Translator * {
        static Translator t;
        void *guest = dlopen("libvexagl.so", RTLD_NOW | RTLD_LOCAL);
        const char *path = std::getenv("VEXA_GL_HOST");
        void *host = path ? dlopen(path, RTLD_NOW | RTLD_LOCAL) : nullptr;
        void (*setLibrary)(void *) = nullptr;
        Dl_info self{};
        if (!guest || !host || !dladdr(reinterpret_cast<void *>(&Done), &self)) {
            std::fprintf(stderr, "[VEXA][GL] %s\n", dlerror());
            return nullptr;
        }
        if (!Load(host, "Vexa_SetGlLibrary", setLibrary) || !Load(guest, "glXCreateContextAttribsARB", t.create) ||
            !Load(guest, "glXDestroyContext", t.destroy) || !Load(guest, "glXMakeCurrent", t.makeCurrent) ||
            !Load(guest, "glXSwapBuffers", t.swap) || !Load(guest, "glXGetProcAddress", t.find)) return nullptr;
        setLibrary(dlopen(self.dli_fname, RTLD_NOW | RTLD_NOLOAD));
        return &t;
    }();
    return loaded;
}

template <class T> T X11(const char *name) {
    static void *const library = dlopen("libX11.so", RTLD_NOW | RTLD_LOCAL);
    return library ? reinterpret_cast<T>(dlsym(library, name)) : nullptr;
}
EGLint DefaultVisual() {
    static const EGLint id = [] {
        const auto screen = X11<int (*)(void *)>("XDefaultScreen");
        const auto visual = X11<void *(*)(void *, int)>("XDefaultVisual");
        const auto number = X11<unsigned long (*)(void *)>("XVisualIDFromVisual");
        return xDisplay && screen && visual && number ? static_cast<EGLint>(number(visual(xDisplay, screen(xDisplay)))) : 0;
    }();
    return id;
}

/// Contexts without a surface still need one for the driver.
Surface *Nowhere() {
    static Surface surface{Vexa::X11::AddGlPbuffer(1, 1), 1, 1};
    return &surface;
}

EGLDisplay GetPlatformDisplay(EGLenum platform, void *native, const EGLAttrib *) {
    if (platform == EGL_PLATFORM_X11_KHR) xDisplay = native;
    return Gl() ? kDisplay : EGL_NO_DISPLAY;
}
EGLDisplay GetDisplay(EGLNativeDisplayType) { return Gl() ? kDisplay : EGL_NO_DISPLAY; }
EGLBoolean Initialize(EGLDisplay, EGLint *major, EGLint *minor) {
    if (major) *major = 1;
    if (minor) *minor = 5;
    return Done();
}
EGLBoolean GetConfigs(EGLDisplay, EGLConfig *configs, EGLint size, EGLint *count) {
    if (!count) return Fail(EGL_BAD_PARAMETER);
    *count = !configs || size > 0 ? 1 : 0;
    if (configs && size > 0) configs[0] = kConfig;
    return Done();
}
EGLBoolean ChooseConfig(EGLDisplay display, const EGLint *, EGLConfig *configs, EGLint size, EGLint *count) {
    return GetConfigs(display, configs, size, count);
}
EGLBoolean GetConfigAttrib(EGLDisplay, EGLConfig, EGLint name, EGLint *value) {
    switch (name) {
    case EGL_BUFFER_SIZE: *value = 32; break;
    case EGL_RED_SIZE: case EGL_GREEN_SIZE: case EGL_BLUE_SIZE: case EGL_ALPHA_SIZE: case EGL_STENCIL_SIZE: *value = 8; break;
    case EGL_DEPTH_SIZE: *value = 24; break;
    case EGL_CONFIG_ID: *value = 1; break;
    case EGL_NATIVE_VISUAL_ID: *value = DefaultVisual(); break;
    case EGL_SURFACE_TYPE: *value = EGL_WINDOW_BIT | EGL_PBUFFER_BIT; break;
    case EGL_RENDERABLE_TYPE: case EGL_CONFORMANT: *value = EGL_OPENGL_BIT; break;
    case EGL_COLOR_BUFFER_TYPE: *value = EGL_RGB_BUFFER; break;
    case EGL_TRANSPARENT_TYPE: case EGL_CONFIG_CAVEAT: *value = EGL_NONE; break;
    case EGL_MAX_PBUFFER_WIDTH: case EGL_MAX_PBUFFER_HEIGHT: *value = 4096; break;
    case EGL_MIN_SWAP_INTERVAL: *value = 0; break;
    case EGL_MAX_SWAP_INTERVAL: *value = 4; break;
    default: *value = 0;
    }
    return Done();
}

EGLContext CreateContext(EGLDisplay, EGLConfig, EGLContext share, const EGLint *) {
    // The translator's contexts are all of the one version it reports.
    void *context = Gl() ? Gl()->create(nullptr, nullptr, share, 1, nullptr) : nullptr;
    lastError = context ? EGL_SUCCESS : EGL_BAD_ALLOC;
    return context;
}
EGLBoolean MakeCurrent(EGLDisplay, EGLSurface draw, EGLSurface read, EGLContext context) {
    if (!Gl()) return Fail(EGL_NOT_INITIALIZED);
    auto *target = static_cast<Surface *>(draw);
    if (context == currentContext && (!context || (target ? target : Nowhere()) == currentDraw)) {
        if (context) currentRead = static_cast<Surface *>(read);
        return Done();
    }
    if (!context) {
        if (!Gl()->makeCurrent(nullptr, 0, nullptr)) return Fail(EGL_BAD_ACCESS);
        currentContext = EGL_NO_CONTEXT;
        currentDraw = currentRead = nullptr;
        return Done();
    }
    if (!target) target = Nowhere();
    if (!Gl()->makeCurrent(nullptr, target->drawable, context)) return Fail(EGL_BAD_SURFACE);
    currentContext = context;
    currentDraw = target;
    currentRead = static_cast<Surface *>(read);
    return Done();
}
EGLBoolean DestroyContext(EGLDisplay, EGLContext context) {
    if (!context || !Gl()) return Fail(EGL_BAD_CONTEXT);
    if (context == currentContext) MakeCurrent(kDisplay, nullptr, nullptr, nullptr);
    Gl()->destroy(nullptr, context);
    return Done();
}

EGLSurface CreateWindowSurface(EGLDisplay, EGLConfig, EGLNativeWindowType window, const EGLint *) {
    // Wine's driver without the X server counts its surfaces above 32 bits.
    if (const uint64_t surface = reinterpret_cast<uintptr_t>(window); surface >> 32) {
        Done();
        return new Surface{Vexa::X11::GlDriverWindow(surface), 0, 0};
    }
    // The presenter asks for the window over a connection of its own, which must not overtake its creation.
    if (const auto sync = X11<int (*)(void *, int)>("XSync"); sync && xDisplay) sync(xDisplay, 0);
    Done();
    return new Surface{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(window)), 0, 0};
}
EGLSurface CreatePbufferSurface(EGLDisplay, EGLConfig, const EGLint *attributes) {
    EGLint width = 1, height = 1;
    for (; attributes && *attributes != EGL_NONE; attributes += 2) {
        if (attributes[0] == EGL_WIDTH) width = attributes[1];
        if (attributes[0] == EGL_HEIGHT) height = attributes[1];
    }
    if (width < 1 || height < 1) return Fail(EGL_BAD_PARAMETER), EGL_NO_SURFACE;
    Done();
    return new Surface{Vexa::X11::AddGlPbuffer(width, height), width, height};
}
EGLBoolean DestroySurface(EGLDisplay, EGLSurface surface) {
    // Kept: EGL lets a destroyed surface live on while a thread has it current, and there are few.
    return surface ? Done() : Fail(EGL_BAD_SURFACE);
}
EGLBoolean QuerySurface(EGLDisplay, EGLSurface surface, EGLint name, EGLint *value) {
    const auto *s = static_cast<Surface *>(surface);
    *value = !s ? 0 : name == EGL_WIDTH ? s->width : name == EGL_HEIGHT ? s->height : 0;
    return Done();
}
EGLBoolean SwapInterval(EGLDisplay, EGLint interval) {
    swapInterval = interval;
    return Done();
}
EGLBoolean SwapBuffers(EGLDisplay, EGLSurface surface) {
    if (!surface || surface != currentDraw || !currentContext) return Fail(EGL_BAD_SURFACE);
    const auto drawable = currentDraw->drawable;
    if (drawable >= Vexa::X11::kGlPbuffer) return Done();
    using Clock = std::chrono::steady_clock;
    static std::mutex mutex;
    static Vexa::X11::PerformanceHints hints;
    static Clock::time_point released{};
    {
        std::lock_guard lock(mutex);
        if (released.time_since_epoch().count()) hints.Frame(Clock::now() - released, Vexa::RefreshRate());
        Vexa::Pace(swapInterval);
        released = Clock::now();
    }
    Gl()->swap(nullptr, drawable);
    return Done();
}

EGLContext GetCurrentContext() { return currentContext; }
EGLDisplay GetCurrentDisplay() { return currentContext ? kDisplay : EGL_NO_DISPLAY; }
EGLSurface GetCurrentSurface(EGLint which) { return which == EGL_READ ? currentRead : currentDraw; }
EGLint GetError() { return std::exchange(lastError, EGL_SUCCESS); }
EGLenum QueryApi() { return EGL_OPENGL_API; }
EGLBoolean Accept() { return Done(); }
EGLBoolean Refuse() { return Fail(EGL_BAD_MATCH); }
} // namespace

/// winevexa.drv looks for this; without it, it offers no OpenGL.
extern "C" __attribute__((visibility("default"))) void vexa_surface_size(uint64_t surface, int width, int height) {
    Vexa::X11::SetGlDriverSize(surface, uint32_t(width), uint32_t(height));
}

extern "C" __attribute__((visibility("default"))) const char *eglQueryString(EGLDisplay display, EGLint name) {
    switch (name) {
    case EGL_VENDOR: return "VEXA";
    case EGL_VERSION: return "1.5";
    case EGL_CLIENT_APIS: return "OpenGL";
    case EGL_EXTENSIONS:
        return display ? "EGL_KHR_create_context EGL_KHR_create_context_no_error EGL_KHR_no_config_context EGL_KHR_surfaceless_context"
                       : "EGL_EXT_client_extensions EGL_KHR_client_get_all_proc_addresses EGL_EXT_platform_base EGL_KHR_platform_x11";
    default: return nullptr;
    }
}

extern "C" __attribute__((visibility("default"))) __eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) {
    using Function = __eglMustCastToProperFunctionPointerType;
#define ENTRY(egl, ours) {#egl, reinterpret_cast<Function>(ours)}
    static const struct { const char *name; Function function; } entries[] = {
        ENTRY(eglGetPlatformDisplay, GetPlatformDisplay), ENTRY(eglGetDisplay, GetDisplay), ENTRY(eglInitialize, Initialize),
        ENTRY(eglGetConfigs, GetConfigs), ENTRY(eglChooseConfig, ChooseConfig), ENTRY(eglGetConfigAttrib, GetConfigAttrib),
        ENTRY(eglCreateContext, CreateContext), ENTRY(eglDestroyContext, DestroyContext), ENTRY(eglMakeCurrent, MakeCurrent),
        ENTRY(eglCreateWindowSurface, CreateWindowSurface), ENTRY(eglCreatePbufferSurface, CreatePbufferSurface),
        ENTRY(eglDestroySurface, DestroySurface), ENTRY(eglQuerySurface, QuerySurface), ENTRY(eglSwapInterval, SwapInterval),
        ENTRY(eglSwapBuffers, SwapBuffers), ENTRY(eglGetCurrentContext, GetCurrentContext), ENTRY(eglGetCurrentDisplay, GetCurrentDisplay),
        ENTRY(eglGetCurrentSurface, GetCurrentSurface), ENTRY(eglGetError, GetError), ENTRY(eglQueryAPI, QueryApi),
        ENTRY(eglQueryString, eglQueryString), ENTRY(eglGetProcAddress, eglGetProcAddress),
        ENTRY(eglBindAPI, Accept), ENTRY(eglReleaseThread, Accept), ENTRY(eglSurfaceAttrib, Accept), ENTRY(eglTerminate, Accept),
        ENTRY(eglWaitClient, Accept), ENTRY(eglWaitGL, Accept), ENTRY(eglWaitNative, Accept),
        // Wine wants all functions of EGL 1.5 but does not call these for what is offered above.
        ENTRY(eglBindTexImage, Refuse), ENTRY(eglReleaseTexImage, Refuse), ENTRY(eglClientWaitSync, Refuse), ENTRY(eglCopyBuffers, Refuse),
        ENTRY(eglCreateImage, Refuse), ENTRY(eglCreatePbufferFromClientBuffer, Refuse), ENTRY(eglCreatePixmapSurface, Refuse),
        ENTRY(eglCreatePlatformPixmapSurface, Refuse), ENTRY(eglCreatePlatformWindowSurface, Refuse), ENTRY(eglCreateSync, Refuse),
        ENTRY(eglDestroyImage, Refuse), ENTRY(eglDestroySync, Refuse), ENTRY(eglGetSyncAttrib, Refuse), ENTRY(eglQueryContext, Refuse),
        ENTRY(eglWaitSync, Refuse),
    };
#undef ENTRY
    if (!std::strncmp(name, "egl", 3)) {
        for (const auto &entry : entries)
            if (!std::strcmp(entry.name, name)) return entry.function;
        return nullptr;
    }
    return Gl() ? reinterpret_cast<Function>(Gl()->find(name)) : nullptr;
}
