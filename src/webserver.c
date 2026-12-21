/*
 * TCPSER Web Dashboard - small HTTP server
 *
 * Security model:
 *   - Binds to 127.0.0.1 by default (override with TCPSER_DASH_BIND).
 *   - Sign-in uses a POST header and an HttpOnly, SameSite=Strict cookie.
 *     Legacy ?token= links still work, but proxies can log their query strings.
 *   - Actions (hang up, clear timed blocks) are POSTs that additionally require
 *     the header X-Requested-With: tcpser, which a cross-site form cannot set.
 *   - Static files are embedded at build time (src/web/ -> web_assets.c); the
 *     CSP allows no inline script, no third-party origins, no framing.
 *   - Per-connection read/write timeouts and a bounded handler pool (with a
 *     separate budget for long-lived SSE streams) bound slow/idle clients.
 *   - Everything caller-derived (IPs, traffic bytes) is JSON-escaped here and
 *     rendered with textContent on the client.
 */

#include <stdio.h>
#include <sys/select.h>   // fd_set, select (not pulled in by other headers on musl)
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdint.h>
#include <time.h>

#include "webserver.h"
#include "web_assets.h"
#include "dashboard.h"
#include "modem_core.h"
#include "bridge.h"
#include "init.h"
#include "version.h"
#include "debug.h"
#include "secure_http.h"
#include "util.h"

#define MAX_WEB_HANDLERS   16   /* concurrent client handler threads (all kinds) */
#define MAX_SSE_STREAMS     8   /* of which at most this many long-lived SSE streams */
#define WEB_IO_TIMEOUT_S   10   /* per-connection read/write timeout (seconds) */
#define SSE_PERIOD_S        2   /* status push interval */
#define SSE_MAX_S        3600   /* a stream is closed after this; the client reconnects */
#define COOKIE_NAME  "tcpser_dash"

static int g_web_port = 0;
static int g_web_socket = -1;
static pthread_t g_web_thread;
static _Atomic int g_web_running = 0;   /* set by main, read by the accept thread */
static char g_web_bind[64] = "127.0.0.1";
static char g_web_token[128], g_view_token[128];
enum { DENIED, VIEWER, OPERATOR };
static char g_web_hosts[256] = {0};     /* extra Host names accepted without a token (TCPSER_DASH_HOST) */
static char g_web_name[64] = "TCPSER";
/* Live-traffic CONTENT is opt-in (TCPSER_DASH_TRAFFIC=1): the raw bytes can
 * include what callers type into the BBS (even passwords). Without it the feed
 * carries direction + byte counts only. */
static int g_web_traffic = 0;
static int g_screen, g_demo;

static int g_web_handlers = 0;
static int g_web_sse = 0;
static pthread_mutex_t g_web_handlers_mutex = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------------------
 * Growable output buffer (replaces the fixed 8 KB strncat builder, which
 * silently truncated into invalid JSON as soon as fields were added).
 * ------------------------------------------------------------------------- */
typedef struct { char *s; size_t len, cap; int err; } jbuf_t;

static void jb_init(jbuf_t *b) { b->cap = 4096; b->len = 0; b->err = 0; b->s = malloc(b->cap); if(!b->s) { b->err = 1; b->cap = 0; } else b->s[0] = 0; }
static void jb_free(jbuf_t *b) { free(b->s); b->s = NULL; b->len = b->cap = 0; }
static int jb_reserve(jbuf_t *b, size_t extra) {
  if(b->err) return 0;
  if(b->len + extra + 1 <= b->cap) return 1;
  size_t ncap = b->cap ? b->cap : 4096;
  while(ncap < b->len + extra + 1) ncap *= 2;
  if(ncap > (16u << 20)) { b->err = 1; return 0; }   /* 16 MB sanity cap */
  char *ns = realloc(b->s, ncap);
  if(!ns) { b->err = 1; return 0; }
  b->s = ns; b->cap = ncap;
  return 1;
}
static void jb_raw(jbuf_t *b, const char *s) {
  size_t n = strlen(s);
  if(!jb_reserve(b, n)) return;
  memcpy(b->s + b->len, s, n + 1); b->len += n;
}
static void jb_printf(jbuf_t *b, const char *fmt, ...) {
  /* measure, reserve, then format straight into the buffer: no fixed
   * scratch size, so a long format is never cut short */
  va_list ap; va_start(ap, fmt);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if(n < 0) return;
  if(!jb_reserve(b, (size_t)n)) return;
  va_start(ap, fmt);
  vsnprintf(b->s + b->len, (size_t)n + 1, fmt, ap);
  va_end(ap);
  b->len += (size_t)n;
}
/* JSON string literal with escaping; NULL -> null */
static void jb_qstr(jbuf_t *b, const char *s) {
  if(!s) { jb_raw(b, "null"); return; }
  if(!jb_reserve(b, strlen(s) * 6 + 2)) return;
  b->s[b->len++] = '"';
  for(const unsigned char *p = (const unsigned char *)s; *p; p++) {
    unsigned char c = *p;
    if(c == '"' || c == '\\') { b->s[b->len++] = '\\'; b->s[b->len++] = (char)c; }
    else if(c < 0x20 || c == 0x7f || c >= 0x80) { b->len += (size_t)snprintf(b->s + b->len, 7, "\\u%04x", (unsigned)c); }
    else b->s[b->len++] = (char)c;
  }
  b->s[b->len++] = '"'; b->s[b->len] = 0;
}
static void jb_b64(jbuf_t *b, const unsigned char *d, int n) {
  static const char tb[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if(!jb_reserve(b, (size_t)((n + 2) / 3) * 4 + 2)) return;
  b->s[b->len++] = '"';
  for(int i = 0; i < n; i += 3) {
    unsigned v = (unsigned)d[i] << 16 | (i + 1 < n ? (unsigned)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    b->s[b->len++] = tb[(v >> 18) & 63]; b->s[b->len++] = tb[(v >> 12) & 63];
    b->s[b->len++] = i + 1 < n ? tb[(v >> 6) & 63] : '=';
    b->s[b->len++] = i + 2 < n ? tb[v & 63] : '=';
  }
  b->s[b->len++] = '"'; b->s[b->len] = 0;
}
/* ISO-8601 with a colon in the offset so every JS Date() parses it. */
static void iso_time(time_t t, char *out, size_t sz) {
  struct tm tmb; char z[8];
  if(t <= 0 || !localtime_r(&t, &tmb)) { snprintf(out, sz, "1970-01-01T00:00:00Z"); return; }
  strftime(out, sz, "%Y-%m-%dT%H:%M:%S", &tmb);
  strftime(z, sizeof(z), "%z", &tmb);                 /* +0100 */
  size_t l = strlen(out);
  if(strlen(z) == 5 && l + 7 < sz) { out[l] = z[0]; out[l+1] = z[1]; out[l+2] = z[2]; out[l+3] = ':'; out[l+4] = z[3]; out[l+5] = z[4]; out[l+6] = 0; }
}

/* ---------------------------------------------------------------------------
 * JSON status document
 * ------------------------------------------------------------------------- */
static const char *result_name(int r) {
  switch(r) { case 0: return "BLOCKED"; case 1: return "GATE_FAIL"; case 2: return "GATE_PASS"; case 3: return "CONNECTED"; default: return "UNKNOWN"; }
}

static void gate_json(jbuf_t *b, const modem_config *cfg) {
  const char *mode = !cfg ? "unknown" : cfg->gate_mode == 1 ? "backspace" :
                     cfg->gate_mode == 2 ? "password" : "off";
  jb_printf(b, "{\"mode\":\"%s\",\"timeout\":%d,\"fails\":%d}", mode,
            cfg ? cfg->gate_timeout : 0, cfg ? cfg->gate_max_fails : 0);
}

/* No caller identities. Keep the 90-day series out of the console's SSE feed. */
static void activity_json(jbuf_t *b, int display, time_t now) {
  dashboard_activity_tick(now);
  const activity_t *a = &g_dash.activity;
  jb_printf(b, "\"maintenance\":%s,\"activity\":{\"busy\":%lu,\"longest_s\":%u,"
               "\"peak_day\":%u,\"peak_date\":%d,\"peak_24h\":%u,\"last\":",
            maintenance_enabled() ? "true" : "false", a->busy, a->longest,
            a->peak_day, a->peak_date, a->peak_24h);
  if(a->last_end)
    jb_printf(b, "{\"ago_s\":%lld,\"duration_s\":%u,\"bytes_in\":%lu,\"bytes_out\":%lu}",
              now > a->last_end ? (long long)(now - a->last_end) : 0LL,
              a->last_duration, a->last_in, a->last_out);
  else jb_raw(b, "null");
  if(display) {
    jb_raw(b, ",\"days\":[");
    for(int i = 0; i < ACTIVITY_DAYS; i++) {
      const activity_day *d = &a->days[i];
      jb_printf(b, "%s{\"date\":%d,\"answered\":%u,\"busy\":%u,\"occupied_s\":%u,\"capacity_s\":%u}",
                i ? "," : "", d->date, d->answered, d->busy, d->occupied, d->capacity);
    }
    jb_raw(b, "]");
  }
  jb_raw(b, "},");
}

static void build_status_json(jbuf_t *b, int role, int display) {
  int payload = role == OPERATOR && g_web_traffic;
  extern dashboard_state_t g_dash;
  char ts[40];
  block_info_t blocks[64];
  int nblocks = blocklist_list_ex(blocks, 64);     /* takes its own lock; do it before ours */
  char allow[256][16];
  int nallow = allowlist_list(allow, 256);

  dashboard_lock();
  time_t now = time(NULL);
  iso_time(now, ts, sizeof(ts));
  jb_raw(b, "{\"version\":\"" VERSION "\",\"name\":"); jb_qstr(b, g_web_name);
  if(!display) jb_printf(b, ",\"access\":\"%s\"", role == OPERATOR ? "operator" : "viewer");
  jb_printf(b, ",\"now\":\"%s\",\"uptime_s\":%ld,\"listen_port\":%d,", ts, (long)(now - g_dash.start_time), g_dash.port);

  if(!display) jb_printf(b, "\"screen_enabled\":%s,", role == OPERATOR && g_screen ? "true" : "false");
  /* lines */
  jb_raw(b, "\"lines\":[");
  int first = 1;
  for(int i = 0; i < DASH_MAX_LINES; i++) {
    dash_line_t *l = &g_dash.lines[i];
    if(!l->inited) continue;
    if(!first) jb_raw(b, ",");
    first = 0;
    jb_printf(b, "{\"id\":%d", i);
    const modem_config *cfg = l->cfg;
    jb_printf(b, ",\"receive_only\":%s,\"setup_ms\":", cfg->receive_only ? "true" : "false");
    if(l->setup_ms >= 0) jb_printf(b, "%lld", l->setup_ms); else jb_raw(b, "null");
    jb_raw(b, ",\"timeline\":[");
    for(int j = 0; j < l->transitions; j++) {
      const dash_transition *t = &l->timeline[j];
      iso_time(t->when, ts, sizeof(ts));
      jb_printf(b, "%s{\"time\":\"%s\",\"state\":\"%s\",\"previous_ms\":%lld,\"reason\":",
                j ? "," : "", ts, dashboard_phase_name(t->phase), t->previous_ms);
      jb_qstr(b, t->reason);
      jb_raw(b, "}");
    }
    jb_raw(b, "]");
    int ready = dashboard_line_ready(l);
    int ip232 = cfg->dce_data.is_ip232;
    const char *link = ready ? "attached" : ip232 ? "waiting" : "reconnecting";
    jb_printf(b, ",\"speed\":%d,\"state\":\"%s\",\"link\":\"%s\"",
              l->speed, dashboard_phase_name(l->phase), link);
    jb_raw(b, ",\"reason\":"); jb_qstr(b, l->reason);
    jb_raw(b, ",\"direction\":"); jb_qstr(b, l->phase == DASH_IDLE ? NULL : l->outbound ? "outbound" : "inbound");
    if(!display) {
      jb_raw(b, ",\"device\":"); jb_qstr(b, l->device);
      jb_raw(b, ",\"peer\":"); jb_qstr(b, dashboard_line_has_call(l) ? l->peer_ip : NULL);
      jb_raw(b, ",\"ip232\":"); jb_qstr(b, ip232 ? cfg->dce_data.tty : NULL);
    }
    jb_raw(b, ",\"gate\":"); gate_json(b, cfg);
    jb_raw(b, ",\"ports\":[");
    for(int p = 0; p < cfg->listen_count; p++) jb_printf(b, "%s%d", p ? "," : "", cfg->listen_ports[p]);
    jb_raw(b, "],\"caller_port\":");
    if(l->caller_port) jb_printf(b, "%d", l->caller_port); else jb_raw(b, "null");
    if(!display && dashboard_line_has_call(l))
      jb_printf(b, ",\"call_id\":\"%ld-%u\"", (long)l->call_start, l->call_gen);
    if(l->connected) {
      iso_time(l->session_start, ts, sizeof(ts));
      jb_printf(b, ",\"since\":\"%s\",\"session_s\":%ld", ts, (long)(now - l->session_start));
    } else jb_raw(b, ",\"since\":null,\"session_s\":0");
    jb_printf(b, ",\"bytes_in\":%lu,\"bytes_out\":%lu,\"dcd\":%s,\"dtr\":%s}",
              l->bytes_in, l->bytes_out, l->dcd ? "true" : "false", l->dtr ? "true" : "false");
  }
  /* Preserve the original first-line summary for existing monitors. */
  jb_raw(b, "],\"gate\":");
  gate_json(b, g_dash.lines[0].cfg);
  jb_raw(b, ",");

  /* counters */
  jb_printf(b, "\"stats\":{\"total_connections\":%lu,\"dropped\":%lu,\"blocked\":%lu,\"gate_pass\":%lu,\"gate_fail\":%lu,\"bytes_in\":%lu,\"bytes_out\":%lu},",
            g_dash.total_connections, g_dash.blocked, g_dash.blocked, g_dash.gate_pass, g_dash.gate_fail, g_dash.bytes_in, g_dash.bytes_out);

  activity_json(b, display, now);
  const dash_analytics *a = &g_dash.analytics;
  jb_printf(b, "\"analytics\":{\"calls\":%u,\"unique\":%u,\"returning\":%u,\"average_s\":%u,\"longest_s\":%u,\"hours\":[",
            a->calls, a->unique, a->returning, a->average, a->longest);
  for(int h = 0; h < 24; h++) jb_printf(b, "%s%u", h ? "," : "", a->hours[h]);
  jb_raw(b, "]},");

  /* history, newest first */
  jb_raw(b, "\"history\":[");
  for(int i = 0; i < g_dash.history_count && i < DASH_HISTORY_LINES; i++) {
    int idx = (g_dash.history_head - 1 - i + DASH_HISTORY_LINES) % DASH_HISTORY_LINES;
    dash_history_entry_t *h = &g_dash.history[idx];
    iso_time(h->connect_time, ts, sizeof(ts));
    jb_printf(b, "%s{\"time\":\"%s\"", i ? "," : "", ts);
    if(!display) { jb_raw(b, ",\"ip\":"); jb_qstr(b, h->ip); }
    jb_printf(b, ",\"result\":\"%s\",\"duration\":%d,\"bytes_in\":%d,\"bytes_out\":%d}", result_name(h->result), h->duration, h->bytes_in, h->bytes_out);
  }
  jb_raw(b, "],");

  /* activity series: oldest -> newest, ending at the current bucket */
  {
    long hp = (long)(now / 3600), mp = (long)(now / 60);
    jb_raw(b, "\"series\":{\"hour_calls\":[");
    for(int i = 23; i >= 0; i--) { long p = hp - i; int h = (int)(p % 24); jb_printf(b, "%s%u", i == 23 ? "" : ",", g_dash.hour_stamp[h] == p ? g_dash.hour_calls[h] : 0u); }
    jb_raw(b, "],\"hour_fail\":[");
    for(int i = 23; i >= 0; i--) { long p = hp - i; int h = (int)(p % 24); jb_printf(b, "%s%u", i == 23 ? "" : ",", g_dash.hour_stamp[h] == p ? g_dash.hour_fail[h] : 0u); }
    jb_raw(b, "],\"min_in\":[");
    for(int i = 59; i >= 0; i--) { long p = mp - i; int m = (int)(p % 60); jb_printf(b, "%s%lu", i == 59 ? "" : ",", g_dash.min_stamp[m] == p ? g_dash.min_in[m] : 0ul); }
    jb_raw(b, "],\"min_out\":[");
    for(int i = 59; i >= 0; i--) { long p = mp - i; int m = (int)(p % 60); jb_printf(b, "%s%lu", i == 59 ? "" : ",", g_dash.min_stamp[m] == p ? g_dash.min_out[m] : 0ul); }
    jb_printf(b, "],\"hour_now\":%d,\"min_now\":%d},", (int)(hp % 24), (int)(mp % 60));
  }

  /* The wall display receives aggregates and fixed modem transitions.
   * Keep arbitrary log text, addresses and payloads out of this response,
   * even when this browser has an operator session. */
  if(display) {
    jb_printf(b, "\"blocked_count\":%d,\"allowed_count\":%d,", nblocks, nallow);
    jb_raw(b, "\"seconds\":[");
    for(int i = 59; i >= 0; i--) {
      time_t t = now - i;
      int s = (int)(t % 60);
      int valid = g_dash.sec_stamp[s] == t;
      jb_printf(b, "%s[%lu,%lu]", i == 59 ? "" : ",",
                valid ? g_dash.sec_in[s] : 0ul, valid ? g_dash.sec_out[s] : 0ul);
    }
    jb_raw(b, "]}");
    dashboard_unlock();
    return;
  }

  /* traffic, oldest first so the client appends naturally */
  jb_printf(b, "\"traffic_content\":%s,\"traffic\":[", payload ? "true" : "false");
  {
    int n = g_dash.traffic_count < DASH_TRAFFIC_LINES ? g_dash.traffic_count : DASH_TRAFFIC_LINES;
    for(int i = n - 1; i >= 0; i--) {
      int idx = (g_dash.traffic_head - 1 - i + DASH_TRAFFIC_LINES) % DASH_TRAFFIC_LINES;
      dash_traffic_line_t *t = &g_dash.traffic[idx];
      jb_printf(b, "%s{\"dir\":\"%s\",\"bytes\":%d,\"raw\":", i == n - 1 ? "" : ",", t->type == 16 ? "in" : "out", t->bytes);
      if(payload) { int rl = t->rawlen; if(rl > (int)sizeof(t->raw)) rl = (int)sizeof(t->raw); jb_b64(b, t->raw, rl); }
      else jb_raw(b, "null");
      jb_raw(b, "}");
    }
  }
  jb_raw(b, "],");

  /* blocklist */
  jb_raw(b, "\"blocklist\":[");
  for(int i = 0; i < nblocks; i++) {
    jb_printf(b, "%s{\"ip\":", i ? "," : ""); jb_qstr(b, blocks[i].ip);
    if(blocks[i].permanent) jb_raw(b, ",\"kind\":\"permanent\",\"expires\":null}");
    else { iso_time(blocks[i].until, ts, sizeof(ts)); jb_printf(b, ",\"kind\":\"timed\",\"expires\":\"%s\"}", ts); }
  }
  jb_raw(b, "],");

  jb_raw(b, "\"allowlist\":[");
  for(int i = 0; i < nallow; i++) { if(i) jb_raw(b, ","); jb_qstr(b, allow[i]); }
  jb_raw(b, "],");

  /* events, newest first */
  jb_raw(b, "\"events\":[");
  for(int i = 0; i < g_dash.events_count && i < DASH_EVENTS; i++) {
    int idx = (g_dash.events_head - 1 - i + DASH_EVENTS) % DASH_EVENTS;
    iso_time(g_dash.events[idx].when, ts, sizeof(ts));
    jb_printf(b, "%s{\"time\":\"%s\",\"text\":", i ? "," : "", ts); jb_qstr(b, g_dash.events[idx].text); jb_raw(b, "}");
  }
  jb_raw(b, "]}");
  dashboard_unlock();
}

/* Prometheus/OpenMetrics text exposition */
static void build_metrics(jbuf_t *b) {
  extern dashboard_state_t g_dash;
  dashboard_lock();
  time_t now = time(NULL);
  jb_printf(b,
    "# HELP tcpser_connections_total Total accepted connections.\n# TYPE tcpser_connections_total counter\ntcpser_connections_total %lu\n"
    "# HELP tcpser_dropped_total Connections dropped by blocklist or rate limit.\n# TYPE tcpser_dropped_total counter\ntcpser_dropped_total %lu\n"
    "# HELP tcpser_blocked_total Alias of tcpser_dropped_total (kept for older dashboards).\n# TYPE tcpser_blocked_total counter\ntcpser_blocked_total %lu\n"
    "# HELP tcpser_gate_pass_total Successful gate passes.\n# TYPE tcpser_gate_pass_total counter\ntcpser_gate_pass_total %lu\n"
    "# HELP tcpser_gate_fail_total Failed gate attempts.\n# TYPE tcpser_gate_fail_total counter\ntcpser_gate_fail_total %lu\n"
    "# HELP tcpser_bytes_in_total Bytes received from callers.\n# TYPE tcpser_bytes_in_total counter\ntcpser_bytes_in_total %lu\n"
    "# HELP tcpser_bytes_out_total Bytes sent to callers.\n# TYPE tcpser_bytes_out_total counter\ntcpser_bytes_out_total %lu\n"
    "# HELP tcpser_uptime_seconds Process uptime in seconds.\n# TYPE tcpser_uptime_seconds gauge\ntcpser_uptime_seconds %ld\n"
    "# HELP tcpser_connected Whether a caller is connected (any line).\n# TYPE tcpser_connected gauge\ntcpser_connected %d\n"
    "# HELP tcpser_line_connected Whether a caller is connected, per line.\n# TYPE tcpser_line_connected gauge\n",
    g_dash.total_connections, g_dash.blocked, g_dash.blocked, g_dash.gate_pass, g_dash.gate_fail,
    g_dash.bytes_in, g_dash.bytes_out, (long)(now - g_dash.start_time), g_dash.connected ? 1 : 0);
  for(int i = 0; i < DASH_MAX_LINES; i++)
    if(g_dash.lines[i].inited) jb_printf(b, "tcpser_line_connected{line=\"%d\"} %d\n", i, g_dash.lines[i].connected ? 1 : 0);
  jb_raw(b, "# HELP tcpser_line_state Current call phase per modem.\n# TYPE tcpser_line_state gauge\n");
  for(int i = 0; i < DASH_MAX_LINES; i++) {
    dash_line_t *l = &g_dash.lines[i];
    if(!l->inited) continue;
    for(dash_phase_t phase = DASH_IDLE; phase < DASH_PHASES; phase++)
      jb_printf(b, "tcpser_line_state{line=\"%d\",state=\"%s\"} %d\n",
                i, dashboard_phase_name(phase), l->phase == phase);
  }
  jb_raw(b, "# HELP tcpser_line_attached Local serial device or emulator attached.\n# TYPE tcpser_line_attached gauge\n");
  for(int i = 0; i < DASH_MAX_LINES; i++)
    if(g_dash.lines[i].inited) jb_printf(b, "tcpser_line_attached{line=\"%d\"} %d\n", i, dashboard_line_ready(&g_dash.lines[i]) ? 1 : 0);
  dashboard_unlock();
}

/* ---------------------------------------------------------------------------
 * HTTP plumbing
 * ------------------------------------------------------------------------- */
static int write_all_fd(int fd, const char *p, size_t n) {
  while(n > 0) {
    ssize_t w = write(fd, p, n);
    if(w < 0) { if(errno == EINTR) continue; return -1; }
    p += w; n -= (size_t)w;
  }
  return 0;
}

static const char *status_text(int code) {
  switch(code) {
    case 200: return "OK"; case 204: return "No Content"; case 302: return "Found"; case 304: return "Not Modified";
    case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden"; case 404: return "Not Found";
    case 405: return "Method Not Allowed"; case 409: return "Conflict";
    case 500: return "Internal Server Error"; case 503: return "Service Unavailable"; default: return "Error";
  }
}

/* extra may be NULL or a string of complete "Header: value\r\n" lines */
static __thread int g_head_only;   /* this handler is answering a HEAD: headers only */
static void send_response(int fd, int code, const char *ctype, const char *extra, const char *body, size_t blen) {
  char hdr[1024];
  int n = snprintf(hdr, sizeof(hdr),
    "HTTP/1.1 %d %s\r\n"
    "Content-Type: %s\r\n"
    "Content-Length: %zu\r\n"
    "Connection: close\r\n"
    "X-Content-Type-Options: nosniff\r\n"
    "X-Frame-Options: DENY\r\n"
    "Referrer-Policy: no-referrer\r\n"
    "Content-Security-Policy: default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; form-action 'self'\r\n"
    "%s\r\n",
    code, status_text(code), ctype ? ctype : "text/plain; charset=utf-8", blen, extra ? extra : "");
  if(n < 0 || n >= (int)sizeof(hdr)) return;
  if(write_all_fd(fd, hdr, (size_t)n) == 0 && body && blen && !g_head_only) write_all_fd(fd, body, blen);
}
static void send_text(int fd, int code, const char *msg) { send_response(fd, code, "text/plain; charset=utf-8", NULL, msg, strlen(msg)); }
static void send_json(int fd, int code, jbuf_t *b) {
  if(b->err) { send_text(fd, 503, "out of memory"); return; }
  send_response(fd, code, "application/json; charset=utf-8", "Cache-Control: no-store\r\n", b->s, b->len);
}

/* Find "Name: value" in the raw request (case-insensitive name); copies the
 * value (trimmed, up to CRLF) into out. */
static int header_get(const char *req, const char *name, char *out, size_t outsz) {
  size_t nl = strlen(name);
  const char *p = req;
  while((p = strchr(p, '\n')) != NULL) {
    p++;
    if(strncasecmp(p, name, nl) == 0 && p[nl] == ':') {
      const char *v = p + nl + 1;
      while(*v == ' ' || *v == '\t') v++;
      size_t i = 0;
      while(v[i] && v[i] != '\r' && v[i] != '\n' && i + 1 < outsz) { out[i] = v[i]; i++; }
      out[i] = 0;
      return 1;
    }
  }
  return 0;
}
/* DNS-rebinding guard. With no token configured, anything that can make the
 * operator's browser send a request to this port can read the console: a
 * hostile web page only has to point its own host name at 127.0.0.1 and it is
 * "same origin". Such a request carries the attacker's NAME in Host, so
 * without a token we answer only to an IP literal, "localhost", the bind
 * address, or a name the operator listed (--web-host). With a token the
 * cookie is bound to the host and the check is not needed (and a
 * reverse proxy may pass any public name). */
static int host_allowed(const char *req) {
  char host[128];
  if(g_web_token[0]) return 1;
  if(!header_get(req, "Host", host, sizeof(host)) || !host[0]) return 1;   /* HTTP/1.0 tools; browsers always send it */
  if(host[0] == '[') return 1;                                              /* IPv6 literal */
  char *colon = strrchr(host, ':');
  if(colon) *colon = 0;
  if(strcasecmp(host, "localhost") == 0 || strcasecmp(host, g_web_bind) == 0) return 1;
  if(host[0] && strspn(host, "0123456789.") == strlen(host)) return 1;      /* IPv4 literal */
  size_t hl = strlen(host);
  for(const char *p = g_web_hosts; *p; ) {
    size_t n = strcspn(p, ", ");
    if(n == hl && strncasecmp(p, host, n) == 0) return 1;
    p += n;
    while(*p == ',' || *p == ' ') p++;
  }
  return 0;
}
static int cookie_get(const char *cookies, const char *name, char *out, size_t outsz) {
  size_t nl = strlen(name);
  const char *p = cookies;
  while(p && *p) {
    while(*p == ' ' || *p == ';') p++;
    if(strncmp(p, name, nl) == 0 && p[nl] == '=') {
      const char *v = p + nl + 1; size_t i = 0;
      while(v[i] && v[i] != ';' && i + 1 < outsz) { out[i] = v[i]; i++; }
      out[i] = 0; return 1;
    }
    p = strchr(p, ';');
  }
  return 0;
}
static int query_get(const char *query, const char *key, char *out, size_t outsz) {
  size_t klen = strlen(key);
  const char *p = query;
  out[0] = 0;
  while(p && *p) {
    if(strncmp(p, key, klen) == 0 && p[klen] == '=') {
      const char *v = p + klen + 1; size_t i = 0;
      while(v[i] && v[i] != '&' && i + 1 < outsz) { out[i] = v[i]; i++; }
      out[i] = 0; return 1;
    }
    p = strchr(p, '&');
    if(p) p++;
  }
  return 0;
}

/* Session IDs are random opaque handles. The two roles have separate
 * quotas so signing in as a viewer can never evict an operator. */
#define SESSION_SLOTS 16
#define SESSION_TTL_S (8 * 60 * 60)
typedef struct { char id[65]; time_t expires; } browser_session;
static browser_session sessions[2][SESSION_SLOTS];
static pthread_mutex_t session_mutex = PTHREAD_MUTEX_INITIALIZER;

static int new_session(int role, char id[65]) {
  static const char hex[] = "0123456789abcdef";
  unsigned char bytes[32];
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if(fd < 0) return 0;
  size_t used = 0;
  while(used < sizeof(bytes)) {
    ssize_t n = read(fd, bytes + used, sizeof(bytes) - used);
    if(n < 0 && errno == EINTR) continue;
    if(n <= 0) { close(fd); return 0; }
    used += (size_t)n;
  }
  close(fd);
  for(size_t i = 0; i < sizeof(bytes); i++) {
    id[2*i] = hex[bytes[i] >> 4]; id[2*i+1] = hex[bytes[i] & 15];
  }
  id[64] = 0;
  pthread_mutex_lock(&session_mutex);
  browser_session *pool = sessions[role - VIEWER], *slot = pool;
  for(int n = 1; n < SESSION_SLOTS; n++)
    if(pool[n].expires < slot->expires) slot = &pool[n];
  memcpy(slot->id, id, sizeof(slot->id));
  slot->expires = mono_now() + SESSION_TTL_S;
  pthread_mutex_unlock(&session_mutex);
  return 1;
}

static int session_role(const char *id, int revoke) {
  if(strlen(id) != 64) return DENIED;
  int result = DENIED;
  pthread_mutex_lock(&session_mutex);
  time_t now = mono_now();
  for(int role = VIEWER; role <= OPERATOR; role++) {
    for(int n = 0; n < SESSION_SLOTS; n++) {
      browser_session *s = &sessions[role - VIEWER][n];
      if(s->expires > now && ct_streq(s->id, id)) {
        result = role;
        if(revoke) memset(s, 0, sizeof(*s));
      }
    }
  }
  pthread_mutex_unlock(&session_mutex);
  return result;
}

static int token_role(const char *token) {
  if(g_web_token[0] && ct_streq(token, g_web_token)) return OPERATOR;
  if(g_view_token[0] && ct_streq(token, g_view_token)) return VIEWER;
  return DENIED;
}

static void sign_in(int fd, int redirect, int role, const char *previous) {
  char extra[320], id[65];
  if(!new_session(role, id)) { send_text(fd, 503, "Unable to create session"); return; }
  session_role(previous, 1);
  snprintf(extra, sizeof(extra), "%sSet-Cookie: " COOKIE_NAME "=%s; Path=/; HttpOnly; SameSite=Strict\r\nCache-Control: no-store\r\n",
           redirect ? "Location: /\r\n" : "", id);
  send_response(fd, redirect ? 302 : 204, NULL, extra, NULL, 0);
}

/* Second CSRF line of defence for the POST actions: a browser says where a
 * request comes from. Refuse when it says "another site". Non-browser clients
 * (curl, scripts) send neither header and pass. */
static int same_origin_post(const char *req) {
  char v[300], host[256];
  if(header_get(req, "Sec-Fetch-Site", v, sizeof(v)) && strcasecmp(v, "same-origin") != 0 && strcasecmp(v, "none") != 0) return 0;
  if(header_get(req, "Origin", v, sizeof(v))) {
    const char *h = strstr(v, "://");
    if(!h || !header_get(req, "Host", host, sizeof(host)) || strcasecmp(h + 3, host) != 0) return 0;
  }
  return 1;
}

static const web_asset_t *find_asset(const char *path) {
  if(strcmp(path, "/") == 0) path = "/index.html";
  if(!strcmp(path, "/dashboard") || !strcmp(path, "/dashboard/")) path = "/dashboard.html";
  for(int i = 0; i < web_assets_count; i++)
    if(strcmp(web_assets[i].path, path) == 0) return &web_assets[i];
  return NULL;
}

static int sse_slot_take(void) {
  int ok = 0;
  pthread_mutex_lock(&g_web_handlers_mutex);
  if(g_web_sse < MAX_SSE_STREAMS) { g_web_sse++; ok = 1; }
  pthread_mutex_unlock(&g_web_handlers_mutex);
  return ok;
}
static void sse_slot_release(void) { pthread_mutex_lock(&g_web_handlers_mutex); if(g_web_sse > 0) g_web_sse--; pthread_mutex_unlock(&g_web_handlers_mutex); }

static void send_screen(int fd, const char *path, int role) {
  if(!g_screen || role != OPERATOR) { send_text(fd, 403, "Screen unavailable"); return; }
  int id, end = 0;
  if(sscanf(path, "/api/screen/%2d%n", &id, &end) != 1 || !end || path[end] ||
     id < 0 || id >= DASH_MAX_LINES) { send_text(fd, 404, "No such line"); return; }
  dashboard_lock();
  const dash_line_t *l = &g_dash.lines[id];
  int available = l->inited && l->connected && !l->outbound;
  if(!available) {
    int code = l->inited ? 204 : 404;
    dashboard_unlock();
    send_response(fd, code, NULL, "Cache-Control: no-store\r\n", NULL, 0);
    return;
  }
  pet_screen s = l->screen;
  long start = (long)l->call_start;
  unsigned gen = l->call_gen;
  dashboard_unlock();
  jbuf_t b;
  jb_init(&b);
  jb_printf(&b, "{\"call_id\":\"%ld-%u\",\"x\":%d,\"y\":%d,\"lower\":%s,\"text\":",
            start, gen, s.x, s.y, s.lower ? "true" : "false");
  jb_b64(&b, s.text, PET_CELLS);
  jb_raw(&b, ",\"attr\":");
  jb_b64(&b, s.attr, PET_CELLS);
  jb_raw(&b, "}");
  send_json(fd, 200, &b);
  jb_free(&b);
}

static void handle_request(int fd) {
  char buffer[8192];
  http_request_t request;
  /* Read until the blank line that ends the headers (a request may arrive in
   * several segments), then cut the buffer there: nothing below looks at a
   * body, and header_get() must never see one. A body line reading
   * "X-Requested-With: tcpser" would otherwise satisfy the CSRF guard from a
   * plain cross-site form post. */
  ssize_t n = 0;
  char *hend = NULL;
  while((size_t)n < sizeof(buffer) - 1) {
    ssize_t r = read(fd, buffer + n, sizeof(buffer) - 1 - (size_t)n);
    if(r < 0 && errno == EINTR) continue;
    if(r <= 0) break;
    n += r; buffer[n] = 0;
    if((hend = strstr(buffer, "\r\n\r\n")) != NULL) { hend += 4; break; }
    if((hend = strstr(buffer, "\n\n")) != NULL) { hend += 2; break; }
    if(memchr(buffer, 0, (size_t)n)) break;   /* binary junk: let the parser refuse it */
  }
  if(n <= 0) { close(fd); return; }
  buffer[n] = 0;
  if(hend) { *hend = 0; n = hend - buffer; }

  if(parse_http_request_safe(buffer, (size_t)n, &request) != 0) { send_text(fd, 400, "Bad Request"); close(fd); return; }
  if(!request.headers_complete) { send_text(fd, 400, "Incomplete Request"); close(fd); return; }

  if(!host_allowed(buffer)) {
    LOG(LOG_WARN, "Web request with an unexpected Host header refused (DNS rebinding guard). Set a token, or list the name with --web-host.");
    send_text(fd, 403, "Forbidden: unexpected Host header. Set a web token, or allow this name with --web-host.");
    close(fd);
    return;
  }

  char *query = strchr(request.path, '?');
  if(query) { *query = 0; query++; }
  const char *path = request.path;
  char supplied[160], cookies[1024], session[160] = "";
  if(header_get(buffer, "Cookie", cookies, sizeof(cookies)))
    cookie_get(cookies, COOKIE_NAME, session, sizeof(session));
  int has_header = header_get(buffer, "X-Tcpser-Token", supplied, sizeof(supplied));
  int header_role = has_header ? token_role(supplied) : DENIED;
  int has_query = query && query_get(query, "token", supplied, sizeof(supplied));
  int query_role = has_query ? token_role(supplied) : DENIED;
  int use_cookie = g_web_token[0] && !has_header && !has_query;
  int role = !g_web_token[0] ? OPERATOR : has_header ? header_role :
             has_query ? query_role : session_role(session, 0);
  int is_get = strcmp(request.method, "GET") == 0 || strcmp(request.method, "HEAD") == 0;
  int is_post = strcmp(request.method, "POST") == 0;
  g_head_only = strcmp(request.method, "HEAD") == 0;
  LOG(LOG_DEBUG, "Web request: %s %s (%s)", request.method, path, role ? "auth" : "anon");

  /* ---- sign-in: /?token=SECRET -> cookie + redirect to a clean URL ---- */
  if(is_get && strcmp(path, "/") == 0 && has_query && g_web_token[0]) {
    if(query_role) {
      sign_in(fd, 1, query_role, session);
      close(fd); return;
    }
    send_text(fd, 401, "Unauthorized"); close(fd); return;
  }

  /* Only the dedicated demo process can switch the page to sample data.
   * Do not cache this choice across restarts on the same origin. */
  if(is_get && !strcmp(path, "/demo.js")) {
    const web_asset_t *sample = g_demo ? find_asset(path) : NULL;
    send_response(fd, 200, "application/javascript; charset=utf-8", "Cache-Control: no-store\r\n",
                  sample ? (const char *)sample->data : "", sample ? (size_t)sample->len : 0);
    close(fd); return;
  }
  /* ---- static assets (no data inside; the page shows a lock panel if the API says 401) ---- */
  const web_asset_t *a = is_get ? find_asset(path) : NULL;
  if(a) {
    char etag[64], inm[80], extra[200];
    snprintf(etag, sizeof(etag), "\"%s-%lu\"", VERSION, a->len);
    if(header_get(buffer, "If-None-Match", inm, sizeof(inm)) && strcmp(inm, etag) == 0) {
      snprintf(extra, sizeof(extra), "ETag: %s\r\n", etag);
      send_response(fd, 304, a->ctype, extra, "", 0); close(fd); return;
    }
    snprintf(extra, sizeof(extra), "ETag: %s\r\nCache-Control: %s\r\n", etag, strstr(a->ctype, "text/html") ? "no-cache" : "max-age=3600");
    send_response(fd, 200, a->ctype, extra, (const char *)a->data, (size_t)a->len);
    close(fd); return;
  }

  if(g_demo) { send_text(fd, 404, "Demo has no API"); close(fd); return; }
  /* Do not accept an existing cookie as proof that a freshly entered token is valid. */
  int login = is_post && strcmp(path, "/api/login") == 0;
  if(!role || (login && !header_role)) {
    const char msg[] = "Unauthorized. Open / to sign in.";
    send_response(fd, 401, NULL, "Cache-Control: no-store\r\n", msg, sizeof(msg) - 1);
    close(fd); return;
  }

  if(is_get && !strncmp(path, "/api/screen/", 12)) {
    send_screen(fd, path, role); close(fd); return;
  }
  int display = !strcmp(path, "/api/dashboard");
  if(is_get && (display || !strcmp(path, "/api/status"))) {
    jbuf_t b; jb_init(&b); build_status_json(&b, role, display); send_json(fd, 200, &b); jb_free(&b); close(fd); return;
  }
  if(is_get && strcmp(path, "/metrics") == 0) {
    jbuf_t b; jb_init(&b); build_metrics(&b);
    if(!b.err) send_response(fd, 200, "text/plain; version=0.0.4; charset=utf-8", "Cache-Control: no-store\r\n", b.s, b.len); else send_text(fd, 503, "oom");
    jb_free(&b); close(fd); return;
  }
  if(is_get && strcmp(path, "/api/events") == 0) {
    if(g_head_only) {
      send_response(fd, 200, "text/event-stream", "Cache-Control: no-store\r\n", NULL, 0);
      close(fd); return;
    }
    if(!sse_slot_take()) { send_text(fd, 503, "Too many live streams"); close(fd); return; }
    const char *hdr = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: keep-alive\r\nX-Content-Type-Options: nosniff\r\n\r\nretry: 3000\n\n";
    if(write_all_fd(fd, hdr, strlen(hdr)) == 0) {
      for(int t = 0; t < SSE_MAX_S && g_web_running; t += SSE_PERIOD_S) {
        if(use_cookie && session_role(session, 0) != role) break;
        jbuf_t b; jb_init(&b); jb_raw(&b, "event: status\ndata: "); build_status_json(&b, role, 0); jb_raw(&b, "\n\n");
        int rc = b.err ? -1 : write_all_fd(fd, b.s, b.len);
        jb_free(&b);
        if(rc < 0) break;
        sleep(SSE_PERIOD_S);
      }
    }
    sse_slot_release(); close(fd); return;
  }

  /* ---- actions: POST + X-Requested-With (CSRF guard) ---- */
  if(is_post) {
    char xrw[32];
    if(!header_get(buffer, "X-Requested-With", xrw, sizeof(xrw)) || strcmp(xrw, "tcpser") != 0) { send_text(fd, 403, "Forbidden"); close(fd); return; }
    if(!same_origin_post(buffer)) { send_text(fd, 403, "Forbidden: cross-site request"); close(fd); return; }
    if(login) { sign_in(fd, 0, header_role, session); close(fd); return; }
    if(strcmp(path, "/api/logout") == 0) {
      session_role(session, 1);
      send_response(fd, 204, NULL, "Set-Cookie: " COOKIE_NAME "=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\nCache-Control: no-store\r\n", NULL, 0);
      close(fd); return;
    }
    if(role != OPERATOR) { send_text(fd, 403, "Read-only console"); close(fd); return; }
    int line, end = 0;
    if(sscanf(path, "/api/line/%2d/hangup%n", &line, &end) == 1 && end && !path[end]) {
      extern dashboard_state_t g_dash;
      modem_config *c = NULL;
      char requested[64], current[64];
      int conditional = header_get(buffer, "X-Tcpser-Call", requested, sizeof(requested));
      int stale = 0;
      dashboard_lock();
      if(line >= 0 && line < DASH_MAX_LINES && g_dash.lines[line].inited) {
        dash_line_t *l = &g_dash.lines[line];
        c = l->cfg;
        if(c) {
          unsigned gen = l->call_gen;
          snprintf(current, sizeof(current), "%ld-%u", (long)l->call_start, gen);
          stale = !dashboard_line_has_call(l) || gen != c->line_data.gen ||
                  (conditional && strcmp(requested, current) != 0);
          if(!stale) c->hangup_gen = gen;
        }
      }
      dashboard_unlock();
      if(!c) { send_text(fd, 404, "No such line"); close(fd); return; }
      if(stale) { send_text(fd, 409, "Call has changed"); close(fd); return; }
      if(writePipe(c->mp[1][1], MSG_CALL_HANGUP) != 1) { send_text(fd, 503, "Line unavailable"); close(fd); return; }
      dashboard_note("web: hang up requested on line %d", line);
      send_text(fd, 200, "{\"ok\":true}"); close(fd); return;
    }
    if(!strcmp(path, "/api/maintenance/on") || !strcmp(path, "/api/maintenance/off")) {
      int paused = !strcmp(path, "/api/maintenance/on");
      maintenance_set(paused);
      dashboard_note("web: maintenance %s", paused ? "enabled" : "disabled");
      send_text(fd, 200, "{\"ok\":true}"); close(fd); return;
    }
    if(strcmp(path, "/api/unblock") == 0) {
      int cleared = blocklist_unblock_all_timed();
      dashboard_note("web: cleared %d timed block(s)", cleared);
      char msg[64]; snprintf(msg, sizeof(msg), "{\"ok\":true,\"cleared\":%d}", cleared);
      send_response(fd, 200, "application/json; charset=utf-8", NULL, msg, strlen(msg)); close(fd); return;
    }
    /* allowlist: /api/allow/<ipv4> and /api/unallow/<ipv4>. An allowed address
     * is never blocked, so this sits behind the same guards as hang up. */
    if(strncmp(path, "/api/allow/", 11) == 0 || strncmp(path, "/api/unallow/", 13) == 0) {
      int add = path[5] == 'a';
      char ip[32]; snprintf(ip, sizeof(ip), "%.31s", path + (add ? 11 : 13));
      ip[strcspn(ip, "?")] = 0;
      int rc = add ? allowlist_add(ip) : allowlist_remove(ip);
      if(rc == -1) { send_text(fd, 400, "Not an IPv4 address"); close(fd); return; }
      if(rc == -3) { send_text(fd, 400, "Allowlist is full"); close(fd); return; }
      if(rc < 0)   { send_text(fd, 500, "Cannot write the allowlist file"); close(fd); return; }
      if(rc == 0) dashboard_note(add ? "web: %s added to the allowlist" : "web: %s removed from the allowlist", ip);
      char msg[64]; snprintf(msg, sizeof(msg), "{\"ok\":true,\"changed\":%s}", rc == 0 ? "true" : "false");
      send_response(fd, 200, "application/json; charset=utf-8", NULL, msg, strlen(msg)); close(fd); return;
    }
    send_text(fd, 404, "Not Found"); close(fd); return;
  }

  send_text(fd, is_get ? 404 : 405, is_get ? "Not Found" : "Method Not Allowed");
  close(fd);
}

/* One slot per running handler, so one remote address cannot take the whole
 * pool. Loopback is exempt: behind a reverse proxy every client is 127.0.0.1. */
#define MAX_WEB_PER_IP 6
static struct { int used; int fd; in_addr_t addr; } g_web_slots[MAX_WEB_HANDLERS];

static void *handler_entry(void *arg) {
  int slot = (int)(intptr_t)arg;
  handle_request(g_web_slots[slot].fd);
  pthread_mutex_lock(&g_web_handlers_mutex);
  g_web_slots[slot].used = 0;
  if(g_web_handlers > 0) g_web_handlers--;
  pthread_mutex_unlock(&g_web_handlers_mutex);
  return NULL;
}

static void *webserver_thread(void *arg) {
  (void)arg;
  struct sockaddr_in client_addr;
  socklen_t client_len = sizeof(client_addr);
  LOG(LOG_INFO, "Web dashboard started on %s:%d", g_web_bind, g_web_port);

  while(g_web_running) {
    fd_set readfds; struct timeval tv;
    FD_ZERO(&readfds); FD_SET(g_web_socket, &readfds);
    tv.tv_sec = 1; tv.tv_usec = 0;
    int activity = select(g_web_socket + 1, &readfds, NULL, NULL, &tv);
    if(activity <= 0 || !FD_ISSET(g_web_socket, &readfds)) continue;
    int client_fd = accept(g_web_socket, (struct sockaddr *)&client_addr, &client_len);
    if(client_fd < 0) continue;

    struct timeval to = { WEB_IO_TIMEOUT_S, 0 };
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof(to));
    setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &to, sizeof(to));

    set_cloexec(client_fd);
    in_addr_t peer = client_addr.sin_addr.s_addr;
    int loop_peer = ((ntohl(peer) >> 24) == 127);
    int slot = -1, same = 0;
    pthread_mutex_lock(&g_web_handlers_mutex);
    for(int i = 0; i < MAX_WEB_HANDLERS; i++) {
      if(!g_web_slots[i].used) { if(slot < 0) slot = i; }
      else if(g_web_slots[i].addr == peer) same++;
    }
    int busy = (g_web_handlers >= MAX_WEB_HANDLERS) || slot < 0 || (!loop_peer && same >= MAX_WEB_PER_IP);
    if(!busy) { g_web_handlers++; g_web_slots[slot].used = 1; g_web_slots[slot].fd = client_fd; g_web_slots[slot].addr = peer; }
    pthread_mutex_unlock(&g_web_handlers_mutex);
    if(busy) { send_text(client_fd, 503, "Server Busy"); close(client_fd); continue; }

    pthread_t th; pthread_attr_t attr;
    pthread_attr_init(&attr); pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if(pthread_create(&th, &attr, handler_entry, (void *)(intptr_t)slot) != 0) {
      pthread_mutex_lock(&g_web_handlers_mutex); g_web_handlers--; g_web_slots[slot].used = 0; pthread_mutex_unlock(&g_web_handlers_mutex);
      close(client_fd);
    }
    pthread_attr_destroy(&attr);
  }
  return NULL;
}

/* ---------------------------------------------------------------------------
 * Public API
 * ------------------------------------------------------------------------- */
void webserver_set_screen(int enabled) { g_screen = enabled; }
int webserver_screen_enabled(void) { return g_screen; }

int webserver_demo(int port) {
  /* Do not read service settings, tokens or user files in the demo. */
  g_demo = 1;
  g_web_port = port;
  return webserver_start();
}

void webserver_init(int port) {
  g_web_port = port;
}

static void read_token(const char *name, char *out, size_t size) {
  const char *value = getenv(name);
  if(!value || !*value) return;
  if(strlen(value) >= size || value[strspn(value, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")]) {
    fprintf(stderr, "  tcpser: %s requires 1..%zu letters, digits, '-', '_' or '.'\n", name, size - 1);
    exit(2);
  }
  safe_strncpy(out, value, size);
}

/* Called once option parsing is complete, so --web-bind/--web-token given
 * after -H (or in a config file) are seen. */
void webserver_read_env(void) {
  const char *bind_env = getenv("TCPSER_DASH_BIND");
  const char *traffic_env = getenv("TCPSER_DASH_TRAFFIC");
  const char *name_env = getenv("TCPSER_DASH_NAME");
  const char *host_env = getenv("TCPSER_DASH_HOST");
  if(host_env && host_env[0]) safe_strncpy(g_web_hosts, host_env, sizeof(g_web_hosts));
  struct in_addr addr;
  if(bind_env && strcmp(bind_env, "localhost") == 0) bind_env = "127.0.0.1";
  if(inet_pton(AF_INET, bind_env ? bind_env : g_web_bind, &addr) != 1) {
    fprintf(stderr, "  tcpser: --web-bind expects an IPv4 address\n");
    exit(2);
  }
  if(bind_env) safe_strncpy(g_web_bind, bind_env, sizeof(g_web_bind));
  read_token("TCPSER_DASH_TOKEN", g_web_token, sizeof(g_web_token));
  read_token("TCPSER_DASH_VIEW_TOKEN", g_view_token, sizeof(g_view_token));
  if(g_view_token[0] && (!g_web_token[0] || ct_streq(g_view_token, g_web_token))) {
    fprintf(stderr, "  tcpser: TCPSER_DASH_VIEW_TOKEN requires a distinct TCPSER_DASH_TOKEN\n");
    exit(2);
  }
  /* A partial match in an environment variable must never opt in to capture. */
  g_web_traffic = traffic_env && (!strcmp(traffic_env, "1") || !strcasecmp(traffic_env, "yes") ||
                                  !strcasecmp(traffic_env, "true") || !strcasecmp(traffic_env, "on"));
  int loopback = (ntohl(addr.s_addr) >> 24) == 127;
  if(!loopback && !g_web_token[0]) {
    fprintf(stderr, "  tcpser: a non-loopback --web-bind requires TCPSER_DASH_TOKEN. Use 127.0.0.1 for local access.\n");
    exit(2);
  }
  if(g_screen && (!loopback || !g_web_token[0])) {
    fprintf(stderr, "  tcpser: --web-screen requires a loopback web listener and TCPSER_DASH_TOKEN\n");
    exit(2);
  }
  if(g_web_traffic && (!loopback || !g_web_token[0])) {
    fprintf(stderr, "  tcpser: --web-traffic requires a loopback web listener and TCPSER_DASH_TOKEN\n");
    exit(2);
  }
  if(name_env && name_env[0]) safe_strncpy(g_web_name, name_env, sizeof(g_web_name));
}

int webserver_start(void) {
  struct sockaddr_in server_addr;
  if(g_web_port <= 0) return -1;

  g_web_socket = socket(AF_INET, SOCK_STREAM, 0);
  if(g_web_socket < 0) { LOG(LOG_ERROR, "Failed to create web server socket"); return -1; }
  int opt = 1;
  setsockopt(g_web_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

  memset(&server_addr, 0, sizeof(server_addr));
  server_addr.sin_family = AF_INET;
  server_addr.sin_port = htons((uint16_t)g_web_port);
  inet_pton(AF_INET, g_web_bind, &server_addr.sin_addr); /* validated in webserver_read_env */
  if(bind(g_web_socket, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
    LOG(LOG_ERROR, "Failed to bind web server to %s:%d: %s", g_web_bind, g_web_port, strerror(errno));
    fprintf(stderr, "  ERROR: web dashboard could not bind %s:%d: %s\n", g_web_bind, g_web_port, strerror(errno));
    close(g_web_socket); g_web_socket = -1; return -1;
  }
  if(listen(g_web_socket, 8) < 0) {
    LOG(LOG_ERROR, "Failed to listen on web server port %d", g_web_port);
    fprintf(stderr, "  ERROR: web dashboard could not listen on port %d: %s\n", g_web_port, strerror(errno));
    close(g_web_socket); g_web_socket = -1; return -1;
  }

  set_cloexec(g_web_socket);
  g_web_running = 1;
  /* like every other worker (see spawn_thread): the operator signals go to
   * the main thread only; handler threads inherit this mask */
  sigset_t blk, old;
  sigemptyset(&blk);
  sigaddset(&blk, SIGTERM); sigaddset(&blk, SIGINT); sigaddset(&blk, SIGHUP);
  sigaddset(&blk, SIGUSR1); sigaddset(&blk, SIGUSR2);
  pthread_sigmask(SIG_BLOCK, &blk, &old);
  int trc = pthread_create(&g_web_thread, NULL, webserver_thread, NULL);
  pthread_sigmask(SIG_SETMASK, &old, NULL);
  if(trc != 0) {
    LOG(LOG_ERROR, "Failed to start web server thread");
    close(g_web_socket); g_web_socket = -1; g_web_running = 0; return -1;
  }
  dashboard_note("web dashboard listening on %s:%d%s", g_web_bind, g_web_port, g_web_token[0] ? " (token)" : "");
  return 0;
}

void webserver_stop(void) {
  if(g_web_running) {
    g_web_running = 0;
    pthread_join(g_web_thread, NULL);
    close(g_web_socket);
    g_web_socket = -1;
  }
}

int webserver_is_running(void) { return g_web_running; }
int webserver_get_port(void) { return g_web_port; }
const char *webserver_get_bind(void) { return g_web_bind; }
int webserver_has_token(void) { return g_web_token[0] != 0; }

int webserver_traffic_enabled(void) { return g_web_traffic; }
