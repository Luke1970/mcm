/* http.h - a small HTTPS client (HTTP/1.1, one request per connection)
 *
 * Part of the calendar module: CalDAV (PROPFIND, REPORT) and .ics files.
 * Only https:// (webcal:// is taken as https://); certificates are checked
 * like those of the mail servers (net.h, with the same "accept anyway"
 * question). Basic authentication is sent only to the host the request was
 * made for, also after a redirect. Bodies: Content-Length, chunked, or up
 * to the end of the connection; at most 64 MB.
 */
#ifndef MCM_HTTP_H
#define MCM_HTTP_H

#include "net.h"
#include "util.h"

typedef struct {
	int   status;            /* 200, 207, 401 ... */
	buf_t body;
	char  ctype[128];        /* Content-Type */
	char  url[2048];         /* where the answer came from (after redirects) */
} http_resp;

/* method on url; headers: extra "Name: value" lines, NULL-terminated (or
 * NULL); body may be NULL. Redirects (301, 302, 303, 307, 308) are followed
 * up to 5 times. Returns 0 when an answer came (any status), -1 with err. */
int  http_request(const char *method, const char *url, const char *user, const char *pass,
                  const char *const *headers, const char *body, size_t blen, net_trust *trust,
                  http_resp *r, char *err, size_t errn);
void http_resp_free(http_resp *r);

/* https://host[:port]/path -> its parts (port "443" when not given).
 * webcal:// counts as https://. -1: not such a URL. */
int  http_url_split(const char *url, char *host, size_t hn, char *port, size_t pn, char *path, size_t ptn);
/* href (a full URL, or a path on the same server) relative to base. */
void http_url_join(char *out, size_t n, const char *base, const char *href);

#endif
