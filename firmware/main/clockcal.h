#pragma once
// Time of day, night window, alarm and sunrise decisions, date text.
// Pure logic (no ESP-IDF calls), tested on the computer (test/test_alarm.c).
#include <stdbool.h>
#include <time.h>

int cc_minutes(int h, int m);
int cc_day_key(const struct tm *t);                     // one number per calendar day
bool cc_day_enabled(int days_mask, const struct tm *t); // bit 0 = Monday ... bit 6 = Sunday
bool cc_in_window(int now, int from, int to);           // minutes, window may cross midnight

typedef struct {
    bool on;
    int h, m, days, sunrise_min;
} cc_alarm_t;

// Should the alarm start now? done_key: day it already rang, -1 if none.
// It rings once per enabled day, within 30 minutes after its time.
bool cc_alarm_due(const cc_alarm_t *a, const struct tm *now, int done_key);

// Sunrise light before the alarm, 0 when none, else 0..1 rising to the alarm
// time (also when the alarm is just after midnight). day_key_out: day of that alarm.
float cc_sunrise(const cc_alarm_t *a, time_t now, int done_key, int *day_key_out);

// "dimanche 27 décembre" or "Sunday, December 27"
void cc_date_text(char *out, int n, const struct tm *t, int lang);
