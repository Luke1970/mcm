/* caldav.c - CalDAV calendars and events (see caldav.h) */
#include "caldav.h"
#include "http.h"
#include "ical.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ------------------------------------------------------------------ */
/* XML                                                                 */

/* needle in [s, e), or NULL */
static const char *strnstr_n(const char *s, const char *e, const char *needle, size_t nl)
{
	return s < e ? memmem(s, (size_t)(e - s), needle, nl) : NULL;
}

/* Skip a comment, CDATA section, <?...?> or <!...> at s: where it ends;
 * NULL when s is none of these. */
static const char *skip_special(const char *s, const char *e)
{
	size_t n = (size_t)(e - s);
	const char *x;
	if (n >= 4 && !memcmp(s, "<!--", 4)) return (x = strnstr_n(s + 4, e, "-->", 3)) ? x + 3 : e;
	if (n >= 9 && !memcmp(s, "<![CDATA[", 9)) return (x = strnstr_n(s + 9, e, "]]>", 3)) ? x + 3 : e;
	if (n >= 2 && (s[1] == '?' || s[1] == '!')) return (x = memchr(s, '>', n)) ? x + 1 : e;
	return NULL;
}

/* The qualified name at s (after '<' or '</'): its length; *local: after the prefix. */
static size_t qname(const char *s, const char *e, const char **local, size_t *llen)
{
	size_t n = 0;
	while (s + n < e && !isspace((unsigned char)s[n]) && s[n] != '>' && s[n] != '/') n++;
	const char *c = memchr(s, ':', n);
	*local = c ? c + 1 : s;
	*llen = n - (size_t)(*local - s);
	return n;
}

/* The end of the tag that starts at s ('<'): just after its '>'; *empty for "/>". */
static const char *tag_end(const char *s, const char *e, int *empty)
{
	char q = 0;
	for (const char *p = s + 1; p < e; p++) {
		if (q) { if (*p == q) q = 0; continue; }
		if (*p == '"' || *p == '\'') q = *p;
		else if (*p == '>') {
			*empty = p[-1] == '/';
			return p + 1;
		}
	}
	return NULL;
}

const char *xml_find(const char *s, const char *e, const char *local, const char **is, const char **ie)
{
	size_t want = strlen(local);
	for (const char *p = s; p < e; p++) {
		if (*p != '<') continue;
		const char *sp = skip_special(p, e);
		if (sp) { p = sp - 1; continue; }
		if (p + 1 < e && p[1] == '/') continue;
		const char *ln;
		size_t ll, qn = qname(p + 1, e, &ln, &ll);
		int empty = 0;
		const char *te = tag_end(p, e, &empty);
		if (!te) return NULL;
		if (ll != want || strncmp(ln, local, want)) { p = te - 1; continue; }
		if (empty) {
			*is = *ie = te;
			return te;
		}
		/* the matching end tag: same qualified name, nested ones counted */
		int depth = 1;
		for (const char *q = te; q < e; q++) {
			if (*q != '<') continue;
			const char *sq = skip_special(q, e);
			if (sq) { q = sq - 1; continue; }
			int close = q + 1 < e && q[1] == '/';
			const char *l2;
			size_t l2n, q2 = qname(q + 1 + close, e, &l2, &l2n);
			int emp = 0;
			const char *t2 = tag_end(q, e, &emp);
			if (!t2) return NULL;
			if (q2 == qn && !strncmp(q + 1 + close, p + 1, qn)) {
				if (close && --depth == 0) {
					*is = te;
					*ie = q;
					return t2;
				}
				if (!close && !emp) depth++;
			}
			q = t2 - 1;
		}
		return NULL;
	}
	return NULL;
}

char *xml_text(const char *s, const char *e)
{
	buf_t b = {0};
	for (const char *p = s; p < e;) {
		if (*p == '<') {
			if (e - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
				const char *end = strnstr_n(p + 9, e, "]]>", 3);
				const char *stop = end ? end : e;
				buf_add(&b, p + 9, (size_t)(stop - p - 9));
				p = end ? end + 3 : e;
				continue;
			}
			const char *sp = skip_special(p, e);
			if (sp) { p = sp; continue; }
			const char *gt = memchr(p, '>', (size_t)(e - p));
			p = gt ? gt + 1 : e;
			continue;
		}
		if (*p == '&') {
			const char *semi = memchr(p, ';', (size_t)(e - p) < 12 ? (size_t)(e - p) : 12);
			if (semi) {
				size_t n = (size_t)(semi - p - 1);
				const char *x = p + 1;
				uint32_t cp = 0;
				if (n == 2 && !memcmp(x, "lt", 2)) cp = '<';
				else if (n == 2 && !memcmp(x, "gt", 2)) cp = '>';
				else if (n == 3 && !memcmp(x, "amp", 3)) cp = '&';
				else if (n == 4 && !memcmp(x, "quot", 4)) cp = '"';
				else if (n == 4 && !memcmp(x, "apos", 4)) cp = '\'';
				else if (n > 1 && *x == '#') cp = (uint32_t)(x[1] == 'x' || x[1] == 'X' ? strtoul(x + 2, NULL, 16)
				                                                                   : strtoul(x + 1, NULL, 10));
				if (cp && cp < 0x110000) {
					utf8_put(&b, cp);
					p = semi + 1;
					continue;
				}
			}
		}
		buf_addc(&b, *p++);
	}
	buf_cstr(&b);
	return buf_steal(&b);
}

/* ------------------------------------------------------------------ */
/* Requests                                                            */

static int propfind(const char *url, const char *depth, const char *props, const char *user,
                    const char *pass, net_trust *trust, http_resp *r, char *err, size_t errn)
{
	char dh[32];
	snprintf(dh, sizeof dh, "Depth: %s", depth);
	const char *hdr[] = {dh, "Content-Type: application/xml; charset=utf-8", NULL};
	buf_t body = {0};
	buf_printf(&body,
	           "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
	           "<D:propfind xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">"
	           "<D:prop>%s</D:prop></D:propfind>\r\n", props);
	int rc = http_request("PROPFIND", url, user, pass, hdr, body.d, body.len, trust, r, err, errn);
	buf_free(&body);
	return rc;
}

/* The text of the first <local> inside <outer> ... in [s, e), or NULL. */
static char *find_text(const char *s, const char *e, const char *outer, const char *local)
{
	const char *is, *ie;
	if (outer) {
		if (!xml_find(s, e, outer, &is, &ie)) return NULL;
		s = is;
		e = ie;
	}
	if (!xml_find(s, e, local, &is, &ie)) return NULL;
	char *t = xml_text(is, ie);
	char *trim = str_trim(t);
	if (!*trim) { free(t); return NULL; }
	memmove(t, trim, strlen(trim) + 1);
	return t;
}

/* Is there a <calendar> in the <resourcetype> of [s, e)? */
static int is_calendar(const char *s, const char *e)
{
	const char *is, *ie, *a, *b;
	return xml_find(s, e, "resourcetype", &is, &ie) && xml_find(is, ie, "calendar", &a, &b);
}

/* A calendar for events: without supported-calendar-component-set, or
 * with VEVENT in it (not only tasks or journals). */
static int has_events(const char *s, const char *e)
{
	const char *is, *ie;
	if (!xml_find(s, e, "supported-calendar-component-set", &is, &ie)) return 1;
	return strnstr_n(is, ie, "VEVENT", 6) != NULL;
}

static void add_cal(caldav_cal **out, int *n, const char *base, const char *href, const char *name)
{
	*out = xrealloc(*out, sizeof **out * (size_t)(*n + 1));
	caldav_cal *c = &(*out)[(*n)++];
	http_url_join(c->url, sizeof c->url, base, href);
	if (name && *name) {
		snprintf(c->name, sizeof c->name, "%s", name);
	} else {                                   /* the last part of the path */
		char p[2048];
		snprintf(p, sizeof p, "%s", href);
		size_t l = strlen(p);
		while (l && p[l - 1] == '/') p[--l] = '\0';
		const char *sl = strrchr(p, '/');
		snprintf(c->name, sizeof c->name, "%.127s", sl ? sl + 1 : p);
	}
}

static const char PROPS[] =
    "<D:resourcetype/><D:displayname/><D:current-user-principal/>"
    "<C:calendar-home-set/><C:supported-calendar-component-set/>";

int caldav_discover(const char *url, const char *user, const char *pass, net_trust *trust,
                    caldav_cal **out, int *n, int *status, char *err, size_t errn)
{
	*out = NULL;
	*n = 0;
	*status = 0;
	http_resp r;
	if (propfind(url, "0", PROPS, user, pass, trust, &r, err, errn) != 0) return -1;
	*status = r.status;
	if (r.status != 207) {
		http_resp_free(&r);
		return 0;
	}
	char base[2048];
	snprintf(base, sizeof base, "%s", r.url);
	const char *s = r.body.d ? r.body.d : "", *e = s + r.body.len;
	const char *rs, *re;
	if (xml_find(s, e, "response", &rs, &re) && is_calendar(rs, re)) {
		char *name = find_text(rs, re, NULL, "displayname");
		add_cal(out, n, base, base, name);
		free(name);
		http_resp_free(&r);
		return 0;
	}
	/* the user's calendars: calendar-home-set, else via the principal */
	char *home = find_text(s, e, "calendar-home-set", "href");
	if (!home) {
		char *princ = find_text(s, e, "current-user-principal", "href");
		if (princ) {
			char pu[2048];
			http_url_join(pu, sizeof pu, base, princ);
			http_resp p;
			if (propfind(pu, "0", "<C:calendar-home-set/>", user, pass, trust, &p, err, errn) == 0 &&
			    p.status == 207) {
				home = find_text(p.body.d, p.body.d + p.body.len, "calendar-home-set", "href");
				if (home) {
					char full[2048];
					http_url_join(full, sizeof full, p.url, home);
					free(home);
					home = xstrdup(full);
				}
			}
			http_resp_free(&p);
			free(princ);
		}
	} else {
		char full[2048];
		http_url_join(full, sizeof full, base, home);
		free(home);
		home = xstrdup(full);
	}
	http_resp_free(&r);
	const char *list = home ? home : base;
	http_resp h;
	int rc = propfind(list, "1", PROPS, user, pass, trust, &h, err, errn);
	if (rc == 0 && h.status == 207) {
		const char *p = h.body.d, *pe = h.body.d + h.body.len;
		while ((p = xml_find(p, pe, "response", &rs, &re))) {
			if (!is_calendar(rs, re) || !has_events(rs, re)) continue;
			char *href = find_text(rs, re, NULL, "href");
			char *name = find_text(rs, re, NULL, "displayname");
			if (href) add_cal(out, n, h.url, href, name);
			free(href);
			free(name);
		}
	} else if (rc == 0) {
		*status = h.status;
	}
	http_resp_free(&h);
	free(home);
	return rc;
}

int caldav_fetch(const char *url, const char *user, const char *pass, net_trust *trust,
                 time_t from, time_t to, buf_t *ics, int *status, char *err, size_t errn)
{
	char a[32], b[32];
	ical_utc_stamp(a, sizeof a, from);
	ical_utc_stamp(b, sizeof b, to);
	buf_t q = {0};
	buf_printf(&q,
	           "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
	           "<C:calendar-query xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">"
	           "<D:prop><C:calendar-data/></D:prop>"
	           "<C:filter><C:comp-filter name=\"VCALENDAR\"><C:comp-filter name=\"VEVENT\">"
	           "<C:time-range start=\"%s\" end=\"%s\"/>"
	           "</C:comp-filter></C:comp-filter></C:filter></C:calendar-query>\r\n", a, b);
	const char *hdr[] = {"Depth: 1", "Content-Type: application/xml; charset=utf-8", NULL};
	http_resp r;
	int rc = http_request("REPORT", url, user, pass, hdr, q.d, q.len, trust, &r, err, errn);
	buf_free(&q);
	*status = rc == 0 ? r.status : 0;
	if (rc == 0 && r.status != 207) {
		snprintf(err, errn, "the server answered %d", r.status);
		rc = -1;
	}
	if (rc == 0) {
		const char *p = r.body.d, *e = r.body.d + r.body.len, *is, *ie;
		while ((p = xml_find(p, e, "calendar-data", &is, &ie))) {
			char *t = xml_text(is, ie);
			buf_adds(ics, t);
			buf_adds(ics, "\r\n");
			free(t);
		}
	}
	http_resp_free(&r);
	return rc;
}
