/* caldav.h - CalDAV (RFC 4791): find the calendars, read their events
 *
 * Part of the calendar module. Only reads: PROPFIND to find the calendars
 * of a user (current-user-principal -> calendar-home-set -> the
 * collections that are a calendar), REPORT calendar-query with a time
 * range for the events. The XML is read without a full parser: elements
 * are found by their local name, whatever namespace prefix they have.
 */
#ifndef MCM_CALDAV_H
#define MCM_CALDAV_H

#include <time.h>

#include "net.h"
#include "util.h"

typedef struct {
	char url[2048];
	char name[128];          /* displayname, else the last part of the path */
} caldav_cal;

/* The calendars at url: url itself when it is one, else the user's.
 * *status: the HTTP status of the first answer (401: wrong password; not
 * 207: no CalDAV there, e.g. an .ics file). 0 = done (*n may be 0). */
int caldav_discover(const char *url, const char *user, const char *pass, net_trust *trust,
                    caldav_cal **out, int *n, int *status, char *err, size_t errn);

/* The events of calendar url that touch [from, to): the VCALENDARs, one
 * after the other, appended to ics. */
int caldav_fetch(const char *url, const char *user, const char *pass, net_trust *trust,
                 time_t from, time_t to, buf_t *ics, int *status, char *err, size_t errn);

/* XML (exposed for the tests): the next element called local (any prefix)
 * in [s, e); [*is, *ie) is what is inside it (empty for <x/>). Returns
 * where the element ends, NULL when there is none. */
const char *xml_find(const char *s, const char *e, const char *local, const char **is, const char **ie);
/* The text in [s, e): tags left out, &entities; and CDATA undone (malloc'd). */
char *xml_text(const char *s, const char *e);

#endif
