#include "clockcal.h"
#include <stdio.h>

static const char *DAYS[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
static const char *DAYS_EN[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *MONTHS[] = { "janvier", "février", "mars", "avril", "mai", "juin", "juillet",
                                "août", "septembre", "octobre", "novembre", "décembre" };
static const char *MONTHS_EN[] = { "January", "February", "March", "April", "May", "June", "July",
                                   "August", "September", "October", "November", "December" };

int cc_minutes(int h, int m) { return h * 60 + m; }
int cc_day_key(const struct tm *t) { return t->tm_year * 400 + t->tm_yday; }
bool cc_day_enabled(int days_mask, const struct tm *t) { return days_mask & (1 << ((t->tm_wday + 6) % 7)); }

bool cc_in_window(int now, int from, int to)
{
    if (from == to) return false;
    return from < to ? (now >= from && now < to) : (now >= from || now < to);
}

bool cc_alarm_due(const cc_alarm_t *a, const struct tm *now, int done_key)
{
    if (!a->on || !cc_day_enabled(a->days, now) || done_key == cc_day_key(now)) return false;
    int to_alarm = cc_minutes(a->h, a->m) - cc_minutes(now->tm_hour, now->tm_min);
    return to_alarm <= 0 && to_alarm > -30;
}

float cc_sunrise(const cc_alarm_t *a, time_t now, int done_key, int *day_key_out)
{
    if (day_key_out) *day_key_out = -1;
    if (!a->on || a->sunrise_min <= 0) return 0;
    struct tm tn;
    localtime_r(&now, &tn);
    int delta = (cc_minutes(a->h, a->m) - cc_minutes(tn.tm_hour, tn.tm_min) + 1440) % 1440;
    if (delta <= 0 || delta > a->sunrise_min) return 0;
    time_t at = now + delta * 60;
    struct tm ta;
    localtime_r(&at, &ta);
    if (!cc_day_enabled(a->days, &ta) || done_key == cc_day_key(&ta)) return 0;
    if (day_key_out) *day_key_out = cc_day_key(&ta);
    float level = 1.0f - (float)delta / a->sunrise_min;
    return level > 0 ? level : 0.0001f;  // just started: tiny but not "none"
}

void cc_date_text(char *out, int n, const struct tm *t, int lang)
{
    if (lang == 1) snprintf(out, n, "%s, %s %d", DAYS_EN[t->tm_wday], MONTHS_EN[t->tm_mon], t->tm_mday);
    else snprintf(out, n, "%s %d %s", DAYS[t->tm_wday], t->tm_mday, MONTHS[t->tm_mon]);
}
