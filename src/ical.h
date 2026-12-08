/* ical.h - iCalendar (RFC 5545): the events of a calendar in a time range
 *
 * Part of the calendar module (make CALENDAR=1, the default). Only reads:
 * VEVENTs with SUMMARY, LOCATION, DESCRIPTION, DTSTART, DTEND or DURATION,
 * RRULE (FREQ DAILY/WEEKLY/MONTHLY/YEARLY with INTERVAL, COUNT, UNTIL,
 * BYDAY, BYMONTHDAY, BYMONTH, BYSETPOS), EXDATE, RECURRENCE-ID (a changed
 * occurrence) and STATUS:CANCELLED. Times with a TZID use the system's time
 * zone data (/usr/share/zoneinfo; Windows: the local zone), UTC times (Z)
 * and floating times are converted to local time; dates are all-day events.
 */
#ifndef MCM_ICAL_H
#define MCM_ICAL_H

#include <stddef.h>
#include <time.h>

typedef struct {
	time_t start, end;      /* end not included; all-day: local midnights */
	int    allday;
	int    cal;             /* the calendar it came from (the caller's number) */
	char  *summary, *location, *description, *uid;
} cal_event;

typedef struct {
	cal_event *ev;
	int        n, cap;
} cal_list;

/* Add the occurrences of the events in text (one or more VCALENDARs) that
 * overlap [from, to) to out, marked with cal. Returns how many were added. */
int  ical_expand(const char *text, size_t len, time_t from, time_t to, int cal, cal_list *out);
/* Sort by start (all-day events first on their day), then summary. */
void cal_list_sort(cal_list *l);
void cal_list_free(cal_list *l);

/* The events of text in words, for the mail view: what, when, repeats,
 * where, organizer, attendees and details of the first few, headed by
 * what METHOD says (invitation, cancelled, reply). malloc'd; NULL when
 * the text has no events. */
char *ical_describe(const char *text, size_t len);
/* The earliest DTSTART of the events in text. 0, or -1 if there is none. */
int   ical_first_start(const char *text, size_t len, time_t *start);

/* "20261208T093000Z" (UTC) for CalDAV time ranges. */
void ical_utc_stamp(char *out, size_t n, time_t t);

/* Dates as day numbers (days since 1970-01-01); weekday: Monday = 0. */
long long ical_days(int y, int m, int d);
void      ical_civil(long long dn, int *y, int *m, int *d);
int       ical_weekday(long long dn);
int       ical_days_in_month(int y, int m);

#endif
