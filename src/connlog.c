#include <stdio.h>
#include <time.h>
#include <string.h>
#include <pthread.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include "connlog.h"
#include "util.h"

static char g_logpath[256] = {0};
static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Open the connection log for appending, restricting it to owner-only (0600).
 * The log records caller IP addresses (PII), so it must not be world-readable
 * regardless of the process umask. */
static FILE *connlog_open(void) {
  /* create with 0600 directly: fopen() + chmod() left a moment in which the
   * new file had the umask's (usually world-readable) mode */
  int fd = open(g_logpath, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
  if(fd < 0) return NULL;
  struct stat st;
  if(fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); errno = EINVAL; return NULL; }
  if(fchmod(fd, S_IRUSR | S_IWUSR) != 0) { close(fd); return NULL; }
  FILE *f = fdopen(fd, "a");
  if(!f) close(fd);
  return f;
}

void connlog_set_path(const char *path) {
  if(path && path[0]) safe_strncpy(g_logpath, path, sizeof(g_logpath));
}
const char *connlog_get_path(void) { return g_logpath[0] ? g_logpath : NULL; }

int connlog_init(void) {
  FILE *f = connlog_open();
  if(!f) return -1;
  /* An append stream can start with position zero even for an existing file. */
  struct stat st;
  int failed = fstat(fileno(f), &st) != 0;
  if(!failed && st.st_size == 0)
    failed = fprintf(f, "timestamp,ip,result,duration,bytes_in,bytes_out\n") < 0;
  return fclose(f) == 0 && !failed ? 0 : -1;
}

static void write_entry(const char *ip, const char *result, int duration,
                         long bytes_in, long bytes_out) {
  char ts[32];
  FILE *f;

  if(!g_logpath[0]) return;

  fmt_timestamp(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S");

  pthread_mutex_lock(&g_log_mutex);
  f = connlog_open();
  if(f) {
    fprintf(f, "%s,%s,%s,%d,%ld,%ld\n", ts, ip ? ip : "?", result,
            duration, bytes_in, bytes_out);
    fclose(f);
  }
  pthread_mutex_unlock(&g_log_mutex);
}

void connlog_event(const char *ip, const char *result) {
  write_entry(ip, result, 0, 0, 0);
}

void connlog_session_end(const char *ip, int duration, long bytes_in, long bytes_out) {
  write_entry(ip, CONNLOG_HANGUP, duration, bytes_in, bytes_out);
}
