/* t_ical.c - iCalendar events and recurrence (src/ical.c) */
#include "check.h"
#include "../src/buildopt.h"

#if MCM_CALENDAR
#include "../src/ical.h"

#include <time.h>

/* Local (Europe/Amsterdam) time as text: "2026-12-08 09:30". */
static const char *lt(time_t t)
{
	static char s[4][32];
	static int k;
	struct tm tm;
	localtime_r(&t, &tm);
	k = (k + 1) % 4;
	strftime(s[k], sizeof s[k], "%Y-%m-%d %H:%M", &tm);
	return s[k];
}

static time_t at(int y, int m, int d)
{
	struct tm tm = {0};
	tm.tm_year = y - 1900;
	tm.tm_mon = m - 1;
	tm.tm_mday = d;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

static int expand(const char *ics, int y0, int m0, int d0, int y1, int m1, int d1, cal_list *l)
{
	memset(l, 0, sizeof *l);
	int n = ical_expand(ics, strlen(ics), at(y0, m0, d0), at(y1, m1, d1), 3, l);
	cal_list_sort(l);
	return n;
}

#define CAL(body) "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n" body "END:VCALENDAR\r\n"

static void t_single(void)
{
	cal_list l;
	/* UTC, a zone, and a floating time; folded and escaped text */
	const char *ics = CAL(
	    "BEGIN:VEVENT\r\nUID:a\r\nDTSTART:20261208T083000Z\r\nDTEND:20261208T093000Z\r\n"
	    "SUMMARY:Stand-up\\, team\r\n DAILY\r\nLOCATION:Room 1\\;2\r\n"
	    "DESCRIPTION:line one\\nline two\r\n"
	    "BEGIN:VALARM\r\nACTION:DISPLAY\r\nSUMMARY:not this\r\nTRIGGER:-PT5M\r\nEND:VALARM\r\nEND:VEVENT\r\n"
	    "BEGIN:VEVENT\r\nUID:b\r\nDTSTART;TZID=America/New_York:20261208T090000\r\n"
	    "DURATION:PT1H30M\r\nSUMMARY:NY call\r\nEND:VEVENT\r\n"
	    "BEGIN:VEVENT\r\nUID:c\r\nDTSTART:20261208T120000\r\nSUMMARY:Lunch\r\nEND:VEVENT\r\n"
	    "BEGIN:VEVENT\r\nUID:d\r\nDTSTART:20261109T100000Z\r\nSUMMARY:Last month\r\nEND:VEVENT\r\n"
	    "BEGIN:VEVENT\r\nUID:e\r\nDTSTART:20261208T100000Z\r\nSTATUS:CANCELLED\r\nSUMMARY:Gone\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(ics, 2026, 12, 1, 2027, 1, 1, &l), 3);
	CHECK_STR(l.ev[0].summary, "Stand-up, teamDAILY");
	CHECK_STR(lt(l.ev[0].start), "2026-12-08 09:30");
	CHECK_STR(lt(l.ev[0].end), "2026-12-08 10:30");
	CHECK_STR(l.ev[0].location, "Room 1;2");
	CHECK_STR(l.ev[0].description, "line one\nline two");
	CHECK_INT(l.ev[0].cal, 3);
	CHECK_STR(l.ev[1].summary, "Lunch");
	CHECK_STR(lt(l.ev[1].start), "2026-12-08 12:00");
	CHECK_INT(l.ev[1].end, l.ev[1].start);
	CHECK_STR(l.ev[2].summary, "NY call");
	CHECK_STR(lt(l.ev[2].start), "2026-12-08 15:00");
	CHECK_STR(lt(l.ev[2].end), "2026-12-08 16:30");
	cal_list_free(&l);
	/* the TZ of the program is left as it was */
	CHECK_STR(getenv("TZ"), "Europe/Amsterdam");
}

static void t_allday(void)
{
	cal_list l;
	/* a birthday every year; a three-day event (DTEND not included) */
	const char *ics = CAL(
	    "BEGIN:VEVENT\r\nUID:bd\r\nDTSTART;VALUE=DATE:19700310\r\nRRULE:FREQ=YEARLY\r\n"
	    "SUMMARY:Birthday\r\nEND:VEVENT\r\n"
	    "BEGIN:VEVENT\r\nUID:trip\r\nDTSTART;VALUE=DATE:20260329\r\nDTEND;VALUE=DATE:20260401\r\n"
	    "SUMMARY:Trip\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(ics, 2026, 3, 1, 2026, 4, 1, &l), 2);
	CHECK_STR(l.ev[0].summary, "Birthday");
	CHECK(l.ev[0].allday);
	CHECK_STR(lt(l.ev[0].start), "2026-03-10 00:00");
	CHECK_STR(lt(l.ev[0].end), "2026-03-11 00:00");
	CHECK_STR(lt(l.ev[1].start), "2026-03-29 00:00");      /* over the DST change */
	CHECK_STR(lt(l.ev[1].end), "2026-04-01 00:00");
	cal_list_free(&l);
	/* the trip still shows on its last day */
	CHECK_INT(expand(ics, 2026, 3, 31, 2026, 4, 1, &l), 1);
	cal_list_free(&l);
}

static void t_rules(void)
{
	cal_list l;
	/* weekly Monday and Wednesday, four times: from Mon 7 Dec */
	const char *w = CAL("BEGIN:VEVENT\r\nUID:w\r\nDTSTART;TZID=Europe/Amsterdam:20261207T180000\r\n"
	                    "DTEND;TZID=Europe/Amsterdam:20261207T190000\r\n"
	                    "RRULE:FREQ=WEEKLY;BYDAY=MO,WE;COUNT=4\r\nSUMMARY:Training\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(w, 2026, 12, 1, 2027, 2, 1, &l), 4);
	CHECK_STR(lt(l.ev[0].start), "2026-12-07 18:00");
	CHECK_STR(lt(l.ev[1].start), "2026-12-09 18:00");
	CHECK_STR(lt(l.ev[2].start), "2026-12-14 18:00");
	CHECK_STR(lt(l.ev[3].start), "2026-12-16 18:00");
	cal_list_free(&l);
	/* COUNT counts from DTSTART, also before the range */
	CHECK_INT(expand(w, 2026, 12, 10, 2027, 2, 1, &l), 2);
	cal_list_free(&l);

	/* the last Friday of the month, every other month, until April */
	const char *m = CAL("BEGIN:VEVENT\r\nUID:m\r\nDTSTART:20260130T150000Z\r\n"
	                    "RRULE:FREQ=MONTHLY;INTERVAL=2;BYDAY=-1FR;UNTIL=20260430T000000Z\r\n"
	                    "SUMMARY:Drinks\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(m, 2026, 1, 1, 2026, 12, 31, &l), 2);
	CHECK_STR(lt(l.ev[0].start), "2026-01-30 16:00");
	CHECK_STR(lt(l.ev[1].start), "2026-03-27 16:00");
	cal_list_free(&l);

	/* the 31st only in months that have one */
	const char *d = CAL("BEGIN:VEVENT\r\nUID:d\r\nDTSTART;VALUE=DATE:20260131\r\n"
	                    "RRULE:FREQ=MONTHLY\r\nSUMMARY:Rent\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(d, 2026, 1, 1, 2026, 6, 1, &l), 3);        /* Jan, Mar, May */
	cal_list_free(&l);

	/* the second working day of the month (BYSETPOS) */
	const char *s = CAL("BEGIN:VEVENT\r\nUID:s\r\nDTSTART:20260102T080000Z\r\n"
	                    "RRULE:FREQ=MONTHLY;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=2\r\nSUMMARY:Pay\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(s, 2026, 2, 1, 2026, 4, 1, &l), 2);
	CHECK_STR(lt(l.ev[0].start), "2026-02-03 09:00");
	CHECK_STR(lt(l.ev[1].start), "2026-03-03 09:00");
	cal_list_free(&l);

	/* every day, one taken out, one moved */
	const char *x = CAL("BEGIN:VEVENT\r\nUID:x\r\nDTSTART:20261201T070000Z\r\nDURATION:PT15M\r\n"
	                    "RRULE:FREQ=DAILY\r\nEXDATE:20261203T070000Z,20261204T070000Z\r\nSUMMARY:Walk\r\nEND:VEVENT\r\n"
	                    "BEGIN:VEVENT\r\nUID:x\r\nRECURRENCE-ID:20261205T070000Z\r\n"
	                    "DTSTART:20261205T100000Z\r\nDURATION:PT15M\r\nSUMMARY:Late walk\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(x, 2026, 12, 1, 2026, 12, 7, &l), 4);
	CHECK_STR(lt(l.ev[0].start), "2026-12-01 08:00");
	CHECK_STR(lt(l.ev[1].start), "2026-12-02 08:00");
	CHECK_STR(l.ev[2].summary, "Late walk");
	CHECK_STR(lt(l.ev[2].start), "2026-12-05 11:00");
	CHECK_STR(lt(l.ev[3].start), "2026-12-06 08:00");
	cal_list_free(&l);

	/* a daily event since 1990 is found quickly in 2026 */
	const char *old = CAL("BEGIN:VEVENT\r\nUID:o\r\nDTSTART:19900101T060000Z\r\n"
	                      "RRULE:FREQ=DAILY\r\nSUMMARY:Old\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(old, 2026, 12, 1, 2026, 12, 8, &l), 7);
	cal_list_free(&l);
}

static void t_zones(void)
{
	cal_list l;
	/* Outlook's Windows names and Mozilla's prefixed names */
	const char *ics = CAL("BEGIN:VEVENT\r\nUID:o\r\nDTSTART;TZID=\"W. Europe Standard Time\":20261208T140000\r\n"
	                      "SUMMARY:Outlook\r\nEND:VEVENT\r\n"
	                      "BEGIN:VEVENT\r\nUID:m\r\nDTSTART;TZID=/mozilla.org/20050126_1/Europe/London:20261208T140000\r\n"
	                      "SUMMARY:Mozilla\r\nEND:VEVENT\r\n"
	                      "BEGIN:VEVENT\r\nUID:x\r\nDTSTART;TZID=../../etc/passwd:20261208T160000\r\n"
	                      "SUMMARY:Bad zone\r\nEND:VEVENT\r\n");
	CHECK_INT(expand(ics, 2026, 12, 8, 2026, 12, 9, &l), 3);
	CHECK_STR(l.ev[0].summary, "Outlook");
	CHECK_STR(lt(l.ev[0].start), "2026-12-08 14:00");
	CHECK_STR(l.ev[1].summary, "Mozilla");
	CHECK_STR(lt(l.ev[1].start), "2026-12-08 15:00");
	CHECK_STR(lt(l.ev[2].start), "2026-12-08 16:00");     /* unknown: local time */
	cal_list_free(&l);
}

static void t_junk(void)
{
	/* damaged input: no crash, nothing silly */
	static const char *const bad[] = {
	    "", "BEGIN:VEVENT", "BEGIN:VEVENT\nDTSTART:2026\nEND:VEVENT\n",
	    "BEGIN:VEVENT\nDTSTART:20261301T000000Z\nEND:VEVENT\n",
	    "BEGIN:VEVENT\nDTSTART:20261208T100000Z\nRRULE:FREQ=WEEKLY;BYDAY=XX;INTERVAL=-4\nEND:VEVENT\n",
	    "BEGIN:VEVENT\nDTSTART:20261208T100000Z\nRRULE:FREQ=MONTHLY;BYMONTHDAY=99\nEND:VEVENT\n",
	    "BEGIN:VEVENT\nDTSTART:20261208T100000Z\nRRULE:FREQ=YEARLY;BYMONTH=2;BYMONTHDAY=30\nEND:VEVENT\n",
	    "BEGIN:VEVENT\nDTSTART:20261208T100000Z\nDURATION:P-5Q\nEXDATE:,,,\nEND:VEVENT\n",
	    "BEGIN:VEVENT\nDTSTART;TZID=\"unterminated:20261208T100000\nEND:VEVENT\n",
	    "END:VEVENT\nEND:VCALENDAR\nBEGIN:VALARM\n",
	};
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		cal_list l;
		int n = expand(bad[i], 2026, 1, 1, 2027, 1, 1, &l);
		CHECK(n >= 0 && n <= 60);
		cal_list_free(&l);
	}
	/* random bytes into a valid event */
	const char *base = CAL("BEGIN:VEVENT\r\nUID:r\r\nDTSTART;TZID=Europe/Amsterdam:20261207T180000\r\n"
	                       "RRULE:FREQ=WEEKLY;BYDAY=MO,WE;COUNT=40;BYSETPOS=1\r\nEXDATE:20261209T180000\r\n"
	                       "SUMMARY:x\r\nEND:VEVENT\r\n");
	size_t bl = strlen(base);
	char *m = malloc(bl + 1);
	unsigned seed = 7;
	for (int round = 0; round < 3000; round++) {
		memcpy(m, base, bl + 1);
		for (int k = 0; k < 4; k++) {
			seed = seed * 1103515245 + 12345;
			m[(seed >> 8) % bl] = (char)(seed >> 20);
		}
		cal_list l = {0};
		ical_expand(m, bl, at(2026, 1, 1), at(2027, 6, 1), 0, &l);
		checks_run++;
		cal_list_free(&l);
	}
	free(m);
}

/* An invitation in words (the mail view) */
static void t_describe(void)
{
	const char *inv = "BEGIN:VCALENDAR\r\nMETHOD:REQUEST\r\nBEGIN:VEVENT\r\n"
		"DTSTART;TZID=America/New_York:20261215T090000\r\nDTEND;TZID=America/New_York:20261215T100000\r\n"
		"RRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=TU,TH;COUNT=6\r\n"
		"SUMMARY:Planning\\, Q1\r\nLOCATION:Room 4\r\n"
		"ORGANIZER;CN=Anna de Vries:mailto:anna@example.com\r\n"
		"ATTENDEE;CN=\"Bob\";PARTSTAT=ACCEPTED:mailto:bob@example.com\r\n"
		"ATTENDEE;PARTSTAT=NEEDS-ACTION:mailto:carol@example.com\r\n"
		"DESCRIPTION:Agenda:\\n1. budget\\n2. hiring\r\n"
		"BEGIN:VALARM\r\nDESCRIPTION:not this\r\nEND:VALARM\r\n"
		"END:VEVENT\r\nEND:VCALENDAR\r\n";
	char *d = ical_describe(inv, strlen(inv));
	CHECK(d != NULL);
	if (!d) return;
	CHECK_HAS(d, "---------- Invitation ----------\n");
	CHECK_HAS(d, "What       Planning, Q1\n");
	CHECK_HAS(d, "When       Tue 15 Dec 2026 15:00-16:00\n");      /* Amsterdam time */
	CHECK_HAS(d, "Repeats    every 2 weeks on Tue, Thu, 6 times\n");
	CHECK_HAS(d, "Where      Room 4\n");
	CHECK_HAS(d, "Organizer  Anna de Vries <anna@example.com>\n");
	CHECK_HAS(d, "Attendees  Bob <bob@example.com> (accepted)\n           carol@example.com (no answer yet)\n");
	CHECK_HAS(d, "Details    Agenda:\n           1. budget\n           2. hiring\n");
	CHECK_NOT_HAS(d, "not this");
	free(d);
	/* TZ is back to the local zone */
	CHECK_STR(lt(at(2026, 7, 1)), "2026-07-01 00:00");

	const char *cancel = CAL("METHOD:CANCEL\r\nBEGIN:VEVENT\r\nDTSTART;VALUE=DATE:20261224\r\n"
	                         "DTEND;VALUE=DATE:20261227\r\nSUMMARY:Holiday\r\nSTATUS:CANCELLED\r\nEND:VEVENT\r\n");
	d = ical_describe(cancel, strlen(cancel));
	CHECK(d != NULL);
	if (d) {
		CHECK_HAS(d, "---------- Cancelled ----------");
		CHECK_HAS(d, "When       Thu 24 Dec 2026 - Sat 26 Dec 2026 (all day)  CANCELLED\n");
	}
	free(d);

	CHECK(ical_describe("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n", 30) == NULL);
	CHECK(ical_describe("", 0) == NULL);

	time_t t;
	const char *two = CAL("BEGIN:VEVENT\r\nDTSTART:20270105T120000Z\r\nEND:VEVENT\r\n"
	                      "BEGIN:VEVENT\r\nDTSTART:20261231T230000Z\r\nEND:VEVENT\r\n");
	CHECK_INT(ical_first_start(two, strlen(two), &t), 0);
	CHECK_STR(lt(t), "2027-01-01 00:00");
	CHECK_INT(ical_first_start("x", 1, &t), -1);
}

void run_ical(void)
{
	setenv("TZ", "Europe/Amsterdam", 1);
	tzset();
	RUN(t_single);
	RUN(t_allday);
	RUN(t_rules);
	RUN(t_zones);
	RUN(t_junk);
	RUN(t_describe);
}
#else
void run_ical(void) {}
#endif
