#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;

// Run inside VEXA for both ELF ABIs. The child must load an anonymous ELF,
// preserve a custom argv[0], consume the transport env, and preserve the
// original descriptor only when it was not marked CLOEXEC.
int main(int argc, char **argv) {
  if (argc == 5 && !strcmp(argv[0], "fd-child-name")) {
    const int fd = atoi(argv[2]), cloexec = atoi(argv[3]);
    assert(!strcmp(argv[1], "child"));
    assert(getenv("FEX_EXECVEFD") == NULL);
    struct stat st;
    const int same_file = fstat(fd, &st) == 0 && st.st_ino == strtoull(argv[4], NULL, 10);
    assert(cloexec ? !same_file : same_file);
    return 0;
  }
  for (int path_only = 0; path_only != 2; ++path_only)
  for (int cloexec = 0; cloexec != 2; ++cloexec) {
    int fd = memfd_create("vexa-exec-test", cloexec ? MFD_CLOEXEC : 0);
    assert(fd >= 0);
    int source = open("/proc/self/exe", O_RDONLY);
    assert(source >= 0);
    char buffer[16384]; ssize_t n;
    while ((n = read(source, buffer, sizeof(buffer))) > 0) {
      ssize_t at = 0;
      while (at < n) { ssize_t wrote = write(fd, buffer + at, n - at); assert(wrote > 0); at += wrote; }
    }
    assert(n == 0); close(source);
    // memfd is executable by default. Android SELinux can forbid chmod on
    // this inode even though its existing execute bits already suffice.
    struct stat mode; assert(fstat(fd, &mode) == 0);
    if (!(mode.st_mode & 0111)) assert(fchmod(fd, 0700) == 0);
    if (path_only) {
      char path[64]; snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
      const int path_fd = open(path, O_PATH | (cloexec ? O_CLOEXEC : 0));
      assert(path_fd >= 0); close(fd); fd = path_fd;
    }
    const pid_t pid = fork(); assert(pid >= 0);
    if (!pid) {
      char fd_text[24], cloexec_text[8], inode_text[32];
      struct stat st; assert(fstat(fd, &st) == 0);
      snprintf(fd_text, sizeof(fd_text), "%d", fd);
      snprintf(cloexec_text, sizeof(cloexec_text), "%d", cloexec);
      snprintf(inode_text, sizeof(inode_text), "%llu", (unsigned long long)st.st_ino);
      char *args[] = {"fd-child-name", "child", fd_text, cloexec_text, inode_text, NULL};
      syscall(SYS_execveat, fd, "", args, environ, AT_EMPTY_PATH);
      perror("execveat"); _exit(111);
    }
    int status; assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    close(fd);
  }
  puts("FD exec and descriptor ownership OK");
}
