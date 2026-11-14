#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t mutex;
static void *owner(void *unused) {
  assert(pthread_mutex_lock(&mutex) == 0);
  return NULL; // robust mutex must become recoverable
}
static void *late_exit(void *unused) {
  usleep(150000);
  puts("LEADER_EXIT_WORKER_SURVIVED"); fflush(stdout);
  return NULL;
}
int main(int argc, char **argv) {
  setbuf(stdout, NULL);
  if (argc > 1 && !strcmp(argv[1], "seccomp-child")) {
    assert(getenv("FEX_SECCOMPFD") == NULL);
    errno = 0;
    assert(syscall(SYS_getppid) == -1 && errno == EACCES);
    puts("SECCOMP_EXEC_PASS");
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "leader")) {
    pthread_t worker;
    assert(pthread_create(&worker, NULL, late_exit, NULL) == 0);
    syscall(SYS_exit, 23);
    abort();
  }
  struct timespec ts;
  assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
  assert(clock_getres(CLOCK_MONOTONIC, &ts) == 0);
  errno = 0;
  assert(syscall(SYS_clock_gettime, CLOCK_MONOTONIC, (void*)1) == -1 && errno == EFAULT);
  errno = 0;
  assert(syscall(SYS_clock_getres, CLOCK_MONOTONIC, (void*)1) == -1 && errno == EFAULT);
  puts("CLOCK_FAULT_SAFE_PASS");
  pthread_mutexattr_t attr;
  assert(pthread_mutexattr_init(&attr) == 0);
  assert(pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST) == 0);
  assert(pthread_mutex_init(&mutex, &attr) == 0);
  pthread_t thread;
  assert(pthread_create(&thread, NULL, owner, NULL) == 0);
  assert(pthread_join(thread, NULL) == 0);
  assert(pthread_mutex_lock(&mutex) == EOWNERDEAD);
  assert(pthread_mutex_consistent(&mutex) == 0);
  assert(pthread_mutex_unlock(&mutex) == 0);
  puts("ROBUST_FUTEX_PASS");
  pid_t pid = fork(); assert(pid >= 0);
  if (!pid) {
    puts("SECCOMP_CHILD_AFTER_FORK");
    struct sock_filter code[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog prog = {sizeof(code) / sizeof(code[0]), code};
    assert(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0);
    assert(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) == 0);
    puts("SECCOMP_CHILD_FILTER_INSTALLED");
    execl(argv[0], argv[0], "seccomp-child", NULL);
    perror("exec"); _exit(111);
  }
  int status;
  assert(waitpid(pid, &status, 0) == pid);
  printf("SECCOMP_CHILD_STATUS=%d\n", status);
  assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  puts("RUNTIME_LIFECYCLE_PASS");
  return 0;
}
