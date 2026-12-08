/* mime.h - RFC 2047 header decoding and MIME message rendering */
#ifndef MCM_MIME_H
#define MCM_MIME_H

#include <stddef.h>
#include <time.h>
#include "util.h"

/* Convert text in `charset` to UTF-8. Always returns a malloc'd NUL-terminated string. */
char *conv_to_utf8(const char *charset, const char *in, size_t len, size_t *outlen);

/* Decode RFC 2047 encoded-words (=?utf-8?Q?...?=) into UTF-8. */
char *mime_decode_words(const char *s);

/* The value of parameter `want` (e.g. "filename") from n attribute/value
 * pairs, decoded to UTF-8: RFC 2231 (want*=charset''%XX, continuations
 * want*0, want*1*, ...) before the plain form, which may hold RFC 2047
 * words. malloc'd, or NULL when absent or empty. */
char *mime_param_decode(const char *const *attr, const char *const *vals, int n, const char *want);

/* Return the (unfolded, decoded) value of a top-level header, or NULL. */
char *mime_header(const char *raw, size_t len, const char *name);

/* Unfolded but undecoded value of a top-level header, or NULL. */
char *mime_header_raw(const char *raw, size_t len, const char *name);

/* Render a raw RFC 822 message as plain UTF-8 text for display.
 * all_headers: show the complete raw header block instead of a summary. */
char *mime_render(const char *raw, size_t len, int all_headers);

/* Only the body of a raw message as plain UTF-8 text (no header summary). */
char *mime_render_body(const char *raw, size_t len);

/* The attachments of a raw message: the parts that are listed as
 * "[Attachment: ...]" when it is shown, with their data decoded. */
typedef struct {
	char  *name;       /* decoded file name, or "(unnamed)" */
	char  *type;       /* "image/png" */
	char  *data;       /* decoded content */
	size_t len;
} mime_att;
int  mime_attachments(const char *raw, size_t len, mime_att **out);
void mime_att_free(mime_att *a, int n);
/* Does the start of a raw message (the header, and as much of the body as
 * there is) show an attachment? A part marked attachment, or one that is
 * not text and not a picture of the HTML text (Content-ID) counts. With
 * only the header: multipart/mixed counts. */
int  mime_has_attachment(const char *raw, size_t len);

/* The parts of a multipart entity (header block and body), in order. */
typedef struct { const char *p; size_t len; } mime_span;
int  mime_split(const char *raw, size_t len, mime_span **parts);
/* The body of an entity (after its header block). */
void mime_body_of(const char *p, size_t len, const char **body, size_t *blen);

/* Undo a Content-Transfer-Encoding (base64, quoted-printable, else as is). */
char *mime_decode_cte(const char *in, size_t len, const char *cte, size_t *outlen);

/* Summary (From, To, Cc, Date, Subject) of a header block, ending in a blank line. */
char *mime_summary(const char *hdr, size_t len);

/* The kinds of text part that are shown. */
enum { MIME_PLAIN, MIME_HTML, MIME_MARKDOWN };
/* Does text s start (after blank lines) as an HTML page: <!DOCTYPE html or
 * <html? (Some newsletters send one as their plain-text version.) */
int mime_looks_like_html(const char *s, size_t n);
/* A plain-text version not worth showing when there is HTML: an HTML page,
 * text with three or more CSS rules (sel{prop:value}) left in it, or a short
 * text that only points at the HTML ("your mail program cannot show HTML",
 * "view this e-mail in your browser" and a link). */
int mime_plain_is_bad(const char *s, size_t n);
/* T: render the plain-text version as sent (mime_render), not mcm's
 * choice; does the message have a plain-text part T can show? */
void mime_set_plain(int on);
int  mime_has_plain(const char *raw, size_t len);
/* Undo the transfer encoding of a body part and convert it to UTF-8. */
char *mime_decode_text(const char *data, size_t len, const char *cte,
                       const char *charset, size_t *outlen);

/* One text part as it is shown. Both ways of showing a message use this:
 * mime_render (the raw message) and msgview.c (the IMAP structure). Steps:
 * transfer encoding, charset; HTML or Markdown to text; plain text:
 * the hook (msgview.c: inline PGP), format=flowed, Markdown detected in it
 * (md_detect), the characters that show nothing. as_sent (T): plain text
 * only decoded and unflowed. Returns a malloc'd string (*outlen). */
typedef struct {
	int         kind;              /* MIME_PLAIN, MIME_HTML, MIME_MARKDOWN */
	const char *cte, *charset;
	int         flowed, delsp;     /* format=flowed; delsp=yes (plain only) */
	int         as_sent;           /* T */
	void      (*hook)(void *ctx, char **t, size_t *n);   /* plain, before unflowing */
	void       *ctx;
} mime_textopt;
char *mime_text_part(const char *data, size_t len, const mime_textopt *o, size_t *outlen);

/* Which part of a multipart/alternative is shown: the index of the plain
 * text part (plain), html, multi (a multipart), -1 for none; plain_poor:
 * the plain text is (nearly) empty, an HTML page or full of CSS; as_sent:
 * T. The plain text, unless it is poor and there is HTML; else HTML, the
 * multipart, the first. */
int mime_alt_choose(int plain, int html, int multi, int plain_poor, int as_sent);
/* Encoded size up to which a text part counts as empty (a line break or
 * two, also in base64). */
#define MIME_EMPTY_PART 8

/* "[Attachment: name  (type, size)]\n"; size: the encoded size, cte its
 * transfer encoding (base64 is counted as 3/4). */
void mime_att_line(buf_t *out, const char *name, const char *type, size_t size, const char *cte);
/* text/markdown or text/x-markdown */
int   mime_is_markdown(const char *type);

/* Calendar invitations: is a part of this type and file name iCalendar
 * (text/calendar, application/ics, a .ics file)? */
int   mime_is_calendar(const char *type, const char *name);
#define MIME_CAL_MAX (1024 * 1024)   /* larger ones are only listed */
/* Append the events of an (encoded) iCalendar part in words, once per
 * message (mime_cal_reset when a message is rendered); nothing when the
 * calendar module is not built in. */
void  mime_cal_text(buf_t *out, const char *data, size_t len, const char *cte, const char *charset);
void  mime_cal_reset(void);

/* Undo format=flowed (RFC 3676): join soft-broken lines (ending in a space)
 * into paragraphs, remove space-stuffing; with delsp the joining space is
 * dropped too. Quoted lines come out as ">> text". malloc'd, NUL-terminated. */
char *mime_unflow(const char *s, size_t n, int delsp, size_t *outlen);

void  mime_human_size(char *dst, size_t n, size_t bytes);

/* RFC 2822 date ("Thu, 12 Nov 2026 23:10:05 +0100") or IMAP INTERNALDATE
 * ("12-Nov-2026 23:10:05 +0100") as a time_t; 0 if it cannot be read. */
time_t mime_parse_date(const char *s);

/* Display form of a From: header value: the decoded name, else the address. */
char *mime_addr_display(const char *v);
char *mime_addr_email(const char *v);

#endif
