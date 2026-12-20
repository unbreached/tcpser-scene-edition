#include <stdlib.h>       // for exit...
#include <time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#define DEBUG_VARS 1      // need this so we don't get extern defs
#include "debug.h"
#include "util.h"
#include "dashboard.h"

int log_level = 0;
FILE *log_file;
int trace_flags = 0;
static char log_filename[256] = "";
char *log_desc[LOG_TRACE + 1];
pthread_mutex_t log_mutex;

char *get_trace_type(int type) {
  switch(type) {
  case TRACE_MODEM_IN:
    return "RS<-";
  case TRACE_MODEM_OUT:
    return "RS->";
  case TRACE_SERIAL_IN:
    return "SR<-";
  case TRACE_SERIAL_OUT:
    return "SR->";
  case TRACE_IP_IN:
    return "IP<-";
  case TRACE_IP_OUT:
    return "IP->";
  }
  return "NONE";
}

int log_init() {
  log_file = stdout;
  log_level = 0;
  trace_flags = 0;
  log_desc[LOG_FATAL] =           "FATAL";
  log_desc[LOG_ERROR] =           "ERROR";
  log_desc[LOG_WARN] =            "WARN";
  log_desc[LOG_INFO] =            "INFO";
  log_desc[LOG_DEBUG] =           "DEBUG";
  log_desc[LOG_ENTER_EXIT] =      "ENTER_EXIT";
  log_desc[LOG_ALL] =             "DEBUG_X";
  log_desc[LOG_TRACE]=            "TRACE";
  if( 0 != pthread_mutex_init(&log_mutex, NULL)) {
    perror("Could not create Log Mutex");
    exit(-1);
  }
  return 0;
}

void log_set_file(FILE *a) {
  log_file = a;
}

void log_capture(int level, const char *fmt, ...) {
  if(!dashboard_capture_active()) return;
  char text[96];
  va_list ap; va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  /* strip a trailing newline, flatten control characters */
  for(char *p = text; *p; p++) { unsigned char ch = (unsigned char)*p; if(ch < 0x20) *p = ' '; else if(ch >= 0x7F) *p = '?'; }   /* our messages are ASCII; anything else came from outside */
  /* Deferred: LOG() is called from everywhere, including code that holds the
   * blocklist lock or the dashboard lock itself. Taking the dashboard lock
   * here deadlocked (lock-order inversion, and plain re-entry). */
  char line[112];
  snprintf(line, sizeof(line), "%s: %s", level <= LOG_FATAL ? "FATAL" : level == LOG_ERROR ? "ERROR" : "WARN", text);
  dashboard_note_deferred(line);
}

/* Pin the file across fork even if SIGHUP rotates the log in the meantime. */
int log_dup_fd(void) {
  pthread_mutex_lock(&log_mutex);
  int fd = fcntl(fileno(log_file), F_DUPFD_CLOEXEC, 3);
  pthread_mutex_unlock(&log_mutex);
  return fd;
}

FILE *log_open(const char *name) {
  int fd = open(name, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
  if(fd < 0) return NULL;
  FILE *f = fdopen(fd, "a");
  if(!f) close(fd);
  return f;
}

const char *log_get_filename(void) {
  return log_filename[0] ? log_filename : NULL;
}

/* Remember the name until all startup checks have passed. */
void log_set_filename_only(const char *name) {
  if(name) snprintf(log_filename, sizeof(log_filename), "%s", name);
}

int log_get_level(void) { return log_level; }

void log_reopen(void) {
  if(log_filename[0]) {
    FILE *f = log_open(log_filename);
    if(f) {
      /* Swap under the log mutex: other threads may be mid-LOG() on the old
       * FILE*, and fclose() of a stream in use is a use-after-free. */
      pthread_mutex_lock(&log_mutex);
      FILE *old = log_file;
      log_file = f;
      pthread_mutex_unlock(&log_mutex);
      if(old && old != stdout && old != stderr)
        fclose(old);
    }
  }
}

void log_set_level(int a) {
  log_level = a;
}

void log_set_trace_flags(int a) {
  trace_flags = a;
}

int log_get_trace_flags() {
  return trace_flags;
}

void log_trace(int type, unsigned char *line, int len) {
  if(len <= 0) return;
  log_monitor(type, line, len);
  if(!(type & trace_flags)) return;

  /* One fixed-width hex and ASCII row, including a padded final row. */
  static const char digits[] = "0123456789abcdef";
  for(int off = 0; off < len; ) {
    char hex[16 * 3], text[17];
    int count = len - off > 16 ? 16 : len - off;
    memset(hex, ' ', sizeof(hex));
    memset(text, ' ', sizeof(text));
    hex[sizeof(hex) - 1] = text[16] = 0;
    for(int i = 0; i < count; i++) {
      unsigned char ch = line[off + i];
      hex[i * 3] = digits[ch >> 4];
      hex[i * 3 + 1] = digits[ch & 15];
      text[i] = ch > 31 && ch < 127 ? (char)ch : '.';
    }
    log_start(LOG_TRACE);
    fprintf(log_file, "%s|%04x|%s|%s|", get_trace_type(type), (unsigned)off, hex, text);
    log_end();
    off += count;
  }
}

/*
 * Visual traffic monitor — feeds the full-screen dashboard.
 * Activated by -M flag (TRACE_MONITOR).
 */
void log_monitor(int type, unsigned char *data, int len) {
  /* Capture traffic into g_dash whenever ANY dashboard is active — the
   * terminal monitor (-M, TRACE_MONITOR) or the web dashboard (-H, which runs
   * a headless g_dash). dashboard_event() itself no-ops if neither is up. */
  if(len == 0) return;
  if(!(trace_flags & TRACE_MONITOR) && !dashboard_capture_active()) return;
  dashboard_event(type, data, len);
}

void log_start(int level) {
  char t[23];
  time_t now;

  if(0 != pthread_mutex_lock(&log_mutex)) {
    perror("Could not lock the log mutex");
  } else {
    // we have the lock.
    now = time(NULL);
    struct tm tmbuf;
    struct tm *tmv = localtime_r(&now, &tmbuf);
    if(tmv) strftime(t, 22, "%Y-%m-%d %H:%M:%S", tmv);
    else snprintf(t, sizeof(t), "0000-00-00 00:00:00");
    fprintf(log_file, "%s:%5.5ld:%s:", t, (long)pthread_self(), log_desc[level]);
    //free(t);
  }
}

void log_end() {
  fprintf(log_file, "\n");
  fflush(log_file);
  if(0 != pthread_mutex_unlock(&log_mutex)) {
    perror("Could not lock the log mutex");
  }
}
