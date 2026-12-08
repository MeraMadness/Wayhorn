/* wlr-output-management client: see outman.h */
#include <string.h>
#include <stdio.h>
#include <wayland-client.h>
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "outman.h"

static struct wl_display *dpy;
static struct zwlr_output_manager_v1 *mgr;
static uint32_t serial;
static bool done;
static struct om_head heads[OM_MAX_HEADS];
static int n_heads;

static struct om_head *head_of(struct zwlr_output_head_v1 *h) { for (int i = 0; i < n_heads; i++) if (heads[i].obj == h) return &heads[i]; return NULL; }
static struct om_mode *mode_of(struct zwlr_output_mode_v1 *m, struct om_head **hp) {
	for (int i = 0; i < n_heads; i++) for (int k = 0; k < heads[i].n_modes; k++) if (heads[i].modes[k].obj == m) { if (hp) *hp = &heads[i]; return &heads[i].modes[k]; }
	return NULL;
}

static void m_size(void *d, struct zwlr_output_mode_v1 *m, int32_t w, int32_t h) { (void)d; struct om_mode *x = mode_of(m, NULL); if (x) { x->w = w; x->h = h; } }
static void m_refresh(void *d, struct zwlr_output_mode_v1 *m, int32_t r) { (void)d; struct om_mode *x = mode_of(m, NULL); if (x) x->refresh = r; }
static void m_preferred(void *d, struct zwlr_output_mode_v1 *m) { (void)d; struct om_mode *x = mode_of(m, NULL); if (x) x->preferred = true; }
static void m_finished(void *d, struct zwlr_output_mode_v1 *m) { (void)d; (void)m; }
static const struct zwlr_output_mode_v1_listener mode_l = { m_size, m_refresh, m_preferred, m_finished };

static void h_name(void *d, struct zwlr_output_head_v1 *h, const char *s) { (void)d; struct om_head *x = head_of(h); if (x) snprintf(x->name, sizeof x->name, "%s", s); }
static void h_desc(void *d, struct zwlr_output_head_v1 *h, const char *s) { (void)d; struct om_head *x = head_of(h); if (x) snprintf(x->description, sizeof x->description, "%s", s); }
static void h_phys(void *d, struct zwlr_output_head_v1 *h, int32_t w, int32_t hh) { (void)d; struct om_head *x = head_of(h); if (x) { x->phys_w = w; x->phys_h = hh; } }
static void h_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) {
	(void)d; struct om_head *x = head_of(h);
	if (!x || x->n_modes >= OM_MAX_MODES) return;
	struct om_mode *md = &x->modes[x->n_modes++]; memset(md, 0, sizeof *md); md->obj = m;
	zwlr_output_mode_v1_add_listener(m, &mode_l, NULL);
}
static void h_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t e) { (void)d; struct om_head *x = head_of(h); if (x) x->enabled = e; }
static void h_cur(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) {
	(void)d; struct om_head *x = head_of(h), *o = NULL;
	if (!x) return;
	struct om_mode *md = mode_of(m, &o);
	x->cur = md && o == x ? (int)(md - x->modes) : -1;
}
static void h_pos(void *d, struct zwlr_output_head_v1 *h, int32_t px, int32_t py) { (void)d; struct om_head *x = head_of(h); if (x) { x->x = px; x->y = py; } }
static void h_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t) { (void)d; struct om_head *x = head_of(h); if (x) x->transform = t; }
static void h_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s) { (void)d; struct om_head *x = head_of(h); if (x) x->scale = wl_fixed_to_double(s); }
static void h_finished(void *d, struct zwlr_output_head_v1 *h) {
	(void)d;
	for (int i = 0; i < n_heads; i++) if (heads[i].obj == h) { heads[i] = heads[--n_heads]; break; }
}
static void h_make(void *d, struct zwlr_output_head_v1 *h, const char *s) { (void)d; struct om_head *x = head_of(h); if (x) snprintf(x->make, sizeof x->make, "%s", s); }
static void h_model(void *d, struct zwlr_output_head_v1 *h, const char *s) { (void)d; struct om_head *x = head_of(h); if (x) snprintf(x->model, sizeof x->model, "%s", s); }
static void h_serial(void *d, struct zwlr_output_head_v1 *h, const char *s) { (void)d; (void)h; (void)s; }
static void h_async(void *d, struct zwlr_output_head_v1 *h, uint32_t s) { (void)d; (void)h; (void)s; }
static const struct zwlr_output_head_v1_listener head_l = { h_name, h_desc, h_phys, h_mode, h_enabled, h_cur, h_pos, h_transform, h_scale, h_finished, h_make, h_model, h_serial, h_async };

static void mg_head(void *d, struct zwlr_output_manager_v1 *m, struct zwlr_output_head_v1 *h) {
	(void)d; (void)m;
	if (n_heads >= OM_MAX_HEADS) return;
	struct om_head *x = &heads[n_heads++];
	memset(x, 0, sizeof *x); x->obj = h; x->cur = -1; x->scale = 1;
	zwlr_output_head_v1_add_listener(h, &head_l, NULL);
}
static void mg_done(void *d, struct zwlr_output_manager_v1 *m, uint32_t s) { (void)d; (void)m; serial = s; done = true; }
static void mg_finished(void *d, struct zwlr_output_manager_v1 *m) { (void)d; (void)m; mgr = NULL; }
static const struct zwlr_output_manager_v1_listener mgr_l = { mg_head, mg_done, mg_finished };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, zwlr_output_manager_v1_interface.name)) {
		mgr = wl_registry_bind(r, name, &zwlr_output_manager_v1_interface, ver < 4 ? ver : 4);
		zwlr_output_manager_v1_add_listener(mgr, &mgr_l, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

static bool connect_once(void) {
	if (dpy) return mgr != NULL;
	dpy = wl_display_connect(NULL);
	if (!dpy) return false;
	struct wl_registry *r = wl_display_get_registry(dpy);
	wl_registry_add_listener(r, &reg_l, NULL);
	wl_display_roundtrip(dpy);
	if (!mgr) return false;
	for (int i = 0; i < 20 && !done; i++) wl_display_roundtrip(dpy);   /* heads, modes, then done */
	return true;
}

int om_read(struct om_head *out, int max) {
	if (!connect_once()) return 0;
	wl_display_roundtrip(dpy);
	int n = n_heads < max ? n_heads : max;
	memcpy(out, heads, n * sizeof *out);
	return n;
}

static int result;                                              /* 0 waiting, 1 succeeded, -1 failed or cancelled */
static void c_ok(void *d, struct zwlr_output_configuration_v1 *c) { (void)d; (void)c; result = 1; }
static void c_fail(void *d, struct zwlr_output_configuration_v1 *c) { (void)d; (void)c; result = -1; }
static const struct zwlr_output_configuration_v1_listener conf_l = { c_ok, c_fail, c_fail };

bool om_apply(const struct om_head *want, int n, bool test) {
	if (!connect_once()) return false;
	wl_display_roundtrip(dpy);                                     /* the newest serial */
	struct zwlr_output_configuration_v1 *c = zwlr_output_manager_v1_create_configuration(mgr, serial);
	zwlr_output_configuration_v1_add_listener(c, &conf_l, NULL);
	for (int i = 0; i < n; i++) {
		const struct om_head *w = &want[i];
		if (!w->enabled) { zwlr_output_configuration_v1_disable_head(c, w->obj); continue; }
		struct zwlr_output_configuration_head_v1 *ch = zwlr_output_configuration_v1_enable_head(c, w->obj);
		if (w->cur >= 0 && w->cur < w->n_modes) zwlr_output_configuration_head_v1_set_mode(ch, w->modes[w->cur].obj);
		zwlr_output_configuration_head_v1_set_position(ch, w->x, w->y);
		zwlr_output_configuration_head_v1_set_transform(ch, w->transform);
		zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(w->scale > 0 ? w->scale : 1));
	}
	result = 0;
	if (test) zwlr_output_configuration_v1_test(c); else zwlr_output_configuration_v1_apply(c);
	for (int i = 0; i < 50 && !result; i++) wl_display_roundtrip(dpy);
	zwlr_output_configuration_v1_destroy(c);
	done = false;
	for (int i = 0; i < 10 && !done; i++) wl_display_roundtrip(dpy); /* the new state */
	return result == 1;
}
