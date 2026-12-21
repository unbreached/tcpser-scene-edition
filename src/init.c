#include <stdio.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdlib.h>       // for exit,atoi
#include <string.h>
#include <unistd.h>
#include "version.h"
#include "debug.h"
#include "phone_book.h"
#include "init.h"
#include "connlog.h"
#include "webhook.h"
#include "dashboard.h"
#include "webserver.h"
#include "util.h"
#include "serial.h"
#include "secure_script.h"
#include "secure_paths.h"
#include "options.h"
#include <getopt.h>
#include <sys/stat.h>
#include <errno.h>
#include <ctype.h>
#include <arpa/inet.h>
#include <sys/socket.h>

/* Exit codes: 0 ok, 1 runtime, 2 usage/config error. */
#define EXIT_USAGE 2

static int g_check_mode = 0;      /* `tcpser check ...`: validate, print, exit 0; no files are created */

static int g_doctor;
#define ARGV_CAP 1024
static const char *config_files[ARGV_CAP];
static int file_count;

int busy_hold_seconds = 8;
char maintenance_file[255];
static atomic_int maintenance;
int maintenance_enabled(void) { return atomic_load(&maintenance); }
void maintenance_set(int enabled) { atomic_store(&maintenance, enabled); }

static void usage_error(const char *name, const char *fmt, ...) __attribute__((format(printf, 2, 3), noreturn));
static void usage_error(const char *name, const char *fmt, ...) {
  va_list ap;
  fputs("\n  tcpser: ", stderr);
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fprintf(stderr, "\n  Run '%s -h' for the full option list.\n\n", name);
  exit(EXIT_USAGE);
}

/* "-d" / "--web-bind": how an option is named in messages */
static const char *optname(int id) {
  static char buf[4][48]; static int k = 0;
  char *b = buf[k++ & 3];
  const opt_desc *o = opt_by_id(id);
  if(id > 0 && id <= 255) snprintf(b, sizeof(buf[0]), "-%c", id);
  else if(o) snprintf(b, sizeof(buf[0]), "--%s", o->name);
  else snprintf(b, sizeof(buf[0]), "option");
  return b;
}

/* Strict integer option: rejects "abc", "12abc", empty. */
static int opt_int(const char *name, int flag, const char *s) {
  char *end = NULL;
  errno = 0;
  long v = strtol(s, &end, 10);
  if(!s[0] || !end || *end != '\0' || errno != 0 || v < -2147483647L || v > 2147483647L)
    usage_error(name, "%s expects a number, got '%s'", optname(flag), s);
  return (int)v;
}

static const char *bind_address(const char *name, int flag, const char *addr) {
  struct in_addr parsed;
  if(!strcmp(addr, "localhost")) return "127.0.0.1";
  if(inet_pton(AF_INET, addr, &parsed) != 1)
    usage_error(name, "%s expects an IPv4 address, got '%s'", optname(flag), addr);
  return addr;
}

/* Resolve after all flags so --ip232-bind works on either side of -v.
 * The startup summary and the listener use the same validated endpoint. */
static void resolve_ip232(const char *name, dce_config *dce) {
  char *colon = strchr(dce->tty, ':');
  const char *addr = getenv("TCPSER_IP232_BIND");
  if(!addr) addr = "127.0.0.1";
  if(colon) { *colon = 0; addr = dce->tty; }
  addr = bind_address(name, 'v', addr);
  int port = opt_int(name, 'v', colon ? colon + 1 : dce->tty);
  if(port < 1 || port > 65535) usage_error(name, "-v port must be 1..65535");
  char spec[32];
  snprintf(spec, sizeof(spec), "%s:%d", addr, port);
  safe_strncpy(dce->tty, spec, sizeof(dce->tty));
}

/* Clamp with a visible warning (previously a LOG_WARN nobody saw at startup). */
static int opt_clamp(int flag, int v, int lo, int hi) {
  if(v < lo) { fprintf(stderr, "  Warning: %s %d is below the minimum, using %d\n", optname(flag), v, lo); return lo; }
  if(v > hi) { fprintf(stderr, "  Warning: %s %d is above the maximum, using %d\n", optname(flag), v, hi); return hi; }
  return v;
}

/* A file option must exist and be readable now, not fail silently per caller. */
static void opt_readable(const char *name, int flag, const char *path, int allow_dir) {
  struct stat st;
  if(stat(path, &st) != 0)
    usage_error(name, "%s %s: %s", optname(flag), path, strerror(errno));
  if(S_ISDIR(st.st_mode) && !allow_dir)
    usage_error(name, "%s %s is a directory; a file is required", optname(flag), path);
  if(!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
    usage_error(name, "%s %s is not a regular file", optname(flag), path);
  if(access(path, R_OK) != 0)
    usage_error(name, "%s %s is not readable: %s", optname(flag), path, strerror(errno));
}

/* A file we will create/append: its directory must exist and be writable
 * (or the file itself, if it exists). Used in check mode instead of opening. */
static void opt_writable(const char *name, int flag, const char *path) {
  struct stat st;
  if(!path[0] || path[strlen(path) - 1] == '/' || (stat(path, &st) == 0 && S_ISDIR(st.st_mode)))
    usage_error(name, "%s requires a file path", optname(flag));
  if((flag == 'Y' || flag == 'O') && lstat(path, &st) == 0 && !S_ISREG(st.st_mode))
    usage_error(name, "%s expects a regular file, not a symlink or device", optname(flag));
  if(flag != 'Y' && access(path, F_OK) == 0) {
    if(access(path, W_OK) != 0) usage_error(name, "%s %s is not writable: %s", optname(flag), path, strerror(errno));
    return;
  }
  char dir[512]; safe_strncpy(dir, path, sizeof(dir));
  char *sl = strrchr(dir, '/');
  if(sl) { if(sl == dir) sl[1] = 0; else *sl = 0; } else safe_strncpy(dir, ".", sizeof(dir));
  if(access(dir, W_OK | X_OK) != 0) usage_error(name, "%s %s: cannot create it in %s: %s", optname(flag), path, dir, strerror(errno));
}

void print_help(char* name) {
  opt_print_help(stdout, name);
  exit(0);
}

void print_config_summary(FILE *out, modem_config cfg[], int modem_count, port_config ports[], int port_count) {
  int i;
  fprintf(out, "\n");
  fprintf(out, "  TCPSER %s - %s%s\n", VERSION, EDITION, g_check_mode ? "   (check: configuration is valid)" : "   (preflight passed)");
  fprintf(out, "  ====================================\n");
  if(maintenance_enabled()) fprintf(out, "  Maintenance: ON (new incoming calls paused)\n");
  for(int n = 0; n < file_count; n++) fprintf(out, "  Config:  %s\n", config_files[n]);
  fprintf(out, "  Ports:   %d configured\n", port_count);
  for(i = 0; i < port_count; i++) {
    fprintf(out, "    %s -> modems", ports[i].addr);
    for(int j = 0; j < ports[i].modem_count; j++) fprintf(out, "%s%d", j == 0 ? " " : ",", ports[i].modem_list[j]);
    fprintf(out, "\n");
  }
  fprintf(out, "  Modems:  %d\n", modem_count);
  for(i = 0; i < modem_count; i++) {
    const char *gate = cfg[i].gate_mode == 1 ? "BACKSPACE x2" : cfg[i].gate_mode == 2 ? "password" : "no gate";
    fprintf(out, "    #%d: %s%s @ %d baud", i,
            cfg[i].dce_data.is_ip232 ? "ip232 " : "", cfg[i].dce_data.tty,
            cfg[i].dce_data.port_speed);
    if(cfg[i].line_speed != cfg[i].dce_data.port_speed) fprintf(out, " (CONNECT says %d)", cfg[i].line_speed);
    fprintf(out, ", %s", gate);
    if(cfg[i].receive_only) fprintf(out, " [receive only]");
    if(cfg[i].direct_conn) fprintf(out, " [direct %s]", cfg[i].direct_conn_num);
    if(cfg[i].cur_line[0]) fprintf(out, ", init AT%s", cfg[i].cur_line);
    if(cfg[i].invert_dcd) fprintf(out, ", DCD inverted");
    fprintf(out, "\n");
  }
  fprintf(out, "  DCD:     %s\n", cfg[0].force_dcd ? "always on (6551 ACIA mode)" : "follows carrier");
  fprintf(out, "  DSR:     %s\n", cfg[0].force_dsr ? "always on" : "follows state");
  if(cfg[0].gate_mode)
    fprintf(out, "  Gate:    %s (%ds timeout, block after %d fails)\n",
            cfg[0].gate_mode == 1 ? "BACKSPACE x2" : "password", cfg[0].gate_timeout, cfg[0].gate_max_fails);
  else
    fprintf(out, "  Gate:    disabled\n");
  if(cfg[0].pre_connect_file[0]) fprintf(out, "  Banner:  %s\n", cfg[0].pre_connect_file);
  if(cfg[0].access_granted_file[0]) fprintf(out, "  Granted: %s\n", cfg[0].access_granted_file);
  if(cfg[0].on_gate_success_script[0]) fprintf(out, "  Hook:    %s/%s\n", TCPSER_SCRIPT_DIR, cfg[0].on_gate_success_script);
  if(cfg[0].watchdog_timeout > 0) fprintf(out, "  Watch:   %ds (DTR toggle after idle disconnect)\n", cfg[0].watchdog_timeout);
  else fprintf(out, "  Watch:   disabled\n");
  if(cfg[0].max_session_minutes > 0) fprintf(out, "  MaxTime: %d min\n", cfg[0].max_session_minutes);
  else fprintf(out, "  MaxTime: unlimited\n");
  {
    const char *sp = dashboard_get_stats_path();
    if(sp) fprintf(out, "  Stats:   %s (auto-save every 60s)\n", sp);
    const char *cl = connlog_get_path();
    if(cl) fprintf(out, "  CSV:     %s\n", cl);
    const char *lf = log_get_filename();
    if(lf) fprintf(out, "  Log:     %s (level %d)\n", lf, log_get_level());
    if(webhook_count() > 0) fprintf(out, "  Webhook: %d target%s\n", webhook_count(), webhook_count() == 1 ? "" : "s");
    if(webserver_get_port() > 0) {
      fprintf(out, "  Web:     http://%s:%d/%s\n", webserver_get_bind(), webserver_get_port(), webserver_has_token() ? "  (token required)" : "  (no token)");
      fprintf(out, "  Traffic: %s\n", webserver_traffic_enabled() ? "web payload previews ON (may include BBS passwords)" : "web metadata only");
    }
    if(webserver_screen_enabled()) fprintf(out, "  Screen:  PETSCII preview ON (incoming calls, operator only)\n");
    const char *bl = getenv("TCPSER_BLOCKLIST");
    fprintf(out, "  Blocks:  %s\n", bl && bl[0] ? bl : "tcpser.blocklist (working directory)");
    if(log_get_trace_flags() & TRACE_MONITOR) fprintf(out, "  TUI:     -M terminal dashboard\n");
  }
  fprintf(out, "  Signals: SIGHUP=reopen log, SIGUSR1=dump stats\n");
  fprintf(out, "  ====================================\n\n");
}

/* `tcpser help [config|markdown|man]`, `tcpser version`, `tcpser check ...`.
 * Returns the number of leading argv words consumed (0 or 1). */
static int subcommand(int argc, char **argv) {
  if(argc < 2 || argv[1][0] == '-') return 0;
  const char *w = argv[1];
  if(!strcmp(w, "help")) {
    const char *topic = argc > 2 ? argv[2] : "";
    if(!strcmp(topic, "config") || !strcmp(topic, "--config")) opt_print_config_template(stdout);
    else if(!strcmp(topic, "markdown") || !strcmp(topic, "--markdown")) opt_print_markdown(stdout);
    else if(!strcmp(topic, "man") || !strcmp(topic, "--man")) opt_print_man(stdout);
    else opt_print_help(stdout, argv[0]);
    exit(0);
  }
  if(!strcmp(w, "version")) { printf("TCPSER %s - %s\n", VERSION, EDITION); exit(0); }
  if(!strcmp(w, "check") || !strcmp(w, "doctor")) {
    g_doctor = !strcmp(w, "doctor");
    g_check_mode = 1;
    return 1;
  }
  usage_error(argv[0], "unknown command '%s' (commands: check, doctor, demo, help, version; or start with -d/-v/--config)", w);
}

/* Expand --config FILE (anywhere, repeatable) into the equivalent long options,
 * keeping everything else in order, so one parser validates both sources. */
static int expand_config(int argc, char **argv, char **out) {
  int n = 0;
  out[n++] = argv[0];
  for(int i = 1; i < argc; i++) {
    const char *file = NULL;
    if(!strcmp(argv[i], "--config") || !strcmp(argv[i], "-f")) {
      if(i + 1 >= argc) usage_error(argv[0], "--config expects a file name");
      file = argv[++i];
    } else if(!strncmp(argv[i], "--config=", 9)) file = argv[i] + 9;
    if(file) {
      if(file_count == ARGV_CAP) usage_error(argv[0], "too many config files");
      config_files[file_count++] = file;
      n = opt_load_config(file, out, n, ARGV_CAP, argv[0]);
      if(n < 0) exit(EXIT_USAGE);
      continue;
    }
    if(n >= ARGV_CAP - 1) usage_error(argv[0], "too many arguments");
    out[n++] = argv[i];
  }
  out[n] = NULL;
  return n;
}

/* Only check-only invocations discover a file. Never start a listener or
 * run hooks because a config happened to be present in the current directory. */
static const char *default_config(const char *prog) {
  const char *override = getenv("TCPSER_CONFIG");
  const char *files[] = { "./tcpser.conf", "/etc/tcpser/tcpser.conf",
                          "/usr/local/etc/tcpser/tcpser.conf", NULL };
  for(int i = 0; files[i]; i++) {
    const char *path = override && *override ? override : files[i];
    struct stat st;
    if(stat(path, &st) == 0) {
      if(!S_ISREG(st.st_mode)) usage_error(prog, "%s is not a regular config file", path);
      return path;
    }
    if(errno != ENOENT || path == override) usage_error(prog, "%s: %s", path, strerror(errno));
  }
  return NULL;
}

typedef struct {
  struct sockaddr_in address;
  char label[32];
} endpoint;

static void add_endpoint(const char *prog, endpoint *list, int *n,
                         const char *role, int index, const char *spec) {
  endpoint *e = &list[(*n)++];
  char ip[16];
  int port;
  if(sscanf(spec, "%15[0-9.]:%d", ip, &port) != 2 || inet_pton(AF_INET, ip, &e->address.sin_addr) != 1)
    usage_error(prog, "invalid %s endpoint", role);
  e->address.sin_family = AF_INET;
  e->address.sin_port = htons(port);
  snprintf(e->label, sizeof(e->label), "%s #%d", role, index);
  for(endpoint *other = list; other < e; other++) {
    struct sockaddr_in *a = &other->address, *b = &e->address;
    if(a->sin_port == b->sin_port && (!a->sin_addr.s_addr || !b->sin_addr.s_addr ||
                                      a->sin_addr.s_addr == b->sin_addr.s_addr))
      usage_error(prog, "port %d overlaps between %s and %s", port, other->label, e->label);
  }
}

/* Only doctor binds temporary sockets. No listen(), no serial opens and
 * no data sent. Startup still has to handle a port becoming busy later. */
static int doctor(endpoint *list, int count, modem_config *cfg, int lines) {
  int failed = 0;
  for(int i = 0; i < count; i++) {
    struct sockaddr_in *a = &list[i].address;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int ok = fd >= 0 && bind(fd, (struct sockaddr *)a, sizeof(*a)) == 0;
    int err = errno;
    if(fd >= 0) close(fd);
    printf("  %-12s %s:%d  %s\n", list[i].label, inet_ntoa(a->sin_addr),
           ntohs(a->sin_port), ok ? "available" : strerror(err));
    if(!ok) failed++;
  }
  for(int i = 0; i < lines; i++) {
    if(cfg[i].dce_data.is_ip232) continue;
    const char *path = cfg[i].dce_data.tty;
    struct stat st;
    const char *error = NULL;
    if(stat(path, &st) != 0 || access(path, R_OK | W_OK) != 0) error = strerror(errno);
    else if(!S_ISCHR(st.st_mode)) error = "not a character device";
    printf("  Serial #%d    %s  %s\n", i, path, error ? error : "read/write access");
    if(error) failed++;
  }
  printf("  Doctor: %d issue(s) found\n", failed);
  return failed ? 1 : 0;
}

int init(int argc,
         char **argv,
         modem_config cfg[],
         int max_modem,
         port_config ports[],
         int *port_count,
         char *all_busy,
         int all_busy_len,
         int *analyzer_mode
         ) {
  int i = 0;
  int j = 0;
  int opt = 0;
  int trace_flags = 0;
  char *tok;

  *port_count = 0;
  int dce_set = FALSE;
  int tty_set = FALSE;

  LOG_ENTER();
  mdm_init_config(&cfg[0]);
  cfg[0].idx = 0;
  cfg[0].dce_data.port_speed = 38400;
  cfg[0].line_speed = 38400;

  /* `tcpser check ...` / `help` / `version`, then --config expansion */
  {
    int skip = subcommand(argc, argv);
    if(skip) { argv[skip] = argv[0]; argv += skip; argc -= skip; }
  }
  char *defaults[] = { argv[0], "--config", NULL, NULL };
  if(argc == 1) {
    defaults[2] = (char *)default_config(argv[0]);
    if(!defaults[2]) {
      if(g_check_mode) usage_error(argv[0], "no default config found. Specify --config FILE or set TCPSER_CONFIG");
      fprintf(stdout, "  No default tcpser.conf found. Use --config FILE or set TCPSER_CONFIG.\n");
      print_help(argv[0]);
    }
    g_check_mode = 1;
    argc = 3;
    argv = defaults;
  }
  int requested_log_level = log_get_level();
  static char *xargv[ARGV_CAP + 1];
  argc = expand_config(argc, argv, xargv);
  argv = xargv;
  const char *password_vars[ARGV_CAP];
  int password_count = 0;

  while(opt>-1 && i < max_modem) {
    opt = getopt_long(argc, argv, opt_short_string(), opt_long_options(), NULL);
    switch(opt) {
      case ':':
        usage_error(argv[0], "%s requires an argument", optopt ? optname(optopt) : argv[optind - 1]);
        break;
      case LO_WEB_BIND: case LO_WEB_TOKEN: case LO_WEB_VIEW_TOKEN: case LO_NAME: case LO_IP232_BIND: case LO_WEB_HOST:
      case LO_BLOCKLIST: case LO_ALLOWLIST: case LO_PHOSPHOR: case LO_LISTEN_BIND:
        if((opt == LO_WEB_TOKEN || opt == LO_WEB_VIEW_TOKEN) && !optarg[0]) usage_error(argv[0], "%s cannot be empty", optname(opt));
        if(setenv(opt_by_id(opt)->env, optarg, 1) != 0)
          usage_error(argv[0], "cannot apply %s: %s", optname(opt), strerror(errno));
        break;
      case LO_RECEIVE_ONLY: case LO_ALLOW_DIAL:
        cfg[i].receive_only = opt == LO_RECEIVE_ONLY;
        break;
      case LO_WEB_SCREEN: case LO_NO_WEB_SCREEN:
        webserver_set_screen(opt == LO_WEB_SCREEN);
        break;
      case LO_NO_WEB_TRAFFIC:
        if(unsetenv("TCPSER_DASH_TRAFFIC") != 0)
          usage_error(argv[0], "cannot apply %s: %s", optname(opt), strerror(errno));
        break;
      case LO_WEB_TRAFFIC: case LO_ASCII:
        if(setenv(opt_by_id(opt)->env, "1", 1) != 0)
          usage_error(argv[0], "cannot apply %s: %s", optname(opt), strerror(errno));
        break;
      case LO_CONFIG:
        /* consumed by expand_config(); only reachable as "--config" with no file */
        usage_error(argv[0], "--config expects a file name");
        break;
      case 't':
        trace_flags = log_get_trace_flags();
        for(j = 0; optarg[j] != '\0'; j++) {
          switch(optarg[j]) {
            case 'm':
              trace_flags |= TRACE_MODEM_IN;
              break;
            case 'M':
              trace_flags |= TRACE_MODEM_OUT;
              break;
            case 's':
              trace_flags |= TRACE_SERIAL_IN;
              break;
            case 'S':
              trace_flags |= TRACE_SERIAL_OUT;
              break;
            case 'i':
              trace_flags |= TRACE_IP_IN;
              break;
            case 'I':
              trace_flags |= TRACE_IP_OUT;
              break;
            default:
              usage_error(argv[0], "-t: unknown trace flag '%c' (use m M s S i I)", optarg[j]);
          }
          log_set_trace_flags(trace_flags);
        }
        break;
      case 'a':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].local_answer, optarg, sizeof(cfg[i].local_answer));
        break;
      case 'A':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].remote_answer, optarg, sizeof(cfg[i].remote_answer));
        break;
      case 'c':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].local_connect, optarg, sizeof(cfg[i].local_connect));
        break;
      case 'C':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].remote_connect, optarg, sizeof(cfg[i].remote_connect));
        break;
      case 'B':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(all_busy, optarg, all_busy_len);
        break;
      case 'N':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].no_answer, optarg, sizeof(cfg[i].no_answer));
        break;
      case 'T':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].inactive, optarg, sizeof(cfg[i].inactive));
        break;
      case 'i':
        safe_strncpy(cfg[i].cur_line, optarg, sizeof(cfg[i].cur_line));
        cfg[i].cur_line_idx = strlen(cfg[i].cur_line);
        break;
      case 'P':
        opt_readable(argv[0], opt, optarg, TRUE);   /* file, or a directory for rotation */
        safe_strncpy(cfg[i].pre_connect_file, optarg, sizeof(cfg[i].pre_connect_file));
        break;
      case 'G':
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(cfg[i].access_granted_file, optarg, sizeof(cfg[i].access_granted_file));
        break;
      case 'E':
        /* Fail at startup, not at the first successful gate with an invisible
         * LOG_ERROR. -E takes a NAME inside TCPSER_SCRIPT_DIR, not a path. */
        if(strchr(optarg, '/'))
          usage_error(argv[0], "-E takes a script NAME inside %s, not a path ('%s')", TCPSER_SCRIPT_DIR, optarg);
        if(!validate_script_name(optarg))
          usage_error(argv[0], "-E '%s': use letters, digits, '-', '_' and '.' only", optarg);
        {
          char spath[600];
          snprintf(spath, sizeof(spath), "%s/%s", TCPSER_SCRIPT_DIR, optarg);
          if(access(spath, X_OK) != 0)
            usage_error(argv[0], "-E %s: %s is not an executable file (%s)", optarg, spath, strerror(errno));
        }
        safe_strncpy(cfg[i].on_gate_success_script, optarg, sizeof(cfg[i].on_gate_success_script));
        break;
      case 'x':
        cfg[i].gate_mode = 1; // esc
        break;
      case LO_NO_GATE:
        cfg[i].gate_mode = 0;
        cfg[i].gate_password[0] = 0;
        break;
      case 'k': {
        cfg[i].gate_mode = 2; // password
        /* "-k env:VARNAME" reads the password from environment variable VARNAME
         * so the secret never appears in the process table (ps). A literal
         * "-k password" still works for convenience but is visible in ps. */
        const char *password = optarg;
        if(strncmp(optarg, "env:", 4) == 0) {
          password = getenv(optarg + 4);
          password_vars[password_count++] = optarg + 4;
          if(!password || !password[0])
            usage_error(argv[0], "-k env:%s: that environment variable is unset or empty", optarg + 4);
        }
        if(!password[0] || strlen(password) >= sizeof(cfg[i].gate_password))
          usage_error(argv[0], "-k requires 1..%zu characters", sizeof(cfg[i].gate_password) - 1);
        for(const unsigned char *p = (const unsigned char *)password; *p; p++)
          if(*p < 0x20 || *p > 0x7e) usage_error(argv[0], "-k accepts only printable ASCII characters");
        safe_strncpy(cfg[i].gate_password, password, sizeof(cfg[i].gate_password));
        break;
      }
      case 'W':
        cfg[i].gate_timeout = opt_clamp(opt, opt_int(argv[0], opt, optarg), 1, 300);
        break;
      case 'F':
        cfg[i].gate_max_fails = opt_clamp(opt, opt_int(argv[0], opt, optarg), 1, 100);
        break;
      case 'w':
        cfg[i].watchdog_timeout = opt_clamp(opt, opt_int(argv[0], opt, optarg), 0, 600);
        break;
      case 'O':
        if(!optarg[0] || strlen(optarg) >= 256) usage_error(argv[0], "-O requires a path of 1..255 bytes");
        connlog_set_path(optarg);
        break;
      case LO_MAINTENANCE:
        maintenance_set(1);
        break;
      case LO_MAINTENANCE_FILE:
        if(strlen(optarg) >= sizeof(maintenance_file))
          usage_error(argv[0], "--maintenance-file path is too long");
        opt_readable(argv[0], opt, optarg, FALSE);
        safe_strncpy(maintenance_file, optarg, sizeof(maintenance_file));
        break;
      case LO_BUSY_HOLD:
        busy_hold_seconds = opt_clamp(opt, opt_int(argv[0], opt, optarg), 0, 60);
        break;
      case LO_ANSWER_TIMEOUT:
        cfg[i].incoming_answer_timeout = opt_clamp(opt, opt_int(argv[0], opt, optarg), 1, 120);
        break;
      case 'm':
        cfg[i].max_session_minutes = opt_clamp(opt, opt_int(argv[0], opt, optarg), 0, 7 * 24 * 60);
        break;
      case 'e':
        if(strlen(optarg) >= 512 || strpbrk(optarg, "\r\n"))
          usage_error(argv[0], "-e expects a single URL of at most 511 bytes");
        if(strncmp(optarg, "http://", 7) != 0 && strncmp(optarg, "https://", 8) != 0)
          usage_error(argv[0], "-e expects an http:// or https:// webhook URL");
        webhook_init(optarg);
        break;
      case 'Y':
        if(!optarg[0] || strlen(optarg) >= 512) usage_error(argv[0], "-Y requires a path of 1..511 bytes");
        dashboard_set_stats_path(optarg);
        break;
      case 'H':
        {
          int wport = opt_int(argv[0], opt, optarg);
          if(wport < 1 || wport > 65535)
            usage_error(argv[0], "-H %d: web dashboard port must be 1..65535", wport);
          webserver_init(wport);
        }
        break;
      case 'I':
        cfg[i].invert_dcd = TRUE;
        break;
      case 'b':
        /* -b speed=poke838val[,speed=poke838val...] : on-connect caller baud menu.
         * Each pair defines a selectable serial speed and the value CBase's
         * "POKE 838,<val>" needs to switch to it. Order = menu order. */
        {
          char list[256];
          safe_strncpy(list, optarg, sizeof(list));
          cfg[i].baud_menu_count = 0;
          char *pair = strtok(list, ",");
          while(pair && cfg[i].baud_menu_count < BAUD_MENU_MAX) {
            char *eq = strchr(pair, '=');
            if(eq) {
              *eq = 0;
              int sp = atoi(pair);
              int pv = atoi(eq + 1);
              if(sp > 0 && ser_get_bps_const(sp) >= 0) {
                cfg[i].baud_menu_speed[cfg[i].baud_menu_count] = sp;
                cfg[i].baud_menu_poke[cfg[i].baud_menu_count] = pv;
                cfg[i].baud_menu_count++;
              } else {
                fprintf(stderr, "Warning: -b ignoring unsupported speed '%s'\n", pair);
              }
            } else {
              fprintf(stderr, "Warning: -b entry '%s' is not speed=pokeval, ignoring\n", pair);
            }
            pair = strtok(NULL, ",");
          }
          /* Single-keypress menu tops out at 9 entries; warn if more were given. */
          if(pair != NULL) {
            fprintf(stderr, "Warning: -b supports at most %d speeds (single-key menu); ignoring the rest\n",
                    BAUD_MENU_MAX);
          }
          cfg[i].baud_menu_enabled = (cfg[i].baud_menu_count > 0);
        }
        break;
      case 'p':
        /* Parse -p port[:modem_list] */
        if(*port_count >= MAX_PORTS)
          usage_error(argv[0], "-p: at most %d listen ports are supported", MAX_PORTS);
        {
          port_config *pc = &ports[*port_count];
          char *colon = strchr(optarg, ':');
          int port_num;

          /* Parse port number */
          if(colon) *colon = 0;
          port_num = opt_int(argv[0], opt, optarg);
          if(port_num <= 0 || port_num > 65535)
            usage_error(argv[0], "-p %d: port must be 1..65535", port_num);

          pc->port = port_num;
          pc->socket = -1;
          pc->modem_count = 0;

          /* Parse modem list (if specified) */
          if(colon) {
            char *item = colon + 1;
            for(;;) {
              char *next = strchr(item, ',');
              if(next) *next = 0;
              if(pc->modem_count >= max_modem)
                usage_error(argv[0], "-p %d: too many modem indices", port_num);
              int idx = opt_int(argv[0], 'p', item);
              if(idx < 0) usage_error(argv[0], "-p %d: negative modem index", port_num);
              pc->modem_list[pc->modem_count++] = idx;
              if(!next) break;
              item = next + 1;
            }
          }
          (*port_count)++;
        }
        break;
      case 'n':
        {
          char *eq = strchr(optarg, '=');
          if(!eq || eq == optarg || eq[1] == 0)
            usage_error(argv[0], "-n expects NUMBER=host:port, got '%s'", optarg);
          tok = strtok(optarg, "=");
          if(pb_add(tok, strtok(NULL, "=")) != 0)
            usage_error(argv[0], "-n could not add phone book entry '%s' (book full?)", optarg);
        }
        break;
      case 'l':
        requested_log_level = opt_clamp(opt, opt_int(argv[0], opt, optarg), 0, LOG_TRACE);
        break;
      case 'L':
        if(!optarg[0] || strlen(optarg) >= 256) usage_error(argv[0], "-L requires a path of 1..255 bytes");
        log_set_filename_only(optarg);
        break;
      case 's':
        {
          int sp = opt_int(argv[0], opt, optarg);
          if(sp <= 0 || ser_get_bps_const(sp) < 0)
            usage_error(argv[0], "-s %d is not a supported serial speed (use e.g. 300, 1200, 2400, 9600, 19200, 38400, 57600, 115200)", sp);
          cfg[i].dce_data.port_speed = sp;
        }
        LOG(LOG_ALL, "Setting DTE speed to %d", cfg[i].dce_data.port_speed);
        if(dce_set == FALSE)
          cfg[i].line_speed = cfg[i].dce_data.port_speed;
        break;
      case '?':
        if(optopt) usage_error(argv[0], "unknown option -%c. Usage: %s -d DEVICE | -v PORT | --config FILE [options]", optopt, argv[0]);
        usage_error(argv[0], "unknown option %s. Usage: %s -d DEVICE | -v PORT | --config FILE [options]", argv[optind - 1], argv[0]);
        break;
      case 'h':
        print_help(argv[0]);
        break;
      case 'd':
      case 'v':
        if (tty_set) {
          if (++i < max_modem) {
            dce_set = FALSE;
            mdm_init_config(&cfg[i]);
            cfg[i].idx = i;
            cfg[i].dce_data.port_speed = cfg[i - 1].dce_data.port_speed;
            cfg[i].line_speed = cfg[i - 1].line_speed;
            cfg[i].dce_data.is_ip232 = FALSE;
            safe_strncpy(cfg[i].cur_line, cfg[i - 1].cur_line, sizeof(cfg[i].cur_line));
            cfg[i].cur_line_idx = cfg[i - 1].cur_line_idx;
            cfg[i].incoming_answer_timeout = cfg[i - 1].incoming_answer_timeout;
            safe_strncpy(cfg[i].local_connect, cfg[i - 1].local_connect, sizeof(cfg[i].local_connect));
            safe_strncpy(cfg[i].remote_connect, cfg[i - 1].remote_connect, sizeof(cfg[i].remote_connect));
            safe_strncpy(cfg[i].local_answer, cfg[i - 1].local_answer, sizeof(cfg[i].local_answer));
            safe_strncpy(cfg[i].remote_answer, cfg[i - 1].remote_answer, sizeof(cfg[i].remote_answer));
            safe_strncpy(cfg[i].no_answer, cfg[i - 1].no_answer, sizeof(cfg[i].no_answer));
            safe_strncpy(cfg[i].inactive, cfg[i - 1].inactive, sizeof(cfg[i].inactive));
            safe_strncpy(cfg[i].pre_connect_file, cfg[i - 1].pre_connect_file, sizeof(cfg[i].pre_connect_file));
            safe_strncpy(cfg[i].access_granted_file, cfg[i - 1].access_granted_file, sizeof(cfg[i].access_granted_file));
            safe_strncpy(cfg[i].on_gate_success_script, cfg[i - 1].on_gate_success_script, sizeof(cfg[i].on_gate_success_script));
            cfg[i].receive_only = cfg[i - 1].receive_only;
            cfg[i].gate_mode = cfg[i - 1].gate_mode;
            safe_strncpy(cfg[i].gate_password, cfg[i - 1].gate_password, sizeof(cfg[i].gate_password));
            cfg[i].gate_timeout = cfg[i - 1].gate_timeout;
            cfg[i].gate_max_fails = cfg[i - 1].gate_max_fails;
            cfg[i].watchdog_timeout = cfg[i - 1].watchdog_timeout;
            cfg[i].max_session_minutes = cfg[i - 1].max_session_minutes;
            cfg[i].baud_menu_enabled = cfg[i - 1].baud_menu_enabled;
            cfg[i].baud_menu_count = cfg[i - 1].baud_menu_count;
            for(j = 0; j < cfg[i - 1].baud_menu_count; j++) {
              cfg[i].baud_menu_speed[j] = cfg[i - 1].baud_menu_speed[j];
              cfg[i].baud_menu_poke[j] = cfg[i - 1].baud_menu_poke[j];
            }
          } else {
            /* Used to warn (invisibly at the default log level) and then stop
             * parsing, silently dropping every later option: gate, ports, web. */
            usage_error(argv[0], "too many lines: at most %d -d/-v lines are supported", max_modem);
          }
        }
        if(!optarg[0] || strlen(optarg) >= sizeof(cfg[i].dce_data.tty))
          usage_error(argv[0], "%s: empty or too long", optname(opt));
        safe_strncpy(cfg[i].dce_data.tty, optarg, sizeof(cfg[i].dce_data.tty));
        LOG(LOG_ALL, "Setting TTY to %s", optarg);
        cfg[i].dce_data.is_ip232 = ('v' == opt);
        tty_set = TRUE;
        break;
      case 'S':
        cfg[i].line_speed = opt_int(argv[0], opt, optarg);
        if(cfg[i].line_speed <= 0)
          usage_error(argv[0], "-S expects a positive speed to report in CONNECT");
        dce_set = TRUE;
        break;
      case 'D':
        cfg[i].direct_conn = TRUE;
        safe_strncpy(cfg[i].direct_conn_num, optarg, sizeof(cfg[i].direct_conn_num));
        break;
      case 'Z':
        if(analyzer_mode) *analyzer_mode = TRUE;
        break;
      case 'M':
        trace_flags = log_get_trace_flags();
        trace_flags |= TRACE_MONITOR;
        log_set_trace_flags(trace_flags);
        break;
      case 'V':
        printf("TCPSER %s - %s\n", VERSION, EDITION);
        printf("Original by Jim Brain (tcpser@jbrain.com)\n");
        printf("Modded/Improved by David Jacoby, david@unbreached.se\n");
        exit(0);
        break;
    }
  }

  if (tty_set) {
    if (i < max_modem)
      i++;
  } else {
    /* Arguments were given but none selected a serial device. Give a precise,
     * friendly error pointing at the fix — not a giant help dump after a FATAL. */
    fprintf(stderr,
      "\n  tcpser: no serial device specified.\n"
      "  Give -d <device> for a real serial port (e.g. -d /dev/ttyUSB0)\n"
      "  or   -v <port>   for ip232 over TCP.\n"
      "  Run '%s -h' for the full option list.\n\n", argv[0]);
    exit(EXIT_USAGE);
  }

  LOG(LOG_DEBUG, "Read configuration for %i serial port(s)", i);

  if(optind < argc) usage_error(argv[0], "unexpected positional argument after options");
  for(j = 0; j < i; j++) {
    if(cfg[j].receive_only && cfg[j].direct_conn && cfg[j].direct_conn_num[0] && cfg[j].direct_conn_num[0] != ':')
      usage_error(argv[0], "line %d: --receive-only conflicts with outbound --direct", j);
    if(cfg[j].dce_data.is_ip232) resolve_ip232(argv[0], &cfg[j].dce_data);
  }
  if(analyzer_mode && *analyzer_mode && cfg[0].dce_data.is_ip232)
    usage_error(argv[0], "-Z requires a serial device (-d)");

  const char *listen_addr = getenv("TCPSER_LISTEN_BIND");
  listen_addr = bind_address(argv[0], LO_LISTEN_BIND, listen_addr ? listen_addr : "0.0.0.0");
  if(*port_count == 0) {
    ports[0] = (port_config){ .port = 6400, .socket = -1 };
    *port_count = 1;
  }
  for(j = 0; j < *port_count; j++) {
    port_config *pc = &ports[j];
    snprintf(pc->addr, sizeof(pc->addr), "%s:%d", listen_addr, pc->port);
    snprintf(pc->name, sizeof(pc->name), "port%d", pc->port);
    for(int k = 0; k < j; k++)
      if(ports[k].port == pc->port) usage_error(argv[0], "duplicate listen port %d", pc->port);
    /* Only an omitted list means "all modems". A typo must never widen it. */
    if(pc->modem_count == 0) {
      pc->modem_count = i;
      for(int k = 0; k < i; k++) pc->modem_list[k] = k;
    }
    for(int k = 0; k < pc->modem_count; k++) {
      if(pc->modem_list[k] >= i)
        usage_error(argv[0], "-p %d: modem %d does not exist (valid range 0..%d)", pc->port, pc->modem_list[k], i - 1);
      modem_config *line = &cfg[pc->modem_list[k]];
      if(!line->listen_count || line->listen_ports[line->listen_count - 1] != pc->port)
        line->listen_ports[line->listen_count++] = pc->port;
    }
  }

  /* The list reader accepts absolute paths. Reject bad overrides here
   * instead of silently using the working directory's lists. */
  const int file_opts[] = { LO_BLOCKLIST, LO_ALLOWLIST };
  for(int n = 0; n < 2; n++) {
    const opt_desc *o = opt_by_id(file_opts[n]);
    const char *path = getenv(o->env);
    char resolved[MAX_SAFE_PATH];
    if(!path) continue;
    if(validate_file_path(path, resolved, sizeof(resolved)) != 0)
      usage_error(argv[0], "--%s requires a valid absolute file path", o->name);
    struct stat st;
    if(stat(resolved, &st) == 0 || errno != ENOENT) opt_readable(argv[0], o->id, resolved, FALSE);
  }

  /* TCPSER_DASH_* may have been set by --web-bind etc. after -H */
  if(webserver_screen_enabled() && !webserver_get_port()) usage_error(argv[0], "--web-screen requires --web PORT");
  if(webserver_get_port() > 0) webserver_read_env();

  /* Workers inherit the process environment. Remove credentials only
   * after every line has had a chance to reference the same variable. */
  unsetenv("TCPSER_DASH_TOKEN");
  unsetenv("TCPSER_DASH_VIEW_TOKEN");
  for(int n = 0; n < password_count; n++) unsetenv(password_vars[n]);

  /* One validation path for check, doctor and launch. Only the effective
   * files are checked, so a later override cannot leave stray output behind. */
  const char *logfile = log_get_filename(), *csv = connlog_get_path(), *stats = dashboard_get_stats_path();
  if(logfile) opt_writable(argv[0], 'L', logfile);
  if(csv) opt_writable(argv[0], 'O', csv);
  if(stats) opt_writable(argv[0], 'Y', stats);
  if((logfile && csv && !strcmp(logfile, csv)) || (logfile && stats && !strcmp(logfile, stats)) ||
     (csv && stats && !strcmp(csv, stats)))
    usage_error(argv[0], "log, connection log and stats need separate files");

  endpoint endpoints[MAX_PORTS + DASH_MAX_LINES + 1] = {0};
  int count = 0;
  if(!analyzer_mode || !*analyzer_mode) {
    for(j = 0; j < *port_count; j++) add_endpoint(argv[0], endpoints, &count, "caller", j, ports[j].addr);
    for(j = 0; j < i; j++) if(cfg[j].dce_data.is_ip232)
      add_endpoint(argv[0], endpoints, &count, "ip232", j, cfg[j].dce_data.tty);
    if(webserver_get_port()) {
      char web[32];
      snprintf(web, sizeof(web), "%s:%d", webserver_get_bind(), webserver_get_port());
      add_endpoint(argv[0], endpoints, &count, "web", 0, web);
    }
  }

  log_set_level(requested_log_level);
  print_config_summary(g_check_mode ? stdout : stderr, cfg, i, ports, *port_count);
  if(g_check_mode) exit(g_doctor ? doctor(endpoints, count, cfg, i) : 0);
  if(logfile) {
    FILE *lf = log_open(logfile);
    if(!lf) usage_error(argv[0], "-L could not open log file %s: %s", logfile, strerror(errno));
    log_set_file(lf);
  }
  if(csv && connlog_init() != 0)
    usage_error(argv[0], "-O cannot open connection log %s: %s", csv, strerror(errno));

  LOG_EXIT();
  return i;
}
