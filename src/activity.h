#ifndef ACTIVITY_H
#define ACTIVITY_H

#include <stdio.h>
#include <time.h>

#define ACTIVITY_DAYS 90
#define WINDOW_MINUTES (24 * 60)

/* All access is under the dashboard lock. Dates are local YYYYMMDD. */
typedef struct {
  int date;
  unsigned answered, busy, occupied, capacity;
} activity_day;

typedef struct {
  activity_day days[ACTIVITY_DAYS];   /* oldest first, today last */
  time_t updated, next_midnight;
  unsigned long busy;
  unsigned longest, peak_day, peak_24h;
  int peak_date;
  time_t last_end;
  unsigned last_duration;
  unsigned long last_in, last_out;
  struct { time_t minute; unsigned calls; } window[WINDOW_MINUTES];
} activity_t;

void activity_init(activity_t *a, time_t now);
void activity_tick(activity_t *a, time_t now, unsigned lines, unsigned connected);
void activity_answer(activity_t *a, time_t now);
void activity_busy(activity_t *a);
void activity_end(activity_t *a, time_t now, unsigned duration, unsigned long in, unsigned long out);
void activity_save(const activity_t *a, FILE *file);
void activity_load(activity_t *a, const char *line);

#endif
