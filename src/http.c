/* http.c - a small HTTPS client (see http.h) */
#include "http.h"
#include "mcm.h"

#include <openssl/evp.h>

#define HTTP_TIMEOUT 30
#define HTTP_MAX     (64u << 20)

int http_url_split(const char *url, char *host, size_t hn, char *port, size_t pn, char *path, size_t ptn)
{
	const char *p;
	if (!strncasecmp(url, "https://", 8)) p = url + 8;
	else if (!strncasecmp(url, "webcal://", 9)) p = url + 9;
	else if (!strncasecmp(url, "webcals://", 10)) p = url + 10;
	else return -1;
	size_t hl = strcspn(p, "/?#");
	const char *h = p, *rest = p + hl;
	const char *at = memchr(h, '@', hl);            /* no user:pass@ in URLs */
	if (at) return -1;
	const char *colon = NULL;
	if (*h == '[') {                                 /* [IPv6]:port */
		const char *rb = memchr(h, ']', hl);
		if (!rb) return -1;
		snprintf(host, hn, "%.*s", (int)(rb - h - 1), h + 1);
		if (rb + 1 < rest && rb[1] == ':') colon = rb + 1;
	} else {
		colon = memchr(h, ':', hl);
		size_t l = colon ? (size_t)(colon - h) : hl;
		if (!l || l >= hn) return -1;
		snprintf(host, hn, "%.*s", (int)l, h);
	}
	if (colon) {
		size_t l = (size_t)(rest - colon - 1);
		if (!l || l >= pn) return -1;
		snprintf(port, pn, "%.*s", (int)l, colon + 1);
		for (const char *c = port; *c; c++)
			if (!isdigit((unsigned char)*c)) return -1;
	} else {
		snprintf(port, pn, "443");
	}
	if (!*host) return -1;
	for (const char *c = host; *c; c++)
		if ((unsigned char)*c <= ' ' || strchr("/\\?#@", *c)) return -1;
	snprintf(path, ptn, "%s", *rest == '/' ? rest : "/");
	if (*rest && *rest != '/') snprintf(path, ptn, "/%s", rest);
	for (char *c = path; *c; c++)              /* no fragment, no line breaks */
		if (*c == '#' || *c == '\r' || *c == '\n') { *c = '\0'; break; }
	return 0;
}

void http_url_join(char *out, size_t n, const char *base, const char *href)
{
	if (!strncasecmp(href, "https://", 8) || !strncasecmp(href, "http://", 7)) {
		snprintf(out, n, "%s", href);
		return;
	}
	char host[256], port[16], path[2048];
	if (http_url_split(base, host, sizeof host, port, sizeof port, path, sizeof path) != 0) {
		snprintf(out, n, "%s", href);
		return;
	}
	int ipv6 = strchr(host, ':') != NULL;
	char hp[300];
	snprintf(hp, sizeof hp, "%s%s%s%s%s", ipv6 ? "[" : "", host, ipv6 ? "]" : "",
	         strcmp(port, "443") ? ":" : "", strcmp(port, "443") ? port : "");
	if (*href == '/') {
		snprintf(out, n, "https://%s%s", hp, href);
	} else {                                           /* relative to the base's folder */
		char *slash = strrchr(path, '/');
		if (slash) slash[1] = '\0';
		snprintf(out, n, "https://%s%s%s", hp, path, href);
	}
}

void http_resp_free(http_resp *r)
{
	buf_free(&r->body);
	memset(r, 0, sizeof *r);
}

/* Read a header line into s (CRLF removed). */
static int read_line(net_t *c, char *s, size_t n)
{
	buf_t b = {0};
	int rc = net_line(c, &b);
	size_t l = b.len;
	while (l && (b.d[l - 1] == '\n' || b.d[l - 1] == '\r')) l--;
	snprintf(s, n, "%.*s", (int)(l < n ? l : n - 1), b.d ? b.d : "");
	buf_free(&b);
	return rc;
}

static int one_request(const char *method, const char *url, const char *auth,
                       const char *const *headers, const char *body, size_t blen, net_trust *trust,
                       http_resp *r, char *location, size_t locn, char *err, size_t errn)
{
	char host[256], port[16], path[2048];
	if (http_url_split(url, host, sizeof host, port, sizeof port, path, sizeof path) != 0) {
		snprintf(err, errn, "not an https:// address: %.200s", url);
		return -1;
	}
	net_t *c = net_open(host, port, HTTP_TIMEOUT, err, errn);
	if (!c) return -1;
	if (net_tls(c, trust, 1) != 0) {
		snprintf(err, errn, "%s", net_error(c));
		net_close(c);
		return -1;
	}
	buf_t q = {0};
	int ipv6 = strchr(host, ':') != NULL;
	buf_printf(&q, "%s %s HTTP/1.1\r\nHost: %s%s%s%s%s\r\n", method, path, ipv6 ? "[" : "", host,
	           ipv6 ? "]" : "", strcmp(port, "443") ? ":" : "", strcmp(port, "443") ? port : "");
	buf_printf(&q, "User-Agent: mcm/%s (Mail Commander)\r\nConnection: close\r\n"
	               "Accept-Encoding: identity\r\n", MCM_VERSION);
	if (auth) buf_printf(&q, "Authorization: Basic %s\r\n", auth);
	for (int i = 0; headers && headers[i]; i++) buf_printf(&q, "%s\r\n", headers[i]);
	if (body) buf_printf(&q, "Content-Length: %zu\r\n", blen);
	buf_adds(&q, "\r\n");
	if (body) buf_add(&q, body, blen);
	int rc = net_write(c, q.d, q.len);
	buf_free(&q);

	char line[4096];
	long long clen = -1;
	int chunked = 0;
	if (rc == 0) rc = read_line(c, line, sizeof line);
	if (rc == 0 && (strncmp(line, "HTTP/1.", 7) || sscanf(line + 8, " %d", &r->status) != 1)) {
		snprintf(err, errn, "%s: not an HTTP answer", host);
		net_close(c);
		return -1;
	}
	while (rc == 0) {
		if ((rc = read_line(c, line, sizeof line)) != 0 || !*line) break;
		char *v = strchr(line, ':');
		if (!v) continue;
		*v++ = '\0';
		while (*v == ' ' || *v == '\t') v++;
		if (!strcasecmp(line, "Content-Length")) clen = atoll(v);
		else if (!strcasecmp(line, "Transfer-Encoding")) chunked = strcasestr(v, "chunked") != NULL;
		else if (!strcasecmp(line, "Content-Type")) snprintf(r->ctype, sizeof r->ctype, "%s", v);
		else if (!strcasecmp(line, "Location")) snprintf(location, locn, "%s", v);
	}
	if (rc != 0) {
		snprintf(err, errn, "%s", net_error(c));
		net_close(c);
		return -1;
	}
	if (!strcmp(method, "HEAD") || r->status == 204 || r->status == 304 || (r->status >= 100 && r->status < 200)) {
		net_close(c);
		return 0;
	}
	if (chunked) {
		for (;;) {
			if (read_line(c, line, sizeof line) != 0) { rc = -1; break; }
			unsigned long long sz = strtoull(line, NULL, 16);
			if (sz == 0) {
				while (read_line(c, line, sizeof line) == 0 && *line) {}   /* trailers */
				break;
			}
			if (r->body.len + sz > HTTP_MAX) { snprintf(err, errn, "%s: answer too large", host); rc = -2; break; }
			if (net_bytes(c, &r->body, (size_t)sz) != 0 || read_line(c, line, sizeof line) != 0) { rc = -1; break; }
		}
	} else if (clen >= 0) {
		if ((unsigned long long)clen > HTTP_MAX) {
			snprintf(err, errn, "%s: answer too large", host);
			rc = -2;
		} else if (clen && net_bytes(c, &r->body, (size_t)clen) != 0) {
			rc = -1;
		}
	} else {
		/* up to the end of the connection */
		while (net_line(c, &r->body) == 0)
			if (r->body.len > HTTP_MAX) { snprintf(err, errn, "%s: answer too large", host); rc = -2; break; }
	}
	if (rc == -1) snprintf(err, errn, "%s", net_error(c));
	net_close(c);
	return rc < 0 ? -1 : 0;
}

int http_request(const char *method, const char *url, const char *user, const char *pass,
                 const char *const *headers, const char *body, size_t blen, net_trust *trust,
                 http_resp *r, char *err, size_t errn)
{
	memset(r, 0, sizeof *r);
	char host0[256], port0[16], path0[2048];
	if (http_url_split(url, host0, sizeof host0, port0, sizeof port0, path0, sizeof path0) != 0) {
		snprintf(err, errn, "not an https:// address: %.200s", url);
		return -1;
	}
	char *auth = NULL;
	if (user && *user) {
		buf_t up = {0};
		buf_printf(&up, "%s:%s", user, pass ? pass : "");
		auth = xmalloc(4 * ((up.len + 2) / 3) + 1);
		EVP_EncodeBlock((unsigned char *)auth, (const unsigned char *)up.d, (int)up.len);
		memset(up.d, 0, up.len);
		buf_free(&up);
	}
	char cur[2048];
	snprintf(cur, sizeof cur, "%s", url);
	int rc = -1;
	for (int hop = 0; hop < 6; hop++) {
		char host[256], port[16], path[2048], loc[2048] = "";
		if (http_url_split(cur, host, sizeof host, port, sizeof port, path, sizeof path) != 0) {
			snprintf(err, errn, "redirected to a non-https address: %.200s", cur);
			break;
		}
		/* the password only goes to the server it was given for */
		int same = !strcasecmp(host, host0) && !strcmp(port, port0);
		http_resp_free(r);
		rc = one_request(method, cur, same ? auth : NULL, headers, body, blen, trust, r, loc, sizeof loc, err, errn);
		snprintf(r->url, sizeof r->url, "%s", cur);
		if (rc != 0) break;
		int redir = r->status == 301 || r->status == 302 || r->status == 303 || r->status == 307 || r->status == 308;
		if (!redir || !*loc) break;
		if (hop == 5) {
			snprintf(err, errn, "too many redirects");
			rc = -1;
			break;
		}
		char next[2048];
		http_url_join(next, sizeof next, cur, loc);
		if (!strncasecmp(next, "http://", 7)) {
			snprintf(err, errn, "redirected to plain http://, not followed: %.200s", next);
			rc = -1;
			break;
		}
		snprintf(cur, sizeof cur, "%s", next);
	}
	if (auth) {
		memset(auth, 0, strlen(auth));
		free(auth);
	}
	return rc;
}
