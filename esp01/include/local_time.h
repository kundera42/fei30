#pragma once
#include <time.h>

/// @brief Minutes from UTC to local time at a given moment, using the time zone set with TZ
inline int utcOffsetMinutes(time_t t) {
  struct tm local, utc;
  localtime_r(&t, &local);
  gmtime_r(&t, &utc);

  int days = local.tm_yday - utc.tm_yday;
  if (days > 1) days = -1;       // local time is still in the old year
  if (days < -1) days = 1;       // local time is already in the new year

  return days * 1440 + (local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min;
}
