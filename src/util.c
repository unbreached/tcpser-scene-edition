#include <pthread.h>
#include <stdlib.h>       // for exit...
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <fcntl.h>

#include "debug.h"
#include "util.h"

int writePipe(int fd, char msg) {
  char tmp[1];

  tmp[0] = msg;

  return write(fd, tmp, 1);
}

int readPipe(int fd, unsigned char *buf, int len) {
  return read(fd, buf, len);
}

/* Send a whole file (banner / event screen) to fd. Handles EINTR, short writes
 * and a full non-blocking queue (waits up to ~5 s). The old loop stored
 * write()'s -1 in a size_t and kept going, and dropped the tail on a short
 * write. Returns 0 on success, -1 on open/write failure. */
int writeFile(char *name, int fd) {
  FILE *file;
  unsigned char buf[255];
  size_t n;
  int rc = 0;

  if(NULL == (file = fopen(name, "rb"))) {
    LOG(LOG_WARN, "Could not open file %s to send: %s", name, strerror(errno));
    return -1;
  }
  while(rc == 0 && (n = fread(buf, 1, sizeof(buf), file)) > 0) {
    size_t off = 0;
    int waited_ms = 0;
    while(off < n) {
      ssize_t w = write(fd, buf + off, n - off);
      if(w > 0) { off += (size_t)w; waited_ms = 0; continue; }
      if(w < 0 && errno == EINTR) continue;
      if(w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && waited_ms < 5000) {
        struct pollfd p; p.fd = fd; p.events = POLLOUT; p.revents = 0;
        if(poll(&p, 1, 250) < 0 && errno != EINTR) { rc = -1; break; }
        waited_ms += 250;
        continue;
      }
      LOG(LOG_WARN, "Sending file %s to caller interrupted: %s", name, w < 0 ? strerror(errno) : "stalled");
      rc = -1;
      break;
    }
  }
  fclose(file);
  return rc;
}

void spawn_thread(void * thread, void *arg, char *name) {
  int rc;
  pthread_t thread_id;

  /* pthread_create returns an error number (>0) on failure, 0 on success —
   * never a negative value, so the old `rc < 0` test never fired and we
   * detached an uninitialized thread id. Check rc != 0. */
  /* Worker threads inherit a mask that blocks the operator signals, so they
   * are always delivered to the main thread (which polls the flags) and never
   * interrupt a worker's blocking read/select: a SIGHUP from logrotate used
   * to abort a caller's gate wait with EINTR and strike the IP. */
  sigset_t block, old;
  sigemptyset(&block);
  sigaddset(&block, SIGTERM); sigaddset(&block, SIGINT); sigaddset(&block, SIGHUP);
  sigaddset(&block, SIGUSR1); sigaddset(&block, SIGUSR2);
  pthread_sigmask(SIG_BLOCK, &block, &old);
  rc = pthread_create(&thread_id, NULL, thread, arg);
  pthread_sigmask(SIG_SETMASK, &old, NULL);
  if(rc != 0) {
    ELOG(LOG_FATAL, "%s thread could not be started", name);
    exit(-1);
  }
  LOG(LOG_ALL, "%s thread ID = %ld", name, (long)thread_id);
  pthread_detach(thread_id);
}

/* Safe string copy: always NUL-terminates, unlike strncpy(). */
void safe_strncpy(char *dst, const char *src, size_t size) {
  if(!dst || size == 0) return;
  snprintf(dst, size, "%s", src ? src : "");
}

/* Constant-time string equality. Avoids leaking the matching-prefix length
 * through timing, unlike strcmp(). Used for password/token comparison. */
int ct_streq(const char *a, const char *b) {
  if(!a || !b) return a == b;
  size_t la = strlen(a);
  size_t lb = strlen(b);
  size_t n = la > lb ? la : lb;
  unsigned char diff = (unsigned char)(la ^ lb);
  for(size_t i = 0; i < n; i++) {
    unsigned char ca = i < la ? (unsigned char)a[i] : 0;
    unsigned char cb = i < lb ? (unsigned char)b[i] : 0;
    diff |= (unsigned char)(ca ^ cb);
  }
  return diff == 0;
}

/* Format the current local time into buf using strftime fmt, with a NULL-tm
 * guard (localtime() can return NULL). Several modules duplicated this idiom
 * and three of them lacked the guard. */
void fmt_timestamp(char *buf, size_t size, const char *fmt) {
  if(!buf || size == 0) return;
  buf[0] = 0;
  time_t now = time(NULL);
  struct tm tmbuf;
  struct tm *tm = localtime_r(&now, &tmbuf);   /* thread-safe: called from several threads */
  if(tm) {
    strftime(buf, size, fmt, tm);
  } else {
    snprintf(buf, size, "?");
  }
}

long long mono_ms(void) {
  struct timespec ts;
  if(clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return (long long)time(NULL) * 1000;
  /* +1000 s so the value is never 0 right after boot */
  return ((long long)ts.tv_sec + 1000) * 1000 + ts.tv_nsec / 1000000;
}

time_t mono_now(void) { return (time_t)(mono_ms() / 1000); }

/* Children (curl for webhooks, the -E hook) must not inherit our sockets, the
 * serial port or the pipes: an inherited listening socket kept the port busy
 * across a quick restart. */
void set_cloexec(int fd) {
  if(fd < 0) return;
  int fl = fcntl(fd, F_GETFD);
  if(fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
}
