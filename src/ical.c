/* ical.c - iCalendar events and their occurrences (see ical.h) */
#include "ical.h"
#include "util.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/* Dates as day numbers (days since 1970-01-01), Monday = 0            */

static int64_t days_from_civil(int64_t y, int m, int d)
{
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int *y, int *m, int *d)
{
	z += 719468;
	int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	int64_t doe = z - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int64_t mp = (5 * doy + 2) / 153;
	*d = (int)(doy - (153 * mp + 2) / 5 + 1);
	*m = (int)(mp < 10 ? mp + 3 : mp - 9);
	*y = (int)(yoe + era * 400 + (*m <= 2));
}

static int weekday(int64_t days) { return (int)(((days % 7) + 7 + 3) % 7); }   /* 1970-01-01: Thursday */

static int days_in_month(int y, int m)
{
	static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
	return dm[m - 1];
}

/* ------------------------------------------------------------------ */
/* Time zones                                                          */

enum { T_FLOAT, T_UTC, T_ZONE, T_DATE };

typedef struct {
	int  y, mo, d, h, mi, s;
	int  kind;
	char tz[64];
} itime;

/* Windows zone names (Outlook, Exchange) for the usual IANA ones. */
static const char *const WINZONES[][2] = {
	{"W. Europe Standard Time", "Europe/Amsterdam"}, {"Romance Standard Time", "Europe/Paris"},
	{"Central Europe Standard Time", "Europe/Budapest"}, {"Central European Standard Time", "Europe/Warsaw"},
	{"GMT Standard Time", "Europe/London"}, {"Greenwich Standard Time", "Atlantic/Reykjavik"},
	{"E. Europe Standard Time", "Europe/Chisinau"}, {"FLE Standard Time", "Europe/Kiev"},
	{"GTB Standard Time", "Europe/Bucharest"}, {"Russian Standard Time", "Europe/Moscow"},
	{"Eastern Standard Time", "America/New_York"}, {"Central Standard Time", "America/Chicago"},
	{"Mountain Standard Time", "America/Denver"}, {"Pacific Standard Time", "America/Los_Angeles"},
	{"SA Eastern Standard Time", "America/Cayenne"}, {"SA Pacific Standard Time", "America/Bogota"},
	{"Tokyo Standard Time", "Asia/Tokyo"}, {"China Standard Time", "Asia/Shanghai"},
	{"India Standard Time", "Asia/Kolkata"}, {"AUS Eastern Standard Time", "Australia/Sydney"},
	{"UTC", "UTC"}, {"Coordinated Universal Time", "UTC"},
};

/* The IANA name for a TZID, or "" (unknown: local time is used). Names
 * like "/mozilla.org/20050126_1/Europe/Amsterdam" lose their prefix. Only
 * plain names (letters, digits, _ + - /) are used: the name becomes TZ. */
static void zone_name(char *out, size_t n, const char *tzid)
{
	*out = '\0';
	for (size_t i = 0; i < sizeof WINZONES / sizeof *WINZONES; i++)
		if (!strcasecmp(tzid, WINZONES[i][0])) {
			snprintf(out, n, "%s", WINZONES[i][1]);
			return;
		}
	const char *s = tzid;
	if (*s == '/') {                        /* /vendor/version/Area/City: Area/City */
		for (int k = 0; k < 2 && s; k++) s = strchr(s + 1, '/');
		if (!s) return;
		s++;
	}
	if (!*s || *s == '/' || strstr(s, "..") || strlen(s) >= n) return;
	for (const char *c = s; *c; c++)
		if (!isalnum((unsigned char)*c) && !strchr("_+-/", *c)) return;
#ifndef _WIN32
	const char *dirs[] = {getenv("TZDIR"), "/usr/share/zoneinfo", "/usr/lib/zoneinfo",
	                      "/usr/share/lib/zoneinfo"};
	struct stat st;
	char p[512];
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		if (!dirs[i] || !*dirs[i]) continue;
		snprintf(p, sizeof p, "%s/%s", dirs[i], s);
		if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) {
			snprintf(out, n, "%s", s);
			return;
		}
	}
#endif
}

/* TZ while expanding: changed only when another zone is needed, put back
 * at the end (expand_end). */
#ifndef _WIN32
static char zone_active[64];
static int  zone_changed;
static char *zone_saved;
static int  zone_had;
#endif

static void zone_set(const char *name)
{
#ifdef _WIN32
	(void)name;
#else
	if (!strcmp(zone_active, name)) return;
	if (!zone_changed) {
		const char *tz = getenv("TZ");
		zone_had = tz != NULL;
		zone_saved = tz ? xstrdup(tz) : NULL;
		zone_changed = 1;
	}
	if (*name) setenv("TZ", name, 1);
	else if (zone_had) setenv("TZ", zone_saved, 1);
	else unsetenv("TZ");
	tzset();
	snprintf(zone_active, sizeof zone_active, "%s", name);
#endif
}

static void zone_restore(void)
{
#ifndef _WIN32
	if (!zone_changed) return;
	if (zone_had) setenv("TZ", zone_saved, 1);
	else unsetenv("TZ");
	tzset();
	free(zone_saved);
	zone_saved = NULL;
	zone_changed = 0;
	zone_active[0] = '\0';
#endif
}

/* Wall clock time t (its date replaced by day number dn when dn != INT64_MIN)
 * as a time_t. */
static time_t to_time(const itime *t, int64_t dn)
{
	int y = t->y, mo = t->mo, d = t->d;
	if (dn != INT64_MIN) civil_from_days(dn, &y, &mo, &d);
	struct tm tm = {0};
	tm.tm_year = y - 1900;
	tm.tm_mon = mo - 1;
	tm.tm_mday = d;
	tm.tm_isdst = -1;
	if (t->kind != T_DATE) {
		tm.tm_hour = t->h;
		tm.tm_min = t->mi;
		tm.tm_sec = t->s;
	}
	if (t->kind == T_UTC) return timegm(&tm);
	zone_set(t->kind == T_ZONE ? t->tz : "");
	return mktime(&tm);
}

/* ------------------------------------------------------------------ */
/* Values                                                              */

/* "20261208", "20261208T093000", "20261208T093000Z"; tzid from TZID=. */
static int parse_time(const char *v, const char *tzid, int date_only, itime *t)
{
	memset(t, 0, sizeof *t);
	while (*v == ' ') v++;
	int n = 0;
	if (sscanf(v, "%4d%2d%2d%n", &t->y, &t->mo, &t->d, &n) != 3 || n != 8) return -1;
	if (t->mo < 1 || t->mo > 12 || t->d < 1 || t->d > 31 || t->y < 1000) return -1;
	v += 8;
	if (date_only || *v != 'T') {
		t->kind = T_DATE;
		return 0;
	}
	if (sscanf(v + 1, "%2d%2d%2d%n", &t->h, &t->mi, &t->s, &n) != 3 || n != 6) return -1;
	if (t->h > 23 || t->mi > 59 || t->s > 60) return -1;
	v += 7;
	if (*v == 'Z' || *v == 'z') {
		t->kind = T_UTC;
	} else if (tzid && *tzid) {
		zone_name(t->tz, sizeof t->tz, tzid);
		t->kind = *t->tz ? (strcmp(t->tz, "UTC") ? T_ZONE : T_UTC) : T_FLOAT;
	} else {
		t->kind = T_FLOAT;
	}
	return 0;
}

/* DURATION: [+-]P nW nD T nH nM nS -> days and seconds. */
static int parse_duration(const char *v, long *days, long *secs)
{
	*days = *secs = 0;
	int sign = 1, in_time = 0;
	if (*v == '+' || *v == '-') sign = *v++ == '-' ? -1 : 1;
	if (*v++ != 'P') return -1;
	while (*v) {
		if (*v == 'T') { in_time = 1; v++; continue; }
		char *e;
		long x = strtol(v, &e, 10);
		if (e == v || x < 0 || x > 100000) return -1;
		v = e;
		switch (*v++) {
		case 'W': *days += x * 7; break;
		case 'D': *days += x; break;
		case 'H': if (!in_time) return -1; *secs += x * 3600; break;
		case 'M': if (!in_time) return -1; *secs += x * 60; break;
		case 'S': if (!in_time) return -1; *secs += x; break;
		default: return -1;
		}
	}
	*days *= sign;
	*secs *= sign;
	return 0;
}

/* TEXT: \n \N \, \; \\ undone. */
static char *unescape(const char *v)
{
	buf_t b = {0};
	for (; *v; v++) {
		if (*v == '\\' && v[1]) {
			v++;
			buf_addc(&b, *v == 'n' || *v == 'N' ? '\n' : *v);
		} else {
			buf_addc(&b, *v);
		}
	}
	buf_cstr(&b);
	return buf_steal(&b);
}

/* ------------------------------------------------------------------ */
/* Recurrence rules                                                    */

enum { F_NONE, F_DAILY, F_WEEKLY, F_MONTHLY, F_YEARLY };

typedef struct {
	int    freq, interval, count;
	int    has_until;
	itime  until;
	struct { int ord, wd; } byday[32];
	int    nbyday;
	int    bymd[32], nbymd;
	int    bymonth[12], nbymonth;
	int    setpos[8], nsetpos;
} rrule;

static int wd_code(const char *s)
{
	static const char *const w[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
	for (int i = 0; i < 7; i++)
		if (!strncasecmp(s, w[i], 2)) return i;
	return -1;
}

/* Comma lists of numbers into a[] (at most max); 0 and out of range skipped. */
static int num_list(const char *v, int *a, int max, int lo, int hi)
{
	int n = 0;
	while (*v && n < max) {
		char *e;
		long x = strtol(v, &e, 10);
		if (e == v) break;
		if (x != 0 && x >= lo && x <= hi) a[n++] = (int)x;
		v = *e == ',' ? e + 1 : e;
		if (*e != ',') break;
	}
	return n;
}

static int parse_rrule(const char *v, rrule *r)
{
	memset(r, 0, sizeof *r);
	r->interval = 1;
	char *dup = xstrdup(v), *save = NULL;
	for (char *p = strtok_r(dup, ";", &save); p; p = strtok_r(NULL, ";", &save)) {
		char *eq = strchr(p, '=');
		if (!eq) continue;
		*eq++ = '\0';
		if (!strcasecmp(p, "FREQ")) {
			r->freq = !strcasecmp(eq, "DAILY") ? F_DAILY : !strcasecmp(eq, "WEEKLY") ? F_WEEKLY
			        : !strcasecmp(eq, "MONTHLY") ? F_MONTHLY : !strcasecmp(eq, "YEARLY") ? F_YEARLY : F_NONE;
		} else if (!strcasecmp(p, "INTERVAL")) {
			r->interval = atoi(eq);
			if (r->interval < 1 || r->interval > 1000) r->interval = 1;
		} else if (!strcasecmp(p, "COUNT")) {
			r->count = atoi(eq);
			if (r->count < 1) r->count = 1;
		} else if (!strcasecmp(p, "UNTIL")) {
			r->has_until = parse_time(eq, NULL, 0, &r->until) == 0;
		} else if (!strcasecmp(p, "BYDAY")) {
			for (char *q = eq; *q && r->nbyday < 32;) {
				char *e;
				long ord = strtol(q, &e, 10);
				int wd = wd_code(e);
				if (wd < 0 || ord < -53 || ord > 53) break;
				r->byday[r->nbyday].ord = (int)ord;
				r->byday[r->nbyday++].wd = wd;
				q = e + 2;
				if (*q == ',') q++;
			}
		} else if (!strcasecmp(p, "BYMONTHDAY")) {
			r->nbymd = num_list(eq, r->bymd, 32, -31, 31);
		} else if (!strcasecmp(p, "BYMONTH")) {
			r->nbymonth = num_list(eq, r->bymonth, 12, 1, 12);
		} else if (!strcasecmp(p, "BYSETPOS")) {
			r->nsetpos = num_list(eq, r->setpos, 8, -366, 366);
		}
	}
	free(dup);
	return r->freq == F_NONE ? -1 : 0;
}

static int in_months(const rrule *r, int m)
{
	if (!r->nbymonth) return 1;
	for (int i = 0; i < r->nbymonth; i++)
		if (r->bymonth[i] == m) return 1;
	return 0;
}

static int cmp_i64(const void *a, const void *b)
{
	int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
	return x < y ? -1 : x > y;
}

/* Days (day numbers) of month y-m that the rule picks; d0 when it has no
 * BYDAY or BYMONTHDAY. */
static int month_days(const rrule *r, int y, int m, int d0, int64_t *out)
{
	int dim = days_in_month(y, m), n = 0;
	int64_t first = days_from_civil(y, m, 1);
	if (!r->nbyday && !r->nbymd) {
		if (d0 <= dim) out[n++] = first + d0 - 1;
		return n;
	}
	for (int d = 1; d <= dim; d++) {
		int64_t dn = first + d - 1;
		int ok = 1;
		if (r->nbymd) {
			ok = 0;
			for (int i = 0; i < r->nbymd; i++)
				if (r->bymd[i] == d || r->bymd[i] == d - dim - 1) ok = 1;
		}
		if (ok && r->nbyday) {
			ok = 0;
			int wd = weekday(dn);
			for (int i = 0; i < r->nbyday; i++) {
				if (r->byday[i].wd != wd) continue;
				int ord = r->byday[i].ord;
				if (!ord || (ord > 0 && (d - 1) / 7 + 1 == ord) || (ord < 0 && (dim - d) / 7 + 1 == -ord))
					ok = 1;
			}
		}
		if (ok) out[n++] = dn;
	}
	return n;
}

/* BYSETPOS: keep only the chosen positions of the sorted set. */
static int apply_setpos(const rrule *r, int64_t *c, int n)
{
	if (!r->nsetpos || !n) return n;
	int64_t keep[400];
	int k = 0;
	for (int i = 0; i < r->nsetpos && k < 400; i++) {
		int p = r->setpos[i];
		int idx = p > 0 ? p - 1 : n + p;
		if (idx >= 0 && idx < n) keep[k++] = c[idx];
	}
	qsort(keep, (size_t)k, sizeof *keep, cmp_i64);
	memcpy(c, keep, sizeof *keep * (size_t)k);
	return k;
}

/* The candidate days of period k (sorted). */
static int period_days(const rrule *r, int64_t d0n, int y0, int m0, int dd0, long k, int64_t *c)
{
	int n = 0;
	switch (r->freq) {
	case F_DAILY: {
		int64_t dn = d0n + (int64_t)k * r->interval;
		int y, m, d;
		civil_from_days(dn, &y, &m, &d);
		int ok = in_months(r, m);
		if (ok && r->nbymd) {
			int dim = days_in_month(y, m);
			ok = 0;
			for (int i = 0; i < r->nbymd; i++)
				if (r->bymd[i] == d || r->bymd[i] == d - dim - 1) ok = 1;
		}
		if (ok && r->nbyday) {
			ok = 0;
			for (int i = 0; i < r->nbyday; i++)
				if (r->byday[i].wd == weekday(dn)) ok = 1;
		}
		if (ok) c[n++] = dn;
		break;
	}
	case F_WEEKLY: {
		int64_t mon = d0n - weekday(d0n) + (int64_t)k * r->interval * 7;
		for (int w = 0; w < 7; w++) {
			int64_t dn = mon + w;
			int want = !r->nbyday && w == weekday(d0n);
			for (int i = 0; i < r->nbyday; i++)
				if (r->byday[i].wd == w) want = 1;
			int y, m, d;
			civil_from_days(dn, &y, &m, &d);
			if (want && in_months(r, m)) c[n++] = dn;
		}
		break;
	}
	case F_MONTHLY: {
		long mi = (long)(m0 - 1) + k * r->interval;
		int y = y0 + (int)(mi / 12), m = (int)(mi % 12) + 1;
		if (in_months(r, m)) n = month_days(r, y, m, dd0, c);
		break;
	}
	case F_YEARLY: {
		int y = y0 + (int)(k * r->interval);
		if (r->nbyday && !r->nbymonth && !r->nbymd) {
			/* BYDAY in the whole year: 20MO, -1FR ... or every such weekday */
			int64_t first = days_from_civil(y, 1, 1), last = days_from_civil(y, 12, 31);
			for (int64_t dn = first; dn <= last && n < 380; dn++)
				for (int i = 0; i < r->nbyday; i++) {
					int ord = r->byday[i].ord;
					if (r->byday[i].wd != weekday(dn)) continue;
					if (!ord || (ord > 0 && (dn - first) / 7 + 1 == ord) || (ord < 0 && (last - dn) / 7 + 1 == -ord)) {
						c[n++] = dn;
						break;
					}
				}
		} else {
			for (int m = 1; m <= 12; m++) {
				if (r->nbymonth ? !in_months(r, m) : m != m0) continue;
				n += month_days(r, y, m, dd0, c + n);
			}
		}
		break;
	}
	}
	qsort(c, (size_t)n, sizeof *c, cmp_i64);
	return apply_setpos(r, c, n);
}

/* ------------------------------------------------------------------ */
/* Events                                                              */

typedef struct {
	char  *uid, *summary, *location, *desc, *rrule, *organizer;
	buf_t  att;             /* attendees, one per line (ical_describe) */
	int    natt;
	itime  start, end, rid;
	int    has_start, has_end, has_rid, has_dur, cancelled;
	long   dur_days, dur_secs;
	itime *ex;
	int    nex;
} vev;

static void vev_free(vev *e)
{
	free(e->uid);
	free(e->summary);
	free(e->location);
	free(e->desc);
	free(e->rrule);
	free(e->organizer);
	buf_free(&e->att);
	free(e->ex);
}

/* A parameter's value from ";A=x;B="y"" (quotes removed), or "". */
static void param(const char *params, size_t plen, const char *name, char *out, size_t n)
{
	*out = '\0';
	size_t nl = strlen(name);
	for (size_t i = 0; i < plen; i++) {
		if (params[i] != ';' || i + 1 + nl >= plen || strncasecmp(params + i + 1, name, nl) ||
		    params[i + 1 + nl] != '=')
			continue;
		const char *v = params + i + 2 + nl, *e = params + plen;
		int q = v < e && *v == '"';
		if (q) v++;
		size_t k = 0;
		while (v + k < e && (q ? v[k] != '"' : v[k] != ';' && v[k] != ':')) k++;
		snprintf(out, n, "%.*s", (int)k, v);
		return;
	}
}

static void set_str(char **slot, const char *v)
{
	free(*slot);
	*slot = unescape(v);
}

/* ORGANIZER / ATTENDEE: "Name <address>" (or one of them), malloc'd. */
static char *person(const char *params, size_t plen, const char *v)
{
	char cn[200];
	param(params, plen, "CN", cn, sizeof cn);
	if (!strncasecmp(v, "mailto:", 7)) v += 7;
	buf_t b = {0};
	char *c = unescape(cn);
	if (*c && *v && strcasecmp(c, v)) buf_printf(&b, "%s <%s>", c, v);
	else buf_adds(&b, *c ? c : v);
	free(c);
	buf_cstr(&b);
	return buf_steal(&b);
}

/* PARTSTAT as words ("" for none or unknown) */
static const char *partstat(const char *ps)
{
	static const char *const map[][2] = {
		{"ACCEPTED", "accepted"}, {"DECLINED", "declined"}, {"TENTATIVE", "maybe"},
		{"NEEDS-ACTION", "no answer yet"}, {"DELEGATED", "delegated"},
	};
	for (size_t i = 0; i < sizeof map / sizeof *map; i++)
		if (!strcasecmp(ps, map[i][0])) return map[i][1];
	return "";
}

/* One logical (unfolded) line into an event. */
static void event_line(vev *e, char *line)
{
	/* NAME;PARAMS:VALUE - the ':' outside quotes */
	size_t nlen = strcspn(line, ";:");
	char *p = line + nlen, *colon = NULL;
	int q = 0;
	for (char *c = p; *c; c++) {
		if (*c == '"') q = !q;
		else if (*c == ':' && !q) { colon = c; break; }
	}
	if (!colon) return;
	const char *params = p;
	size_t plen = (size_t)(colon - p);
	const char *v = colon + 1;
	char name[32];
	snprintf(name, sizeof name, "%.*s", (int)(nlen < 31 ? nlen : 31), line);
	char tzid[128], vt[16];
	param(params, plen, "TZID", tzid, sizeof tzid);
	param(params, plen, "VALUE", vt, sizeof vt);
	int date_only = !strcasecmp(vt, "DATE");

	if (!strcasecmp(name, "UID")) set_str(&e->uid, v);
	else if (!strcasecmp(name, "SUMMARY")) set_str(&e->summary, v);
	else if (!strcasecmp(name, "LOCATION")) set_str(&e->location, v);
	else if (!strcasecmp(name, "DESCRIPTION")) set_str(&e->desc, v);
	else if (!strcasecmp(name, "RRULE")) { free(e->rrule); e->rrule = xstrdup(v); }
	else if (!strcasecmp(name, "ORGANIZER")) { free(e->organizer); e->organizer = person(params, plen, v); }
	else if (!strcasecmp(name, "ATTENDEE") && e->natt < 200) {
		char ps[32];
		param(params, plen, "PARTSTAT", ps, sizeof ps);
		char *who = person(params, plen, v);
		const char *st = partstat(ps);
		buf_printf(&e->att, "%s%s%s%s\n", who, *st ? " (" : "", st, *st ? ")" : "");
		e->natt++;
		free(who);
	}
	else if (!strcasecmp(name, "STATUS")) e->cancelled = !strncasecmp(v, "CANCELLED", 9);
	else if (!strcasecmp(name, "DTSTART")) e->has_start = parse_time(v, tzid, date_only, &e->start) == 0;
	else if (!strcasecmp(name, "DTEND")) e->has_end = parse_time(v, tzid, date_only, &e->end) == 0;
	else if (!strcasecmp(name, "RECURRENCE-ID")) e->has_rid = parse_time(v, tzid, date_only, &e->rid) == 0;
	else if (!strcasecmp(name, "DURATION")) e->has_dur = parse_duration(v, &e->dur_days, &e->dur_secs) == 0;
	else if (!strcasecmp(name, "EXDATE")) {
		for (const char *s = v; *s && e->nex < 2000;) {
			size_t k = strcspn(s, ",");
			char one[40];
			snprintf(one, sizeof one, "%.*s", (int)(k < 39 ? k : 39), s);
			itime t;
			if (parse_time(one, tzid, date_only, &t) == 0) {
				e->ex = xrealloc(e->ex, sizeof *e->ex * (size_t)(e->nex + 1));
				e->ex[e->nex++] = t;
			}
			s += k;
			if (*s == ',') s++;
		}
	}
}

/* Unfold the text and collect its VEVENTs (VALARMs etc. inside left out). */
static int parse_events(const char *text, size_t len, vev **out, char *method, size_t mn)
{
	if (method) *method = '\0';
	vev *ev = NULL;
	int n = 0, in_ev = 0, depth = 0;
	buf_t line = {0};
	size_t i = 0;
	while (i < len) {
		/* one logical line: CRLF/LF, a following line starting with a
		 * space or tab continues it */
		line.len = 0;
		for (;;) {
			size_t e = i;
			while (e < len && text[e] != '\n') e++;
			size_t l = e - i;
			if (l && text[i + l - 1] == '\r') l--;
			buf_add(&line, text + i, l);
			i = e < len ? e + 1 : e;
			if (i < len && (text[i] == ' ' || text[i] == '\t')) i++;
			else break;
		}
		char *s = buf_cstr(&line);
		if (!strncasecmp(s, "BEGIN:", 6)) {
			if (!in_ev && !strcasecmp(s + 6, "VEVENT")) {
				ev = xrealloc(ev, sizeof *ev * (size_t)(n + 1));
				memset(&ev[n], 0, sizeof *ev);
				n++;
				in_ev = 1;
				depth = 0;
			} else if (in_ev) {
				depth++;
			}
			continue;
		}
		if (!strncasecmp(s, "END:", 4)) {
			if (in_ev && depth) depth--;
			else if (in_ev && !strcasecmp(s + 4, "VEVENT")) in_ev = 0;
			continue;
		}
		if (in_ev && !depth) event_line(&ev[n - 1], s);
		else if (!in_ev && method && !strncasecmp(s, "METHOD:", 7)) snprintf(method, mn, "%s", s + 7);
	}
	buf_free(&line);
	*out = ev;
	return n;
}

static void add_event(cal_list *l, const vev *e, time_t s, time_t t, int allday, int cal)
{
	if (l->n == l->cap) {
		l->cap = l->cap ? l->cap * 2 : 64;
		l->ev = xrealloc(l->ev, sizeof *l->ev * (size_t)l->cap);
	}
	cal_event *c = &l->ev[l->n++];
	c->start = s;
	c->end = t;
	c->allday = allday;
	c->cal = cal;
	c->summary = xstrdup(e->summary ? e->summary : "(no title)");
	c->location = e->location && *e->location ? xstrdup(e->location) : NULL;
	c->description = e->desc && *e->desc ? xstrdup(e->desc) : NULL;
	c->uid = xstrdup(e->uid ? e->uid : "");
}

/* The end of an occurrence that starts on day dn at time s. */
static time_t occ_end(const vev *e, int64_t dn, time_t s, int64_t len_days, long len_secs)
{
	if (e->start.kind == T_DATE) return to_time(&e->start, dn + (len_days > 0 ? len_days : 1));
	return s + len_secs;
}

int ical_expand(const char *text, size_t len, time_t from, time_t to, int cal, cal_list *out)
{
	vev *ev;
	int n = parse_events(text, len, &ev, NULL, 0), added = 0;
	/* the range in days, with room for time zones and long events */
	struct tm tf, tt;
	localtime_r(&from, &tf);
	localtime_r(&to, &tt);
	int64_t from_day = days_from_civil(tf.tm_year + 1900, tf.tm_mon + 1, tf.tm_mday) - 2;
	int64_t to_day = days_from_civil(tt.tm_year + 1900, tt.tm_mon + 1, tt.tm_mday) + 2;

	/* changed occurrences: uid + the start they replace */
	time_t *rid = xcalloc((size_t)n + 1, sizeof *rid);
	for (int i = 0; i < n; i++)
		if (ev[i].has_rid) rid[i] = to_time(&ev[i].rid, INT64_MIN);

	for (int i = 0; i < n; i++) {
		vev *e = &ev[i];
		if (!e->has_start || e->cancelled) continue;
		int allday = e->start.kind == T_DATE;
		int64_t d0n = days_from_civil(e->start.y, e->start.mo, e->start.d);
		time_t s0 = to_time(&e->start, INT64_MIN);
		/* the length: DTEND, DURATION, else a day (dates) or nothing */
		int64_t len_days = 1;
		long len_secs = 0;
		if (e->has_end) {
			if (allday) len_days = days_from_civil(e->end.y, e->end.mo, e->end.d) - d0n;
			else len_secs = (long)(to_time(&e->end, INT64_MIN) - s0);
		} else if (e->has_dur) {
			if (allday) len_days = e->dur_days ? e->dur_days : 1;
			else len_secs = e->dur_days * 86400 + e->dur_secs;
		}
		if (len_secs < 0) len_secs = 0;
		if (len_days < 1) len_days = 1;
		int64_t span = allday ? len_days : len_secs / 86400 + 1;

		rrule r;
		if (e->has_rid || !e->rrule || parse_rrule(e->rrule, &r) != 0) {
			time_t t = occ_end(e, d0n, s0, len_days, len_secs);
			if (s0 < to && (t > from || (t == s0 && s0 >= from))) {
				add_event(out, e, s0, t, allday, cal);
				added++;
			}
			continue;
		}
		time_t *exs = xcalloc((size_t)e->nex + 1, sizeof *exs);
		for (int k = 0; k < e->nex; k++) exs[k] = to_time(&e->ex[k], INT64_MIN);
		int64_t until_day = INT64_MAX;
		time_t until = 0;
		if (r.has_until) {
			until = to_time(&r.until, INT64_MIN);
			until_day = days_from_civil(r.until.y, r.until.mo, r.until.d) + 1;
		}
		int64_t c[400];
		long emitted = 0;
		int done = 0;
		/* DTSTART is the first occurrence, even when the rule would not
		 * pick it; the rule's days come after it */
		for (long k = -1; !done && k < 200000; k++) {
			int nc;
			if (k < 0) {
				c[0] = d0n;
				nc = 1;
			} else {
				nc = period_days(&r, d0n, e->start.y, e->start.mo, e->start.d, k, c);
				if (nc == 0) {
					/* a period without days: stop when its start is past the end */
					if (r.freq == F_DAILY && d0n + (int64_t)k * r.interval > to_day) break;
					if (r.freq == F_WEEKLY && d0n + (int64_t)k * r.interval * 7 > to_day + 7) break;
					if (r.freq == F_MONTHLY && k * r.interval > (to_day - d0n) / 28 + 2) break;
					if (r.freq == F_YEARLY && k * r.interval > (to_day - d0n) / 365 + 2) break;
					continue;
				}
				if (c[0] > to_day || c[0] > until_day) break;
			}
			for (int j = 0; j < nc; j++) {
				int64_t dn = c[j];
				if (k >= 0 && dn <= d0n) continue;
				if (dn > to_day || dn > until_day) { done = 1; break; }
				emitted++;
				if (r.count && emitted > r.count) { done = 1; break; }
				if (dn + span < from_day) continue;          /* long before the range */
				time_t s = to_time(&e->start, dn);
				if (k >= 0 && r.has_until && s > until) { done = 1; break; }
				int skip = 0;
				for (int x = 0; x < e->nex && !skip; x++) skip = exs[x] == s;
				for (int x = 0; x < n && !skip; x++)
					skip = ev[x].has_rid && rid[x] == s && e->uid && ev[x].uid && !strcmp(ev[x].uid, e->uid);
				if (skip) continue;
				time_t t = occ_end(e, dn, s, len_days, len_secs);
				if (s < to && (t > from || (t == s && s >= from))) {
					add_event(out, e, s, t, allday, cal);
					added++;
				}
			}
		}
		free(exs);
	}
	free(rid);
	for (int i = 0; i < n; i++) vev_free(&ev[i]);
	free(ev);
	zone_restore();
	return added;
}

static int ev_cmp(const void *a, const void *b)
{
	const cal_event *x = a, *y = b;
	struct tm tx, ty;
	localtime_r(&x->start, &tx);
	localtime_r(&y->start, &ty);
	int dx = (tx.tm_year * 12 + tx.tm_mon) * 31 + tx.tm_mday, dy = (ty.tm_year * 12 + ty.tm_mon) * 31 + ty.tm_mday;
	if (dx != dy) return dx < dy ? -1 : 1;
	if (x->allday != y->allday) return x->allday ? -1 : 1;
	if (x->start != y->start) return x->start < y->start ? -1 : 1;
	return strcmp(x->summary, y->summary);
}

void cal_list_sort(cal_list *l)
{
	if (l->n > 1) qsort(l->ev, (size_t)l->n, sizeof *l->ev, ev_cmp);
}

void cal_list_free(cal_list *l)
{
	for (int i = 0; i < l->n; i++) {
		free(l->ev[i].summary);
		free(l->ev[i].location);
		free(l->ev[i].description);
		free(l->ev[i].uid);
	}
	free(l->ev);
	memset(l, 0, sizeof *l);
}

void ical_utc_stamp(char *out, size_t n, time_t t)
{
	struct tm tm;
	gmtime_r(&t, &tm);
	strftime(out, n, "%Y%m%dT%H%M%SZ", &tm);
}

long long ical_days(int y, int m, int d) { return days_from_civil(y, m, d); }
void ical_civil(long long dn, int *y, int *m, int *d) { civil_from_days(dn, y, m, d); }
int ical_weekday(long long dn) { return weekday(dn); }
int ical_days_in_month(int y, int m) { return days_in_month(y, m); }

/* ------------------------------------------------------------------ */
/* An invitation or .ics file in words                                 */

static const char *const WD3[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
static const char *const MO3[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/* "Mon 15 Dec 2026" (and " 10:00" with time) in local time */
static void fmt_day(buf_t *b, time_t t, int with_time)
{
	struct tm tm;
	localtime_r(&t, &tm);
	int64_t dn = days_from_civil(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
	buf_printf(b, "%s %d %s %d", WD3[weekday(dn)], tm.tm_mday, MO3[tm.tm_mon], tm.tm_year + 1900);
	if (with_time) buf_printf(b, " %02d:%02d", tm.tm_hour, tm.tm_min);
}

static int same_day(time_t a, time_t b)
{
	struct tm x, y;
	localtime_r(&a, &x);
	localtime_r(&b, &y);
	return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

/* RRULE in words: "every 2 weeks on Mon, Wed, until 31 Dec 2026" */
static void fmt_rule(buf_t *b, const rrule *r, time_t until)
{
	static const char *const unit[] = {"", "day", "week", "month", "year"};
	if (r->interval > 1) buf_printf(b, "every %d %ss", r->interval, unit[r->freq]);
	else buf_printf(b, "every %s", unit[r->freq]);
	static const char *const ordw[] = {"last", "first", "second", "third", "fourth", "fifth"};
	for (int i = 0; i < r->nbyday; i++) {
		int o = r->byday[i].ord;
		buf_adds(b, i ? ", " : " on ");
		if (o == -1 || (o >= 1 && o <= 5)) buf_printf(b, "the %s ", ordw[o < 0 ? 0 : o]);
		else if (o) buf_printf(b, "%d. ", o);
		buf_adds(b, WD3[r->byday[i].wd]);
	}
	for (int i = 0; i < r->nbymd; i++) buf_printf(b, "%s%d", i ? ", " : " on day ", r->bymd[i]);
	for (int i = 0; i < r->nbymonth; i++) buf_printf(b, "%s%s", i ? ", " : " in ", MO3[r->bymonth[i] - 1]);
	if (r->count) buf_printf(b, ", %d times", r->count);
	else if (r->has_until) {
		buf_adds(b, ", until ");
		fmt_day(b, until, 0);
	}
}

/* Indent text after the first line (labels are 11 wide); at most max lines. */
static void add_field(buf_t *b, const char *label, const char *text, int max)
{
	if (!text || !*text) return;
	buf_printf(b, "%-11s", label);
	int lines = 0;
	for (const char *s = text; *s && lines < max; lines++) {
		size_t k = strcspn(s, "\n");
		size_t l = k;
		while (l && (s[l - 1] == '\r' || s[l - 1] == ' ')) l--;
		if (lines && l) buf_adds(b, "           ");
		buf_add(b, s, l);
		buf_addc(b, '\n');
		s += k;
		if (*s) s++;
		if (lines + 1 == max && *s) buf_adds(b, "           ...\n");
	}
}

#define DESCRIBE_MAX 5      /* events described; the rest are counted */

char *ical_describe(const char *text, size_t len)
{
	vev *ev;
	char method[32];
	int n = parse_events(text, len, &ev, method, sizeof method);
	if (n == 0) {
		free(ev);
		return NULL;
	}
	/* times first: to_time changes TZ, the formatting is in local time */
	time_t *st = xcalloc((size_t)n + 1, sizeof *st), *en = xcalloc((size_t)n + 1, sizeof *en);
	time_t *un = xcalloc((size_t)n + 1, sizeof *un);
	rrule *rr = xcalloc((size_t)n + 1, sizeof *rr);
	int *hasr = xcalloc((size_t)n + 1, sizeof *hasr);
	for (int i = 0; i < n && i < DESCRIBE_MAX; i++) {
		vev *e = &ev[i];
		if (!e->has_start) continue;
		st[i] = to_time(&e->start, INT64_MIN);
		if (e->has_end) en[i] = to_time(&e->end, INT64_MIN);
		else if (e->has_dur) en[i] = st[i] + e->dur_days * 86400 + e->dur_secs;
		else en[i] = e->start.kind == T_DATE ? st[i] + 86400 : st[i];
		if (e->rrule && parse_rrule(e->rrule, &rr[i]) == 0) {
			hasr[i] = 1;
			if (rr[i].has_until) un[i] = to_time(&rr[i].until, INT64_MIN);
		}
	}
	zone_restore();

	buf_t b = {0};
	const char *kind = !strcasecmp(method, "REQUEST") ? "Invitation"
	                 : !strcasecmp(method, "CANCEL") ? "Cancelled"
	                 : !strcasecmp(method, "REPLY") ? "Reply to an invitation"
	                 : !strcasecmp(method, "COUNTER") ? "Proposal for a new time"
	                 : n == 1 ? "Calendar event" : "Calendar";
	if (n > 1) buf_printf(&b, "---------- %s: %d events ----------\n", kind, n);
	else buf_printf(&b, "---------- %s ----------\n", kind);
	for (int i = 0; i < n && i < DESCRIBE_MAX; i++) {
		vev *e = &ev[i];
		if (i) buf_addc(&b, '\n');
		buf_t w = {0};
		add_field(&b, "What", e->summary && *e->summary ? e->summary : "(no title)", 3);
		if (e->has_start) {
			int allday = e->start.kind == T_DATE;
			fmt_day(&w, st[i], !allday);
			if (allday) {
				if (en[i] - st[i] > 86400 + 3600) {     /* more days; DTEND is the day after */
					buf_adds(&w, " - ");
					fmt_day(&w, en[i] - 86400, 0);
				}
				buf_adds(&w, " (all day)");
			} else if (en[i] > st[i]) {
				if (same_day(st[i], en[i] - 1)) {
					struct tm tm;
					localtime_r(&en[i], &tm);
					buf_printf(&w, "-%02d:%02d", tm.tm_hour, tm.tm_min);
				} else {
					buf_adds(&w, " - ");
					fmt_day(&w, en[i], 1);
				}
			}
			if (e->cancelled) buf_adds(&w, "  CANCELLED");
			buf_cstr(&w);
			add_field(&b, "When", w.d, 1);
			if (hasr[i] && !e->has_rid) {
				w.len = 0;
				fmt_rule(&w, &rr[i], un[i]);
				buf_cstr(&w);
				add_field(&b, "Repeats", w.d, 1);
			}
		}
		add_field(&b, "Where", e->location, 3);
		add_field(&b, "Organizer", e->organizer, 1);
		if (e->natt) {
			buf_cstr(&e->att);
			add_field(&b, e->natt > 1 ? "Attendees" : "Attendee", e->att.d, 12);
		}
		add_field(&b, "Details", e->desc, 25);
		buf_free(&w);
	}
	if (n > DESCRIBE_MAX) buf_printf(&b, "\n... and %d more events\n", n - DESCRIBE_MAX);

	for (int i = 0; i < n; i++) vev_free(&ev[i]);
	free(ev);
	free(st);
	free(en);
	free(un);
	free(rr);
	free(hasr);
	buf_cstr(&b);
	return buf_steal(&b);
}

int ical_first_start(const char *text, size_t len, time_t *start)
{
	vev *ev;
	int n = parse_events(text, len, &ev, NULL, 0), found = 0;
	for (int i = 0; i < n; i++) {
		if (!ev[i].has_start) continue;
		time_t t = to_time(&ev[i].start, INT64_MIN);
		if (!found || t < *start) *start = t;
		found = 1;
	}
	zone_restore();
	for (int i = 0; i < n; i++) vev_free(&ev[i]);
	free(ev);
	return found ? 0 : -1;
}
