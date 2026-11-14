#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static pthread_once_t once = PTHREAD_ONCE_INIT;
static atomic_int count;
static void init(void) { atomic_fetch_add(&count, 1); usleep(10000); }
static void *worker(void *unused) { (void)unused; assert(!pthread_once(&once, init)); return NULL; }
static pthread_once_t retry = PTHREAD_ONCE_INIT;
static atomic_int entered;
static void cancel_init(void) {
    if (atomic_fetch_add(&entered, 1) == 0) { for (;;) { usleep(1000); pthread_testcancel(); } }
}
static void *cancel_worker(void *unused) { (void)unused; pthread_once(&retry, cancel_init); return NULL; }
static pthread_once_t recursive = PTHREAD_ONCE_INIT;
static void recur(void) { pthread_once(&recursive, recur); }
int main(int argc, char **argv) {
    assert(argc == 2);
    pthread_t threads[24];
    for (int i=0;i<24;i++) assert(!pthread_create(&threads[i], NULL, worker, NULL));
    for (int i=0;i<24;i++) assert(!pthread_join(threads[i], NULL));
    assert(atomic_load(&count) == 1);
    assert(!pthread_create(&threads[0], NULL, cancel_worker, NULL));
    while (!atomic_load(&entered)) usleep(1000);
    assert(!pthread_cancel(threads[0]));
    assert(!pthread_join(threads[0], NULL));
    assert(!pthread_once(&retry, cancel_init));
    assert(atomic_load(&entered) == 2);
    /* Generic recursion must not silently succeed through the compatibility shim. */
    pid_t child = fork(); assert(child >= 0);
    if (!child) { alarm(1); pthread_once(&recursive, recur); _exit(99); }
    int status; assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM);
    void *wine = dlopen(argv[1], RTLD_NOW); if (!wine) { puts(dlerror()); return 2; }
    int (*probe)(void) = dlsym(wine, "wine_once_probe"); assert(probe);
    assert(probe() == 1);
    puts("PASS: concurrent once, cancelled initializer retry, generic recursion preserved, Wine recursion scoped");
    return 0;
}
