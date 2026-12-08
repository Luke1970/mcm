/* cal.c - the calendar screen (F2): day, week and month view (see cal.h)
 *
 *   v              day -> week -> month -> day
 *   Left/Right     a day back / on;  Up/Down: a week (day view: the events)
 *   PgUp/PgDn      the previous / next day, week or month
 *   t, Home        today
 *   Enter          the day (month, week view); the event's details (day view)
 *   r              read the calendars again
 *   c              set up calendars (add, change, remove)
 *   Esc, q, F2     back to the mail
 *
 * Only reads: nothing is changed in the calendars.
 */
#include "cal.h"

#if MCM_CALENDAR
#include "mcm.h"
#include "caldav.h"
#include "http.h"
#include "ical.h"

enum { V_DAY, V_WEEK, V_MONTH };
enum { K_UNKNOWN, K_CALDAV, K_ICS, K_FILE };

/* What is known about calendars[i] during this run. */
typedef struct {
	int         kind;
	caldav_cal *cals;           /* CalDAV: the calendars found */
	int         ncals;
	buf_t       ics;            /* .ics address or file: all of it, read once */
	int         ics_loaded;
	net_trust   trust;
	char       *pass;           /* typed or decrypted; memory only */
	int         typed;          /* pass was typed: offer to store it */
	int         off;            /* failed or cancelled: skipped until r */
	char        err[400];
} srcstate;

static struct {
	int       inited;
	srcstate  s[MAX_CALENDARS];
	char    **names;            /* event.cal -> the calendar's name */
	int       nnames;
	cal_list  ev;
	time_t    lfrom, lto;       /* the loaded range */
	int       loaded;
	long long cur, today;       /* day numbers */
	int       view;
	int       sel, top;         /* day view: the selected event, the first row shown */
	char      status[400];
	/* cal_show_ics: an invitation or .ics attachment shown with the rest */
	const char *xdata;
	size_t    xlen;
	char      xname[128];
	int       xon, xcal;
} C;

static const char *const MONTHS[] = {"January", "February", "March", "April", "May", "June", "July",
                                     "August", "September", "October", "November", "December"};
static const char *const DAYS[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};

static const ui_menuitem cal_menu[] = {
	{"Esc=Back", UI_HOT_KEYNAME, 27}, {"View", 0, 'v'}, {"Today", 0, 't'},
	{"Reload", 0, 'r'}, {"Calendars", 0, 'c'}, {"?=Keys", UI_HOT_KEYNAME, '?'},
};
#define NCAL_MENU (int)(sizeof cal_menu / sizeof *cal_menu)

static void cal_draw(void);

/* The color of an event: the shown attachment's stand out. */
static short ev_pair(const cal_event *e)
{
	if (C.xon && e->cal == C.xcal) return CP_HOTKEY;
	return e->allday ? CP_HEADER : CP_NORMAL;
}

/* ------------------------------------------------------------------ */
/* Days                                                                */

static long long day_of(time_t t)
{
	struct tm tm;
	localtime_r(&t, &tm);
	return ical_days(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}

static time_t day_start(long long dn)
{
	int y, m, d;
	ical_civil(dn, &y, &m, &d);
	struct tm tm = {0};
	tm.tm_year = y - 1900;
	tm.tm_mon = m - 1;
	tm.tm_mday = d;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

/* The first day of the month view of the month of dn (a Monday). */
static long long grid_start(long long dn)
{
	int y, m, d;
	ical_civil(dn, &y, &m, &d);
	long long first = ical_days(y, m, 1);
	return first - ical_weekday(first);
}

/* Does event e take place on day dn? */
static int on_day(const cal_event *e, long long dn)
{
	long long a = day_of(e->start);
	long long b = e->end > e->start ? day_of(e->end - 1) : a;
	return dn >= a && dn <= b;
}

static void fmt_hm(char *out, size_t n, time_t t)
{
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, n, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

/* "09:30-10:30", "09:30", "all day"; on a later day of a long event the
 * times that are not on that day are left out ("-10:30", "...") */
static void when(char *out, size_t n, const cal_event *e, long long dn)
{
	if (e->allday) { snprintf(out, n, "all day"); return; }
	char a[8], b[8];
	fmt_hm(a, sizeof a, e->start);
	fmt_hm(b, sizeof b, e->end);
	int starts = day_of(e->start) == dn, ends = e->end > e->start && day_of(e->end - 1) == dn;
	if (e->end <= e->start) snprintf(out, n, "%s", a);
	else if (starts && ends) snprintf(out, n, "%s-%s", a, b);
	else if (starts) snprintf(out, n, "%s-", a);
	else if (ends) snprintf(out, n, "-%s", b);
	else snprintf(out, n, "all day");
}

/* ------------------------------------------------------------------ */
/* Passwords                                                           */

static void cal_aad(const calsrc_t *c, char *out, size_t n)
{
	snprintf(out, n, "caldav %.250s@%.700s", c->user, c->url);
}

/* After a login with a typed password: store it if wanted. */
static void offer_cal_store(int i)
{
	calsrc_t *c = &calsrcs[i];
	srcstate *s = &C.s[i];
	if (!s->typed || !s->pass || c->store == STORE_NO) return;
	s->typed = 0;
	int c0 = 0;
	if (c->store == STORE_ASK) {
		char l0[400];
		snprintf(l0, sizeof l0, "Store the password of calendar %.60s encrypted (scrypt AES-256-GCM) on disk?",
		         c->name);
		const char *lines[] = {l0};
		static const ui_menuitem b[] = {
			{"Store encrypted", 0, 's'}, {"Not now", 0, 'n'}, {"Don't ask again", 0, 'd'},
		};
		c0 = ui_choice_dialog("Password", lines, 1, b, 3, 1, 0, cal_draw);
		if (c0 == 2) {
			c->store = STORE_NO;
			config_save();
		}
		if (c0 != 0) return;
	}
	if (get_master("It encrypts the passwords stored on disk", cal_draw) != 0) return;
	ui_progress("Encrypting ...", cal_draw);
	char aad[1100];
	cal_aad(c, aad, sizeof aad);
	char *e = vault_encrypt(master, aad, s->pass);
	if (!e) return;
	set_secret(&c->pass_enc, e);
	c->store = STORE_YES;
	config_save();
}

/* The password for calendars[i]: the stored one, else asked (with the user
 * name, which may be changed). -1: cancelled. */
static int get_pass(int i, const char *why)
{
	calsrc_t *c = &calsrcs[i];
	srcstate *s = &C.s[i];
	if (s->pass) return 0;
	if (c->pass_enc && !why) {
		char w[120];
		snprintf(w, sizeof w, "For the stored password of calendar %.40s", c->name);
		if (get_master(w, cal_draw) == 0) {
			char aad[1100];
			cal_aad(c, aad, sizeof aad);
			s->pass = vault_decrypt(master, aad, c->pass_enc);
			if (s->pass) return 0;
			why = "The stored password is for another address/user; type it";
		}
	}
	char user[256], pw[256] = "", title[120];
	snprintf(user, sizeof user, "%s", c->user);
	snprintf(title, sizeof title, "Calendar %.60s", c->name);
	ui_field f[] = {
		{"User", user, sizeof user, 0, 0},
		{"Password", pw, sizeof pw, 1, 0},
	};
	if (ui_input_dialog(title, f, 2, why ? why : c->url, cal_draw) < 0) return -1;
	if (strcmp(user, c->user)) {
		snprintf(c->user, sizeof c->user, "%s", str_trim(user));
		set_secret(&c->pass_enc, NULL);       /* it was for the other user */
		config_save();
	}
	s->pass = xstrdup(pw);
	s->typed = 1;
	memset(pw, 0, sizeof pw);
	return 0;
}

static void forget_pass(srcstate *s)
{
	vault_free(s->pass);
	s->pass = NULL;
}

/* ------------------------------------------------------------------ */
/* Reading                                                             */

static int is_path(const char *u)
{
	return *u == '/' || *u == '~' || *u == '.' || !strncasecmp(u, "file://", 7)
#ifdef _WIN32
	       || (isalpha((unsigned char)u[0]) && u[1] == ':') || *u == '\\'
#endif
	    ;
}

/* Does the address name an .ics file (the path ends in .ics)? */
static int is_ics_url(const char *u)
{
	if (!strncasecmp(u, "webcal", 6)) return 1;
	size_t n = strcspn(u, "?#");
	return n > 4 && !strncasecmp(u + n - 4, ".ics", 4);
}

static int looks_ical(const buf_t *b)
{
	return b->len >= 15 && strstr(buf_cstr((buf_t *)b), "BEGIN:VCALENDAR") != NULL;
}

static void progress(const calsrc_t *c, const char *what)
{
	char m[300];
	snprintf(m, sizeof m, "Calendar %.60s: %s ...", c->name, what);
	ui_progress(m, cal_draw);
}

/* GET an .ics address into s->ics. */
static int get_ics(int i)
{
	calsrc_t *c = &calsrcs[i];
	srcstate *s = &C.s[i];
	for (int tries = 0; tries < 4; tries++) {
		if (*c->user && get_pass(i, tries ? "Wrong user or password" : NULL) != 0) return -1;
		progress(c, "reading");
		http_resp r;
		if (http_request("GET", c->url, c->user, s->pass, NULL, NULL, 0, &s->trust, &r, s->err,
		                 sizeof s->err) != 0)
			return -1;
		if (r.status == 401 && tries < 3) {
			http_resp_free(&r);
			forget_pass(s);
			if (!*c->user) {
				if (get_pass(i, "The server asks for a user and password") != 0) return -1;
			}
			continue;
		}
		if (r.status != 200 || !looks_ical(&r.body)) {
			snprintf(s->err, sizeof s->err, r.status != 200 ? "the server answered %d" : "no iCalendar data there",
			         r.status);
			http_resp_free(&r);
			return -1;
		}
		buf_free(&s->ics);
		s->ics = r.body;
		r.body = (buf_t){0};
		http_resp_free(&r);
		s->ics_loaded = 1;
		offer_cal_store(i);
		return 0;
	}
	snprintf(s->err, sizeof s->err, "login failed");
	return -1;
}

static int read_file(int i)
{
	calsrc_t *c = &calsrcs[i];
	srcstate *s = &C.s[i];
	char path[1100];
	expand_home(path, sizeof path, strncasecmp(c->url, "file://", 7) ? c->url : c->url + 7);
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(s->err, sizeof s->err, "%.300s: %s", path, strerror(errno));
		return -1;
	}
	buf_free(&s->ics);
	char b[65536];
	size_t n;
	while ((n = fread(b, 1, sizeof b, f)) > 0 && s->ics.len < (64u << 20)) buf_add(&s->ics, b, n);
	fclose(f);
	s->ics_loaded = 1;
	return 0;
}

/* Find out what calendars[i] is (and its calendars). -1: s->err says why. */
static int prepare(int i)
{
	calsrc_t *c = &calsrcs[i];
	srcstate *s = &C.s[i];
	if (s->kind != K_UNKNOWN) return 0;
	if (is_path(c->url)) {
		s->kind = K_FILE;
		return 0;
	}
	char host[256], port[16], path[2048];
	if (http_url_split(c->url, host, sizeof host, port, sizeof port, path, sizeof path) != 0) {
		snprintf(s->err, sizeof s->err, "use an https:// or webcal:// address, or a file");
		return -1;
	}
	if (!s->trust.fn) s->trust.fn = cert_check;
	if (is_ics_url(c->url)) {
		s->kind = K_ICS;
		return 0;
	}
	const char *why = NULL;
	for (int tries = 0; tries < 4; tries++) {
		if (*c->user && get_pass(i, why) != 0) return -1;
		progress(c, "looking for calendars");
		int st;
		caldav_cal *cals;
		int n;
		if (caldav_discover(c->url, c->user, s->pass, &s->trust, &cals, &n, &st, s->err, sizeof s->err) != 0)
			return -1;
		if (st == 401) {
			free(cals);
			forget_pass(s);
			why = *c->user ? "Wrong user or password" : "The server asks for a user and password";
			if (!*c->user && get_pass(i, why) != 0) return -1;
			continue;
		}
		if (st == 207) {
			if (!n) {
				snprintf(s->err, sizeof s->err, "no calendars with events found there");
				return -1;
			}
			s->kind = K_CALDAV;
			s->cals = cals;
			s->ncals = n;
			offer_cal_store(i);
			return 0;
		}
		/* no CalDAV: maybe an iCalendar file without .ics in its name */
		free(cals);
		s->kind = K_ICS;
		if (get_ics(i) == 0) return 0;
		s->kind = K_UNKNOWN;
		snprintf(s->err, sizeof s->err, "no CalDAV (%d) and no iCalendar data at this address", st);
		return -1;
	}
	snprintf(s->err, sizeof s->err, "login failed");
	return -1;
}

static int add_name(const char *a, const char *b)
{
	C.names = xrealloc(C.names, sizeof *C.names * (size_t)(C.nnames + 1));
	buf_t n = {0};
	buf_printf(&n, "%s%s%s", a, b ? ": " : "", b ? b : "");
	buf_cstr(&n);
	C.names[C.nnames] = buf_steal(&n);
	return C.nnames++;
}

/* Read the events of every calendar for [from, to). */
static void load(time_t from, time_t to)
{
	cal_list_free(&C.ev);
	for (int i = 0; i < C.nnames; i++) free(C.names[i]);
	free(C.names);
	C.names = NULL;
	C.nnames = 0;
	C.status[0] = '\0';
	int failed = 0;
	for (int i = 0; i < ncalsrcs; i++) {
		calsrc_t *c = &calsrcs[i];
		srcstate *s = &C.s[i];
		if (s->off) { failed++; continue; }
		if (prepare(i) != 0) {
			s->off = 1;
			failed++;
			snprintf(C.status, sizeof C.status, "%.60s: %.300s", c->name, *s->err ? s->err : "cancelled");
			continue;
		}
		if (s->kind == K_CALDAV) {
			for (int k = 0; k < s->ncals; k++) {
				int cal = add_name(c->name, s->ncals > 1 ? s->cals[k].name : NULL);
				char what[200];
				snprintf(what, sizeof what, "reading %.100s", s->cals[k].name);
				progress(c, what);
				buf_t ics = {0};
				int st;
				if (caldav_fetch(s->cals[k].url, c->user, s->pass, &s->trust, from, to, &ics, &st, s->err,
				                 sizeof s->err) != 0) {
					if (st == 401) snprintf(s->err, sizeof s->err, "the password is not accepted (any more)");
					snprintf(C.status, sizeof C.status, "%.60s: %.300s", c->name, s->err);
					failed++;
				} else {
					ical_expand(ics.d ? ics.d : "", ics.len, from, to, cal, &C.ev);
				}
				buf_free(&ics);
			}
		} else {
			int cal = add_name(c->name, NULL);
			if (!s->ics_loaded && (s->kind == K_FILE ? read_file(i) : get_ics(i)) != 0) {
				s->off = 1;
				failed++;
				snprintf(C.status, sizeof C.status, "%.60s: %.300s", c->name, *s->err ? s->err : "cancelled");
				continue;
			}
			ical_expand(s->ics.d ? s->ics.d : "", s->ics.len, from, to, cal, &C.ev);
		}
	}
	if (C.xon) {
		C.xcal = add_name(C.xname, NULL);
		ical_expand(C.xdata, C.xlen, from, to, C.xcal, &C.ev);
	}
	cal_list_sort(&C.ev);
	C.lfrom = from;
	C.lto = to;
	C.loaded = 1;
	if (failed > 1) snprintf(C.status + strlen(C.status), sizeof C.status - strlen(C.status),
	                         " (and %d more, r: try again)", failed - 1);
}

/* Load when the view needs days outside the loaded range: the month of the
 * cursor with the months around it. */
static void ensure_loaded(void)
{
	long long gs = grid_start(C.cur);
	time_t need_from = day_start(C.view == V_MONTH ? gs : C.cur - 7);
	time_t need_to = day_start(C.view == V_MONTH ? gs + 42 : C.cur + 8);
	if (C.loaded && need_from >= C.lfrom && need_to <= C.lto) return;
	load(day_start(gs - 42), day_start(gs + 84));
}

/* r: everything again (calendars that failed are tried again). */
static void reload(void)
{
	for (int i = 0; i < ncalsrcs; i++) {
		srcstate *s = &C.s[i];
		s->off = 0;
		s->err[0] = '\0';
		s->ics_loaded = 0;
		if (s->kind == K_ICS || s->kind == K_FILE) s->kind = K_UNKNOWN;
	}
	C.loaded = 0;
	ensure_loaded();
}

static void state_free(srcstate *s)
{
	free(s->cals);
	buf_free(&s->ics);
	net_trust_free(&s->trust);
	vault_free(s->pass);
	memset(s, 0, sizeof *s);
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */

/* The events of day dn (indexes into C.ev), at most max. */
static int day_events(long long dn, int *out, int max)
{
	int n = 0;
	for (int i = 0; i < C.ev.n && n < max; i++)
		if (on_day(&C.ev.ev[i], dn)) out[n++] = i;
	return n;
}

/* A rule line with the day in it: "─ 8 ────────" */
static void day_rule(int y, int x, int w, const char *label, attr_t a, short pair)
{
	char line[1024];
	size_t o = 0;
	for (int k = 0; k < w && o + 4 < sizeof line; k++) {
		memcpy(line + o, "─", 3);
		o += 3;
	}
	line[o] = '\0';
	ui_puts(y, x, line, w, 0, CP_NORMAL);
	if (w > 2) ui_puts(y, x + 1, label, (int)strlen(label) < w - 1 ? (int)strlen(label) : w - 1, a, pair);
}

/* The attributes of a day's label. */
static void day_look(long long dn, int other_month, attr_t *a, short *pair)
{
	*a = 0;
	*pair = CP_NORMAL;
	if (other_month) *a = A_DIM;
	if (dn == C.today) { *a = A_BOLD; *pair = CP_HOTKEY; }
	if (dn == C.cur) { *a = A_BOLD; *pair = CP_HIGHLIGHT; }
}

/* One cell: the rule with the day, then its events, one per line. */
static void draw_cell(int y, int x, int w, int h, long long dn, const char *label, int other_month)
{
	attr_t a;
	short pair;
	day_look(dn, other_month, &a, &pair);
	day_rule(y, x, w, label, a, pair);
	int idx[200];
	int n = day_events(dn, idx, 200);
	int rows = h - 1;
	for (int r = 0; r < rows; r++) {
		int yy = y + 1 + r;
		if (r >= n) { ui_puts(yy, x, "", w, 0, CP_NORMAL); continue; }
		if (r == rows - 1 && n > rows) {
			char more[32];
			snprintf(more, sizeof more, "+%d more", n - r);
			ui_puts(yy, x, more, w, A_DIM, CP_NORMAL);
			continue;
		}
		const cal_event *e = &C.ev.ev[idx[r]];
		char t[1200];
		if (e->allday || day_of(e->start) != dn) snprintf(t, sizeof t, "%s", e->summary);
		else {
			char hm[8];
			fmt_hm(hm, sizeof hm, e->start);
			snprintf(t, sizeof t, "%s %s", hm, e->summary);
		}
		ui_puts(yy, x, t, w, 0, ev_pair(e));
	}
}

static void draw_month(int top, int left, int W, int H)
{
	int y0, m0, d0;
	ical_civil(C.cur, &y0, &m0, &d0);
	long long gs = grid_start(C.cur);
	for (int c = 0; c < 7; c++) {
		int x = left + c * W / 7, w = (c + 1) * W / 7 - c * W / 7;
		char name[16];
		snprintf(name, sizeof name, "%.*s", w >= 10 ? 9 : 3, DAYS[c]);
		ui_puts(top, x, name, w, A_BOLD, CP_NORMAL);
	}
	int rh = (H - 1) / 6;
	if (rh < 2) rh = 2;
	for (int r = 0; r < 6; r++) {
		int y = top + 1 + r * rh, h = r == 5 ? H - 1 - 5 * rh : rh;
		if (y >= top + H) break;
		for (int c = 0; c < 7; c++) {
			int x = left + c * W / 7, w = (c + 1) * W / 7 - c * W / 7;
			long long dn = gs + r * 7 + c;
			int y1, m1, d1;
			ical_civil(dn, &y1, &m1, &d1);
			char label[16];
			snprintf(label, sizeof label, " %d ", d1);
			/* a gap of one column between the cells */
			draw_cell(y, x, w - 1, h, dn, label, m1 != m0);
			for (int k = 0; k < h; k++) ui_puts(y + k, x + w - 1, k ? " " : "─", 1, 0, CP_NORMAL);
		}
	}
}

/* Text of up to `lines` lines of width w from s (wrapped at spaces). */
static int wrap_lines(const char *s, int w, char out[][256], int lines)
{
	int n = 0;
	wchar_t *ws;
	size_t wn = utf8_to_wcs(s, strlen(s), &ws);
	size_t i = 0;
	while (i < wn && n < lines) {
		size_t j = i, last_sp = 0;
		int cw = 0;
		while (j < wn && ws[j] != L'\n' && cw + ui_wcwidth(ws[j]) <= w) {
			cw += ui_wcwidth(ws[j]);
			if (ws[j] == L' ') last_sp = j;
			j++;
		}
		if (j < wn && ws[j] != L'\n' && last_sp > i) j = last_sp;
		buf_t b = {0};
		for (size_t k = i; k < j; k++) utf8_put(&b, (uint32_t)ws[k]);
		snprintf(out[n++], 256, "%s", b.d ? buf_cstr(&b) : "");
		buf_free(&b);
		i = j;
		while (i < wn && (ws[i] == L' ' || ws[i] == L'\n')) i++;
		if (j == i && i < wn && cw == 0) i++;          /* a character wider than w */
	}
	free(ws);
	return n;
}

static void draw_week(int top, int left, int W, int H)
{
	long long mon = C.cur - ical_weekday(C.cur);
	for (int c = 0; c < 7; c++) {
		int x = left + c * W / 7, w = (c + 1) * W / 7 - c * W / 7 - 1;
		long long dn = mon + c;
		int y, m, d;
		ical_civil(dn, &y, &m, &d);
		char label[48];
		if (w >= 16) snprintf(label, sizeof label, " %.3s %d %.3s ", DAYS[c], d, MONTHS[m - 1]);
		else snprintf(label, sizeof label, " %.2s %d ", DAYS[c], d);
		attr_t a;
		short pair;
		day_look(dn, 0, &a, &pair);
		day_rule(top, x, w, label, a, pair);
		ui_puts(top, x + w, "─", 1, 0, CP_NORMAL);
		int idx[200];
		int n = day_events(dn, idx, 200), row = 1;
		for (int k = 0; k < n && row < H; k++) {
			const cal_event *e = &C.ev.ev[idx[k]];
			int left_rows = H - row;
			if (left_rows == 1 && k < n - 1) {
				char more[32];
				snprintf(more, sizeof more, "+%d more", n - k);
				ui_puts(top + row++, x, more, w, A_DIM, CP_NORMAL);
				break;
			}
			if (!e->allday && day_of(e->start) == dn) {
				char t[24];
				when(t, sizeof t, e, dn);
				ui_puts(top + row++, x, t, w, A_BOLD, CP_NORMAL);
				if (row >= H) break;
			}
			char lines[3][256];
			int nl = wrap_lines(e->summary, w, lines, H - row < 2 ? 1 : 2);
			for (int l = 0; l < nl && row < H; l++)
				ui_puts(top + row++, x, lines[l], w, 0, ev_pair(e));
		}
		for (; row < H; row++) ui_puts(top + row, x, "", w, 0, CP_NORMAL);
	}
}

/* Day view: rows of (event, line); the first line has the time. */
static void draw_day(int top, int left, int W, int H)
{
	int idx[500];
	int n = day_events(C.cur, idx, 500);
	if (C.sel >= n) C.sel = n - 1;
	if (C.sel < 0) C.sel = 0;
	if (!n) {
		ui_puts(top + 1, left + 2, C.loaded ? "No events." : "", W - 2, A_DIM, CP_NORMAL);
		return;
	}
	/* rows per event: 1, plus 1 for a location */
	int rows_of[500], first_row[500], total = 0;
	for (int k = 0; k < n; k++) {
		first_row[k] = total;
		rows_of[k] = 1 + (C.ev.ev[idx[k]].location != NULL);
		total += rows_of[k];
	}
	if (first_row[C.sel] < C.top) C.top = first_row[C.sel];
	if (first_row[C.sel] + rows_of[C.sel] > C.top + H) C.top = first_row[C.sel] + rows_of[C.sel] - H;
	if (C.top < 0) C.top = 0;
	int tw = 13;
	for (int k = 0; k < n; k++) {
		const cal_event *e = &C.ev.ev[idx[k]];
		int r = first_row[k] - C.top;
		if (r + rows_of[k] <= 0 || r >= H) continue;
		short pair = k == C.sel ? CP_HIGHLIGHT : CP_NORMAL;
		char t[24];
		when(t, sizeof t, e, C.cur);
		if (r >= 0) {
			ui_puts(top + r, left, " ", 1, 0, pair);
			ui_puts(top + r, left + 1, t, tw, k == C.sel ? A_BOLD : 0, pair);
			ui_puts(top + r, left + 1 + tw, e->summary, W - 1 - tw, e->allday ? A_BOLD : 0,
			        k == C.sel ? pair : ev_pair(e));
		}
		if (e->location && r + 1 >= 0 && r + 1 < H) {
			ui_puts(top + r + 1, left, "", 1 + tw, 0, pair);
			ui_puts(top + r + 1, left + 1 + tw, e->location, W - 1 - tw, A_DIM, pair);
		}
	}
	/* more above / below */
	if (C.top > 0) ui_puts(top, left + W - 1, "↑", 1, A_BOLD, CP_NORMAL);
	if (C.top + H < total) ui_puts(top + H - 1, left + W - 1, "↓", 1, A_BOLD, CP_NORMAL);
}

static void title(char *out, size_t n)
{
	int y, m, d;
	ical_civil(C.cur, &y, &m, &d);
	if (C.view == V_MONTH) {
		snprintf(out, n, " %s %d ", MONTHS[m - 1], y);
	} else if (C.view == V_DAY) {
		snprintf(out, n, " %s %d %s %d ", DAYS[ical_weekday(C.cur)], d, MONTHS[m - 1], y);
	} else {
		long long mon = C.cur - ical_weekday(C.cur);
		int y1, m1, d1, y2, m2, d2;
		ical_civil(mon, &y1, &m1, &d1);
		ical_civil(mon + 6, &y2, &m2, &d2);
		/* ISO week: the one with this week's Thursday in it */
		long long thu = mon + 3;
		int ty, tm_, td;
		ical_civil(thu, &ty, &tm_, &td);
		char wk[24];
		snprintf(wk, sizeof wk, "%d", (int)((thu - ical_days(ty, 1, 1)) / 7 + 1));
		if (y1 != y2) snprintf(out, n, " Week %s: %d %s %d - %d %s %d ", wk, d1, MONTHS[m1 - 1], y1, d2, MONTHS[m2 - 1], y2);
		else if (m1 != m2) snprintf(out, n, " Week %s: %d %s - %d %s %d ", wk, d1, MONTHS[m1 - 1], d2, MONTHS[m2 - 1], y2);
		else snprintf(out, n, " Week %s: %d - %d %s %d ", wk, d1, d2, MONTHS[m2 - 1], y2);
	}
}

static void cal_draw(void)
{
	erase();
	ui_menubar(cal_menu, NCAL_MENU, 0);
	char t[200];
	title(t, sizeof t);
	ui_fill(1, 0, LINES - 2, COLS, CP_NORMAL);
	ui_box(1, 0, LINES - 2, COLS, CP_NORMAL, t, A_BOLD, CP_TITLE);
	static const char *const vn[] = {"Day", "Week", "Month"};
	char hint[64];
	snprintf(hint, sizeof hint, " v=%s ", vn[(C.view + 1) % 3]);
	ui_box_hint(1, 0, LINES - 2, COLS, hint, CP_NORMAL);
	int top = 2, left = 1, W = COLS - 2, H = LINES - 4;
	if (W >= 20 && H >= 4) {
		if (C.view == V_MONTH) draw_month(top, left, W, H);
		else if (C.view == V_WEEK) draw_week(top, left, W, H);
		else draw_day(top, left, W - 1, H);
	}
	const char *st = *C.status ? C.status
	               : !ncalsrcs && !C.xon ? "No calendars: c sets one up"
	               : C.view == V_DAY ? "Up/Down event  Enter details  Left/Right day  PgUp/PgDn  t today  v view"
	                                 : "Arrows move  Enter day  PgUp/PgDn  t today  v view  r reload  c calendars";
	ui_puts(LINES - 1, 0, " ", 1, 0, CP_MENU);
	ui_puts(LINES - 1, 1, st, COLS - 1, 0, CP_MENU);
}

/* ------------------------------------------------------------------ */
/* Dialogs                                                             */

static void details(void)
{
	int idx[500];
	int n = day_events(C.cur, idx, 500);
	if (!n || C.sel >= n) return;
	const cal_event *e = &C.ev.ev[idx[C.sel]];
	int w = COLS - 12 > 76 ? 76 : COLS - 12;
	if (w < 30) w = 30;
	char (*l)[256] = xcalloc(400, 256);
	int nl = 0;
	struct tm a, b;
	localtime_r(&e->start, &a);
	time_t endt = e->allday ? e->end - 1 : e->end;
	localtime_r(&endt, &b);
	char s1[80], s2[80];
	if (e->allday) {
		snprintf(s1, sizeof s1, "%.3s %d %.3s %d", DAYS[(a.tm_wday + 6) % 7], a.tm_mday, MONTHS[a.tm_mon], a.tm_year + 1900);
		snprintf(s2, sizeof s2, "%.3s %d %.3s %d", DAYS[(b.tm_wday + 6) % 7], b.tm_mday, MONTHS[b.tm_mon], b.tm_year + 1900);
		if (!strcmp(s1, s2)) snprintf(l[nl++], 256, "When      %s, all day", s1);
		else snprintf(l[nl++], 256, "When      %s - %s", s1, s2);
	} else {
		snprintf(s1, sizeof s1, "%.3s %d %.3s %d %02d:%02d", DAYS[(a.tm_wday + 6) % 7], a.tm_mday,
		         MONTHS[a.tm_mon], a.tm_year + 1900, a.tm_hour, a.tm_min);
		if (e->end <= e->start) snprintf(l[nl++], 256, "When      %s", s1);
		else if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year)
			snprintf(l[nl++], 256, "When      %s - %02d:%02d", s1, b.tm_hour, b.tm_min);
		else
			snprintf(l[nl++], 256, "When      %s - %.3s %d %.3s %02d:%02d", s1, DAYS[(b.tm_wday + 6) % 7],
			         b.tm_mday, MONTHS[b.tm_mon], b.tm_hour, b.tm_min);
	}
	if (e->location) {
		char wl[40][256];
		int k = wrap_lines(e->location, w - 10, wl, 40);
		for (int i = 0; i < k && nl < 400; i++) snprintf(l[nl++], 256, "%s%.240s", i ? "          " : "Where     ", wl[i]);
	}
	if (e->cal >= 0 && e->cal < C.nnames) snprintf(l[nl++], 256, "Calendar  %.200s", C.names[e->cal]);
	if (e->description) {
		snprintf(l[nl++], 256, "%s", "");
		/* paragraph by paragraph */
		const char *p = e->description;
		while (*p && nl < 399) {
			size_t k = strcspn(p, "\n");
			char *para = xstrndup(p, k);
			char *cr = strchr(para, '\r');
			if (cr) *cr = '\0';
			if (!*para) snprintf(l[nl++], 256, "%s", "");
			else nl += wrap_lines(para, w, l + nl, 399 - nl);
			free(para);
			p += k;
			if (*p) p++;
		}
	}
	const char **lines = xcalloc((size_t)nl + 1, sizeof *lines);
	for (int i = 0; i < nl; i++) lines[i] = l[i];
	char t[120];
	snprintf(t, sizeof t, "%.110s", e->summary);
	ui_text_dialog(t, lines, nl, cal_draw);
	free(lines);
	free(l);
}

static void show_keys(void)
{
	static const char *const k[] = {
		"v            day -> week -> month view",
		"Left Right   a day back / on",
		"Up Down      a week back / on (day view: the events)",
		"PgUp PgDn    the previous / next day, week or month",
		"t  Home      today",
		"Enter        month, week: that day;  day: the event's details",
		"r            read the calendars again",
		"c            calendars: add, change, remove",
		"Esc q F2     back to the mail",
		"",
		"The calendar only shows: events cannot be changed here.",
	};
	ui_text_dialog("Calendar keys", k, (int)(sizeof k / sizeof *k), cal_draw);
}

/* Set up calendar idx (-1: a new one). 1 = saved. */
static int edit_source(int idx)
{
	calsrc_t tmp = {0};
	if (idx >= 0) tmp = calsrcs[idx];
	char pw[256] = "";
	const char *err = "CalDAV server or calendar, .ics address (https://, webcal://), or a file";
	for (;;) {
		ui_field f[] = {
			{"Name", tmp.name, sizeof tmp.name, 0, 0},
			{"Address", tmp.url, sizeof tmp.url, 0, 0},
			{"User", tmp.user, sizeof tmp.user, 0, 1},
			{"Password", pw, sizeof pw, 1, 1},
		};
		if (ui_input_dialog(idx < 0 ? "New calendar" : "Calendar", f, 4, err, cal_draw) < 0) {
			memset(pw, 0, sizeof pw);
			return 0;
		}
		str_trim(tmp.name);
		str_trim(tmp.user);
		char *u = str_trim(tmp.url);
		memmove(tmp.url, u, strlen(u) + 1);
		char host[256], port[16], path[2048];
		int dup = 0;
		for (int i = 0; i < ncalsrcs; i++)
			if (i != idx && !strcasecmp(calsrcs[i].name, tmp.name)) dup = 1;
		if (!*tmp.name || strchr(tmp.name, ']')) err = "Give it a name (without ']')";
		else if (dup) err = "There is a calendar with that name already";
		else if (!*tmp.url) err = "The address is needed";
		else if (!is_path(tmp.url) && http_url_split(tmp.url, host, sizeof host, port, sizeof port, path, sizeof path) != 0)
			err = "Use an https:// or webcal:// address, or a file (/..., ~/...)";
		else break;
	}
	if (idx < 0) {
		if (ncalsrcs >= MAX_CALENDARS) {
			ui_message("Calendars", "There can be 16 calendars at most.", cal_draw);
			return 0;
		}
		idx = ncalsrcs++;
		memset(&C.s[idx], 0, sizeof C.s[idx]);
	} else {
		/* another address or user: the stored password is not for it */
		if (strcmp(tmp.url, calsrcs[idx].url) || strcmp(tmp.user, calsrcs[idx].user)) set_secret(&tmp.pass_enc, NULL);
		state_free(&C.s[idx]);
	}
	calsrcs[idx] = tmp;
	if (*pw) {
		C.s[idx].pass = xstrdup(pw);
		C.s[idx].typed = 1;
		if (calsrcs[idx].store == STORE_NO) calsrcs[idx].store = STORE_ASK;
		set_secret(&calsrcs[idx].pass_enc, NULL);
	}
	memset(pw, 0, sizeof pw);
	config_save();
	C.loaded = 0;
	return 1;
}

static void remove_source(int idx)
{
	char m[200];
	snprintf(m, sizeof m, "Remove calendar %.60s from mcm? (Nothing is deleted on the server.)", calsrcs[idx].name);
	if (!ui_confirm("Remove calendar", m, cal_draw)) return;
	set_secret(&calsrcs[idx].pass_enc, NULL);
	state_free(&C.s[idx]);
	for (int i = idx; i < ncalsrcs - 1; i++) {
		calsrcs[i] = calsrcs[i + 1];
		C.s[i] = C.s[i + 1];
	}
	ncalsrcs--;
	memset(&calsrcs[ncalsrcs], 0, sizeof calsrcs[ncalsrcs]);
	memset(&C.s[ncalsrcs], 0, sizeof C.s[ncalsrcs]);
	config_save();
	C.loaded = 0;
}

/* c: the list of calendars. */
static void sources(void)
{
	for (;;) {
		char **items = xcalloc((size_t)ncalsrcs + 1, sizeof *items);
		for (int i = 0; i < ncalsrcs; i++) {
			buf_t b = {0};
			buf_printf(&b, "%-16.16s %s", calsrcs[i].name, calsrcs[i].url);
			buf_cstr(&b);
			items[i] = buf_steal(&b);
		}
		items[ncalsrcs] = xstrdup("New calendar ...");
		int i = ui_list_dialog("Calendars", (const char *const *)items, ncalsrcs + 1, 0,
		                       "Enter change   Esc close", cal_draw);
		for (int k = 0; k <= ncalsrcs; k++) free(items[k]);
		free(items);
		if (i < 0) break;
		if (i == ncalsrcs) {
			edit_source(-1);
			continue;
		}
		char l0[1200];
		snprintf(l0, sizeof l0, "%.1100s", calsrcs[i].url);
		const char *lines[] = {l0};
		static const ui_menuitem b[] = {{"Change", 0, 'c'}, {"Remove", 0, 'r'}, {"Cancel", 1, 'a'}};
		char t[100];
		snprintf(t, sizeof t, "Calendar %.60s", calsrcs[i].name);
		int c = ui_choice_dialog(t, lines, 1, b, 3, 0, 0, cal_draw);
		if (c == 0) edit_source(i);
		else if (c == 1) remove_source(i);
	}
	if (!C.loaded) ensure_loaded();
}

/* ------------------------------------------------------------------ */
/* The screen                                                          */

/* The day under screen position (x, y) in the month or week view, or -1. */
static long long day_at(int x, int y)
{
	int top = 2, left = 1, W = COLS - 2, H = LINES - 4;
	if (x < left || x >= left + W || y < top || y >= top + H) return -1;
	int c = 0;
	while (c < 6 && x >= left + (c + 1) * W / 7) c++;
	if (C.view == V_WEEK) return C.cur - ical_weekday(C.cur) + c;
	int rh = (H - 1) / 6;
	if (rh < 2) rh = 2;
	if (y == top) return -1;
	int r = (y - top - 1) / rh;
	if (r > 5) r = 5;
	return grid_start(C.cur) + r * 7 + c;
}

static void move_month(int delta)
{
	int y, m, d;
	ical_civil(C.cur, &y, &m, &d);
	int mi = y * 12 + (m - 1) + delta;
	y = mi / 12;
	m = mi % 12 + 1;
	int dim = ical_days_in_month(y, m);
	C.cur = ical_days(y, m, d > dim ? dim : d);
}

void cal_open(void)
{
	if (!C.inited) {
		C.inited = 1;
		C.view = V_MONTH;
		C.cur = day_of(time(NULL));
	}
	C.today = day_of(time(NULL));
	C.status[0] = '\0';
	if (!ncalsrcs && !C.xon) {
		cal_draw();
		if (!edit_source(-1)) return;
	}
	ensure_loaded();
	for (;;) {
		C.today = day_of(time(NULL));
		cal_draw();
		refresh();
		timeout(30000);                         /* the clock and "today" go on */
		int ch = ui_getch();
		if (ch == ERR) continue;
		long long old = C.cur;
		if (ch == KEY_MOUSE) {
			MEVENT ev;
			if (getmouse(&ev) != OK || !(ev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))) continue;
			if (ev.y == 0) {
				ch = ui_menu_hit(cal_menu, NCAL_MENU, ev.x);
				if (!ch) continue;
			} else if (C.view == V_DAY) {
				/* a click on an event selects it, on the selected one: details */
				int idx[500], n = day_events(C.cur, idx, 500), row = C.top;
				for (int k = 0; k < n; k++) {
					int rows = 1 + (C.ev.ev[idx[k]].location != NULL);
					int r = 0;
					for (int j = 0; j < k; j++) r += 1 + (C.ev.ev[idx[j]].location != NULL);
					if (ev.y - 2 + row >= r && ev.y - 2 + row < r + rows) {
						if (k == C.sel) details();
						C.sel = k;
						break;
					}
				}
				continue;
			} else {
				long long dn = day_at(ev.x, ev.y);
				if (dn < 0) continue;
				if (dn == C.cur) { C.view = V_DAY; C.sel = C.top = 0; }
				C.cur = dn;
				ensure_loaded();
				continue;
			}
		}
		C.status[0] = '\0';
		switch (ch) {
		case 27: case 'q': case 'Q': case KEY_F(2):
			return;
		case 'v': case 'V':
			C.view = C.view == V_DAY ? V_WEEK : C.view == V_WEEK ? V_MONTH : V_DAY;
			C.sel = C.top = 0;
			break;
		case 't': case 'T': case KEY_HOME:
			C.cur = C.today;
			break;
		case KEY_LEFT: C.cur--; break;
		case KEY_RIGHT: C.cur++; break;
		case KEY_UP:
			if (C.view == V_DAY) { if (C.sel > 0) C.sel--; }
			else C.cur -= 7;
			break;
		case KEY_DOWN:
			if (C.view == V_DAY) C.sel++;
			else C.cur += 7;
			break;
		case KEY_PPAGE:
			if (C.view == V_MONTH) move_month(-1);
			else C.cur -= C.view == V_WEEK ? 7 : 1;
			break;
		case KEY_NPAGE:
			if (C.view == V_MONTH) move_month(1);
			else C.cur += C.view == V_WEEK ? 7 : 1;
			break;
		case '\n': case '\r': case KEY_ENTER:
			if (C.view == V_DAY) details();
			else { C.view = V_DAY; C.sel = C.top = 0; }
			break;
		case 'r': case 'R':
			reload();
			break;
		case 'c': case 'C':
			sources();
			break;
		case '?':
			show_keys();
			break;
		case 12:
			clearok(curscr, TRUE);
			break;
		}
		if (C.cur != old) C.sel = C.top = 0;
		ensure_loaded();
	}
}
void cal_show_ics(const char *data, size_t len, const char *name)
{
	time_t first;
	if (ical_first_start(data, len, &first) != 0) {
		set_status("%s has no events", name);
		return;
	}
	if (!C.inited) {
		C.inited = 1;
		C.view = V_MONTH;
		C.cur = day_of(time(NULL));
	}
	long long cur = C.cur;
	int view = C.view;
	C.xdata = data;
	C.xlen = len;
	snprintf(C.xname, sizeof C.xname, "%s", name);
	C.xon = 1;
	C.cur = day_of(first);
	C.view = V_WEEK;
	C.sel = C.top = 0;
	C.loaded = 0;
	cal_open();
	C.xon = 0;
	C.xdata = NULL;
	C.loaded = 0;                           /* without it next time */
	C.cur = cur;
	C.view = view;
	C.sel = C.top = 0;
}
#endif
