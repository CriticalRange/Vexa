// libandroid-sysvshm.so: the System V shared memory names winex11 links to.
//
// Android has no System V shared memory (the calls are blocked for apps). Saying so makes winex11
// send the pictures of plain windows through the X socket, as the x86 runtime does on this system.
// Games draw through Vulkan, whose images are shared with the X server as hardware buffers and do
// not come this way.
#include <errno.h>
#include <stddef.h>
#include <sys/types.h>

#define EXPORT __attribute__((visibility("default")))
struct shmid_ds;

static int unsupported(void) {
    errno = ENOSYS;
    return -1;
}

EXPORT int shmget(key_t key, size_t size, int flags) { (void)key; (void)size; (void)flags; return unsupported(); }
EXPORT void *shmat(int id, const void *address, int flags) { (void)id; (void)address; (void)flags; unsupported(); return (void *)-1; }
EXPORT int shmdt(const void *address) { (void)address; return unsupported(); }
EXPORT int shmctl(int id, int command, struct shmid_ds *buffer) { (void)id; (void)command; (void)buffer; return unsupported(); }
