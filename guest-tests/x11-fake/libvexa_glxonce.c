/* Compatibility for recursive Wine X11 initialization only. Never bypass
 * libc's once protocol for arbitrary guest libraries or concurrent callers. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef int (*once_fn)(pthread_once_t *, void (*)(void));
static _Atomic(once_fn) real_once;
static __thread int resolving;
struct active_once {
    pthread_once_t *control;
    void (*initializer)(void);
    void *caller;
    struct active_once *previous;
};
static __thread struct active_once *active;

static once_fn resolve_once(void) {
    once_fn result = atomic_load_explicit(&real_once, memory_order_acquire);
    if (result) return result;
    /* dlsym is thread-safe; first callers may resolve independently. Never
     * execute an initializer outside libc if the dynamic loader reenters. */
    if (resolving) {
        static const char message[] = "VEXA: recursive pthread_once symbol resolution\n";
        write(2, message, sizeof(message) - 1);
        abort();
    }
    resolving = 1;
    result = (once_fn)dlsym(RTLD_NEXT, "pthread_once");
    resolving = 0;
    if (!result) abort();
    atomic_store_explicit(&real_once, result, memory_order_release);
    return result;
}

static int wine_x11_reentry(const struct active_once *entry, void *caller) {
    Dl_info initializer = {0}, outer = {0}, inner = {0};
    if (!dladdr((void *)entry->initializer, &initializer) ||
        !dladdr(entry->caller, &outer) || !dladdr(caller, &inner) ||
        !initializer.dli_fname || initializer.dli_fbase != outer.dli_fbase ||
        initializer.dli_fbase != inner.dli_fbase) return 0;
    const char *name = strrchr(initializer.dli_fname, '/');
    name = name ? name + 1 : initializer.dli_fname;
    return !strcmp(name, "winex11.so") || !strcmp(name, "winex11.drv.so") ||
           !strcmp(name, "winex11.drv");
}

static void restore_active(void *previous) { active = previous; }

int vexa_pthread_once(pthread_once_t *control, void (*initializer)(void)) {
    once_fn real = resolve_once();
    void *caller = __builtin_extract_return_addr(__builtin_return_address(0));
    for (struct active_once *entry = active; entry; entry = entry->previous) {
        if (entry->control == control && entry->initializer == initializer &&
            wine_x11_reentry(entry, caller)) return 0;
    }
    struct active_once entry = {control, initializer, caller, active};
    int result;
    active = &entry;
    /* Match libc cancellation unwind: do not leave dangling TLS stack nodes. */
    pthread_cleanup_push(restore_active, entry.previous);
    result = real(control, initializer);
    pthread_cleanup_pop(1);
    return result;
}

/* glibc 2.34 moved pthread symbols into libc. Intercept both the historical
 * ABI and new callers, otherwise freshly linked tests bypass the shim. */
#ifdef __i386__
__asm__(".symver vexa_pthread_once,pthread_once@GLIBC_2.0");
#else
__asm__(".symver vexa_pthread_once,pthread_once@GLIBC_2.2.5");
#endif
__asm__(".symver vexa_pthread_once,pthread_once@@GLIBC_2.34");
