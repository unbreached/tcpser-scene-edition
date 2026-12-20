#include <unistd.h>
#include <stdlib.h>       // for atoi
#include <stdio.h>
#include <string.h>

#include "getcmd.h"
#include "debug.h"
#include "modem_core.h"
#include "util.h"
#include "version.h"
#include "connlog.h"
#include "dashboard.h"
#include "webserver.h"
#include "bridge.h"
#include "ip.h"
#include "phone_book.h"
#include <ctype.h>
#include <pthread.h>

char* mdm_responses[MDM_RESP_END_OF_LIST];

void mdm_init(void) {
  mdm_responses[MDM_RESP_OK] =             "OK";
  mdm_responses[MDM_RESP_RING] =           "RING";
  mdm_responses[MDM_RESP_ERROR] =          "ERROR";
  mdm_responses[MDM_RESP_CONNECT] =        "CONNECT";
  mdm_responses[MDM_RESP_NO_CARRIER] =     "NO CARRIER";
  mdm_responses[MDM_RESP_CONNECT_1200] =   "CONNECT 1200";
  mdm_responses[MDM_RESP_NO_DIALTONE] =    "NO DIALTONE";
  mdm_responses[MDM_RESP_BUSY] =           "BUSY";
  mdm_responses[MDM_RESP_NO_ANSWER] =      "NO ANSWER";
  mdm_responses[MDM_RESP_CONNECT_0600] =   "CONNECT 0600";
  mdm_responses[MDM_RESP_CONNECT_2400] =   "CONNECT 2400";
  mdm_responses[MDM_RESP_CONNECT_4800] =   "CONNECT 4800";
  mdm_responses[MDM_RESP_CONNECT_9600] =   "CONNECT 9600";
  mdm_responses[MDM_RESP_CONNECT_7200] =   "CONNECT 7200";
  mdm_responses[MDM_RESP_CONNECT_12000] =  "CONNECT 12000";
  mdm_responses[MDM_RESP_CONNECT_14400] =  "CONNECT 14400";
  mdm_responses[MDM_RESP_CONNECT_19200] =  "CONNECT 19200";
  mdm_responses[MDM_RESP_CONNECT_38400] =  "CONNECT 38400";
  mdm_responses[MDM_RESP_CONNECT_57600] =  "CONNECT 57600";
  mdm_responses[MDM_RESP_CONNECT_115200] = "CONNECT 115200";
  mdm_responses[MDM_RESP_CONNECT_230400]=  "CONNECT 230400";
}

modem_response get_connect_response(int speed, int level) {
  if(level == 0) {
    return MDM_RESP_CONNECT;
  }
  switch (speed) {
    case 230400:
      return MDM_RESP_CONNECT_230400;
    case 115200:
      return MDM_RESP_CONNECT_115200;
    case 57600:
      return MDM_RESP_CONNECT_57600;
    case 38400:
      return MDM_RESP_CONNECT_38400;
    case 19200:
      return MDM_RESP_CONNECT_19200;
    case 9600:
      return MDM_RESP_CONNECT_9600;
    case 4800:
      return MDM_RESP_CONNECT_4800;
    case 2400:
      return MDM_RESP_CONNECT_2400;
    case 1200:
      return MDM_RESP_CONNECT_1200;
    case 600:
      return MDM_RESP_CONNECT_0600;
  }
  return MDM_RESP_CONNECT;
}

void mdm_init_config(modem_config *cfg) {
  int i = 0;
  cfg->local_connect[0] = 0;
  cfg->remote_connect[0] = 0;
  cfg->local_answer[0] = 0;
  cfg->remote_answer[0] = 0;
  cfg->no_answer[0] = 0;
  cfg->inactive[0] = 0;
  cfg->receive_only = FALSE;
  cfg->direct_conn = FALSE;
  cfg->direct_conn_num[0] = 0;
  cfg->gate_pending = FALSE;
  cfg->gate_abort = FALSE;
  cfg->gate_baud = -1;
  cfg->dial_pending = FALSE;
  cfg->dial_gen = 0;
  cfg->dial_fd = -1;
  pthread_mutex_init(&cfg->dial_lock, NULL);
  cfg->dtr_recheck_at = 0;
  cfg->last_peer[0] = 0;

  cfg->send_responses = TRUE;
  cfg->connect_response = 0;
  cfg->response_code_level = 4;
  cfg->text_responses = TRUE;
  cfg->is_echo = TRUE;
  cfg->is_cmd_mode = TRUE;
  cfg->conn_type = MDM_CONN_NONE;
  cfg->is_off_hook = FALSE;
  cfg->is_ringing = FALSE;
  cfg->cur_line_idx = 0;
  cfg->rings = 0;

  // Incoming-call answer timeout (for gated incoming TCP callers)
  cfg->incoming_waiting_answer = FALSE;
  cfg->incoming_answer_deadline = 0;
  cfg->incoming_answer_timeout = 10;

  // BBS watchdog (default 120s = 2 minutes)
  cfg->watchdog_timeout = 120;

  // Max session time (default 0 = unlimited)
  cfg->max_session_minutes = 0;

  // On-connect caller baud menu (-b) disabled by default
  cfg->baud_menu_enabled = FALSE;
  cfg->baud_menu_count = 0;

  for(i = 0; i < (int)(sizeof(cfg->s) / sizeof(cfg->s[0])); i++) {
    cfg->s[i] = 0;
  }
  cfg->s[S_REG_BREAK] = 43;
  cfg->s[S_REG_CR] = 13;
  cfg->s[S_REG_LF] = 10;
  cfg->s[S_REG_BS] = 8;
  cfg->s[S_REG_BLIND_WAIT] = 2;
  cfg->s[S_REG_CARRIER_WAIT] = 50;
  cfg->s[S_REG_COMMA_PAUSE] = 2;
  cfg->s[S_REG_CARRIER_TIME] = 6;
  cfg->s[S_REG_CARRIER_LOSS] = 14;
  cfg->s[S_REG_DTMF_TIME] = 95;
  cfg->s[S_REG_GUARD_TIME] = 50;

  cfg->crlf[0] = cfg->s[S_REG_CR];
  cfg->crlf[1] = cfg->s[S_REG_LF];
  cfg->crlf[2] = 0;

  cfg->dial_type = 0;
  cfg->last_dial_type = 0;
  cfg->disconnect_delay = 0;
  cfg->dtr_mode = 2; // default: hang up on DTR drop (classic Hayes &D2)

  cfg->pre_break_delay = FALSE;
  cfg->break_len = 0;

  cfg->memory_dial = FALSE;
  cfg->dsr_active = FALSE;
  cfg->force_dsr = TRUE;
  cfg->force_dcd = FALSE;
  cfg->first_ch = 0;
  cfg->is_cmd_started = FALSE;
  cfg->allow_transmit = TRUE;
  cfg->invert_dsr = FALSE;
  cfg->invert_dcd = FALSE;

  // Pre-connect banner / bot gate defaults
  cfg->pre_connect_file[0] = 0;
  cfg->access_granted_file[0] = 0;
  cfg->on_gate_success_script[0] = 0;
  cfg->gate_mode = 0;          // off
  cfg->gate_password[0] = 0;
  cfg->gate_timeout = 20;      // seconds
  cfg->gate_max_fails = 3;     // permanent block after N failures

  dce_init_config(&cfg->dce_data);
  line_init_config(&cfg->line_data);
}

int get_new_cts_state(modem_config *cfg, int up) {
  return DCE_CL_CTS;
}

int get_new_dsr_state(modem_config *cfg, int up) {
  if(cfg->force_dsr || up) {
    return (cfg->invert_dsr ? 0 : DCE_CL_DSR);
  }
  return (cfg->invert_dsr ? DCE_CL_DSR : 0);
}

int get_new_dcd_state(modem_config *cfg, int up) {
  if(cfg->force_dcd || up) {
    return (cfg->invert_dcd ? 0 : DCE_CL_DCD);
  }
  return (cfg->invert_dcd ? DCE_CL_DCD : 0);
}

int mdm_set_control_lines(modem_config *cfg) {
  int state = 0;
  int up = (cfg->conn_type == MDM_CONN_NONE ? FALSE : TRUE);

  state |= get_new_cts_state(cfg, up);
  state |= get_new_dsr_state(cfg, up);
  state |= get_new_dcd_state(cfg, up);

  LOG(LOG_INFO, 
      "Control Lines: DSR:%d DCD:%d CTS:%d",
      ((state & DCE_CL_DSR) != 0 ? 1 : 0),
      ((state & DCE_CL_DCD) != 0 ? 1 : 0),
      ((state & DCE_CL_CTS) != 0 ? 1 : 0)
     );

  dashboard_line_dcd(cfg->idx, (state & DCE_CL_DCD) != 0);
  dce_set_control_lines(&cfg->dce_data, state);
  return 0;
}

void mdm_write_char(modem_config *cfg, unsigned char data) {
  unsigned char str[1];

  str[0] = data;
  mdm_write(cfg, str, 1);
}

/* Returns bytes written, or -1. A short count means the serial port did not
 * drain within the write timeout (see serial.c write_all) and the tail was
 * dropped; callers that care should log/count it. */
int mdm_write(modem_config *cfg, unsigned char data[], int len) {
  if(cfg->allow_transmit == TRUE) {
    return dce_write(&cfg->dce_data, data, len);
  }
  return len;
}

/* Snapshot the current settings as the operator profile (call once the -i init
 * string and command-line flags have been applied). */
void mdm_save_profile(modem_config *cfg) {
  mdm_profile *p = &cfg->profile;
  p->send_responses = cfg->send_responses;
  p->connect_response = cfg->connect_response;
  p->response_code_level = cfg->response_code_level;
  p->text_responses = cfg->text_responses;
  p->is_echo = cfg->is_echo;
  p->dtr_mode = cfg->dtr_mode;
  p->force_dsr = cfg->force_dsr;
  p->force_dcd = cfg->force_dcd;
  p->invert_dsr = cfg->invert_dsr;
  p->invert_dcd = cfg->invert_dcd;
  p->flow_control = cfg->dce_data.flow_control;
  for(int i = 0; i < (int)(sizeof(p->s) / sizeof(p->s[0])); i++) p->s[i] = cfg->s[i];
  p->valid = TRUE;
  LOG(LOG_DEBUG, "Operator profile saved (invert_dcd=%d force_dcd=%d force_dsr=%d flow=%d dtr_mode=%d)",
      p->invert_dcd, p->force_dcd, p->force_dsr, p->flow_control, p->dtr_mode);
}

static void mdm_factory_s_regs(_Atomic int *s) {
  for(int r = 0; r < 100; r++) s[r] = 0;
  s[S_REG_BREAK] = 43;
  s[S_REG_CR] = 13;
  s[S_REG_LF] = 10;
  s[S_REG_BS] = 8;
  s[S_REG_BLIND_WAIT] = 2;
  s[S_REG_CARRIER_WAIT] = 50;
  s[S_REG_COMMA_PAUSE] = 2;
  s[S_REG_CARRIER_TIME] = 6;
  s[S_REG_CARRIER_LOSS] = 14;
  s[S_REG_DTMF_TIME] = 95;
  s[S_REG_GUARD_TIME] = 50;
}

/* ATZ / AT&F / dashboard reset: restore the operator profile if one was saved,
 * else compiled-in factory defaults. Single implementation — this used to be
 * four divergent copies (mdm_init_config, ATZ, &F, dashboard MSG_RESET). */
void mdm_reset_profile(modem_config *cfg) {
  mdm_profile *p = &cfg->profile;
  if(p->valid) {
    cfg->send_responses = p->send_responses;
    cfg->connect_response = p->connect_response;
    cfg->response_code_level = p->response_code_level;
    cfg->text_responses = p->text_responses;
    cfg->is_echo = p->is_echo;
    cfg->dtr_mode = p->dtr_mode;
    cfg->force_dsr = p->force_dsr;
    cfg->force_dcd = p->force_dcd;
    cfg->invert_dsr = p->invert_dsr;
    cfg->invert_dcd = p->invert_dcd;
    for(int i = 0; i < (int)(sizeof(p->s) / sizeof(p->s[0])); i++) cfg->s[i] = p->s[i];
    dce_set_flow_control(&cfg->dce_data, p->flow_control);
  } else {
    cfg->send_responses = TRUE;
    cfg->connect_response = 0;
    cfg->response_code_level = 4;
    cfg->text_responses = TRUE;
    cfg->is_echo = TRUE;
    cfg->dtr_mode = 2;
    cfg->force_dcd = FALSE;
    cfg->force_dsr = TRUE;
    cfg->invert_dsr = FALSE;
    cfg->invert_dcd = FALSE;
    mdm_factory_s_regs(cfg->s);
    dce_set_flow_control(&cfg->dce_data, 0);
  }
  cfg->crlf[0] = cfg->s[S_REG_CR];
  cfg->crlf[1] = cfg->s[S_REG_LF];
  cfg->crlf[2] = 0;
  mdm_set_control_lines(cfg);
}

void mdm_send_response(int msg, modem_config *cfg) {
  unsigned char buf[80];
  int n = 0;

  LOG(LOG_DEBUG, "Sending %s response to modem", mdm_responses[msg]);
  if(cfg->send_responses == TRUE) {
    if(cfg->text_responses == TRUE) {
      /* V1 (verbose): <CR><LF><text><CR><LF> — assembled into one write so a
       * response (and every RING) costs a single serial write, not three. */
      LOG(LOG_ALL, "Sending text response");
      const char *txt = mdm_responses[msg];
      size_t tl = strlen(txt);
      if(tl > sizeof(buf) - 4) tl = sizeof(buf) - 4;
      buf[n++] = (unsigned char)cfg->crlf[0];
      buf[n++] = (unsigned char)cfg->crlf[1];
      memcpy(buf + n, txt, tl); n += (int)tl;
      buf[n++] = (unsigned char)cfg->crlf[0];
      buf[n++] = (unsigned char)cfg->crlf[1];
    } else {
      /* V0 (numeric): <number><CR> — no LF, no leading CR+LF */
      LOG(LOG_ALL, "Sending numeric response");
      char msgID[17];
      int m = snprintf(msgID, sizeof(msgID), "%d", msg);
      if(m < 0) m = 0;
      if(m > (int)sizeof(buf) - 1) m = (int)sizeof(buf) - 1;
      memcpy(buf, msgID, (size_t)m); n = m;
      buf[n++] = (unsigned char)cfg->s[S_REG_CR];
    }
    mdm_write(cfg, buf, n);
  }
}

int mdm_print_speed(modem_config *cfg) {
  int speed;

  switch(cfg->connect_response) {
    case 2:
      speed = cfg->dce_data.port_speed;
      break;
    default:
      speed = cfg->line_speed;
      break;

  }
  mdm_send_response(get_connect_response(speed, cfg->response_code_level), cfg);
  return 0;
}

void off_hook(modem_config *cfg) {
  LOG(LOG_INFO, "taking modem off hook");
  cfg->is_off_hook = TRUE;
  line_off_hook(&cfg->line_data);
}

/* Shared by ATA, S0 auto-answer, ATH1, ATD and direct connections. */
void mdm_carrier_up(modem_config *cfg, int direction) {
  cfg->conn_type = direction;
  cfg->conn_established = mono_now();
  snprintf(cfg->last_peer, sizeof(cfg->last_peer), "%s", cfg->line_data.peer_ip);
  dashboard_line_phase(cfg->idx, DASH_CONNECTED, direction == MDM_CONN_OUTGOING ? "dial connected" : "answered");
  connlog_event(cfg->last_peer, CONNLOG_CONNECTED);
}

int mdm_off_hook(modem_config *cfg) {
  off_hook(cfg);
  if(cfg->is_ringing == TRUE) {
    mdm_carrier_up(cfg, MDM_CONN_INCOMING);
    cfg->is_ringing = FALSE;
  }
  if(cfg->conn_type == MDM_CONN_INCOMING) {
    mdm_set_control_lines(cfg);
  }
  return 0;
}

int mdm_answer(modem_config *cfg) {
  if(cfg->is_ringing == TRUE) {
    cfg->is_ringing = FALSE;
    mdm_carrier_up(cfg, MDM_CONN_INCOMING);
    off_hook(cfg);
    cfg->is_cmd_mode = FALSE;
    mdm_set_control_lines(cfg);
    mdm_print_speed(cfg);
  } else if(cfg->conn_type != MDM_CONN_NONE) {
    // we are connected, just go off hook.
    off_hook(cfg);
    cfg->is_cmd_mode = FALSE;
    mdm_set_control_lines(cfg);
  } else {
    mdm_send_response(MDM_RESP_NO_CARRIER, cfg);
    usleep(cfg->disconnect_delay * 1000);
    //mdm_disconnect(cfg, FALSE);
  }
  return 0;
}

/* ---- outgoing calls -------------------------------------------------------
 * ATD starts a dial thread and returns at once, so the line's thread keeps
 * serving the C64 (a keypress aborts the call, like on a real modem), DTR and
 * the dashboards. The old code ran DNS and a blocking connect() right here:
 * an unreachable host froze the line for the OS timeout, S7 was ignored, and
 * a failed call left the modem off-hook so every caller got BUSY. */
typedef struct { modem_config *cfg; unsigned gen; char number[256]; int s7; int s8; } dial_job;

static int dial_aborted(void *arg) {
  dial_job *j = (dial_job *)arg;
  return j->cfg->dial_gen != j->gen;
}

/* "555-1212" or "(555) 1212" are phone numbers: punctuation is not dialled.
 * A host name keeps its hyphens ("my-bbs.example.com:6400"). */
static void dial_clean(const char *in, char *out, size_t outsz) {
  int numeric = TRUE;
  size_t o = 0;
  for(const char *p = in; *p; p++)
    if(!isdigit((unsigned char)*p) && !strchr(" -(),*#", *p)) { numeric = FALSE; break; }
  for(const char *p = in; *p && o < outsz - 1; p++) {
    if(*p == ',' || *p == ' ') continue;
    if(numeric && (*p == '-' || *p == '(' || *p == ')')) continue;
    out[o++] = *p;
  }
  out[o] = 0;
}

static void *dial_thread(void *arg) {
  dial_job *j = (dial_job *)arg;
  modem_config *cfg = j->cfg;
  char raw[256], number[256], address[PH_ENTRY_SIZE];
  int why = IP_ERR_OTHER;
  int fd = -1;
  int pauses = 0;

  /* commas pause S8 seconds each, in slices so a cancelled call stops waiting */
  for(const char *p = j->number; *p; p++) if(*p == ',') pauses++;
  for(int ms = pauses * j->s8 * 1000; ms > 0 && !dial_aborted(j); ms -= 100) usleep(100000);

  if(!dial_aborted(j)) {
    /* the phone book is searched with the number as typed first, then cleaned */
    size_t o = 0;
    for(const char *p = j->number; *p && o < sizeof(raw) - 1; p++) if(*p != ',') raw[o++] = *p;
    raw[o] = 0;
    pb_search(raw, address);
    if(strcmp(address, raw) == 0) {
      dial_clean(j->number, number, sizeof(number));
      pb_search(number, address);
    }
    LOG(LOG_INFO, "Dialling %s", address);
    fd = ip_connect_ex(address, j->s7, dial_aborted, j, &why);
  } else why = IP_ERR_ABORTED;

  pthread_mutex_lock(&cfg->dial_lock);
  if(cfg->dial_gen == j->gen && cfg->dial_pending) {
    cfg->dial_fd = fd;
    cfg->dial_why = why;
    writePipe(cfg->cp[0][1], MSG_DIAL_DONE);
  } else if(fd >= 0) {
    close(fd);      /* cancelled while we were connecting */
  }
  pthread_mutex_unlock(&cfg->dial_lock);
  free(j);
  return NULL;
}

/* Cancel an outgoing call that is still being set up. */
void mdm_dial_abort(modem_config *cfg) {
  pthread_mutex_lock(&cfg->dial_lock);
  if(cfg->dial_pending) {
    cfg->dial_pending = FALSE;
    cfg->dial_gen++;
    if(cfg->dial_fd >= 0) { close(cfg->dial_fd); cfg->dial_fd = -1; }
  }
  pthread_mutex_unlock(&cfg->dial_lock);
}

/* The dial thread reported (MSG_DIAL_DONE): finish the call on the line's thread. */
void mdm_dial_done(modem_config *cfg) {
  int fd, why;

  pthread_mutex_lock(&cfg->dial_lock);
  if(!cfg->dial_pending) { pthread_mutex_unlock(&cfg->dial_lock); return; }
  cfg->dial_pending = FALSE;
  cfg->dial_gen++;
  fd = cfg->dial_fd;
  why = cfg->dial_why;
  cfg->dial_fd = -1;
  pthread_mutex_unlock(&cfg->dial_lock);

  if(fd >= 0) {
    line_attach(&cfg->line_data, fd);
    mdm_carrier_up(cfg, MDM_CONN_OUTGOING);
    mdm_set_control_lines(cfg);
    mdm_print_speed(cfg);
    return;
  }
  dashboard_line_phase(cfg->idx, DASH_IDLE, why == IP_ERR_TIMEOUT ? "dial timeout" :
                       why == IP_ERR_REFUSED ? "dial refused" : "dial failed");
  /* No connection: back on-hook in command mode, so the next caller rings
   * and the next command is not swallowed. X3 and up report why. */
  cfg->is_off_hook = FALSE;
  cfg->is_cmd_mode = TRUE;
  if(cfg->response_code_level >= 3 && why == IP_ERR_REFUSED) mdm_send_response(MDM_RESP_BUSY, cfg);
  else if(cfg->response_code_level >= 3 && why == IP_ERR_TIMEOUT) mdm_send_response(MDM_RESP_NO_ANSWER, cfg);
  else mdm_send_response(MDM_RESP_NO_CARRIER, cfg);
  usleep(cfg->disconnect_delay * 1000);
}

int mdm_connect(modem_config *cfg) {
  if(cfg->conn_type != MDM_CONN_NONE) {
    /* already online (ATD from online command mode): same as ATO */
    off_hook(cfg);
    cfg->is_cmd_mode = FALSE;
    return 0;
  }
  if(cfg->line_data.is_connected == TRUE) {
    /* An incoming caller holds the line (ringing, or still in the gate).
     * Dialling used to overwrite that caller's socket, leaking it and
     * leaving the caller connected to nothing. */
    LOG(LOG_INFO, "ATD refused: an incoming call is pending on this line");
    mdm_send_response(MDM_RESP_BUSY, cfg);
    return 0;
  }
  mdm_dial_abort(cfg);
  dial_job *j = (dial_job *)calloc(1, sizeof(*j));
  if(!j) { mdm_send_response(MDM_RESP_ERROR, cfg); return 0; }
  off_hook(cfg);
  cfg->is_cmd_mode = FALSE;
  pthread_mutex_lock(&cfg->dial_lock);
  cfg->dial_gen++;
  cfg->dial_fd = -1;
  cfg->dial_pending = TRUE;
  j->cfg = cfg;
  j->gen = cfg->dial_gen;
  pthread_mutex_unlock(&cfg->dial_lock);
  snprintf(j->number, sizeof(j->number), "%s", cfg->dialno);
  j->s7 = cfg->s[S_REG_CARRIER_WAIT] > 0 ? cfg->s[S_REG_CARRIER_WAIT] : 50;
  j->s8 = cfg->s[S_REG_COMMA_PAUSE];
  dashboard_line_phase(cfg->idx, DASH_DIALING, "outbound dial");
  spawn_thread((void *)dial_thread, (void *)j, "DIAL");
  return 0;
}

int mdm_listen(modem_config *cfg) {
  return line_listen(&cfg->line_data);
}

/* Send a screen file to the C64 side (-c / -a). */
int mdm_write_file(modem_config *cfg, const char *path) {
  unsigned char buf[256];
  size_t n;
  FILE *f = fopen(path, "rb");
  if(!f) { LOG(LOG_WARN, "Could not open file %s to send", path); return -1; }
  while((n = fread(buf, 1, sizeof(buf), f)) > 0) mdm_write(cfg, buf, (int)n);
  fclose(f);
  return 0;
}

int mdm_disconnect(modem_config* cfg, unsigned char force, const char *reason) {
  return mdm_hangup(cfg, force, FALSE, reason);
}

/* Hang up. Result codes follow Hayes: a call that was up ends with one
 * NO CARRIER, unless an AT command asked for the hangup (quiet), in which
 * case that command's OK is the only result. Hanging up an idle line says
 * nothing: the old code sent an extra OK here, so idle ATH answered OK twice
 * and a late "peer closed" event produced a stray OK after NO CARRIER. */
int mdm_hangup(modem_config* cfg, unsigned char force, int quiet, const char *reason) {
  int type;

  LOG_ENTER();
  LOG(LOG_INFO, "Disconnecting modem");
  if(cfg->dial_pending) dashboard_line_phase(cfg->idx, DASH_IDLE, "dial cancelled");
  mdm_dial_abort(cfg);
  cfg->is_cmd_mode = TRUE;
  cfg->is_off_hook = FALSE;
  cfg->break_len = 0;
  cfg->pre_break_delay = FALSE;
  cfg->dtr_recheck_at = 0;
  if(cfg->direct_conn && !force) {
    LOG(LOG_INFO, "Direct connection active, maintaining link");
    cfg->is_ringing = FALSE;
  } else if(cfg->gate_pending) {
    /* A caller is still in the pre-connect gate; the gate thread owns that
     * socket. The BBS hanging up its idle modem (ATH in an init string) must
     * not throw the caller out; an operator hangup cancels the gate. */
    if(force) {
      cfg->gate_abort = TRUE;
      line_abort(&cfg->line_data);
    }
  } else {
    /* Notify dashboard of disconnect (only if actually connected) */
    if(cfg->conn_type != MDM_CONN_NONE) {
      /* Log session end with duration and byte counts (the counts were
       * always written as 0) */
      long bin = 0, bout = 0;
      dashboard_line_bytes(cfg->idx, &bin, &bout);
      dashboard_line_closed(cfg->idx, reason);
      if(cfg->conn_established > 0) {
        int dur = (int)(mono_now() - cfg->conn_established);
        connlog_session_end(cfg->last_peer, dur, bin, bout);
      }
    } else if(cfg->line_data.is_connected == TRUE) {
      /* a caller was ringing and never got answered */
      dashboard_line_phase(cfg->idx, DASH_IDLE, "unanswered");
      connlog_event(cfg->line_data.peer_ip, CONNLOG_NO_ANSWER);
    }
    cfg->is_ringing = FALSE;
    cfg->incoming_waiting_answer = FALSE;
    cfg->incoming_answer_deadline = 0;
    line_disconnect(&cfg->line_data);
    type = cfg->conn_type;
    cfg->conn_type = MDM_CONN_NONE;
    cfg->conn_established = 0;
    mdm_set_control_lines(cfg);
    if(type != MDM_CONN_NONE) {
      if(!quiet) mdm_send_response(MDM_RESP_NO_CARRIER, cfg);
      /* Assert DCD inactive briefly so the C64's 6551 (which polls DCD) sees the
       * carrier-loss edge, then restore normal lines. One settle is enough — the
       * normal DCD high->low transition already happened via the
       * mdm_set_control_lines() above; the old double-toggle only added ~400ms
       * of hangup latency without producing an extra edge on a normal adapter.
       * On an inverted adapter (-I) this remains a genuine high->low pulse. */
      dce_set_control_lines(&cfg->dce_data, 0);
      usleep(200000);
      mdm_set_control_lines(cfg);
      usleep(cfg->disconnect_delay * 1000);
    }
    cfg->rings = 0;
    mdm_listen(cfg);
  }
  LOG_EXIT();
  return 0;
}

int mdm_parse_cmd(modem_config* cfg) {
  int done = FALSE;
  int index = 0;
  int num = 0;
  int start = 0;
  int end = 0;
  int cmd = AT_CMD_NONE;
  char *command = cfg->cur_line;
  int len = cfg->cur_line_idx;
  char tmp[256];

  LOG_ENTER();
  if(log_level >= LOG_DEBUG) {
    char vis[1030]; size_t vi = 0;
    for(const char *q = command; *q && vi < sizeof(vis) - 1; q++)
      vis[vi++] = (*q >= 0x20 && *q < 0x7f) ? *q : '.';     /* no ANSI/log injection from the modem side */
    vis[vi] = 0;
    LOG(LOG_DEBUG, "Evaluating AT%s", vis);
  }

  while(TRUE != done ) {
    if(cmd != AT_CMD_ERR) {
      cmd = getcmd(command, len, &index, &num, &start, &end);
      LOG(LOG_DEBUG,
          "Command: %c (%d), Flags: %d, index=%d, num=%d, data=%d-%d",
          (cmd > -1 ? cmd & 0xff : ' '),
          cmd,
          cmd  >> 8,
          index,
          num,
          start,
          end
         );
    }
    switch(cmd) {
      case AT_CMD_ERR:
        mdm_send_response(MDM_RESP_ERROR, cfg);
        done = TRUE;
        break;
      case AT_CMD_END:
        if(cfg->is_cmd_mode == TRUE)
          mdm_send_response(MDM_RESP_OK, cfg);
        done = TRUE;
        break;
      case AT_CMD_NONE:
        done = TRUE;
        break;
      case 'A':
          // ATA: answer an incoming call
          mdm_answer(cfg);
          cmd = AT_CMD_END;
          done = TRUE;
          break;
      case 'O':
          // ATO: return to online data mode if a carrier/connection exists
          if (cfg->conn_type != MDM_CONN_NONE && cfg->is_off_hook) {
            cfg->is_cmd_mode = FALSE;
            mdm_print_speed(cfg);
          } else {
            mdm_send_response(MDM_RESP_NO_CARRIER, cfg);
          }
          cmd = AT_CMD_END;
          done = TRUE;
          break;
      case 'B':   // 212A versus V.22 connection
        if(num > 1) {
          cmd = AT_CMD_ERR;
        } else {
          //cfg->connect_1200 = num;
        }
        break;
      case 'D':
        if(cfg->receive_only) {
          LOG(LOG_INFO, "Line %d: outbound dial refused (receive only)", cfg->idx);
          cmd = AT_CMD_ERR;
          break;
        }
        if(end > start) {
          {
            int dlen = end - start;
            if(dlen >= (int)sizeof(cfg->dialno)) dlen = (int)sizeof(cfg->dialno) - 1;
            memcpy(cfg->dialno, command + start, dlen);
            cfg->dialno[dlen] = '\0';
            memcpy(cfg->last_dialno, command + start, dlen);
            cfg->last_dialno[dlen] = '\0';
          }
          cfg->dial_type = (unsigned char)num;
          cfg->last_dial_type = (unsigned char)num;
          cfg->memory_dial = FALSE;
        } else if (num == 'L') {
          snprintf(cfg->dialno, sizeof(cfg->dialno), "%s", cfg->last_dialno);
          cfg->dial_type = cfg->last_dial_type;
          cfg->memory_dial = TRUE;
          mdm_write(cfg, (unsigned char *)cfg->crlf, 2);
          mdm_write(cfg, (unsigned char *)cfg->dialno, strlen(cfg->dialno));
        } else {
          cfg->dialno[0] = 0;
          cfg->last_dialno[0] = 0;
          cfg->dial_type = 0;
          cfg->last_dial_type = 0;
        }
      if (strlen(cfg->dialno) > 0) {
          mdm_connect(cfg);
        } else {
          mdm_off_hook(cfg);
          cfg->is_cmd_mode = FALSE;
        }
        done = TRUE;
        break;
      case 'E':   // still need to define #2
        if(num == 0)
          cfg->is_echo = FALSE;
        else if(num == 1)
          cfg->is_echo = TRUE;
        else {
          cmd = AT_CMD_ERR;
        }
        break;
      case 'H':
          if(num == 0) {
            /* Ignore ATH0 during connection grace period (BBS init race) */
            if(cfg->conn_established > 0 &&
               (mono_now() - cfg->conn_established) < 5 &&
               cfg->is_ringing) {
              LOG(LOG_INFO, "ATH0 ignored (ringing, within grace period)");
            } else {
              mdm_hangup(cfg, FALSE, TRUE, "local hangup");   /* the command's OK is the result */
            }
          } else if(num == 1) {
            mdm_off_hook(cfg);
          } else
            cmd = AT_CMD_ERR;
          break;
      case 'I':
        {
          char info[80];
          switch(num) {
            case 0:
              snprintf(info, sizeof(info), "%sTCPSER %s", cfg->crlf, VERSION);
              mdm_write(cfg, (unsigned char *)info, strlen(info));
              break;
            case 1:
              /* Checksum placeholder (Hayes compat) */
              snprintf(info, sizeof(info), "%s000", cfg->crlf);
              mdm_write(cfg, (unsigned char *)info, strlen(info));
              break;
            case 2:
              mdm_send_response(MDM_RESP_OK, cfg);
              break;
            case 3:
              snprintf(info, sizeof(info), "%sTCPSER %s - Hayes Modem Emulator", cfg->crlf, VERSION);
              mdm_write(cfg, (unsigned char *)info, strlen(info));
              break;
            default:
              /* ATI4+ silently ignored (Hayes compat) */
              break;
          }
        }
        break;
      case 'L':   // Speaker volume
        if(num < 0 || num > 3)   /* L0 is valid (ATM0L0 is a common init string) */
          cmd = AT_CMD_ERR;
        else {
          //cfg->volume = num;
        }
        break;
      case 'M':   // speaker settings
        if(num > 3)
          cmd=AT_CMD_ERR;
        else {
          //cfg->speaker_setting = num;
        }
        break;
      case 'N':   // automode negotiate
        if(num > 1)
          cmd=AT_CMD_ERR;
        else {
          //cfg->auto_mode=num;
        }
        break;
      case 'P':   // defaut to pulse dialing
        //cfg->default_dial_type=MDM_DT_PULSE;
        break;
      case 'Q':   // still need to define #2
        if(num == 0)
          cfg->send_responses = TRUE;
        else if(num == 1)
          cfg->send_responses = FALSE;
        else if(num == 2)  // this should be yes orig/no answer.
          cfg->send_responses = TRUE;
        else {
          cmd = AT_CMD_ERR;
        }
        break;
      case 'S':
        {
          int slen = end - start;
          if(slen >= (int)sizeof(tmp)) slen = (int)sizeof(tmp) - 1;
          memcpy(tmp, command + start, slen);
          tmp[slen] = '\0';
        }
        if(num >= 0 && num < (int)(sizeof(cfg->s) / sizeof(cfg->s[0]))) {
          /* S registers are 8-bit on a real Hayes modem. atoi() on an over-long
           * digit string is UB (gave -1); parse with strtol and clamp 0..255. */
          long sval = strtol(tmp, NULL, 10);
          if(sval < 0) sval = 0;
          if(sval > 255) sval = 255;
          cfg->s[num] = (int)sval;
          switch(num) {
            case S_REG_CR:
              cfg->crlf[0] = cfg->s[S_REG_CR];
              break;
            case S_REG_LF:
              cfg->crlf[1] = cfg->s[S_REG_LF];
              break;
          }
        } else {
          LOG(LOG_DEBUG, "Ignoring S register %d=%s", num, tmp);
        }
        break;
      case AT_CMD_FLAG_QUERY | 'S':
        if(num < 0 || num >= (int)(sizeof(cfg->s) / sizeof(cfg->s[0]))) {
          cmd = AT_CMD_ERR;
        } else {
          snprintf(tmp, sizeof(tmp), "%s%3.3d", cfg->crlf, cfg->s[num]);
          mdm_write(cfg, (unsigned char *)tmp, strlen(tmp));
        }
        break;
      case 'T':   // defaut to tone dialing
        //cfg->default_dial_type = MDM_DT_TONE;
        break;
      case 'V':   // done
        if(num == 0)
          cfg->text_responses = FALSE;
        else if(num == 1)
          cfg->text_responses = TRUE;
        else {
          cmd=AT_CMD_ERR;
        }
        break;
      case 'W':
          if(num > -1 && num < 3) 
            cfg->connect_response = num;
          else
            cmd = AT_CMD_ERR;
          break;
      case 'X':
          if(num > -1 && num < 5) 
            cfg->response_code_level = num;
          else
            cmd = AT_CMD_ERR;
          break;
      case 'Y':   // long space disconnect.
        if(num > 1)
          cmd = AT_CMD_ERR;
        else {
          //cfg->long_disconnect = num;
        }
        break;
      case 'Z':
        if(num > 1) {
          cmd = AT_CMD_ERR;
        } else {
          /* ATZ: restore the operator profile (-i / -I settings), disconnect
           * if online. Used to reset compiled-in defaults — wiping inverted
           * DCD, &C0 and &K3 — and never answered OK. */
          if(cfg->conn_type != MDM_CONN_NONE) {
            mdm_hangup(cfg, FALSE, TRUE, "modem reset");
          }
          mdm_reset_profile(cfg);
          if(cfg->is_cmd_mode == TRUE)
            mdm_send_response(MDM_RESP_OK, cfg);
          done = TRUE; /* ATZ ignores remainder of command line */
        }
        break;
      case AT_CMD_FLAG_EXT + 'F':
        /* &F: load "factory" defaults = the operator profile (see ATZ) */
        if(num > 1) {
          cmd = AT_CMD_ERR;
        } else {
          mdm_reset_profile(cfg);
        }
        break;
      case AT_CMD_FLAG_EXT + 'C':
        switch(num) {
          case 0:
            cfg->force_dcd = TRUE;
            mdm_set_control_lines(cfg);
            break;
          case 1:
            cfg->force_dcd = FALSE;
            mdm_set_control_lines(cfg);
            break;
          default:
            cmd = AT_CMD_ERR;
            break;
        }
        break;
      case AT_CMD_FLAG_EXT + 'K':
        // flow control.
        switch (num) {
          case 0:
            dce_set_flow_control(&cfg->dce_data, 0);
            break;
          case 3:
            dce_set_flow_control(&cfg->dce_data, MDM_FC_RTS);
            break;
          case 4:
            dce_set_flow_control(&cfg->dce_data, MDM_FC_XON);
            break;
          case 5:
            dce_set_flow_control(&cfg->dce_data, MDM_FC_XON);
            // need to add passthrough..  Not sure how.
            break;
          case 6:
            dce_set_flow_control(&cfg->dce_data, MDM_FC_XON | MDM_FC_RTS);
            break;
          default:
            cmd=AT_CMD_ERR;
            break;
        }
        break;
      case AT_CMD_FLAG_EXT + 'D':
        // DTR behavior
        // &D0 ignore, &D1 command mode (keep carrier), &D2 hang up,
        // &D3 hang up and reset to the stored profile
        if (num < 0 || num > 3) {
          cmd = AT_CMD_ERR;
        } else {
          cfg->dtr_mode = num;
        }
        break;
      default:
        break;
    }
  }
  cfg->last_line_idx = cfg->cur_line_idx;
  cfg->cur_line_idx = 0;
  return cmd;
}

/*
 * interestingly, at least the hayes modem I have has the following behavior
 * concerning the AT command:
 *
 * AaaaaaT works (rule is that the first A found is considered the A char, and the
 * trailing T has the same case, so this works
 *
 * abcdefat also works (first 'a' starts the sequence, next letters starts over,
 * and then the last 'a' is paired up with the 't'
 *
 * At and aT will not work (the modem uses AT to determine parity, but mixed case
 * messes with the algorithm
 *
 * If a sequence is started (AT sent) but then the user backspaces, the backspace
 * is echoed to the sender, but then a 'T' is sent if the user has erased all of the
 * command
 *
 * A real modem will complain about incorrect data in the command string.  TCPSER
 * will silently ignore such issues, as it creates more compatibility to ignore
 * unknown commands.
 */

int mdm_handle_char(modem_config *cfg, unsigned char ch) {
  char ch_raw = ch & 0x7f;

  if(cfg->is_echo == TRUE)
    dce_write_char_raw(&cfg->dce_data, ch);
  if(cfg->is_cmd_started == TRUE) { // we previously got an 'AT'
    if(ch_raw == (cfg->s[S_REG_BS])) {
      if(cfg->cur_line_idx <= 0) {
        /* Nothing in the buffer to erase. Never decrement below 0 — doing so
         * would index cur_line[] with a negative offset (out-of-bounds write)
         * on the next CR/character. With echo on, echo the 'T' as a real modem
         * would; with echo off just ignore the stray backspace. */
        cfg->cur_line_idx = 0;
        if(cfg->is_echo == TRUE) {
          mdm_write_char(cfg, 'T');
        }
      } else {
        cfg->cur_line_idx--;
      }
    } else if(ch_raw == (unsigned char)(cfg->s[S_REG_CR])) {
      // we have a line, process.
      if(cfg->cur_line_idx < 0) cfg->cur_line_idx = 0;
      cfg->cur_line[cfg->cur_line_idx] = 0;
      mdm_parse_cmd(cfg);
      cfg->first_ch = 0;
      cfg->is_cmd_started = FALSE;
    } else {
      if(cfg->cur_line_idx >= 0 && cfg->cur_line_idx < (int)sizeof(cfg->cur_line) - 1) {
        cfg->cur_line[cfg->cur_line_idx++] = ch_raw;
      }
    }
  } else if(cfg->first_ch) { // we already got our first char
    // if we received a 't' and the case of both chars is the same, start
    if(((ch_raw & 0x5f) == 'T') && ((cfg->first_ch & 0x20) == (ch_raw & 0x20))) {
      cfg->is_cmd_started = TRUE;
      dce_detect_parity(&cfg->dce_data, cfg->first_ch, ch);
      LOG(LOG_ALL,"'T' parsed in serial stream, switching to command parse mode");
    } else if(ch_raw == '/') {
      LOG(LOG_ALL,"'/' parsed in the serial stream, replaying last command");
      cfg->cur_line_idx = cfg->last_line_idx;
      mdm_parse_cmd(cfg);
      cfg->is_cmd_started = FALSE;
      cfg->first_ch = 0;      /* one A/ = one repeat; every further '/' used to repeat again */
    } else if((ch_raw & 0x5f) != 'A') {
      cfg->first_ch = 0;
    }
  } else if((ch_raw & 0x5f) == 'A') {
    LOG(LOG_ALL, "'A' parsed in serial stream");
    cfg->first_ch = ch;
  }
  return 0;
}

int mdm_clear_break(modem_config* cfg) {
  cfg->break_len = 0;
  cfg->pre_break_delay = FALSE;
  return 0;
}

int mdm_handle_timeout(modem_config *cfg) {
  if(cfg->pre_break_delay == TRUE && cfg->break_len == 3) {
    // pre and post break.
    LOG(LOG_INFO, "Break condition detected");
    cfg->is_cmd_mode = TRUE;
    mdm_send_response(MDM_RESP_OK, cfg);
    mdm_clear_break(cfg);
  } else if(cfg->pre_break_delay == FALSE) {
    // pre break wait over.
    LOG(LOG_DEBUG, "Initial Break Delay detected");
    cfg->pre_break_delay = TRUE;
  } else if(cfg->pre_break_delay == TRUE && cfg->break_len > 0) {
    LOG(LOG_ALL, "Inter-break-char delay time exceeded");
    mdm_clear_break(cfg);
  } else if(cfg->s[S_REG_INACTIVITY_TIME] != 0) {
    // timeout...
    LOG(LOG_INFO, "DTE communication inactivity timeout");
    /* -T screen: was parsed and documented but never sent */
    if(cfg->inactive[0] && cfg->line_data.is_connected && cfg->line_data.fd >= 0)
      writeFile(cfg->inactive, cfg->line_data.fd);
    mdm_disconnect(cfg, FALSE, "inactivity timeout");
  }
  return 0;
}

int mdm_send_ring(modem_config *cfg) {
  LOG(LOG_DEBUG, "Sending 'RING' to modem");
  cfg->is_ringing = TRUE;
  mdm_send_response(MDM_RESP_RING, cfg);
  cfg->rings++;
  LOG(LOG_ALL,"Sent #%d ring", cfg->rings);
  if(cfg->is_cmd_mode == FALSE || (cfg->s[S_REG_RINGS] != 0 && cfg->rings >= cfg->s[S_REG_RINGS])) {
    mdm_answer(cfg);
  }
  return 0;
}

int mdm_parse_data(modem_config *cfg, unsigned char *data, int len) {
  int i;

  if(cfg->is_cmd_mode == TRUE) {
    for(i = 0; i < len; i++) {
      mdm_handle_char(cfg, data[i]);
    }
  } else {
    if(line_write(&cfg->line_data, data, len) < 0 && cfg->conn_type != MDM_CONN_NONE) {
      /* The peer is gone or has not read anything for TCPSER_SEND_TIMEOUT
       * seconds. Waiting longer would block this line's thread (no DTR
       * hangup, no session limit, no dashboard hangup) for as long as the
       * peer likes. */
      LOG(LOG_WARN, "Caller on line %d is not reading (or is gone); hanging up", cfg->idx);
      mdm_disconnect(cfg, FALSE, "write failure");
      return 0;
    }
    if(cfg->conn_type == MDM_CONN_INCOMING && webserver_screen_enabled())
      dashboard_screen_write(cfg->idx, data, len);
    if(cfg->pre_break_delay == TRUE) {
      for(i = 0; i < len; i++) {
        if(dce_strip_parity(&cfg->dce_data, data[i])  == (unsigned char)cfg->s[S_REG_BREAK]) {
          LOG(LOG_DEBUG, "Break character received");
          cfg->break_len++;
          if(cfg->break_len > 3) {  // more than 3, considered invalid
            cfg->pre_break_delay = FALSE;
            cfg->break_len = 0;
          }
        } else {
          LOG(LOG_ALL, "Found non-break character, cancelling break");
          // chars past +++
          mdm_clear_break(cfg);
        }
      }
    }
  }
  return 0;
}

int mdm_read(modem_config *cfg, unsigned char *data, int len) {
  int res;

  if(cfg->is_cmd_mode == TRUE) {
    // read one char in raw mode
    res = dce_read_char_raw(&cfg->dce_data);
    if(res > 0) { // we have a character
      data[0] = (unsigned char)res; // fixup
      res = 1;
    }
  } else {
    res = dce_read(&cfg->dce_data, data, len);
  }
  return res;
}
