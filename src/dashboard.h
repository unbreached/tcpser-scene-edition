#ifndef DASHBOARD_H
#define DASHBOARD_H

#include <time.h>
#include "petscii.h"
#include "activity.h"

#define DASH_TRANSITIONS 12
#define DASH_VISITS 256

#define DASH_TRAFFIC_LINES 16
#define DASH_HISTORY_LINES 12
#define DASH_MAX_LINES     16    /* modem lines tracked individually */
#define DASH_EVENTS        16    /* system events ring (web "Events" panel) */

typedef enum {
  DASH_IDLE, DASH_GATING, DASH_RINGING, DASH_DIALING, DASH_CONNECTED, DASH_PHASES
} dash_phase_t;

typedef struct {
  time_t when;
  dash_phase_t phase;
  const char *reason;
  long long previous_ms;
} dash_transition;

typedef struct {
  char ip[64];
  unsigned hour, duration;
} dash_visit;

typedef struct {
  dash_visit visits[DASH_VISITS];
  unsigned head, calls, unique, returning, average, longest, hours[24];
} dash_analytics;

/* One modem line (one -d/-v) as the dashboards see it. */
typedef struct {
  int    inited;
  char   device[64];
  int    speed;
  int    connected;             /* true only after carrier */
  dash_phase_t phase;
  const char *reason;           /* static string from the modem transition */
  int    outbound, caller_port;
  int    dcd;                   /* commanded output, including &C0 and inversion */
  time_t call_start;            /* stable identity across gate, ring and answer */
  unsigned call_gen;
  long long phase_ms, setup_ms;
  dash_transition timeline[DASH_TRANSITIONS]; /* newest first */
  int transitions;
  pet_screen screen;
  char   peer_ip[64];
  time_t session_start;
  unsigned long bytes_in;       /* this session */
  unsigned long bytes_out;
  int    dtr;                   /* BBS DTR as seen on the serial port (1 = asserted) */
  void  *cfg;                   /* modem_config*, for web/TUI actions */
} dash_line_t;

typedef struct {
  time_t when;
  char   text[80];
} dash_event_t;

typedef struct {
  char dir[16];
  unsigned char raw[96];  /* raw bytes for hex display */
  int  rawlen;
  int  bytes;             /* total bytes in original packet */
  int  type;
} dash_traffic_line_t;

typedef struct {
  char   ip[64];
  time_t connect_time;
  time_t disconnect_time;
  int    duration;
  int    result;        /* 0=blocked, 1=gate_fail, 2=gate_pass, 3=connected */
  int    bytes_in;
  int    bytes_out;
} dash_history_entry_t;

typedef struct {
  char tty[256];
  int  speed;
  int  port;
  int  modem_count;
  int  serial_fd;       /* serial port fd (unused now, kept for compat) */
  void *modem_cfg;      /* pointer to modem_config for direct control */

  time_t start_time;
  int    connected;
  char   peer_ip[64];
  time_t session_start;
  int    dcd_on;
  int    dsr_on;

  unsigned long total_connections;
  unsigned long blocked;
  unsigned long gate_pass;
  unsigned long gate_fail;
  unsigned long bytes_in;
  unsigned long bytes_out;
  unsigned long session_bytes_in;
  unsigned long session_bytes_out;

  /* Activity LED timestamps (for blinking indicators) */
  time_t last_caller_rx;        /* last data from caller (TCP in) */
  time_t last_caller_tx;        /* last data to caller (TCP out) */
  time_t last_bbs_rx;           /* last data from BBS (serial in) */
  time_t last_bbs_tx;           /* last data to BBS (serial out) */

  dash_traffic_line_t traffic[DASH_TRAFFIC_LINES];
  int traffic_head;
  int traffic_count;

  dash_history_entry_t history[DASH_HISTORY_LINES];
  int history_head;
  int history_count;

  activity_t activity;
  dash_analytics analytics;
  dash_line_t  lines[DASH_MAX_LINES];
  dash_event_t events[DASH_EVENTS];
  int events_head;
  int events_count;

  /* Activity time series for the web charts. Buckets are indexed by wall-clock
   * position (hour of day, minute of hour) and carry the stamp of the period
   * they belong to, so stale buckets read as zero without a sweeper. */
  unsigned hour_calls[24];      /* accepted connections per hour */
  unsigned hour_fail[24];       /* gate failures + drops per hour */
  long     hour_stamp[24];      /* time/3600 of the period the bucket holds */
  unsigned long min_in[60];     /* bytes caller->BBS per minute */
  unsigned long min_out[60];    /* bytes BBS->caller per minute */
  long     min_stamp[60];       /* time/60 of the period the bucket holds */
  unsigned long sec_in[60];     /* bytes per second, last minute (terminal throughput graph) */
  unsigned long sec_out[60];
  time_t   sec_stamp[60];       /* the second the bucket holds */
  /* when each stage of the data-flow diagram last saw something */
  time_t last_attempt;          /* a connection arrived */
  time_t last_drop;             /* blocklist / rate limit dropped one */
  time_t last_gate_fail;
  time_t last_gate_pass;

  int enabled;
} dashboard_state_t;

extern dashboard_state_t g_dash;

void dashboard_init(const char *tty, int speed, int port, int modem_count);
void dashboard_init_headless(const char *tty, int speed, int port, int modem_count);
int  dashboard_capture_active(void);
void dashboard_set_serial_fd(int fd);
void dashboard_set_modem_cfg(void *cfg);
void dashboard_lock(void);
void dashboard_unlock(void);
void dashboard_event(int type, unsigned char *data, int len);
/* per-line state (idx = modem_config.idx) */
void dashboard_line_init(int idx, const char *device, int speed, void *cfg);
void dashboard_line_phase(int idx, dash_phase_t phase, const char *reason);
void dashboard_line_dcd(int idx, int dcd);
const char *dashboard_phase_name(dash_phase_t phase);
int dashboard_line_ready(const dash_line_t *l);
int dashboard_line_has_call(const dash_line_t *l);
void dashboard_line_bytes(int idx, long *in, long *out);
void dashboard_screen_write(int idx, const unsigned char *data, int len);
void dashboard_line_closed(int idx, const char *reason);          /* records the history entry */
void dashboard_line_dtr(int idx, int dtr);
/* system event for the Events panel (printf-style, <= 79 chars kept) */
void dashboard_note(const char *fmt, ...);
void dashboard_note_deferred(const char *text);   /* never blocks on the dashboard lock: for the logger */
void dashboard_thread_line(int idx);              /* this thread carries the traffic of line idx */
void dashboard_activity_tick(time_t now); /* caller holds the lock */
void dashboard_stat_busy(void);
void dashboard_stat_connection(const char *ip);
void dashboard_stat_blocked(const char *ip);
void dashboard_stat_gate(int passed, const char *ip);
void dashboard_connection_closed(void);
/* locked snapshot of the lifetime counters (SIGUSR1 dump) */
void dashboard_counters(unsigned long *connections, unsigned long *blocked, unsigned long *gate_pass, unsigned long *gate_fail);
void dashboard_render(void);
int  dashboard_check_winch(void);
void dashboard_check_keyboard(void);
int  dashboard_quit_requested(void);   /* 'q' pressed: main loop exits via the graceful path */
void dashboard_save_stats(const char *path);
void dashboard_load_stats(const char *path);
void dashboard_set_stats_path(const char *path);
const char *dashboard_get_stats_path(void);
void dashboard_autosave(void);

#endif
