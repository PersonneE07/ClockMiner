// Host test of the time, night, alarm and sunrise decisions (clockcal.c).
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "clockcal.h"
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static time_t at(int y, int mo, int d, int h, int mi)
{
    struct tm t = { 0 };
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = h; t.tm_min = mi; t.tm_isdst = -1;
    return mktime(&t);
}
static struct tm tmof(time_t x) { struct tm t; localtime_r(&x, &t); return t; }

int main(void)
{
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    // night window, also across midnight
    CHECK(cc_in_window(cc_minutes(23, 0), cc_minutes(22, 0), cc_minutes(7, 0)));
    CHECK(cc_in_window(cc_minutes(6, 59), cc_minutes(22, 0), cc_minutes(7, 0)));
    CHECK(!cc_in_window(cc_minutes(7, 0), cc_minutes(22, 0), cc_minutes(7, 0)));
    CHECK(!cc_in_window(cc_minutes(12, 0), cc_minutes(22, 0), cc_minutes(7, 0)));
    CHECK(cc_in_window(cc_minutes(13, 0), cc_minutes(12, 0), cc_minutes(14, 0)));
    CHECK(!cc_in_window(cc_minutes(13, 0), cc_minutes(9, 0), cc_minutes(9, 0)));

    // Monday 28 December 2026, alarm 6:45 on weekdays
    cc_alarm_t a = { .on = true, .h = 6, .m = 45, .days = 0x1f, .sunrise_min = 20 };
    struct tm mon = tmof(at(2026, 12, 28, 6, 45));
    CHECK(mon.tm_wday == 1);
    CHECK(cc_alarm_due(&a, &mon, -1));
    struct tm before = tmof(at(2026, 12, 28, 6, 44));
    CHECK(!cc_alarm_due(&a, &before, -1));
    struct tm late = tmof(at(2026, 12, 28, 7, 14));
    CHECK(cc_alarm_due(&a, &late, -1));
    struct tm too_late = tmof(at(2026, 12, 28, 7, 15));
    CHECK(!cc_alarm_due(&a, &too_late, -1));
    CHECK(!cc_alarm_due(&a, &mon, cc_day_key(&mon)));          // already rang today
    struct tm sun = tmof(at(2026, 12, 27, 6, 45));              // Sunday: not a weekday
    CHECK(!cc_alarm_due(&a, &sun, -1));
    a.days = 0x60;                                              // weekend
    CHECK(cc_alarm_due(&a, &sun, -1));
    CHECK(!cc_alarm_due(&a, &mon, -1));
    a.days = 0x1f;
    a.on = false;
    CHECK(!cc_alarm_due(&a, &mon, -1));
    a.on = true;

    // sunrise: 20 minutes before, rising to 1
    int dk;
    CHECK(cc_sunrise(&a, at(2026, 12, 28, 6, 20), -1, &dk) == 0);
    float l1 = cc_sunrise(&a, at(2026, 12, 28, 6, 25), -1, &dk);
    float l2 = cc_sunrise(&a, at(2026, 12, 28, 6, 35), -1, &dk);
    float l3 = cc_sunrise(&a, at(2026, 12, 28, 6, 44), -1, &dk);
    CHECK(l1 > 0 && l1 < l2 && l2 < l3 && l3 < 1);
    CHECK(dk == cc_day_key(&mon));
    CHECK(cc_sunrise(&a, at(2026, 12, 28, 6, 45), -1, &dk) == 0);  // the alarm itself takes over
    CHECK(cc_sunrise(&a, at(2026, 12, 28, 6, 35), cc_day_key(&mon), &dk) == 0);  // already rang
    CHECK(cc_sunrise(&a, at(2026, 12, 27, 6, 35), -1, &dk) == 0);  // Sunday morning, weekday alarm
    // across midnight: alarm at 0:10 on Tuesday, sunrise starts Monday 23:50
    cc_alarm_t b = { .on = true, .h = 0, .m = 10, .days = 0x02, .sunrise_min = 20 };
    float lm = cc_sunrise(&b, at(2026, 12, 28, 23, 55), -1, &dk);
    struct tm tue = tmof(at(2026, 12, 29, 0, 10));
    CHECK(lm > 0 && dk == cc_day_key(&tue));
    CHECK(cc_alarm_due(&b, &tue, -1));
    b.sunrise_min = 0;
    CHECK(cc_sunrise(&b, at(2026, 12, 28, 23, 55), -1, &dk) == 0);

    // date text
    char d[40];
    cc_date_text(d, sizeof(d), &mon, 0);
    CHECK(!strcmp(d, "lundi 28 décembre"));
    cc_date_text(d, sizeof(d), &mon, 1);
    CHECK(!strcmp(d, "Monday, December 28"));

    printf("%d checks, %d failures\n", checks, fails);
    return fails != 0;
}
