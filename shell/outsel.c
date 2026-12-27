#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "outsel.h"

#define MAX_OUTS 16

struct outp {
	uint32_t global;
	struct wl_output *o;
	char name[64];
};
static struct outp outs[MAX_OUTS];
static int n_outs;

static void o_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
		int32_t sp, const char *make, const char *model, int32_t tr) {
	(void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)make; (void)model; (void)tr;
}
static void o_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
	(void)d; (void)o; (void)f; (void)w; (void)h; (void)r;
}
static void o_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void o_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static void o_name(void *d, struct wl_output *o, const char *name) {
	(void)o;
	struct outp *p = d;
	snprintf(p->name, sizeof p->name, "%s", name);
}
static void o_description(void *d, struct wl_output *o, const char *desc) { (void)d; (void)o; (void)desc; }

static const struct wl_output_listener o_listener = {
	.geometry = o_geometry, .mode = o_mode, .done = o_done, .scale = o_scale,
	.name = o_name, .description = o_description,
};

struct wl_output *ui_output_bind(struct wl_registry *r, uint32_t name, uint32_t ver) {
	if (n_outs >= MAX_OUTS) return NULL;
	struct outp *p = &outs[n_outs++];
	memset(p, 0, sizeof *p);
	p->global = name;
	p->o = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4);
	wl_output_add_listener(p->o, &o_listener, p);
	return p->o;
}

void ui_output_unbind(uint32_t name) {
	for (int i = 0; i < n_outs; i++)
		if (outs[i].global == name) {
			if (wl_output_get_version(outs[i].o) >= 3) wl_output_release(outs[i].o);
			outs[i] = outs[--n_outs];
			return;
		}
}

static bool read_primary(char *buf, size_t n) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (!rt || !disp) return false;
	char path[512];
	snprintf(path, sizeof path, "%s/wayhorn-primary-output.%s", rt, disp);
	FILE *f = fopen(path, "r");
	if (!f) return false;
	bool ok = fgets(buf, n, f) != NULL;
	fclose(f);
	if (ok) buf[strcspn(buf, "\r\n")] = 0;
	return ok && *buf;
}

struct wl_output *ui_output_pick(struct wl_display *d, bool primary) {
	bool unnamed = false;
	for (int i = 0; i < n_outs; i++) if (!outs[i].name[0]) unnamed = true;
	if (unnamed && d) wl_display_roundtrip(d); /* the name events follow the bind */

	char want[64] = "";
	if (primary) read_primary(want, sizeof want);
	if (!want[0]) {
		const char *env = getenv("WAYHORN_OUTPUT");
		if (env) snprintf(want, sizeof want, "%s", env);
	}
	if (want[0])
		for (int i = 0; i < n_outs; i++)
			if (!strcmp(outs[i].name, want)) return outs[i].o;
	return n_outs ? outs[0].o : NULL;
}

int ui_output_count(void) { return n_outs; }
struct wl_output *ui_output_get(int i) { return i >= 0 && i < n_outs ? outs[i].o : NULL; }
const char *ui_output_name(struct wl_output *o) { for (int i = 0; i < n_outs; i++) if (outs[i].o == o) return outs[i].name; return ""; }
