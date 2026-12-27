#pragma once
/* the list of time zones, for Date and Time and for the clock gadget's options */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
/* ---- the zones: every entry of zone1970.tab and UTC, as "(GMT+01:00) Europe/Rome", sorted by offset then name ---- */
struct tzent { char id[64]; char label[96]; long off; };
static struct tzent *tzs; static int n_tz;
static const char *tz_labels[700];
static int tz_cmp(const void *a, const void *b) { const struct tzent *x = a, *y = b; return x->off != y->off ? (x->off < y->off ? -1 : 1) : strcmp(x->id, y->id); }
static void tz_load(void) {
	if (tzs) return;
	tzs = calloc(700, sizeof *tzs);
	char *old = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
	time_t now = time(NULL);
	FILE *f = fopen("/usr/share/zoneinfo/zone1970.tab", "r"); if (!f) f = fopen("/usr/share/zoneinfo/zone.tab", "r");
	char line[512];
	const char *extra[1] = { "UTC" };
	for (int pass = 0; pass < 2; pass++) {
		while (n_tz < 699) {
			char id[64] = "";
			if (pass == 0) { if (!f || !fgets(line, sizeof line, f)) break; if (line[0] == '#') continue; char a[64], b[64]; if (sscanf(line, "%63s %63s %63s", a, b, id) != 3) continue; }
			else { if (n_tz && !strcmp(tzs[n_tz - 1].id, extra[0])) break; snprintf(id, sizeof id, "%s", extra[0]); }
			setenv("TZ", id, 1); tzset();
			struct tm tm; localtime_r(&now, &tm);
			struct tzent *z = &tzs[n_tz++];
			snprintf(z->id, sizeof z->id, "%s", id); z->off = tm.tm_gmtoff;
			long o = labs(z->off);
			char nice[64]; snprintf(nice, sizeof nice, "%s", id); for (char *c = nice; *c; c++) if (*c == '_') *c = ' ';
			if (!z->off) snprintf(z->label, sizeof z->label, "(GMT) %s", nice);
			else snprintf(z->label, sizeof z->label, "(GMT%c%02ld:%02ld) %s", z->off < 0 ? '-' : '+', o / 3600, (o % 3600) / 60, nice);
			if (pass == 1) break;
		}
	}
	if (f) fclose(f);
	if (old) { setenv("TZ", old, 1); free(old); } else unsetenv("TZ");
	tzset();
	qsort(tzs, n_tz, sizeof *tzs, tz_cmp);
	for (int i = 0; i < n_tz; i++) tz_labels[i] = tzs[i].label;
}
static int tz_index(const char *id) { tz_load(); for (int i = 0; i < n_tz; i++) if (!strcmp(tzs[i].id, id)) return i; return -1; }
