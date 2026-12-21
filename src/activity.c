#include "activity.h"
#include <string.h>

/* Advance by local calendar days. Midnight can be 23 or 25 hours away. */
static void calendar(activity_t *a, time_t now) {
  struct tm local;
  if(!localtime_r(&now, &local)) return;
  local.tm_hour = local.tm_min = local.tm_sec = 0;
  local.tm_isdst = -1;
  struct tm tomorrow = local;
  tomorrow.tm_mday++;
  tomorrow.tm_isdst = -1;
  a->next_midnight = mktime(&tomorrow);
  activity_day days[ACTIVITY_DAYS] = {0};
  int old = ACTIVITY_DAYS - 1;
  for(int i = ACTIVITY_DAYS - 1; i >= 0; i--) {
    int date = (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
    while(old >= 0 && a->days[old].date > date) old--;
    if(old >= 0 && a->days[old].date == date) days[i] = a->days[old--];
    else days[i].date = date;
    local.tm_mday--;
    local.tm_hour = 12;
    local.tm_isdst = -1;
    mktime(&local);
  }
  memcpy(a->days, days, sizeof(days));
}

void activity_init(activity_t *a, time_t now) {
  memset(a, 0, sizeof(*a));
  a->updated = now;
  calendar(a, now);
}

/* Settle the interval BEFORE a carrier change. Only running time contributes
 * to capacity, so a restart never inserts hours of imaginary idle time. */
void activity_tick(activity_t *a, time_t now, unsigned lines, unsigned connected) {
  if(now < a->updated || difftime(now, a->updated) > (ACTIVITY_DAYS + 1) * 86400) {
    calendar(a, now);
    a->updated = now;
    return;
  }
  while(a->updated < now && a->next_midnight > a->updated) {
    time_t end = now < a->next_midnight ? now : a->next_midnight;
    unsigned seconds = (unsigned)(end - a->updated);
    activity_day *day = &a->days[ACTIVITY_DAYS - 1];
    day->occupied += seconds * connected;
    day->capacity += seconds * lines;
    a->updated = end;
    if(end == a->next_midnight) calendar(a, end);
  }
}

static int in_window(time_t minute, time_t stamp) {
  return stamp <= minute && stamp > minute - WINDOW_MINUTES;
}

void activity_answer(activity_t *a, time_t now) {
  activity_day *day = &a->days[ACTIVITY_DAYS - 1];
  if(++day->answered > a->peak_day) {
    a->peak_day = day->answered;
    a->peak_date = day->date;
  }

  /* One slot per minute keeps the rolling record bounded even on busy boards. */
  time_t minute = now / 60;
  unsigned index = (unsigned long long)minute % WINDOW_MINUTES;
  if(a->window[index].minute != minute) {
    a->window[index].minute = minute;
    a->window[index].calls = 0;
  }
  a->window[index].calls++;
  unsigned total = 0;
  for(int i = 0; i < WINDOW_MINUTES; i++)
    if(in_window(minute, a->window[i].minute)) total += a->window[i].calls;
  if(total > a->peak_24h) a->peak_24h = total;
}

void activity_busy(activity_t *a) {
  a->busy++;
  a->days[ACTIVITY_DAYS - 1].busy++;
}

void activity_end(activity_t *a, time_t now, unsigned duration, unsigned long in, unsigned long out) {
  if(duration > a->longest) a->longest = duration;
  a->last_end = now;
  a->last_duration = duration;
  a->last_in = in;
  a->last_out = out;
}

void activity_save(const activity_t *a, FILE *file) {
  fprintf(file, "records=%lu,%u,%u,%d,%u\n", a->busy, a->longest, a->peak_day, a->peak_date, a->peak_24h);
  if(a->last_end) fprintf(file, "last=%lld,%u,%lu,%lu\n", (long long)a->last_end, a->last_duration, a->last_in, a->last_out);
  for(int i = 0; i < ACTIVITY_DAYS; i++) {
    const activity_day *d = &a->days[i];
    if(d->capacity || d->answered || d->busy)
      fprintf(file, "day=%d,%u,%u,%u,%u\n", d->date, d->answered, d->busy, d->occupied, d->capacity);
  }
  for(int i = 0; i < WINDOW_MINUTES; i++)
    if(a->window[i].calls && in_window(a->updated / 60, a->window[i].minute))
      fprintf(file, "minute=%lld,%u\n", (long long)a->window[i].minute, a->window[i].calls);
}

void activity_load(activity_t *a, const char *line) {
  long long stamp;
  unsigned long busy, in, out;
  unsigned longest, peak, rolling, duration, calls;
  int date;
  activity_day day;
  if(sscanf(line, "records=%lu,%u,%u,%d,%u", &busy, &longest, &peak, &date, &rolling) == 5) {
    a->busy = busy;
    a->longest = longest;
    a->peak_day = peak;
    a->peak_date = date;
    a->peak_24h = rolling;
  } else if(sscanf(line, "last=%lld,%u,%lu,%lu", &stamp, &duration, &in, &out) == 4 && stamp > 0) {
    activity_end(a, (time_t)stamp, duration, in, out);
  } else if(sscanf(line, "day=%d,%u,%u,%u,%u", &day.date, &day.answered, &day.busy, &day.occupied, &day.capacity) == 5 &&
            day.occupied <= day.capacity) {
    for(int i = 0; i < ACTIVITY_DAYS; i++)
      if(a->days[i].date == day.date) a->days[i] = day;
  } else if(sscanf(line, "minute=%lld,%u", &stamp, &calls) == 2 && stamp >= 0 && in_window(a->updated / 60, stamp)) {
    unsigned index = stamp % WINDOW_MINUTES;
    a->window[index].minute = stamp;
    a->window[index].calls = calls;
  }
}
