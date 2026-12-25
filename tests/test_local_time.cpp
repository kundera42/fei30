#include "local_time.h"
#include <cstdio>
#include <cstdlib>

static int failures;

static void check(const char *tz, time_t t, int expected) {
  setenv("TZ", tz, 1);
  tzset();
  int got = utcOffsetMinutes(t);
  if (got != expected) {
    printf("%s at %lld: %d, expected %d\n", tz, (long long)t, got, expected);
    failures++;
  }
}

int main() {
  const char *nl = "CET-1CEST,M3.5.0,M10.5.0/3";
  check(nl, 1798196400, 60);      // 2026-12-25 11:00 UTC
  check(nl, 1782900000, 120);     // 2026-07-01 10:00 UTC
  check(nl, 1774745999, 60);      // 2026-03-29 00:59:59 UTC, last second of winter time
  check(nl, 1774746000, 120);     // one second later
  check(nl, 1792889999, 120);     // 2026-10-25 00:59:59 UTC, last second of summer time
  check(nl, 1792890000, 60);
  check(nl, 1798759800, 60);      // 2026-12-31 23:30 UTC, already 2027 locally
  check("EST5EDT,M3.2.0,M11.1.0", 1798763400, -300);  // 2027-01-01 00:30 UTC, still 2026 locally
  check("IST-5:30", 1798759800, 330);
  check("UTC0", 1798196400, 0);

  printf(failures ? "FAILED\n" : "ok\n");
  return failures != 0;
}
