/* cal.h - the calendar (F2): day, week and month view, only viewing
 *
 * The calendar module: cal.c (this screen), caldav.c, http.c and ical.c.
 * Built when MCM_CALENDAR is 1 (make CALENDAR=1, the default; buildopt.h).
 * The calendars are [calendar NAME] sections in mcm.conf (config.c):
 *   - a CalDAV server or calendar (https://): every calendar of the user
 *     is found (PROPFIND) and read for the shown months (REPORT);
 *   - an .ics address (https:// or webcal://), e.g. Google Calendar's
 *     "secret address in iCal format": read once per run;
 *   - an .ics file on this computer.
 */
#ifndef MCM_CAL_H
#define MCM_CAL_H

#include "buildopt.h"
#include <stddef.h>

#if MCM_CALENDAR
/* Show the calendar until Esc, q or F2 (sets up a calendar when there is none). */
void cal_open(void);
/* The calendar with the events of an iCalendar text (an invitation, an
 * .ics attachment) added to yours, at the first of them, until Esc. */
void cal_show_ics(const char *data, size_t len, const char *name);
#endif

#endif
