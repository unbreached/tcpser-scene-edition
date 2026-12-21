/* Deterministic clock tests without changing the host's clock or timezone. */
#include <assert.h>
#include <stdlib.h>
#include "activity.h"

static time_t midnight(int month, int day) {
  struct tm local = {.tm_year = 126, .tm_mon = month-1, .tm_mday = day, .tm_isdst = -1};
  return mktime(&local);
}

int main(void) {
  setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
  tzset();
  activity_t a;
  const int today = ACTIVITY_DAYS-1;
  time_t start = midnight(3,8);
  activity_init(&a, start-10);
  activity_answer(&a, start-10);
  activity_tick(&a, start+20, 2, 1);
  assert(a.days[today-1].date == 20260307);
  assert(a.days[today-1].occupied == 10 && a.days[today-1].capacity == 20);
  assert(a.days[today].date == 20260308 && a.days[today].occupied == 20);
  activity_answer(&a, start+20);
  assert(a.peak_day == 1 && a.peak_date == 20260307 && a.peak_24h == 2);
  activity_tick(&a, midnight(3,9), 2, 0);
  assert(a.days[today-1].capacity == 2*23*3600);
  assert(a.days[today].capacity == 0);

  /* The 24-hour record spans a day boundary and expires old minutes. */
  activity_tick(&a, start+86400, 2, 0);
  activity_answer(&a, start+86400);
  assert(a.peak_24h == 2);
  activity_answer(&a, start+86400);
  activity_answer(&a, start+86400);
  assert(a.peak_24h == 3 && a.peak_day == 3 && a.peak_date == 20260309);
  activity_busy(&a);
  activity_end(&a, start+86400, 45, 37, 5);
  FILE *fp = tmpfile();
  assert(fp);
  activity_save(&a, fp);
  rewind(fp);
  activity_init(&a, start+86400+60);
  char line[256];
  while(fgets(line, sizeof(line), fp)) activity_load(&a, line);
  fclose(fp);
  activity_answer(&a, start+86400+60);
  assert(a.peak_24h == 4 && a.peak_day == 4);
  assert(a.days[today].capacity == 7200 && a.days[today].busy == 1);
  assert(a.last_duration == 45 && a.last_in == 37 && a.last_out == 5);

  activity_tick(&a, midnight(11,1), 2, 0);
  activity_tick(&a, midnight(11,2), 2, 2);
  assert(a.days[today-1].capacity == 2*25*3600);
  assert(a.days[today-1].occupied == a.days[today-1].capacity);
  assert(a.days[0].date == 20260805);
  assert(a.busy == 1 && a.longest == 45);
  for(int i = 0; i <= today; i++) assert(!a.days[i].answered && !a.days[i].busy);
  return 0;
}
