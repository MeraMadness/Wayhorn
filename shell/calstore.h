/* The calendars of wayhorn-calendar: ~/.local/share/wayhorn/calendar/<id>.ics (iCalendar, RFC 5545) and calendars.ini
 * (name, colour, subscription, publishing). Properties this program does not know are kept and written back. An item's
 * times are civil minutes in its own time zone (so a rule that says "Monday 23:00, New York" stays right); they become
 * local ones when it is shown. Included by calendar.c only. */
#ifndef WAYHORN_CALSTORE_H
#define WAYHORN_CALSTORE_H
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

typedef int64_t cmin;                                   /* minutes since 1970-01-01 00:00 on a wall clock */
#define DAY 1440
struct item {
	bool task, allday, has_start, has_end, done, has_recid, has_remat;
	char *uid, *title, *loc, *url, *notes, *rrule, *tzid;   /* tzid NULL: floating */
	cmin start, end, recid, remat, done_at;             /* end: exclusive; a task's due date. remat, done_at: local */
	int remind, prio;                                   /* minutes before, -1 none; 0 none, 1 high, 5 medium, 9 low */
	GArray *ex;                                         /* the dates a rule leaves out */
	GPtrArray *att;                                     /* raw ATTENDEE lines */
	GString *extra;                                     /* unknown properties and further alarms, as they came */
};
struct calr {
	char id[64], *name, *url, *pub, *error; double rgb[3]; bool on, keep_rem, keep_tasks, pub_auto, dirty;
	int every; int64_t fetched, added; GPtrArray *items;
};
static GPtrArray *cals;
static char *cal_dir;

/* ---------- days and zones ---------- */
static int64_t floordiv(int64_t a, int64_t b) { int64_t q = a / b; return a % b && (a < 0) != (b < 0) ? q - 1 : q; }
static int64_t day_of(cmin c) { return floordiv(c, DAY); }
static int64_t days_civil(int64_t y, int m, int d) { y -= m <= 2; int64_t era = floordiv(y, 400); unsigned yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468; }
static void civil_days(int64_t z, int *y, int *m, int *d) {
	z += 719468; int64_t era = floordiv(z, 146097); unsigned doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *y = yoe + era * 400 + (*m <= 2);
}
static int wday_of(int64_t day) { int w = (day + 4) % 7; return w < 0 ? w + 7 : w; }     /* 0 Sunday */
static int mdays(int y, int m) { static const int n[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }; return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : n[m - 1]; }
static struct tm tm_of(cmin c) { int64_t dd = day_of(c); int y, m, d; civil_days(dd, &y, &m, &d); int mi = c - dd * DAY; struct tm t = { .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = mi / 60, .tm_min = mi % 60, .tm_wday = wday_of(dd), .tm_isdst = -1 }; t.tm_yday = dd - days_civil(y, 1, 1); return t; }

static GHashTable *zones;                               /* TZID -> GTimeZone; an invitation's own VTIMEZONE under its name */
static char *local_id;
static GMutex zlock;                                    /* a subscription is parsed on its own thread */
static GTimeZone *zone(const char *id) {
	if (!id || (local_id && !strcmp(id, local_id))) return NULL;
	g_mutex_lock(&zlock);
	GTimeZone *z = NULL; if (!zones) zones = g_hash_table_new(g_str_hash, g_str_equal);
	if (!g_hash_table_lookup_extended(zones, id, NULL, (gpointer *)&z)) {
		const char *n = id; if (*n == '/') { const char *s = n; for (int k = 0; *s && k < 3; s++) if (*s == '/' && ++k == 3) n = s + 1; }      /* /mozilla.org/2005/Europe/Rome */
		z = g_time_zone_new_identifier(n); g_hash_table_insert(zones, g_strdup(id), z);
	}
	g_mutex_unlock(&zlock); return z;
}
static int64_t to_unix(cmin c, GTimeZone *z) {
	int64_t dd = day_of(c); int y, m, d; civil_days(dd, &y, &m, &d); int mi = c - dd * DAY;
	if (y < 1 || y > 9999) return 0;
	GDateTime *t = z ? g_date_time_new(z, y, m, d, mi / 60, mi % 60, 0) : g_date_time_new_local(y, m, d, mi / 60, mi % 60, 0);
	if (!t) return 0;
	int64_t u = g_date_time_to_unix(t); g_date_time_unref(t); return u;
}
static cmin from_unix(int64_t u, GTimeZone *z) {
	GDateTime *t = g_date_time_new_from_unix_utc(u); if (!t) return 0;
	GDateTime *l = z ? g_date_time_to_timezone(t, z) : g_date_time_to_local(t); cmin c = 0;
	if (l) { c = floordiv(u + g_date_time_get_utc_offset(l) / 1000000, 60); g_date_time_unref(l); }
	g_date_time_unref(t); return c;
}
static cmin now_local(void) { return from_unix(time(NULL), NULL); }
static cmin loc_of(const struct item *it, cmin c) { if (it->allday) return c; GTimeZone *z = zone(it->tzid); return z ? from_unix(to_unix(c, z), NULL) : c; }
static cmin own_of(const struct item *it, cmin local) { if (it->allday) return local; GTimeZone *z = zone(it->tzid); return z ? from_unix(to_unix(local, NULL), z) : local; }
static void find_local(void) {
	char *l = g_file_read_link("/etc/localtime", NULL), *p = l ? strstr(l, "zoneinfo/") : NULL; const char *e = getenv("TZ");
	if (e && *e && strchr(e, '/')) local_id = g_strdup(e[0] == ':' ? e + 1 : e);
	else if (p) local_id = g_strdup(p + 9);
	else { char *t = NULL; if (g_file_get_contents("/etc/timezone", &t, NULL, NULL)) { g_strstrip(t); if (*t) local_id = g_strdup(t); g_free(t); } }
	g_free(l);
}

/* ---------- items ---------- */
static char *new_uid(void) { char *u = g_uuid_string_random(), *r = g_strconcat(u, "@wayhorn", NULL); g_free(u); return r; }
static struct item *item_new(bool task) {
	struct item *it = g_new0(struct item, 1); it->task = task; it->remind = -1; it->ex = g_array_new(FALSE, FALSE, sizeof(cmin)); it->att = g_ptr_array_new_with_free_func(g_free); it->extra = g_string_new("");
	it->title = g_strdup(""); it->loc = g_strdup(""); it->url = g_strdup(""); it->notes = g_strdup(""); return it;
}
static void item_free(void *p) {
	struct item *it = p; g_free(it->uid); g_free(it->title); g_free(it->loc); g_free(it->url); g_free(it->notes); g_free(it->rrule); g_free(it->tzid);
	g_array_free(it->ex, TRUE); g_ptr_array_free(it->att, TRUE); g_string_free(it->extra, TRUE); g_free(it);
}
static struct item *item_copy(const struct item *a) {
	struct item *it = g_new(struct item, 1); *it = *a; it->uid = g_strdup(a->uid); it->title = g_strdup(a->title); it->loc = g_strdup(a->loc); it->url = g_strdup(a->url); it->notes = g_strdup(a->notes); it->rrule = g_strdup(a->rrule); it->tzid = g_strdup(a->tzid);
	it->ex = g_array_new(FALSE, FALSE, sizeof(cmin)); g_array_append_vals(it->ex, a->ex->data, a->ex->len); it->att = g_ptr_array_new_with_free_func(g_free); for (guint i = 0; i < a->att->len; i++) g_ptr_array_add(it->att, g_strdup(a->att->pdata[i])); it->extra = g_string_new(a->extra->str); return it;
}
static struct calr *cal_new(const char *name) {
	struct calr *c = g_new0(struct calr, 1); char *u = g_uuid_string_random(); snprintf(c->id, sizeof c->id, "%s", u); g_free(u);
	c->name = g_strdup(name); c->on = c->keep_rem = c->keep_tasks = true; c->added = time(NULL); c->items = g_ptr_array_new_with_free_func(item_free);
	c->rgb[0] = 0.8; c->rgb[1] = 1; c->rgb[2] = 0.8; return c;
}
static void cal_free(void *p) { struct calr *c = p; g_free(c->name); g_free(c->url); g_free(c->pub); g_free(c->error); g_ptr_array_free(c->items, TRUE); g_free(c); }

/* ---------- reading ---------- */
static char *unesc(const char *s) { GString *o = g_string_new(NULL); for (; *s; s++) { if (*s == '\\' && s[1]) { s++; g_string_append_c(o, *s == 'n' || *s == 'N' ? '\n' : *s); } else g_string_append_c(o, *s); } return g_string_free(o, FALSE); }
static char *prm(const char *params, const char *key) {   /* ;TZID="x";VALUE=DATE */
	size_t kl = strlen(key);
	for (const char *p = params; p && *p == ';';) {
		p++; bool hit = !g_ascii_strncasecmp(p, key, kl) && p[kl] == '='; const char *v = strchr(p, '='); if (!v) return NULL; v++;
		const char *e; bool q = *v == '"'; if (q) { v++; e = strchr(v, '"'); if (!e) return NULL; } else e = v + strcspn(v, ";");
		if (hit) return g_strndup(v, e - v);
		p = e + q; p += strcspn(p, ";");
	}
	return NULL;
}
static bool p_time(const char *v, cmin *c, bool *date, bool *utc) {
	int y, m, d, h = 0, mi = 0; *date = false; *utc = false;
	if (sscanf(v, "%4d%2d%2d", &y, &m, &d) != 3 || m < 1 || m > 12 || d < 1 || d > mdays(y, m) || y < 1 || y > 9999) return false;
	const char *t = strlen(v) > 8 && v[8] == 'T' ? v + 9 : NULL;
	if (!t) *date = true; else { if (sscanf(t, "%2d%2d", &h, &mi) != 2 || h > 24 || mi > 59 || h < 0 || mi < 0) return false; *utc = strchr(t, 'Z') != NULL; }
	*c = days_civil(y, m, d) * DAY + h * 60 + mi; return true;
}
static bool p_dur(const char *v, int64_t *min) {          /* -P1DT2H30M */
	int sg = 1; if (*v == '-') { sg = -1; v++; } else if (*v == '+') v++;
	if (*v++ != 'P') return false;
	int64_t t = 0; while (*v) { if (*v == 'T') { v++; continue; } char *e; long n = strtol(v, &e, 10); if (e == v || n < 0 || n > 10000000) return false; t += *e == 'W' ? n * 7 * DAY : *e == 'D' ? n * DAY : *e == 'H' ? n * 60 : *e == 'M' ? n : 0; if (!*e) return false; v = e + 1; }
	*min = sg * t; return true;
}
static void set_str(char **p, char *v) { g_free(*p); *p = v; }
/* a VTIMEZONE as a POSIX rule, for names the system does not know ("W. Europe Standard Time") */
struct vtz { char *id; int off[2]; int mon[2], wk[2], wd[2], at[2]; bool rule[2], have[2]; int in; int64_t last[2]; };
static void vtz_done(struct vtz *z) {
	if (!z->id || !z->have[0]) return;
	GTimeZone *sys = zone(z->id); if (sys || (local_id && !strcmp(z->id, local_id))) return;
	char b[160]; int n = snprintf(b, sizeof b, "WST%s%02d:%02d", z->off[0] < 0 ? "+" : "-", abs(z->off[0]) / 60, abs(z->off[0]) % 60);
	if (z->have[1] && z->rule[0] && z->rule[1]) snprintf(b + n, sizeof b - n, "WDT%s%02d:%02d,M%d.%d.%d/%d,M%d.%d.%d/%d", z->off[1] < 0 ? "+" : "-", abs(z->off[1]) / 60, abs(z->off[1]) % 60, z->mon[1], z->wk[1], z->wd[1], z->at[1], z->mon[0], z->wk[0], z->wd[0], z->at[0]);
	GTimeZone *t = g_time_zone_new_identifier(b);
	if (t) { g_mutex_lock(&zlock); g_hash_table_insert(zones, g_strdup(z->id), t); g_mutex_unlock(&zlock); }
}
static int wd_code(const char *s) { static const char *n[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" }; for (int i = 0; i < 7; i++) if (!g_ascii_strncasecmp(s, n[i], 2)) return i; return -1; }
static void vtz_line(struct vtz *z, const char *name, const char *val) {
	int k = z->in; if (k < 0) { if (!g_ascii_strcasecmp(name, "TZID")) set_str(&z->id, g_strdup(val)); return; }
	if (!g_ascii_strcasecmp(name, "TZOFFSETTO")) { int o = atoi(val + (*val == '+' || *val == '-')); if (strlen(val) > 5) o /= 100; o = o / 100 * 60 + o % 100; z->off[k] = *val == '-' ? -o : o; z->have[k] = true; }
	else if (!g_ascii_strcasecmp(name, "DTSTART")) { cmin c; bool d, u; if (p_time(val, &c, &d, &u)) z->at[k] = (c - day_of(c) * DAY) / 60; }
	else if (!g_ascii_strcasecmp(name, "RRULE")) {
		const char *m = strstr(val, "BYMONTH="), *d = strstr(val, "BYDAY="); if (!m || !d) return;
		char *e; long w = strtol(d + 6, &e, 10); int wd = wd_code(e); if (wd < 0) return;
		z->mon[k] = atoi(m + 8); z->wk[k] = w < 0 ? 5 : w ? w : 1; z->wd[k] = wd; z->rule[k] = z->mon[k] >= 1 && z->mon[k] <= 12 && z->wk[k] <= 5;
	}
}
static void it_time(struct item *it, const char *params, const char *val, cmin *c, bool *ok, bool main) {
	bool date, utc; if (!p_time(val, c, &date, &utc)) return;
	char *tz = prm(params, "TZID"); *ok = true;
	if (main) { it->allday = date; set_str(&it->tzid, date ? NULL : utc ? g_strdup("UTC") : g_strdup(tz)); if (!date && !utc && tz && !zone(tz) && !(local_id && !strcmp(tz, local_id))) set_str(&it->tzid, NULL); }
	else if (!date && !it->allday) {                       /* the others follow the start's zone */
		GTimeZone *from = utc ? zone("UTC") : zone(tz);
		if (utc || (tz && g_strcmp0(tz, it->tzid))) { GTimeZone *own = zone(it->tzid); *c = from_unix(to_unix(*c, from), own); }
	} else if (!date && it->allday) *c = day_of(*c) * DAY;
	g_free(tz);
}
/* reads the items of an iCalendar text into c (name and colour too when they are there); false: not a calendar */
static bool ics_read(struct calr *c, const char *text, char **name) {
	GString *t = g_string_new(NULL);                    /* unfolded */
	for (const char *p = text; *p; p++) { if (*p == '\r') continue; if (*p == '\n' && (p[1] == ' ' || p[1] == '\t')) { p++; continue; } g_string_append_c(t, *p); }
	if (!g_utf8_validate(t->str, -1, NULL)) { char *u = g_convert(t->str, -1, "UTF-8", "WINDOWS-1252", NULL, NULL, NULL); if (!u) u = g_utf8_make_valid(t->str, -1); g_string_assign(t, u); g_free(u); }
	char **ln = g_strsplit(t->str, "\n", -1); g_string_free(t, TRUE);
	bool cal = false; int pass;
	for (int i = 0; ln[i]; i++) if (!g_ascii_strncasecmp(ln[i] + (g_str_has_prefix(ln[i], "\xef\xbb\xbf") ? 3 : 0), "BEGIN:VCALENDAR", 15)) { cal = true; break; }
	if (!cal) { g_strfreev(ln); return false; }
	for (pass = 0; pass < 2; pass++) {                  /* the zones first: they may come after what uses them */
		struct vtz z = { .in = -1 }; bool inz = false; struct item *it = NULL; int alarm = 0, skip = 0; GString *al = NULL; int64_t a_min = 0; cmin a_at = 0; int a_kind = 0; int64_t dur = -1; bool gone = false;
		GPtrArray *late = g_ptr_array_new();                /* times that wait for DTSTART's zone */
		for (int i = 0; ln[i]; i++) {
			char *l = ln[i]; size_t k = 0; bool q = false; for (; l[k] && (q || (l[k] != ':')); k++) if (l[k] == '"') q = !q;
			if (l[k] != ':') continue;
			char *val = l + k + 1, *head = g_strndup(l, k), *params = strchr(head, ';'); char *ps = params ? g_strdup(params) : NULL; if (params) *params = 0;
			#define IS(x) (!g_ascii_strcasecmp(head, x))
			#define VAL(x) (!g_ascii_strcasecmp(val, x))
			if (pass == 0) {
				if (IS("BEGIN") && VAL("VTIMEZONE")) { inz = true; z = (struct vtz){ .in = -1 }; }
				else if (inz && IS("END") && VAL("VTIMEZONE")) { vtz_done(&z); g_free(z.id); z.id = NULL; inz = false; }
				else if (inz && IS("BEGIN")) z.in = VAL("DAYLIGHT"); else if (inz && IS("END")) z.in = -1;
				else if (inz) vtz_line(&z, head, val);
			} else if (IS("BEGIN")) {
				if (!it && !skip && (VAL("VEVENT") || VAL("VTODO"))) { it = item_new(VAL("VTODO")); dur = -1; alarm = 0; gone = false; }
				else if (it) { if (!alarm++) { al = g_string_new(NULL); a_kind = 0; } g_string_append_printf(al, "%s\n", l); }
				else if (!VAL("VCALENDAR")) skip++;
			} else if (IS("END")) {
				if (alarm) {
					g_string_append_printf(al, "%s\n", l);
					if (!--alarm) { if (a_kind && it->remind < 0 && !it->has_remat) { if (a_kind == 1) it->remind = a_min > 0 ? 0 : -a_min; else { it->has_remat = true; it->remat = a_at; } } else g_string_append(it->extra, al->str); g_string_free(al, TRUE); al = NULL; }
				} else if (it) {
					for (guint j = 0; j < late->len; j++) {      /* DTEND, DUE, EXDATE, RECURRENCE-ID */
						char *L = late->pdata[j], *v = strchr(L, 1); *v++ = 0; char *P = strchr(L, ';'); char *pp = P ? g_strdup(P) : NULL; if (P) *P = 0;
						bool ok = false; cmin x;
						if (!g_ascii_strcasecmp(L, "EXDATE")) { char **e = g_strsplit(v, ",", -1); for (int m = 0; e[m]; m++) { ok = false; it_time(it, pp, e[m], &x, &ok, false); if (ok) g_array_append_val(it->ex, x); } g_strfreev(e); }
						else { bool first = !it->has_start && g_ascii_strcasecmp(L, "RECURRENCE-ID"); it_time(it, pp, v, &x, &ok, first); if (ok) { if (!g_ascii_strcasecmp(L, "RECURRENCE-ID")) { it->has_recid = true; it->recid = x; } else { it->has_end = true; it->end = x; } } }
						g_free(pp); g_free(L);
					}
					g_ptr_array_set_size(late, 0);
					if (!it->task) { if (dur >= 0 && it->has_start && !it->has_end) { it->end = it->start + dur; it->has_end = true; } if (!it->has_end) it->end = it->start + (it->allday ? DAY : 0); it->has_end = true; if (it->end < it->start) it->end = it->start; if (it->allday && it->end <= it->start) it->end = it->start + DAY; }
					if (!it->uid) it->uid = new_uid();
					if ((!it->task && !it->has_start) || gone) item_free(it); else g_ptr_array_add(c->items, it);
					it = NULL;
				} else if (skip) skip--;
			} else if (alarm) {
				g_string_append_printf(al, "%s\n", l);
				if (alarm == 1 && IS("TRIGGER")) { bool d, u; cmin x; if (p_dur(val, &a_min)) a_kind = 1; else if (p_time(val, &x, &d, &u)) { a_kind = 2; a_at = u ? from_unix(to_unix(x, zone("UTC")), NULL) : x; } }
			} else if (it) {
				if (IS("UID")) set_str(&it->uid, g_strdup(val)); else if (IS("SUMMARY")) set_str(&it->title, unesc(val)); else if (IS("LOCATION")) set_str(&it->loc, unesc(val));
				else if (IS("DESCRIPTION")) set_str(&it->notes, unesc(val)); else if (IS("URL")) set_str(&it->url, g_strdup(val));
				else if (IS("DTSTART")) it_time(it, ps, val, &it->start, &it->has_start, true);
				else if (IS("DTEND") || IS("DUE") || IS("EXDATE") || IS("RECURRENCE-ID")) g_ptr_array_add(late, g_strdup_printf("%s%s\001%s", head, ps ? ps : "", val));
				else if (IS("DURATION")) p_dur(val, &dur); else if (IS("RRULE")) set_str(&it->rrule, g_strdup(val));
				else if (IS("PRIORITY")) { int v = atoi(val); it->prio = v < 1 || v > 9 ? 0 : v < 5 ? 1 : v == 5 ? 5 : 9; } else if (IS("COMPLETED")) { cmin x; bool d, u; it->done = true; if (p_time(val, &x, &d, &u)) it->done_at = u ? from_unix(to_unix(x, zone("UTC")), NULL) : x; }
				else if (IS("STATUS") && (VAL("COMPLETED"))) it->done = true; else if (IS("STATUS") && VAL("CANCELLED") && !it->task) { gone = true; g_string_append_printf(it->extra, "%s\n", l); }
				else if (IS("PERCENT-COMPLETE") || IS("DTSTAMP")) ; else if (IS("ATTENDEE")) g_ptr_array_add(it->att, g_strdup(l));
				else g_string_append_printf(it->extra, "%s\n", l);
			} else if (!skip && IS("X-WR-CALNAME") && name && !*name) *name = unesc(val);
			#undef IS
			#undef VAL
			g_free(head); g_free(ps);
		}
		if (it) item_free(it); if (al) g_string_free(al, TRUE); g_free(z.id); for (guint j = 0; j < late->len; j++) g_free(late->pdata[j]); g_ptr_array_free(late, TRUE);
	}
	g_strfreev(ln); return true;
}

/* ---------- writing ---------- */
static void w_line(GString *o, const char *l) {           /* folded at 75 octets, never inside a character */
	size_t n = strlen(l), at = 0; int room = 75;
	while (n - at > (size_t)room) { size_t e = at + room; while (e > at && ((unsigned char)l[e] & 0xC0) == 0x80) e--; g_string_append_len(o, l + at, e - at); g_string_append(o, "\r\n "); at = e; room = 74; }
	g_string_append(o, l + at); g_string_append(o, "\r\n");
}
static void w_raw(GString *o, const char *s) { char **l = g_strsplit(s, "\n", -1); for (int i = 0; l[i]; i++) if (*l[i]) w_line(o, l[i]); g_strfreev(l); }
static void w_text(GString *o, const char *k, const char *v) { if (!v || !*v) return; GString *b = g_string_new(k); g_string_append_c(b, ':'); for (; *v; v++) { if (*v == '\n') g_string_append(b, "\\n"); else if (*v == '\r') continue; else { if (strchr("\\;,", *v)) g_string_append_c(b, '\\'); g_string_append_c(b, *v); } } w_line(o, b->str); g_string_free(b, TRUE); }
static void stamp(cmin c, bool date, bool utc, char *b, size_t n) { struct tm t = tm_of(c); if (date) snprintf(b, n, "%04d%02d%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday); else snprintf(b, n, "%04d%02d%02dT%02d%02d00%s", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, utc ? "Z" : ""); }
static void w_time(GString *o, const struct item *it, const char *k, cmin c) {
	char b[40], l[300]; bool utc = it->tzid && !strcmp(it->tzid, "UTC"); stamp(c, it->allday, utc, b, sizeof b);
	if (it->allday) snprintf(l, sizeof l, "%s;VALUE=DATE:%s", k, b); else if (it->tzid && !utc) snprintf(l, sizeof l, strpbrk(it->tzid, ":;,") ? "%s;TZID=\"%s\":%s" : "%s;TZID=%s:%s", k, it->tzid, b); else snprintf(l, sizeof l, "%s:%s", k, b);
	w_line(o, l);
}
static void w_zone(GString *o, const char *id) {          /* this year's two changes, as yearly rules */
	GTimeZone *z = zone(id); GTimeZone *own = z ? g_time_zone_ref(z) : g_time_zone_new_local(); time_t now = time(NULL); int y = tm_of(from_unix(now, own)).tm_year + 1900;
	int64_t u0 = days_civil(y, 1, 1) * 86400; char l[200]; int n = 0; snprintf(l, sizeof l, "TZID:%s", id); w_line(o, "BEGIN:VTIMEZONE"); w_line(o, l);
	#define OFF(u) ((int)(g_time_zone_get_offset(own, g_time_zone_find_interval(own, G_TIME_TYPE_UNIVERSAL, u)) / 60))
	int prev = OFF(u0), first = prev;
	for (int64_t u = u0; u < u0 + 365 * 86400; u += 3600) {
		int c = OFF(u); if (c == prev) continue;
		cmin at = floordiv(u, 60) + prev; struct tm t = tm_of(at); int wk = (t.tm_mday - 1) / 7 + 1; if (t.tm_mday + 7 > mdays(y, t.tm_mon + 1)) wk = -1; char st[40]; static const char *wn[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
		const char *kind = c > prev ? "DAYLIGHT" : "STANDARD"; stamp(at - (cmin)(days_civil(y, 1, 1) - days_civil(y, 1, 1)) * DAY, false, false, st, sizeof st);
		/* the same rule since 1970, so that older dates are covered too: its first day of that year */
		{ int64_t d0 = days_civil(1970, t.tm_mon + 1, 1), d; if (wk > 0) { d = d0 + (t.tm_wday - wday_of(d0) + 7) % 7 + (wk - 1) * 7; } else { int64_t e = d0 + mdays(1970, t.tm_mon + 1) - 1; d = e - (wday_of(e) - t.tm_wday + 7) % 7; } stamp(d * DAY + t.tm_hour * 60 + t.tm_min, false, false, st, sizeof st); }
		g_string_append_printf(o, "BEGIN:%s\r\nDTSTART:%s\r\nTZOFFSETFROM:%c%02d%02d\r\nTZOFFSETTO:%c%02d%02d\r\nRRULE:FREQ=YEARLY;BYMONTH=%d;BYDAY=%d%s\r\nEND:%s\r\n", kind, st, prev < 0 ? '-' : '+', abs(prev) / 60, abs(prev) % 60, c < 0 ? '-' : '+', abs(c) / 60, abs(c) % 60, t.tm_mon + 1, wk, wn[t.tm_wday], kind);
		prev = c; n++;
	}
	#undef OFF
	if (!n) g_string_append_printf(o, "BEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:%c%02d%02d\r\nTZOFFSETTO:%c%02d%02d\r\nEND:STANDARD\r\n", first < 0 ? '-' : '+', abs(first) / 60, abs(first) % 60, first < 0 ? '-' : '+', abs(first) / 60, abs(first) % 60);
	w_line(o, "END:VTIMEZONE"); g_time_zone_unref(own);
}
static void w_item(GString *o, const struct item *it, bool notes, bool rem) {
	const char *k = it->task ? "VTODO" : "VEVENT"; char b[40], l[80]; g_string_append_printf(o, "BEGIN:%s\r\n", k);
	g_string_append(o, "UID:"); { GString *u = g_string_new("UID:"); g_string_append(u, it->uid); g_string_truncate(o, o->len - 4); w_line(o, u->str); g_string_free(u, TRUE); }
	stamp(floordiv(time(NULL), 60), false, true, b, sizeof b); snprintf(l, sizeof l, "DTSTAMP:%s", b); w_line(o, l);
	if (it->has_recid) w_time(o, it, "RECURRENCE-ID", it->recid);
	if (it->has_start) w_time(o, it, "DTSTART", it->start);
	if (it->has_end) w_time(o, it, it->task ? "DUE" : "DTEND", it->end);
	if (it->rrule) { char *r = g_strconcat("RRULE:", it->rrule, NULL); w_line(o, r); g_free(r); }
	for (guint i = 0; i < it->ex->len; i++) w_time(o, it, "EXDATE", g_array_index(it->ex, cmin, i));
	w_text(o, "SUMMARY", it->title); w_text(o, "LOCATION", it->loc); if (notes) w_text(o, "DESCRIPTION", it->notes);
	if (*it->url) { char *r = g_strconcat("URL:", it->url, NULL); w_line(o, r); g_free(r); }
	if (it->prio) { snprintf(l, sizeof l, "PRIORITY:%d", it->prio); w_line(o, l); }
	if (it->done) { w_line(o, "STATUS:COMPLETED"); if (it->done_at) { stamp(floordiv(to_unix(it->done_at, NULL), 60), false, true, b, sizeof b); snprintf(l, sizeof l, "COMPLETED:%s", b); w_line(o, l); } }
	for (guint i = 0; i < it->att->len; i++) w_line(o, it->att->pdata[i]);
	if (rem && (it->remind >= 0 || it->has_remat)) {
		if (it->has_remat) { stamp(floordiv(to_unix(it->remat, NULL), 60), false, true, b, sizeof b); snprintf(l, sizeof l, "TRIGGER;VALUE=DATE-TIME:%s", b); } else snprintf(l, sizeof l, "TRIGGER:-PT%dM", it->remind);
		w_line(o, "BEGIN:VALARM"); w_line(o, "ACTION:DISPLAY"); w_line(o, "DESCRIPTION:Reminder"); w_line(o, l); w_line(o, "END:VALARM");
	}
	w_raw(o, it->extra->str); g_string_append_printf(o, "END:%s\r\n", k);
}
static char *ics_write(const char *name, GPtrArray *items, bool notes, bool rem, bool tasks) {
	GString *o = g_string_new("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Wayhorn//Wayhorn Calendar//EN\r\n"); if (name) w_text(o, "X-WR-CALNAME", name);
	GHashTable *z = g_hash_table_new(g_str_hash, g_str_equal);
	for (guint i = 0; i < items->len; i++) { struct item *it = items->pdata[i]; if (it->tzid && !it->allday && strcmp(it->tzid, "UTC") && (tasks || !it->task) && g_hash_table_add(z, it->tzid)) w_zone(o, it->tzid); }
	g_hash_table_destroy(z);
	for (guint i = 0; i < items->len; i++) { struct item *it = items->pdata[i]; if (tasks || !it->task) w_item(o, it, notes, rem); }
	g_string_append(o, "END:VCALENDAR\r\n"); return g_string_free(o, FALSE);
}

/* ---------- recurrence ---------- */
struct rule { int freq, interval, count, wkst, nday, dn[32], dw[32], nmd, md[31], nmo, mo[12], npos, pos[16]; bool until; cmin until_c; };   /* freq 0 day 1 week 2 month 3 year */
static bool rule_parse(const struct item *it, struct rule *r) {
	memset(r, 0, sizeof *r); r->freq = -1; r->interval = 1; r->wkst = 1; if (!it->rrule) return false;
	char **p = g_strsplit(it->rrule, ";", -1);
	for (int i = 0; p[i]; i++) {
		char *v = strchr(p[i], '='); if (!v) continue; *v++ = 0; const char *k = p[i]; char **e = g_strsplit(v, ",", -1);
		if (!g_ascii_strcasecmp(k, "FREQ")) { static const char *n[] = { "DAILY", "WEEKLY", "MONTHLY", "YEARLY" }; for (int j = 0; j < 4; j++) if (!g_ascii_strcasecmp(v, n[j])) r->freq = j; }
		else if (!g_ascii_strcasecmp(k, "INTERVAL")) { r->interval = atoi(v); if (r->interval < 1) r->interval = 1; } else if (!g_ascii_strcasecmp(k, "COUNT")) r->count = atoi(v);
		else if (!g_ascii_strcasecmp(k, "WKST")) { int w = wd_code(v); if (w >= 0) r->wkst = w; }
		else if (!g_ascii_strcasecmp(k, "UNTIL")) { bool d, u; cmin c; if (p_time(v, &c, &d, &u)) { r->until = true; r->until_c = u && !it->allday ? from_unix(to_unix(c, zone("UTC")), zone(it->tzid)) : d ? c + DAY - 1 : c; } }
		else if (!g_ascii_strcasecmp(k, "BYDAY")) for (int j = 0; e[j] && r->nday < 32; j++) { char *q; long n = strtol(e[j], &q, 10); int w = wd_code(q); if (w >= 0) { r->dn[r->nday] = n; r->dw[r->nday++] = w; } }
		else if (!g_ascii_strcasecmp(k, "BYMONTHDAY")) for (int j = 0; e[j] && r->nmd < 31; j++) r->md[r->nmd++] = atoi(e[j]);
		else if (!g_ascii_strcasecmp(k, "BYMONTH")) for (int j = 0; e[j] && r->nmo < 12; j++) r->mo[r->nmo++] = atoi(e[j]);
		else if (!g_ascii_strcasecmp(k, "BYSETPOS")) for (int j = 0; e[j] && r->npos < 16; j++) r->pos[r->npos++] = atoi(e[j]);
		g_strfreev(e);
	}
	g_strfreev(p); return r->freq >= 0;
}
static int i64cmp(const void *a, const void *b) { int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return x < y ? -1 : x > y; }
static bool in_ints(const int *a, int n, int v) { for (int i = 0; i < n; i++) if (a[i] == v) return true; return false; }
static int by_days(const struct rule *r, int64_t a, int64_t b, int64_t *out) {   /* the BYDAY days of [a, b): "2MO", "-1FR", "TU" */
	int n = 0; for (int64_t d = a; d < b; d++) for (int j = 0; j < r->nday; j++) if (r->dw[j] == wday_of(d)) { int f = (d - a) / 7 + 1, l = -((b - 1 - d) / 7 + 1); if (!r->dn[j] || r->dn[j] == f || r->dn[j] == l) { out[n++] = d; break; } } return n;
}
static int rule_days(const struct rule *r, int64_t d0, int64_t k, int64_t *out) {   /* the days of the k-th period */
	int n = 0, y, m, d; civil_days(d0, &y, &m, &d);
	if (r->freq == 0) { int64_t x = d0 + k * r->interval; int yy, mm, dd; civil_days(x, &yy, &mm, &dd); if ((!r->nmo || in_ints(r->mo, r->nmo, mm)) && (!r->nday || in_ints(r->dw, r->nday, wday_of(x))) && (!r->nmd || in_ints(r->md, r->nmd, dd) || in_ints(r->md, r->nmd, dd - mdays(yy, mm) - 1))) out[n++] = x; return n; }
	if (r->freq == 1) { int64_t w = d0 - (wday_of(d0) - r->wkst + 7) % 7 + k * r->interval * 7; for (int i = 0; i < 7; i++) if (r->nday ? in_ints(r->dw, r->nday, wday_of(w + i)) : wday_of(w + i) == wday_of(d0)) { int yy, mm, dd; civil_days(w + i, &yy, &mm, &dd); if (!r->nmo || in_ints(r->mo, r->nmo, mm)) out[n++] = w + i; } }
	else {
		int m0, m1; if (r->freq == 2) { int64_t t = (int64_t)y * 12 + m - 1 + k * r->interval; y = t / 12; m0 = m1 = t % 12 + 1; if (r->nmo && !in_ints(r->mo, r->nmo, m0)) return 0; } else { y += k * r->interval; m0 = 1; m1 = 12; }
		if (y > 9000) return 0;
		if (r->freq == 3 && r->nday && !r->nmo && !r->nmd) n = by_days(r, days_civil(y, 1, 1), days_civil(y + 1, 1, 1), out);
		else for (int q = m0; q <= m1; q++) {
			if (r->freq == 3 && !(r->nmo ? in_ints(r->mo, r->nmo, q) : r->nmd ? true : q == m)) continue;
			int64_t a = days_civil(y, q, 1); int md = mdays(y, q);
			if (r->nmd) { for (int i = 1; i <= md; i++) if ((in_ints(r->md, r->nmd, i) || in_ints(r->md, r->nmd, i - md - 1)) && (!r->nday || in_ints(r->dw, r->nday, wday_of(a + i - 1)))) out[n++] = a + i - 1; }
			else if (r->nday) n += by_days(r, a, a + md, out + n);
			else if (d <= md) out[n++] = a + d - 1;
		}
	}
	qsort(out, n, sizeof *out, i64cmp);
	if (r->npos) { int64_t s[400]; int c = 0; for (int i = 0; i < n; i++) if (in_ints(r->pos, r->npos, i + 1) || in_ints(r->pos, r->npos, i - n)) s[c++] = out[i]; memcpy(out, s, c * sizeof *s); n = c; }
	return n;
}
typedef bool (*occ_fn)(struct calr *c, struct item *it, cmin occ, cmin ls, cmin le, void *u);   /* false: enough */
static bool overridden(struct calr *c, struct item *m, cmin ls) { for (guint i = 0; i < c->items->len; i++) { struct item *o = c->items->pdata[i]; if (o->has_recid && o != m && !strcmp(o->uid, m->uid) && loc_of(o, o->recid) == ls) return true; } return false; }
/* the occurrences that touch the local time [from, to) */
static void expand(struct calr *c, struct item *it, cmin from, cmin to, occ_fn fn, void *u) {
	if (it->task || !it->has_start) return;
	cmin dur = it->end - it->start; struct rule r;
	if (it->has_recid || !rule_parse(it, &r)) { cmin a = loc_of(it, it->start), b = a + dur; if (a < to && (b > from || a >= from)) fn(c, it, it->start, a, b, u); return; }
	int64_t d0 = day_of(it->start), days[400]; int tod = it->start - d0 * DAY, n = 0; int64_t k = 0;
	if (!r.count && day_of(from) > d0) { int64_t gap = day_of(from) - d0 - dur / DAY - 2; static const double per[] = { 1, 7, 31, 366 }; k = gap / (per[r.freq] * r.interval) - 1; if (k < 0) k = 0; }
	for (int guard = 0; guard < 40000; guard++, k++) {
		int nd = rule_days(&r, d0, k, days);
		for (int i = 0; i < nd; i++) {
			cmin s = days[i] * DAY + tod; if (s < it->start) continue;
			if (r.until && s > r.until_c) return;
			if (r.count && ++n > r.count) return;
			cmin a = loc_of(it, s), b = a + dur; if (a >= to + 2 * DAY) return;
			if (a >= to || (b <= from && a < from)) continue;
			bool skip = false; for (guint e = 0; e < it->ex->len; e++) if (g_array_index(it->ex, cmin, e) == s) skip = true;
			if (!skip && !overridden(c, it, a) && !fn(c, it, s, a, b, u)) return;
		}
		if (r.freq == 3 ? 1970 + (d0 / 365) + k * r.interval > 2200 : (r.freq == 2 ? 31 : r.freq == 1 ? 7 : 1) * k * r.interval > 90000) return;
	}
}

/* ---------- the files ---------- */
static char *cal_path(const char *name) { return g_build_filename(cal_dir, name, NULL); }
static bool put_file(const char *path, const char *s) {   /* whole or not at all, for this user only */
	char *t = g_strdup_printf("%s.%d.new", path, (int)getpid()); int fd = open(t, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); size_t n = strlen(s), k = 0; bool ok = fd >= 0;
	while (ok && k < n) { ssize_t w = write(fd, s + k, n - k); if (w <= 0) ok = false; else k += w; }
	if (fd >= 0) { if (ok && fsync(fd) != 0) ok = false; if (close(fd) != 0) ok = false; }
	if (ok) ok = rename(t, path) == 0; if (!ok) unlink(t); g_free(t); return ok;
}
static bool cals_save_index(void) {
	GKeyFile *k = g_key_file_new();
	for (guint i = 0; i < cals->len; i++) {
		struct calr *c = cals->pdata[i]; g_key_file_set_string(k, c->id, "name", c->name); g_key_file_set_boolean(k, c->id, "on", c->on); g_key_file_set_int64(k, c->id, "added", c->added);
		char b[16]; snprintf(b, sizeof b, "#%02X%02X%02X", (int)(c->rgb[0] * 255 + .5), (int)(c->rgb[1] * 255 + .5), (int)(c->rgb[2] * 255 + .5)); g_key_file_set_string(k, c->id, "color", b);
		if (c->url) { g_key_file_set_string(k, c->id, "url", c->url); g_key_file_set_integer(k, c->id, "every", c->every); g_key_file_set_int64(k, c->id, "fetched", c->fetched); }
		if (c->pub) { g_key_file_set_string(k, c->id, "publish", c->pub); g_key_file_set_boolean(k, c->id, "publish_auto", c->pub_auto); }
		g_key_file_set_boolean(k, c->id, "reminders", c->keep_rem); g_key_file_set_boolean(k, c->id, "tasks", c->keep_tasks);
	}
	char *s = g_key_file_to_data(k, NULL, NULL), *p = cal_path("calendars.ini"); bool ok = put_file(p, s); g_free(p); g_free(s); g_key_file_free(k); return ok;
}
static bool cal_save(struct calr *c) { char *s = ics_write(c->name, c->items, true, true, true), *n = g_strconcat(c->id, ".ics", NULL), *p = cal_path(n); bool ok = put_file(p, s); if (ok) c->dirty = false; g_free(p); g_free(n); g_free(s); return ok; }
static void cal_strip(struct calr *c) { for (guint i = c->items->len; i-- > 0;) { struct item *it = c->items->pdata[i]; if (it->task && !c->keep_tasks) g_ptr_array_remove_index(c->items, i); else if (!c->keep_rem) { it->remind = -1; it->has_remat = false; } } }
static void hex_rgb(const char *s, double *rgb) { unsigned r, g, b; if (s && sscanf(s, "#%2x%2x%2x", &r, &g, &b) == 3) { rgb[0] = r / 255.0; rgb[1] = g / 255.0; rgb[2] = b / 255.0; } }
static void cals_load(void) {                             /* a file that cannot be read keeps its calendar off the disk's way: never overwritten */
	if (!local_id) find_local();
	if (!cal_dir) cal_dir = g_build_filename(g_get_user_data_dir(), "wayhorn", "calendar", NULL);
	g_mkdir_with_parents(cal_dir, 0700); if (cals) g_ptr_array_free(cals, TRUE); cals = g_ptr_array_new_with_free_func(cal_free);
	GKeyFile *k = g_key_file_new(); char *p = cal_path("calendars.ini"); g_key_file_load_from_file(k, p, G_KEY_FILE_NONE, NULL); g_free(p);
	char **g = g_key_file_get_groups(k, NULL);
	for (int i = 0; g[i]; i++) {
		if (strchr(g[i], '/') || strlen(g[i]) > 60) continue;
		char *nm = g_key_file_get_string(k, g[i], "name", NULL); struct calr *c = cal_new(nm ? nm : "Calendar"); g_free(nm); snprintf(c->id, sizeof c->id, "%s", g[i]);
		c->on = g_key_file_get_boolean(k, g[i], "on", NULL); c->added = g_key_file_get_int64(k, g[i], "added", NULL); char *h = g_key_file_get_string(k, g[i], "color", NULL); hex_rgb(h, c->rgb); g_free(h);
		c->url = g_key_file_get_string(k, g[i], "url", NULL); c->every = g_key_file_get_integer(k, g[i], "every", NULL); c->fetched = g_key_file_get_int64(k, g[i], "fetched", NULL);
		c->pub = g_key_file_get_string(k, g[i], "publish", NULL); c->pub_auto = g_key_file_get_boolean(k, g[i], "publish_auto", NULL); c->keep_rem = g_key_file_get_boolean(k, g[i], "reminders", NULL); c->keep_tasks = g_key_file_get_boolean(k, g[i], "tasks", NULL);
		char *n = g_strconcat(c->id, ".ics", NULL), *f = cal_path(n), *t = NULL;
		if (g_file_get_contents(f, &t, NULL, NULL) && !ics_read(c, t, NULL) && *t) { char *b = g_strconcat(f, ".damaged", NULL); put_file(b, t); g_free(b); }
		if (c->url) cal_strip(c);
		g_free(t); g_free(f); g_free(n); g_ptr_array_add(cals, c);
	}
	g_strfreev(g); g_key_file_free(k);
}

/* ---------- reminders: "reminders" holds what was dismissed (0) or snoozed (until), by item and occurrence ---------- */
struct due { struct calr *c; struct item *it; cmin occ, when; int64_t trig; char key[400]; };
static GKeyFile *rem_state(void) { GKeyFile *k = g_key_file_new(); char *p = cal_path("reminders"); g_key_file_load_from_file(k, p, G_KEY_FILE_NONE, NULL); g_free(p); return k; }
static void rem_key(const struct item *it, cmin occ, char *b, size_t n) { char *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, it->uid, -1); snprintf(b, n, "%s-%lld", h, (long long)(it->task ? it->remat : loc_of(it, occ) - it->remind)); g_free(h); }
struct scan { GKeyFile *st; int64_t now, next; GArray *due; };
static void scan_one(struct scan *s, struct calr *c, struct item *it, cmin occ, cmin when, cmin end, int64_t trig) {
	struct due d = { c, it, occ, when, trig, "" }; rem_key(it, occ, d.key, sizeof d.key);
	if (g_key_file_has_key(s->st, "state", d.key, NULL)) { int64_t v = g_key_file_get_int64(s->st, "state", d.key, NULL); if (v == 0) return; trig = v; }
	if (trig > s->now) { if (!s->next || trig < s->next) s->next = trig; return; }
	if (to_unix(end, NULL) < s->now && (d.trig < s->now - 86400 || d.trig < c->added)) return;      /* long over */
	if (s->due) g_array_append_val(s->due, d);
}
static bool scan_occ(struct calr *c, struct item *it, cmin occ, cmin ls, cmin le, void *u) { scan_one(u, c, it, occ, ls, le, to_unix(ls - it->remind, NULL)); return true; }
/* what is due now (due, if not NULL), and when to look again */
static int64_t rem_scan(GArray *due) {
	struct scan s = { rem_state(), time(NULL), 0, due }; cmin n = now_local();
	for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; for (guint j = 0; j < c->items->len; j++) { struct item *it = c->items->pdata[j];
		if (it->task) { if (it->has_remat && !it->done) scan_one(&s, c, it, 0, it->has_end ? it->end : it->remat, it->remat + 7 * DAY, to_unix(it->remat, NULL)); }
		else if (it->remind >= 0) expand(c, it, n - 2 * DAY, n + 45 * DAY + it->remind, scan_occ, &s); } }
	g_key_file_free(s.st); int64_t again = s.now + 30 * 86400; return s.next && s.next < again ? s.next : again;
}
static void rem_set(const char *key, int64_t v) {          /* and forgets what is older than three months */
	GKeyFile *k = rem_state(); g_key_file_set_int64(k, "state", key, v); char **e = g_key_file_get_keys(k, "state", NULL, NULL); cmin old = now_local() - 400 * DAY;
	for (int i = 0; e && e[i]; i++) { char *d = strrchr(e[i], '-'); if (d && atoll(d + 1) < old) g_key_file_remove_key(k, "state", e[i], NULL); }
	g_strfreev(e); char *s = g_key_file_to_data(k, NULL, NULL), *p = cal_path("reminders"); put_file(p, s); g_free(p); g_free(s); g_key_file_free(k);
}
static void rem_plan(bool on) {                           /* next-reminder: the time wayhorn-notifyd opens the Reminder window at */
	GArray *d = g_array_new(FALSE, FALSE, sizeof(struct due)); int64_t t = rem_scan(d); if (d->len) t = time(NULL); g_array_free(d, TRUE);
	char b[40]; snprintf(b, sizeof b, "%lld\n", on ? (long long)t : 0LL); char *p = cal_path("next-reminder"); put_file(p, b); g_free(p);
}
#endif
