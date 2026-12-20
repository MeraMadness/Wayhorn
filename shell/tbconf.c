#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "tbconf.h"

static const char *keys[] = { "lock", "autohide", "ontop", "group", "ql", "thumbs", "lang", "wmp", "hideinactive" };

void tbconf_path(char *out, int n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/taskbar", home ? home : ".");
}

static bool *field(struct tbconf *c, int i) {
	bool *f[] = { &c->lock, &c->autohide, &c->ontop, &c->group, &c->ql, &c->thumbs, &c->lang, &c->wmp, &c->hideinactive };
	return f[i];
}

void tbconf_load(struct tbconf *c) {
	*c = (struct tbconf){ .lock = true, .autohide = false, .ontop = true, .group = true, .ql = true, .thumbs = true, .lang = true, .wmp = false, .hideinactive = true };
	char p[600], line[160];
	tbconf_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f))
		for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
			size_t l = strlen(keys[i]);
			if (!strncmp(line, keys[i], l) && line[l] == '=') *field(c, i) = atoi(line + l + 1) != 0;
		}
	fclose(f);
}

void tbconf_save(const struct tbconf *cc) {
	struct tbconf c = *cc;
	char p[600], d[600], tmp[640], line[512];
	tbconf_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	snprintf(tmp, sizeof tmp, "%s.tmp", p);
	FILE *out = fopen(tmp, "w");
	if (!out) return;
	FILE *in = fopen(p, "r");
	if (in) { /* keep the lines we do not own */
		while (fgets(line, sizeof line, in)) {
			bool ours = false;
			for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
				size_t l = strlen(keys[i]);
				if (!strncmp(line, keys[i], l) && line[l] == '=') ours = true;
			}
			if (!ours) fputs(line, out);
		}
		fclose(in);
	}
	for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) fprintf(out, "%s=%d\n", keys[i], *field(&c, i));
	fclose(out);
	rename(tmp, p);
}
