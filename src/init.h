#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

#include <stdio.h>
#include "modem_core.h"


typedef struct {
  char addr[64];         /* bind address:port (e.g., ":23", "127.0.0.1:6400") */
  int  port;             /* port number */
  int  socket;           /* server socket fd */
  int  modem_list[16];   /* assigned modem indices */
  int  modem_count;      /* number of assigned modems */
  char name[32];         /* display name for logging */
} port_config;

/* seconds a caller stays connected after the all-lines-busy screen (--busy-hold) */
extern int busy_hold_seconds;
extern char maintenance_file[255];
int maintenance_enabled(void);
void maintenance_set(int enabled);

void print_help(char *name);
/* The startup summary; also what `tcpser check` prints. */
void print_config_summary(FILE *out, modem_config cfg[], int modem_count, port_config ports[], int port_count);
int init(int argc,
         char **argv,
         modem_config cfg[],
         int max_modem,
         port_config ports[],
         int *port_count,
         char *all_busy,
         int all_busy_len,
         int *analyzer_mode
        );

