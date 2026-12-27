/* The Windows Experience Index of this computer: what wayhorn-winsat measured (shell/winsat.c), read by Performance
 * Information and Tools, System and Games. ~/.local/share/wayhorn/winsat: "key=value" lines. */
#ifndef WAYHORN_WINSAT_H
#define WAYHORN_WINSAT_H
#include <glob.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WS_CPU, WS_MEM, WS_GFX, WS_GAME, WS_DISK, WS_N };
struct winsat {
	bool ok;                     /* rated, all five parts */
	double score[WS_N], base;    /* 1.0 to 5.9, as in Vista; the base score is the lowest */
	double raw[WS_N];            /* millions of steps/s, GB/s, Gtexel/s, frames/s, MB/s */
	char gpu[128], hw[256]; time_t when;
};
static const char *const winsat_key[WS_N] = { "cpu", "memory", "graphics", "gaming", "disk" };

static inline void winsat_path(char *out, size_t n) {
	const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
	if (x && *x) snprintf(out, n, "%s/wayhorn/winsat", x); else snprintf(out, n, "%s/.local/share/wayhorn/winsat", h ? h : ".");
}
/* the parts the index depends on (processor, memory, display adapters): another string later means "New hardware detected" */
static inline void winsat_hw(char *out, size_t n) {
	char l[512], cpu[128] = ""; double gb = 0; FILE *f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "model name", 10) || !strncmp(l, "Hardware", 8)) { char *c = strchr(l, ':'); if (c) { c += strspn(c, ": "); c[strcspn(c, "\n")] = 0; snprintf(cpu, sizeof cpu, "%s", c); } break; }
	if (f) fclose(f);
	if ((f = fopen("/proc/meminfo", "r"))) { if (fgets(l, sizeof l, f) && !strncmp(l, "MemTotal:", 9)) gb = atof(l + 9) / 1048576.0; fclose(f); }
	size_t o = (size_t)snprintf(out, n, "%s|%d GB", cpu, (int)(gb + 0.999));
	glob_t g; if (glob("/sys/class/drm/card[0-9]*/device/device", 0, NULL, &g) == 0) {
		char seen[8][16]; int ns = 0;                            /* a card's connectors have the same device: once is enough */
		for (size_t i = 0; i < g.gl_pathc; i++) {
			char id[16] = ""; if ((f = fopen(g.gl_pathv[i], "r"))) { if (fgets(id, sizeof id, f)) id[strcspn(id, "\n")] = 0; fclose(f); }
			bool dup = !id[0]; for (int k = 0; k < ns; k++) if (!strcmp(seen[k], id)) dup = true;
			if (dup || ns == 8 || o + 20 > n) continue;
			memcpy(seen[ns++], id, sizeof id); o += (size_t)snprintf(out + o, n - o, "|%s", id);
		}
		globfree(&g);
	}
}
static inline void winsat_load(struct winsat *w) {
	memset(w, 0, sizeof *w);
	char p[1100], l[400]; winsat_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0; char *v = strchr(l, '='); if (!v) continue;
		*v++ = 0;
		if (!strcmp(l, "gpu")) snprintf(w->gpu, sizeof w->gpu, "%s", v);
		else if (!strcmp(l, "hardware")) snprintf(w->hw, sizeof w->hw, "%s", v);
		else if (!strcmp(l, "time")) w->when = (time_t)atoll(v);
		else for (int i = 0; i < WS_N; i++) if (!strcmp(l, winsat_key[i])) sscanf(v, "%lf %lf", &w->score[i], &w->raw[i]);
	}
	fclose(f);
	w->ok = true; w->base = 5.9;
	for (int i = 0; i < WS_N; i++) { if (!(w->score[i] >= 1 && w->score[i] <= 5.9)) w->ok = false; else if (w->score[i] < w->base) w->base = w->score[i]; }
}
static inline bool winsat_new_hw(const struct winsat *w) { char h[256]; winsat_hw(h, sizeof h); return w->ok && strcmp(h, w->hw) != 0; }

int winsat_run(int fd);              /* winsat.c: measure and save; each part's number (0 to 4) is written to fd as it starts. 0: done */
#endif
