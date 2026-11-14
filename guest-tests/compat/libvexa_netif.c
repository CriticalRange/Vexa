#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Android denies the route-netlink query used by guest glibc. Its legacy
 * interface ioctl remains available. Preserve glibc on unrestricted hosts;
 * use real kernel names/indices when the netlink access check fails.
 * Allocate names separately, matching glibc if_freenameindex's ownership. */
static struct if_nameindex *vexa_ioctl_nameindex(void) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return NULL;
    struct ifreq *requests = NULL;
    struct ifconf conf = {0};
    size_t capacity = 16;
    struct if_nameindex *result = NULL;
    for (;;) {
        void *next = realloc(requests, capacity * sizeof(*requests));
        if (!next) goto fail;
        requests = next;
        conf.ifc_len = (int)(capacity * sizeof(*requests));
        conf.ifc_req = requests;
        if (ioctl(fd, SIOCGIFCONF, &conf) < 0) goto fail;
        if (conf.ifc_len < 0 || conf.ifc_len > (int)(capacity * sizeof(*requests))) {
            errno = EIO; goto fail;
        }
        if ((size_t)conf.ifc_len + sizeof(*requests) < capacity * sizeof(*requests)) break;
        if (capacity >= 4096) { errno = EOVERFLOW; goto fail; }
        capacity *= 2;
    }
    size_t count = (size_t)conf.ifc_len / sizeof(*requests), used = 0;
    result = calloc(count + 1, sizeof(*result));
    if (!result) goto fail;
    for (size_t i = 0; i < count; ++i) {
        struct ifreq req = {0};
        memcpy(req.ifr_name, requests[i].ifr_name, IFNAMSIZ);
        req.ifr_name[IFNAMSIZ - 1] = 0;
        if (ioctl(fd, SIOCGIFINDEX, &req) < 0) goto fail;
        if (req.ifr_ifindex <= 0) { errno = EIO; goto fail; }
        size_t j;
        for (j = 0; j < used; ++j) if (result[j].if_index == (unsigned)req.ifr_ifindex) break;
        if (j != used) continue;
        result[used].if_name = strdup(req.ifr_name);
        if (!result[used].if_name) goto fail;
        result[used++].if_index = (unsigned)req.ifr_ifindex;
    }
    free(requests); close(fd);
    return result;
fail:;
    int saved = errno;
    if (result) {
        for (size_t i = 0; result[i].if_name; ++i) free(result[i].if_name);
        free(result);
    }
    free(requests); close(fd); errno = saved;
    return NULL;
}

struct if_nameindex *if_nameindex(void) {
    typedef struct if_nameindex *(*nameindex_fn)(void);
    nameindex_fn original = (nameindex_fn)dlsym(RTLD_NEXT, "if_nameindex");
    if (!original) { errno = ENOSYS; return NULL; }
    struct if_nameindex *result = original();
    if (result || (errno != EACCES && errno != EPERM)) return result;
    result = vexa_ioctl_nameindex();
    if (result) fprintf(stderr, "[VEXA][NETIF] route-netlink denied; enumerated kernel interfaces with ioctl\n");
    return result;
}
