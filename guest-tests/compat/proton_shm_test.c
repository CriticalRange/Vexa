#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

// Run as a guest ELF with VEXA_COMPAT_SESSION set and private rootfs/dev/shm.
// Exercises glibc's actual shm_open/shm_unlink syscalls, plus dirfd cleanup.
int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "child")) {
        int fd = shm_open(argv[2], O_RDWR, 0600);
        assert(fd >= 0);
        int *value = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        assert(value != MAP_FAILED && *value == 123);
        *value = 456;
        assert(shm_unlink(argv[2]) == 0);
        close(fd);
        munmap(value, 4096);
        return 0;
    }
    char name[80];
    snprintf(name, sizeof(name), "/vexa-shm-probe-%ld", (long)getpid());
    int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0);
    assert(ftruncate(fd, 4096) == 0);
    int *value = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(value != MAP_FAILED);
    *value = 123;
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        execl(argv[0], argv[0], "child", name, (char *)NULL);
        _exit(99);
    }
    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(*value == 456);
    errno = 0;
    assert(shm_open(name, O_RDWR, 0600) == -1 && errno == ENOENT);
    munmap(value, 4096);
    close(fd);
    int dir = open("/dev/shm", O_RDONLY | O_DIRECTORY);
    assert(dir >= 0);
    fd = openat(dir, name + 1, O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0);
    close(fd);
    assert(unlinkat(dir, name + 1, 0) == 0);
    close(dir);
    puts("PROTON_SHM_PASS: create, exec-reopen, shared mmap, unlink, dirfd cleanup");
    return 0;
}
