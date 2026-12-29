/* wayhorn-taskbar: glass taskbar + Start orb + clock, as a wlr-layer-shell client.
 * The compositor blurs the area behind it (namespace "wayhorn-taskbar"). */
#define _GNU_SOURCE
#include <cairo.h>
#include <glib-unix.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib.h>
#include <fontconfig/fontconfig.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <linux/input-event-codes.h>

#include "bluetooth.h"
#include "jumplist.h"
#include "menu.h"
#include "tbconf.h"
#include "outsel.h"
#include "tooltip.h"
#include "wmpfly.h"
#include "tray.h"
#include "ui.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

/* metrics measured on a real Vista (96 dpi): the bar is 30 px, the orb 40 px across, centred on it */
#define BAR_H      30   /* visible bar, also the exclusive zone */
#define SURF_H     64   /* bar + room for the orb to overhang it (a custom orb can be big) */
#define ORB_R      20
#define ORB_CX     30
#define ORB_IMG_W  72   /* optional sprite: 3 stacked states (normal, hover, pressed) */
#define ORB_IMG_H  54
#define ORB_SCALE  0.8  /* the sprite's orb is 50 px wide; Vista draws it 40 px */
#define ORB_SPR_CX 36   /* centre of the orb inside one sprite frame */
#define ORB_SPR_CY 27
#define CLOCK_RIGHT 17   /* the time ends this far from the screen edge (measured on the VM) */
static double clock_text_w(void);
#define CLOCK_W    (clock_text_w() + CLOCK_RIGHT - 8)   /* the clock box, from its left edge to the screen edge, less the tray's 8 px gap */

/* task buttons (metrics from the reference taskbar) */
#define TASKS_X0    70
#define TASK_MAX_W  158
#define TASK_SPACING 4
#define TASK_TOP    2      /* inside the bar */
#define TASK_H      26
#define ICON_SZ     16

/* quick launch: icons right after the orb */
static bool cls;            /* Windows Classic / Standard: the grey bar, a Start button, black text (set by draw_bar) */
static int ql_x_v = 62;     /* where the quick launch starts: 62, or further right behind a wide Start button */
#define QL_X        ql_x_v
#define QL_CELL     24
#define MAX_QL      32
#define QL_VIS      6                /* icons shown before the rest move behind the » chevron */
#define QL_CHEV_W   16
enum ql_kind { QL_DESKTOP, QL_SWITCH, QL_APP };
struct ql { enum ql_kind kind; char *name, *exec, *icon; cairo_surface_t *img; char *id; };

/* system tray cells sit between the task buttons and the clock */
#define TRAY_CELL   22
enum cell_kind { C_SNI, C_VOL, C_NET, C_BAT, C_MORE, C_BT, C_LANG, C_WS, C_BURN, C_SAFE };
static bool tint_on;
static double tint_r, tint_g, tint_b;
static long long tint_seen = -1;

static cairo_surface_t *wh_tray_icon(enum cell_kind kind);
struct tray_cell { enum cell_kind kind; struct tray_item *it; double x; };

struct app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_output *output;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct zwlr_foreign_toplevel_manager_v1 *toplevel_mgr;
	struct wl_list tasks; /* struct task.link, in creation order */
	struct task *hover_task, *press_task;
	int press_button;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	int width;
	bool configured, running;
	GMainLoop *loop;
	struct tray_cell cells[96];
	int n_cells, hover_cell;
	double tray_left;
	guint idle_redraw;
	struct wl_surface *ptr_surface;   /* surface the pointer is currently over */
	char *menu_bus, *menu_path;       /* target of the open dbusmenu */
	double menu_anchor_x;
	int menu_gx, menu_gy;
	struct tray_item *menu_item_hint;
	struct task *menu_task;           /* the task button its right-click menu belongs to */
	char *hid_bus[32], *hid_path[32];   /* the tray items the arrow's right-click menu lets you show or hide */
	int n_hid;
	bool tray_open;                     /* the arrow is open: the hidden icons are shown in the bar */
	char *tip_key;                    /* text of the pending/visible tooltip */
	double tip_x;
	int tip_task_idx;                 /* >= 0 while hovering a task button */
	bool thumb_up;
	char tip_idxs[96];                /* the grouped windows to preview, "3,5,7" */
	bool tip_peek_desktop;            /* hovering the Show desktop icon */
	bool peek_up;
	guint peek_timer;
	guint tip_timer;
	double tasks_x0;
	int hover_ql;
	bool desktop_shown;

	bool orb_hover, orb_down;
	double px, py;
	double wmp_x;       /* left edge of the Windows Media Player toolbar (when it is shown) */
	int wmp_hover;      /* the toolbar button under the pointer, -2 on its frame, -1 off it */
	int wmp_down;       /* the toolbar button pressed, -1 none */
	bool wmp_vol_open;  /* the toolbar's volume slider is shown (its arrow was clicked) */
	int last_minute;
};


/* ---------- task buttons ---------- */

static struct tbconf tb;                 /* ~/.config/wayhorn/taskbar (the Properties dialog edits it) */

static bool bar_hidden;                  /* auto-hide: the bar is tucked away, a strip at the screen edge brings it back */
static guint hide_timer;
static bool last_ontop = true;

struct task {
	struct wl_list link;
	struct task *head;                /* grouped under this task's button (Group similar taskbar buttons) */
	int gn;                           /* on a group's first button: how many windows it stands for */
	struct app *app;
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char *title, *app_id;
	bool active, minimized, maximized, done, desk_min;
	int sent_x, sent_w;          /* last rectangle reported to the compositor */
	cairo_surface_t *icon; /* ICON_SZ x ICON_SZ */
	double glow[3];
	bool icon_tried, icon_plain; time_t icon_at;
	double x, w; /* layout, surface coords */
	bool on_out; /* the compositor says this window is on the monitor this bar is on */
};

static struct svgfile tasks_svg;
static bool have_tasks_svg;

static cairo_surface_t *get_frame(const char *prefix, int w, int h) {
	return have_tasks_svg ? svg_frame(&tasks_svg, prefix, w, h) : NULL;
}

/* glow colour from the icon: average of saturated, opaque pixels */
static void icon_glow(cairo_surface_t *icon, double out[3]) {
	out[0] = 0x33 / 255.0; out[1] = 0xc2 / 255.0; out[2] = 1.0; /* default */
	if (!icon) return;
	cairo_surface_flush(icon);
	unsigned char *d = cairo_image_surface_get_data(icon);
	int stride = cairo_image_surface_get_stride(icon);
	double r = 0, g = 0, b = 0, wsum = 0;
	for (int y = 0; y < ICON_SZ; y++) for (int x = 0; x < ICON_SZ; x++) {
		uint32_t px = *(uint32_t *)(d + y * stride + x * 4);
		double a = ((px >> 24) & 0xff) / 255.0;
		if (a < 0.5) continue;
		double pr = ((px >> 16) & 0xff) / 255.0 / a, pg = ((px >> 8) & 0xff) / 255.0 / a,
			pb = (px & 0xff) / 255.0 / a;
		double mx = fmax(pr, fmax(pg, pb)), mn = fmin(pr, fmin(pg, pb));
		double sat = mx > 0 ? (mx - mn) / mx : 0, wgt = sat * sat * a;
		r += pr * wgt; g += pg * wgt; b += pb * wgt; wsum += wgt;
	}
	if (wsum > 0.5) { out[0] = r / wsum; out[1] = g / wsum; out[2] = b / wsum; }
}

static void task_load_icon(struct task *t) {
	if (!t->app_id || (t->icon_tried && !(t->icon_plain && time(NULL) - t->icon_at > 3))) return;   /* none yet: X11 windows may send theirs late */
	t->icon_tried = true;
	t->icon = ui_window_icon(t->app_id, t->title, ICON_SZ); /* cached + owned by ui.c */
	t->icon_plain = ui_window_icon_generic; t->icon_at = time(NULL);
	icon_glow(t->icon, t->glow);
}

/* --- layout + drawing --- */

static bool local_only;  /* secondary bar: only the windows on its own monitor ("secondary=local" in ~/.config/wayhorn/taskbar) */
static bool secondary;   /* a taskbar on a monitor that is not the primary: task buttons and the clock only */

/* a task button this bar shows */
static bool task_shown(const struct task *t) {
	return t->done && !(secondary && local_only && !t->on_out);
}
static bool task_button(const struct task *t) { return task_shown(t) && !t->head; }     /* a grouped window has no button of its own */

/* Group similar taskbar buttons: windows of one program (same app id) share the first one's button */
static void group_compute(struct app *a) {
	struct task *t, *h;
	wl_list_for_each(t, &a->tasks, link) { t->head = NULL; t->gn = 1; }
	if (!tb.group) return;
	wl_list_for_each(t, &a->tasks, link) {
		if (!task_shown(t) || !t->app_id || !t->app_id[0]) continue;
		wl_list_for_each(h, &a->tasks, link) {
			if (h == t) break;
			if (task_shown(h) && !h->head && h->app_id && !strcmp(h->app_id, t->app_id)) { t->head = h; h->gn++; break; }
		}
	}
}
static const char *group_name(const struct task *t) {
	static char nm[80];
	if (!t->app_id) return "";
	if (g_str_has_prefix(t->app_id, "wayhorn-explorer") || !strcmp(t->app_id, "wayhorn-controlpanel") || !strcmp(t->app_id, "wayhorn-welcome")) return "Wayhorn Explorer";
	const char *dot = strrchr(t->app_id, '.'); snprintf(nm, sizeof nm, "%s", dot ? dot + 1 : t->app_id);
	if (g_str_has_prefix(nm, "wayhorn-")) memmove(nm, nm + 8, strlen(nm) - 7);
	if (nm[0]) nm[0] = (char)g_ascii_toupper(nm[0]);
	return nm;
}

static int task_count(struct app *a) {
	int n = 0;
	struct task *t;
	group_compute(a);
	wl_list_for_each(t, &a->tasks, link) if (task_button(t)) n++;
	return n;
}

static void layout_tasks(struct app *a) {
	int n = task_count(a);
	if (!n) return;
	double x0 = a->tasks_x0 > 0 ? a->tasks_x0 : TASKS_X0, x1 = (a->n_cells ? a->tray_left : a->width - CLOCK_W - 8) - 12;
	double avail = x1 - x0 - TASK_SPACING * (n - 1);
	double bw = floor(fmin(TASK_MAX_W, avail / n));
	if (bw < 20) bw = 20;
	double x = x0;
	struct task *t;
	wl_list_for_each(t, &a->tasks, link) {
		if (!task_shown(t)) continue;
		if (t->head) { t->x = t->head->x; t->w = t->head->w; continue; }          /* a grouped window flies to its group's button */
		t->x = x; t->w = bw;
		x += bw + TASK_SPACING;
	}
}

static struct task *task_at(struct app *a, double px, double py) {
	double top = SURF_H - BAR_H + TASK_TOP;
	if (py < top || py >= top + TASK_H) return NULL;
	struct task *t;
	wl_list_for_each(t, &a->tasks, link)
		if (task_button(t) && px >= t->x && px < t->x + t->w) return t;
	return NULL;
}

static void draw_text(cairo_t *cr, const char *font, const char *text,
		double x, double y, double w, PangoAlignment align, double alpha);

/* ---- progress on the buttons: the signal programs send for it (com.canonical.Unity.LauncherEntry; ours: tbprogress.h) ---- */

struct prog { char *sender, *app, *title; double f; bool visible; guint watch; };
static GPtrArray *progs;                 /* struct prog * */

static bool same_program(const char *x, const char *y) {
	if (!x || !y) return false;
	if (!g_ascii_strcasecmp(x, y)) return true;
	const char *i = jl_id(x), *j = jl_id(y);
	return i && j && !strcmp(i, j);
}
static double task_progress(struct app *a, struct task *t) {     /* 0..1, or -1; a group shows that of any of its windows */
	if (!progs || !progs->len) return -1;
	struct task *m;
	wl_list_for_each(m, &a->tasks, link) if (m == t || m->head == t)
		for (guint i = 0; i < progs->len; i++) {
			struct prog *p = g_ptr_array_index(progs, i);
			if (p->visible && same_program(p->app, m->app_id) && (!p->title || !*p->title || (m->title && !strcmp(p->title, m->title)))) return p->f;
		}
	return -1;
}
static void draw_progress(cairo_t *cr, double x, double y, double w, double h, double f) {   /* Vista's green, under the icon and the text */
	if (f < 0) return;
	double fw = floor((w - 4) * fmin(1, f)); x += 2; y += 2; h -= 4;
	if (fw < 1) return;
	cairo_save(cr); cairo_new_path(cr);
	if (cls) { cairo_set_source_rgb(cr, 0.55, 0.80, 0.55); cairo_rectangle(cr, x, y, fw, h); cairo_fill(cr); cairo_restore(cr); return; }
	double r = 2; w -= 4;
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2); cairo_close_path(cr); cairo_clip(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgba(g, 0, 0.62, 0.92, 0.60, 0.80); cairo_pattern_add_color_stop_rgba(g, 0.48, 0.24, 0.70, 0.22, 0.80);
	cairo_pattern_add_color_stop_rgba(g, 0.5, 0.04, 0.52, 0.05, 0.85); cairo_pattern_add_color_stop_rgba(g, 1, 0.20, 0.78, 0.20, 0.85);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, fw, h); cairo_fill(cr); cairo_pattern_destroy(g);
	if (fw < w) { cairo_set_source_rgba(cr, 0.85, 1, 0.82, 0.7); cairo_rectangle(cr, x + fw - 1, y, 1, h); cairo_fill(cr); }
	cairo_restore(cr);
}

static bool lhglass(void); static void lh_task(cairo_t *cr, double x, double y, double w, double h, bool active, bool hot, bool press);
static void draw_task(cairo_t *cr, struct app *a, struct task *t) {
	double top = SURF_H - BAR_H + TASK_TOP;
	bool hover = a->hover_task == t, press = a->press_task == t;
	bool grp_active = false; { struct task *m; wl_list_for_each(m, &a->tasks, link) if ((m == t || m->head == t) && m->active && !m->minimized) grp_active = true; }
	bool active = grp_active || press;
	int w = (int)t->w, h = TASK_H;

	/* As in real Vista: the focused window's button is the dark pressed-in "active" frame, the others
	 * are the light "normal" glass. (A reference screenshot with the Start menu open showed a light
	 * button only because the menu had taken the focus.) */
	if (cls) {                                                     /* Classic: a raised button, or pressed in and dithered when active */
		ui_classic_edge(cr, t->x, top, w, h, active ? 1 : 0, true);
		if (active && !press) {
			cairo_save(cr); cairo_rectangle(cr, t->x + 2, top + 2, w - 4, h - 4); cairo_clip(cr);
			cairo_set_source_rgb(cr, 1, 1, 1);
			for (int yy = 0; yy < h; yy++) for (int xx = (yy & 1); xx < w; xx += 2) { cairo_rectangle(cr, t->x + xx, top + yy, 1, 1); }
			cairo_fill(cr); cairo_restore(cr);
		}
		draw_progress(cr, t->x, top, w, h, task_progress(a, t));
		double ix = t->x + 4 + (active ? 1 : 0), iy = top + (h - ICON_SZ) / 2.0 + (active ? 1 : 0);
		task_load_icon(t);
		if (t->icon) { cairo_set_source_surface(cr, t->icon, ix, iy); cairo_paint(cr); }
		if (w >= 44 && t->title) {
			char glabel[200]; if (t->gn > 1) snprintf(glabel, sizeof glabel, "%d %s", t->gn, group_name(t)); else snprintf(glabel, sizeof glabel, "%s", t->title);
			double tx = ix + ICON_SZ + 4;
			draw_text(cr, active ? ui_font_bold : ui_font, glabel, tx, top + (h - 15) / 2.0 + (active ? 1 : 0), t->x + w - tx - 4, PANGO_ALIGN_LEFT, 1.0);
		}
		return;
	}
	int vm[4], vn; cairo_surface_t *vbtn = ui_vstyle_part("taskbar/button", vm, &vn);   /* an imported visual style's own button */
	if (vbtn && lhglass()) lh_task(cr, t->x, top, w, h, active, hover, press);
	else if (vbtn) {                                /* the toolbar button's states: normal, hot, pressed, disabled, checked, hot checked */
		int st = press ? 2 : active ? (hover ? 5 : 4) : hover ? 1 : 0;
		ui_vstyle_draw(cr, vbtn, vm, vn, st, t->x, top, w, h, t->minimized && !hover ? 0.65 : 1.0);
	} else {
	cairo_surface_t *frame = get_frame(active ? "active" : "normal", w, h);
	if (frame) {
		cairo_set_source_surface(cr, frame, t->x, top);
		cairo_paint_with_alpha(cr, t->minimized && !hover ? 0.65 : 1.0);
	}
	}

	if (hover && !press && !vbtn) {
		cairo_surface_t *hg = get_frame("hoverglow", w, h);
		if (hg) {
			cairo_set_source_surface(cr, hg, t->x, top);
			cairo_paint(cr);
		}

		/* radial glow following the pointer, tinted by the icon colour */
		double mx = fmin(fmax(a->px - t->x, 4), w - 4);
		cairo_save(cr);
		cairo_new_path(cr);
		double rx = t->x + 2, ry = top + 2, rw = w - 4, rh = h - 4, rr = 3;
		cairo_move_to(cr, rx + rr, ry);
		cairo_arc(cr, rx + rw - rr, ry + rr, rr, -M_PI / 2, 0);
		cairo_arc(cr, rx + rw - rr, ry + rh - rr, rr, 0, M_PI / 2);
		cairo_arc(cr, rx + rr, ry + rh - rr, rr, M_PI / 2, M_PI);
		cairo_arc(cr, rx + rr, ry + rr, rr, M_PI, 3 * M_PI / 2);
		cairo_close_path(cr);
		cairo_clip(cr);
		cairo_save(cr);
		cairo_translate(cr, t->x + mx, top + h);
		cairo_scale(cr, w * 0.9, h * 1.1);
		cairo_pattern_t *g = cairo_pattern_create_radial(0, 0, 0, 0, 0, 1);
		const double *c = t->glow;
		double cc[3] = { 0.92 * 0.8 + c[0] * 0.2, 0.92 * 0.8 + c[1] * 0.2, 0.92 * 0.8 + c[2] * 0.2 };
		cairo_pattern_add_color_stop_rgba(g, 0.00, cc[0], cc[1], cc[2], 0.95);
		cairo_pattern_add_color_stop_rgba(g, 0.50, c[0], c[1], c[2], 0.75);
		cairo_pattern_add_color_stop_rgba(g, 0.75, c[0], c[1], c[2], 0.40);
		cairo_pattern_add_color_stop_rgba(g, 1.00, c[0], c[1], c[2], 0.15);
		cairo_set_source(cr, g);
		cairo_paint_with_alpha(cr, 0.85);
		cairo_pattern_destroy(g);
		cairo_restore(cr);
		cairo_restore(cr);
	}

	draw_progress(cr, t->x, top, w, h, task_progress(a, t));

	/* icon + label */
	double ix = t->x + 8 + (active ? 1 : 0), iy = top + (h - ICON_SZ) / 2.0 + (active ? 0 : 0);
	bool icon_only = w < 44;
	if (icon_only) ix = t->x + (w - ICON_SZ) / 2.0;
	task_load_icon(t);
	if (t->icon) {
		cairo_set_source_surface(cr, t->icon, ix, iy);
		cairo_paint_with_alpha(cr, t->minimized ? 0.7 : 1.0);
	}
	if (!icon_only && t->title) {
		double tx = ix + ICON_SZ + 5;
		char glabel[200]; if (t->gn > 1) snprintf(glabel, sizeof glabel, "%d %s", t->gn, group_name(t)); else snprintf(glabel, sizeof glabel, "%s", t->title);
		draw_text(cr, ui_font, glabel, tx, top + (h - 15) / 2.0, t->x + w - tx - 6,
			PANGO_ALIGN_LEFT, t->minimized ? 0.85 : 1.0);
	}
}

/* --- quick launch --- */

static struct ql qls[MAX_QL];
static int n_ql;
static int ql_press = -1, ql_target = -1;     /* Quick Launch drag-reordering: the pressed icon and the slot it would drop into */
static double ql_press_x, ql_drag_x; static bool ql_dragging;
static void ql_save(void) {
	const char *home = getenv("HOME"); char path[512];
	if (!home) return;
	snprintf(path, sizeof path, "%s/.config/wayhorn/quicklaunch", home);
	FILE *f = fopen(path, "w"); if (!f) return;
	for (int i = 0; i < n_ql; i++) {
		if (qls[i].kind == QL_DESKTOP) fprintf(f, "@showdesktop\n");
		else if (qls[i].kind == QL_SWITCH) fprintf(f, "@switcher\n");
		else if (qls[i].id) fprintf(f, "%s\n", qls[i].id);
	}
	fclose(f);
}
static void ql_move(int from, int to) {
	if (from == to || from < 0 || to < 0 || from >= n_ql || to >= n_ql) return;
	struct ql t = qls[from];
	if (from < to) memmove(&qls[from], &qls[from + 1], sizeof(struct ql) * (to - from));
	else memmove(&qls[to + 1], &qls[to], sizeof(struct ql) * (from - to));
	qls[to] = t;
}
static int arrange_undo;                 /* 0 nothing to undo, 1 cascade, 2 stacked, 3 side by side */
static int nql(void) { return tb.ql ? n_ql : 0; }
static int qvis(void) { int n = nql(); return n > QL_VIS ? QL_VIS : n; }
static bool qchev(void) { return nql() > QL_VIS; }
static int menu_ql = -1;                 /* the Quick Launch icon a right-click menu was opened on */

static char *desktop_value(const char *path, const char *key) {
	FILE *f = fopen(path, "r");
	if (!f) return NULL;
	char line[1024], *out = NULL;
	bool in = false;
	size_t kl = strlen(key);
	while (!out && fgets(line, sizeof line, f)) {
		if (line[0] == '[') { in = !strncmp(line, "[Desktop Entry]", 15); continue; }
		if (in && !strncmp(line, key, kl) && line[kl] == '=') {
			line[strcspn(line, "\r\n")] = 0;
			out = g_strdup(line + kl + 1);
		}
	}
	fclose(f);
	return out;
}

static bool add_app_ql(const char *id) {
	if (n_ql >= MAX_QL) return false;
	char base[256];
	snprintf(base, sizeof base, "%s", id);
	size_t n = strlen(base);
	if (n > 8 && !strcmp(base + n - 8, ".desktop")) base[n - 8] = 0;
	const char *xdg = getenv("XDG_DATA_DIRS");
	char *dirs = g_strdup(xdg && *xdg ? xdg : "/usr/local/share:/usr/share");
	const char *home = getenv("HOME");
	char first[512] = "";
	if (home) snprintf(first, sizeof first, "%s/.local/share", home);
	char *list = g_strdup_printf("%s:%s", first, dirs);
	g_free(dirs);
	bool ok = false;
	for (char *d = strtok(list, ":"); d && !ok; d = strtok(NULL, ":")) {
		if (!*d) continue;
		char path[1024];
		snprintf(path, sizeof path, "%s/applications/%s.desktop", d, base);
		if (access(path, R_OK) != 0) continue;
		char *name = desktop_value(path, "Name"), *exec = desktop_value(path, "Exec"),
			*icon = desktop_value(path, "Icon");
		if (name && exec) {
			/* drop %f/%u style field codes */
			char clean[1024]; size_t j = 0;
			for (const char *c = exec; *c && j < sizeof clean - 1; c++) {
				if (*c == '%' && c[1]) { c++; continue; }
				clean[j++] = *c;
			}
			clean[j] = 0;
			qls[n_ql++] = (struct ql){ QL_APP, name, g_strdup(clean), icon, NULL, g_strdup(base) };
			ok = true;
		} else { g_free(name); g_free(icon); }
		g_free(exec);
	}
	g_free(list);
	return ok;
}

static char *query_default_id(const char *cmd) {
	FILE *p = popen(cmd, "r");
	if (!p) return NULL;
	char buf[256] = "";
	if (!fgets(buf, sizeof buf, p)) buf[0] = 0;
	pclose(p);
	buf[strcspn(buf, "\r\n")] = 0;
	return buf[0] ? g_strdup(buf) : NULL;
}

static void load_quicklaunch(void) {
	const char *home = getenv("HOME");
	char path[512] = "";
	if (home) snprintf(path, sizeof path, "%s/.config/wayhorn/quicklaunch", home);
	FILE *f = *path ? fopen(path, "r") : NULL;
	if (f) {
		char line[256];
		while (n_ql < MAX_QL && fgets(line, sizeof line, f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (!line[0] || line[0] == '#') continue;
			if (!strcmp(line, "@showdesktop")) qls[n_ql++] = (struct ql){ QL_DESKTOP, g_strdup("Show desktop"), NULL, NULL, NULL };
			else if (!strcmp(line, "@switcher")) qls[n_ql++] = (struct ql){ QL_SWITCH, g_strdup("Switch between windows"), NULL, NULL, NULL };
			else add_app_ql(line);
		}
		fclose(f);
	} else {
		qls[n_ql++] = (struct ql){ QL_DESKTOP, g_strdup("Show desktop"), NULL, NULL, NULL };
		qls[n_ql++] = (struct ql){ QL_SWITCH, g_strdup("Switch between windows"), NULL, NULL, NULL };
		char *browser = query_default_id("xdg-settings get default-web-browser 2>/dev/null");
		if (browser) { add_app_ql(browser); g_free(browser); }
	}
	for (int i = 0; i < n_ql; i++) {
		char p[1024];
		if (qls[i].kind == QL_DESKTOP || qls[i].kind == QL_SWITCH) {
			snprintf(p, sizeof p, "%s/icons/ql_%d.png", ui_assets_dir(), qls[i].kind == QL_DESKTOP ? 100 : 258);
			cairo_surface_t *s = cairo_image_surface_create_from_png(p);
			if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
			qls[i].img = s;
		} else qls[i].img = ui_icon_or_app(qls[i].icon, ICON_SZ); /* cache-owned */
	}
}

static int ql_at(struct app *a, double px, double py) {
	(void)a;
	double top = SURF_H - BAR_H;
	if (py < top || py >= top + BAR_H) return -1;
	for (int i = 0; i < qvis(); i++)
		if (px >= QL_X + i * QL_CELL && px < QL_X + (i + 1) * QL_CELL) return i;
	return -1;
}

static bool ql_chev_at(double px, double py) {
	double top = SURF_H - BAR_H, x = QL_X + qvis() * QL_CELL;
	return qchev() && py >= top && py < top + BAR_H && px >= x && px < x + QL_CHEV_W;
}

static void draw_quicklaunch(cairo_t *cr, struct app *a) {
	if (!nql()) return;
	double top = SURF_H - BAR_H;
	int slot = 0;
	if (qchev()) {                                                            /* the » overflow button */
		double x = QL_X + qvis() * QL_CELL, cy = top + BAR_H / 2.0;
		if (a->hover_ql == -2) ui_glass_hover(cr, x, top + 3, QL_CHEV_W, BAR_H - 6, 3, 2);
		/* the real glyph, copied pixel for pixel from Vista: two bold 2 px chevrons, 8x5, in the upper half of the bar */
		static const unsigned char rows[5][2] = { {0,4}, {1,5}, {2,6}, {1,5}, {0,4} };
		cairo_save(cr); cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE); cairo_set_source_rgb(cr, 1, 1, 1);
		for (int r = 0; r < 5; r++) for (int k = 0; k < 2; k++) cairo_rectangle(cr, x + 4 + rows[r][k], top + 7 + r, 2, 1);
		cairo_fill(cr); cairo_restore(cr);
		(void)cy;
	}
	for (int i = 0; i < qvis(); i++) {
		if (ql_dragging && i == ql_press) continue;
		if (ql_dragging && slot == ql_target) slot++;                       /* the gap where the dragged icon would land */
		double x = QL_X + slot * QL_CELL; slot++;
		if (a->hover_ql == i && !ql_dragging) {
			ui_glass_hover(cr, x, top + 3, QL_CELL, BAR_H - 6, 3, 2);
		}
		cairo_surface_t *img = qls[i].img;
		if (!img) continue;
		double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
		cairo_save(cr);
		cairo_translate(cr, x + (QL_CELL - ICON_SZ) / 2.0, top + (BAR_H - ICON_SZ) / 2.0);
		cairo_scale(cr, ICON_SZ / iw, ICON_SZ / ih);
		ui_paint_best(cr, img, 1);
		cairo_restore(cr);
	}
	if (ql_dragging && qls[ql_press].img) {                                  /* the icon follows the pointer */
		cairo_surface_t *img = qls[ql_press].img;
		double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
		cairo_save(cr);
		cairo_translate(cr, ql_drag_x - ICON_SZ / 2.0, top + (BAR_H - ICON_SZ) / 2.0);
		cairo_scale(cr, ICON_SZ / iw, ICON_SZ / ih);
		cairo_set_source_surface(cr, img, 0, 0); cairo_paint_with_alpha(cr, 0.8);
		cairo_restore(cr);
	}
	/* (Vista draws no divider between quick launch and the task buttons: checked on the VM) */
}

static void show_desktop(struct app *a) {
	struct task *t;
	if (!a->desktop_shown) {
		bool any = false;
		wl_list_for_each(t, &a->tasks, link)
			if (t->done && !t->minimized) {
				t->desk_min = true;
				zwlr_foreign_toplevel_handle_v1_set_minimized(t->handle);
				any = true;
			}
		a->desktop_shown = any;
	} else {
		wl_list_for_each(t, &a->tasks, link)
			if (t->desk_min) {
				t->desk_min = false;
				zwlr_foreign_toplevel_handle_v1_activate(t->handle, a->seat);
			}
		a->desktop_shown = false;
	}
}

/* "Switch between windows" = Flip 3D: the compositor listens for SIGUSR1 */
static void trigger_switcher(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char path[512];
	const char *disp = getenv("WAYLAND_DISPLAY");
	snprintf(path, sizeof path, "%s/wayhorn-compositor.%s.pid", rt ? rt : "/tmp", disp ? disp : "0");
	FILE *f = fopen(path, "r");
	if (!f) return;
	int pid = 0;
	if (fscanf(f, "%d", &pid) == 1 && pid > 1) kill(pid, SIGUSR1);
	fclose(f);
}

/* --- system tray --- */


static void layout_tasks(struct app *a);

/* ---- keyboard layout indicator ("IT"): the compositor keeps $XDG_RUNTIME_DIR/wayhorn-layout.<display> up to date ---- */

static void on_tray_changed(void *user);
static void on_tray_changed_cb(void *user) { on_tray_changed(user); }
static void relayout_cb(void *user);
static void ws_load(void);
static void send_thumb(const char *msg);

static char lang_code[8], lang_name[64];
static int lang_n;

static void lang_load(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char path[512], l1[16] = "", l2[16] = "", l3[64] = "";
	snprintf(path, sizeof path, "%s/wayhorn-layout.%s", rt ? rt : "/tmp", disp ? disp : "0");
	FILE *f = fopen(path, "r");
	lang_code[0] = 0; lang_n = 0;
	if (!f) return;
	if (fgets(l1, sizeof l1, f) && fgets(l2, sizeof l2, f)) {
		fgets(l3, sizeof l3, f);
		l1[strcspn(l1, "\r\n")] = 0; l3[strcspn(l3, "\r\n")] = 0;
		snprintf(lang_code, sizeof lang_code, "%.7s", l1);
		snprintf(lang_name, sizeof lang_name, "%s", l3);
		lang_n = atoi(l2);
	}
	fclose(f);
}

static bool vs_start_on, sm_open;                    /* see the Start button, further down */
struct app; static void redraw(struct app *a);
static void lang_changed(GFileMonitor *m, GFile *file, GFile *other, GFileMonitorEvent ev, gpointer user) {
	(void)m; (void)other; (void)ev;
	char *base = g_file_get_basename(file);
	bool ours = base && !strncmp(base, "wayhorn-layout.", 15) && !g_str_has_suffix(base, ".tmp");
	if (base && !strncmp(base, "wayhorn-startmenu-open.", 23)) {     /* the Start menu opened or closed */
		const char *disp = getenv("WAYLAND_DISPLAY");
		if (!strcmp(base + 23, disp ? disp : "0")) { sm_open = g_file_query_exists(file, NULL); if (vs_start_on) redraw(user); }
		g_free(base); return;
	}
	g_free(base);
	if (!ours) {
		char *b2 = g_file_get_basename(file);
		bool ws = b2 && !strncmp(b2, "wayhorn-workspace.", 18) && !g_str_has_suffix(b2, ".tmp");
		g_free(b2);
		if (!ws) return;
		ws_load();
		relayout_cb(user);
		on_tray_changed_cb(user);
		return;
	}
	lang_load();
	on_tray_changed_cb(user);
}

/* Explorer's "files waiting to be burned" icon: Vista keeps it in the notification area while a disc's waiting folder
 * ($XDG_DATA_HOME/wayhorn/burn/<sr0>/, shell/burn.c) holds files; a click opens that folder. Looked at every 2 s. */
static char burn_dev[16];
static bool burn_check(void) {                    /* true when it changed */
	char root[600], found[16] = "";
	const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (xd && *xd) snprintf(root, sizeof root, "%s/wayhorn/burn", xd); else snprintf(root, sizeof root, "%s/.local/share/wayhorn/burn", home ? home : ".");
	DIR *d = opendir(root); struct dirent *e;
	while (d && !found[0] && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof found) continue;
		char sub[900]; snprintf(sub, sizeof sub, "%s/%s", root, e->d_name);
		DIR *f = opendir(sub); struct dirent *g; bool any = false;
		while (f && !any && (g = readdir(f))) any = strcmp(g->d_name, ".") && strcmp(g->d_name, "..");
		if (f) closedir(f);
		if (any) snprintf(found, sizeof found, "%s", e->d_name);
	}
	if (d) closedir(d);
	if (!strcmp(found, burn_dev)) return false;
	snprintf(burn_dev, sizeof burn_dev, "%s", found);
	return true;
}
static bool burn_visible(void) { return burn_dev[0] != 0; }

/* Safely Remove Hardware (stobject.dll's icon from hotplug.dll): in the notification area while a hot-pluggable drive is
 * connected (a USB stick, a card reader, a USB disc drive or hard disk). A click lists them as Vista does ("Safely remove
 * USB Mass Storage Device - Drive(sda1)"); the one chosen is ejected through GIO (every volume unmounted, LUKS locked, then
 * the media ejected or the device powered off) and a balloon says "Safe To Remove Hardware". Follows GIO's drive events (sr_watch). */
static GVolumeMonitor *sr_mon; static int sr_count = -1;
static GPtrArray *sr_menu_drives;                                  /* the drives of the menu now open, by its ids 200.. */
static bool sr_wanted(GDrive *d) { return g_drive_is_removable(d) && (g_drive_can_eject(d) || g_drive_can_stop(d)); }
static bool sr_check(void) {                                       /* true when the icon appears or goes */
	if (!sr_mon) sr_mon = g_volume_monitor_get();
	GList *dl = g_volume_monitor_get_connected_drives(sr_mon); int n = 0;
	for (GList *l = dl; l; l = l->next) if (sr_wanted(l->data)) n++;
	g_list_free_full(dl, g_object_unref);
	bool changed = (n > 0) != (sr_count > 0); sr_count = n;
	return changed;
}
static bool sr_visible(void) { return sr_count > 0; }
/* Vista names a USB storage device by its class ("USB Mass Storage Device"), the others by their model */
static char *sr_device_name(GDrive *d) {
	char *dev = g_drive_get_identifier(d, G_DRIVE_IDENTIFIER_KIND_UNIX_DEVICE); bool usb = false;
	if (dev) { char sp[96]; snprintf(sp, sizeof sp, "/sys/class/block/%s", dev + 5); char rp[PATH_MAX]; if (realpath(sp, rp) && strstr(rp, "/usb")) usb = true; }
	g_free(dev);
	return usb ? g_strdup("USB Mass Storage Device") : g_drive_get_name(d);
}
static char *sr_label(GDrive *d) {
	char *nm = sr_device_name(d); GString *drv = g_string_new(NULL); int nv = 0;
	GList *vl = g_drive_get_volumes(d);
	for (GList *l = vl; l; l = l->next) { char *vd = g_volume_get_identifier(l->data, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE); if (vd) { g_string_append_printf(drv, "%s%s", nv ? ", " : "", vd + 5); nv++; } g_free(vd); }
	g_list_free_full(vl, g_object_unref);
	if (!nv) { char *dd = g_drive_get_identifier(d, G_DRIVE_IDENTIFIER_KIND_UNIX_DEVICE); g_string_append(drv, dd ? dd + 5 : "?"); g_free(dd); nv = 1; }
	char *r = g_strdup_printf("Safely remove %s - %s(%s)", nm, nv > 1 ? "Drives" : "Drive", drv->str);   /* stobject.dll's strings */
	g_free(nm); g_string_free(drv, TRUE);
	return r;
}
static void sr_notify(const char *title, const char *body) {
	GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!c) return;
	g_dbus_connection_call(c, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
		g_variant_new("(susssasa{sv}i)", "Safely Remove Hardware", 0u, "dialog-information", title, body, NULL, NULL, -1), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
	g_object_unref(c);
}
struct sr_job { bool stop; char *name; };
static void sr_done(GObject *src, GAsyncResult *res, gpointer u) {
	struct sr_job *j = u; GError *e = NULL;
	bool ok = j->stop ? g_drive_stop_finish(G_DRIVE(src), res, &e) : g_drive_eject_with_operation_finish(G_DRIVE(src), res, &e);
	char *m;
	if (ok) { m = g_strdup_printf("The '%s' device can now be safely removed from the computer.", j->name); sr_notify("Safe To Remove Hardware", m); }   /* hotplug.dll's */
	else if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
		char *t = g_strdup_printf("Problem Ejecting %s", j->name);
		if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_BUSY)) m = g_strdup_printf("Windows can't stop your '%s' device because it is in use. Close any programs or windows that might be using the device, and then try again later.", j->name);
		else m = g_strdup_printf("The device '%s' cannot be stopped: %s", j->name, e->message);
		sr_notify(t, m); g_free(t);
	} else m = NULL;
	g_free(m); if (e) g_error_free(e); g_free(j->name); g_free(j);
}
static void sr_remove(GDrive *d) {
	struct sr_job *j = g_new0(struct sr_job, 1); j->name = sr_device_name(d);
	GMountOperation *op = g_mount_operation_new();
	if (g_drive_can_eject(d)) g_drive_eject_with_operation(d, G_MOUNT_UNMOUNT_NONE, op, NULL, sr_done, j);
	else { j->stop = true; g_drive_stop(d, G_MOUNT_UNMOUNT_NONE, op, NULL, sr_done, j); }
	g_object_unref(op);
}

static bool lang_visible(void) { return lang_n > 1 && lang_code[0] && tb.lang; }

/* workspaces (the compositor's window-manager mode): the current one and which ones hold windows */
static int ws_cur = 1, ws_used;
static void ws_load(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char path[512];
	snprintf(path, sizeof path, "%s/wayhorn-workspace.%s", rt ? rt : "/tmp", disp ? disp : "0");
	FILE *f = fopen(path, "r");
	ws_cur = 1; ws_used = 0;
	if (!f) return;
	/* one line per monitor: "<name> <workspace shown> <workspaces with windows>"; ours is the one named $WAYHORN_OUTPUT */
	const char *mine = getenv("WAYHORN_OUTPUT");
	char line[160], name[64];
	bool first = true;
	while (fgets(line, sizeof line, f)) {
		int cur, used;
		if (sscanf(line, "%63s %d %d", name, &cur, &used) != 3) continue;
		if (first || (mine && !strcmp(name, mine))) { ws_cur = cur; ws_used = used; }
		first = false;
		if (mine && !strcmp(name, mine)) break;
	}
	fclose(f);
}
/* "ws N <monitor>": this bar's monitor switches */
static void ws_send(int n) {
	char m[96];
	const char *mine = getenv("WAYHORN_OUTPUT");
	snprintf(m, sizeof m, "ws %d %s", n, mine ? mine : "");
	send_thumb(m);
}
/* shown only once workspaces are in use, so a plain Vista desktop has no extra icon */
static bool ws_visible(void) { return ws_cur != 1 || (ws_used & ~1) != 0; }

/* ~/.config/wayhorn/wm: tiling=, follow=, gap= (the compositor reloads it when told or within a second) */
struct wmcfg { bool tiling, follow; int gap; bool numapps; };
static void wmcfg_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/wm", home ? home : ".");
}
static struct wmcfg wmcfg_load(void) {
	struct wmcfg c = { false, false, 6, true };
	char p[600], line[128];
	wmcfg_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return c;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "tiling=%d", &v) == 1) c.tiling = v;
		else if (sscanf(line, "follow=%d", &v) == 1) c.follow = v;
		else if (sscanf(line, "gap=%d", &v) == 1) c.gap = v;
		else if (sscanf(line, "numapps=%d", &v) == 1) c.numapps = v;
	}
	fclose(f);
	return c;
}
static void wmcfg_save(const struct wmcfg *c) {
	char p[600], d[600];
	wmcfg_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	g_mkdir_with_parents(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "tiling=%d\nfollow=%d\ngap=%d\nnumapps=%d\n", c->tiling, c->follow, c->gap, c->numapps);
	fclose(f);
}

#define WMP_W UI_WMP_W
#define WMP_H UI_WMP_H
static bool wmp_visible(void);
struct app;
static void draw_wmp(cairo_t *cr, struct app *a);
static bool mpris_refresh(void);
static void request_redraw(struct app *a);

static void layout_tray(struct app *a) {
	if (secondary) { a->n_cells = 0; a->tray_left = a->width - CLOCK_W - 8; return; }
	const struct tray_sys *sys = tray_sys_state();
	int n = tray_n_visible();
	if (n > 90) n = 90;
	int nh = tray_n_hidden(); if (nh > 20) nh = 20;
	if (n > 60) n = 60;
	bool arrow = nh > 0 || tray_n_all() > 0;                              /* (also with nothing hidden, so a pinned icon can be un-pinned again from its menu) */
	if (!nh) a->tray_open = false;
	int shown_hidden = a->tray_open ? nh : 0;
	double wmp_extra = wmp_visible() ? WMP_W + 8 : 0;
	int total = (ws_visible() ? 1 : 0) + (lang_visible() ? 1 : 0) + (arrow ? 1 : 0) + shown_hidden + n + (burn_visible() ? 1 : 0) + (sr_visible() ? 1 : 0) + (bt_available() ? 1 : 0) + (sys->net_ok ? 1 : 0) + (sys->bat_ok ? 1 : 0) + (sys->vol_ok ? 1 : 0);
	double right = a->width - CLOCK_W - 8;
	double x = right - total * TRAY_CELL - wmp_extra;
	a->n_cells = 0;
	a->tray_left = (total || wmp_extra) ? x : right;
	if (ws_visible()) { a->cells[a->n_cells++] = (struct tray_cell){ C_WS, NULL, x }; x += TRAY_CELL; }
	if (lang_visible()) { a->cells[a->n_cells++] = (struct tray_cell){ C_LANG, NULL, x }; x += TRAY_CELL; }
	if (wmp_extra) { a->wmp_x = x; x += wmp_extra; }                        /* the Windows Media Player toolbar, after the language bar */
	if (arrow) { a->cells[a->n_cells++] = (struct tray_cell){ C_MORE, NULL, x }; x += TRAY_CELL; }
	for (int i = 0; i < shown_hidden; i++, x += TRAY_CELL)                  /* opened: the icons that were waiting under the arrow, right after it */
		a->cells[a->n_cells++] = (struct tray_cell){ C_SNI, tray_hidden(i), x };
	for (int i = 0; i < n; i++, x += TRAY_CELL)
		a->cells[a->n_cells++] = (struct tray_cell){ C_SNI, tray_visible(i), x };
	if (burn_visible()) { a->cells[a->n_cells++] = (struct tray_cell){ C_BURN, NULL, x }; x += TRAY_CELL; }   /* among the programs' icons, as in the VM */
	if (sr_visible()) { a->cells[a->n_cells++] = (struct tray_cell){ C_SAFE, NULL, x }; x += TRAY_CELL; }
	if (bt_available()) { a->cells[a->n_cells++] = (struct tray_cell){ C_BT, NULL, x }; x += TRAY_CELL; }
	if (sys->net_ok) { a->cells[a->n_cells++] = (struct tray_cell){ C_NET, NULL, x }; x += TRAY_CELL; }
	if (sys->bat_ok) { a->cells[a->n_cells++] = (struct tray_cell){ C_BAT, NULL, x }; x += TRAY_CELL; }
	if (sys->vol_ok) { a->cells[a->n_cells++] = (struct tray_cell){ C_VOL, NULL, x }; x += TRAY_CELL; }
}

/* Tell the compositor where each task button is: minimize/restore animations fly
 * the window to/from it (zwlr_foreign_toplevel_handle_v1.set_rectangle). */
static void send_task_rects(struct app *a) {
	if (!a->surface || secondary) return;
	struct task *t;
	wl_list_for_each(t, &a->tasks, link) {
		if (!t->done || (t->sent_x == (int)t->x && t->sent_w == (int)t->w && t->sent_w > 0)) continue;
		t->sent_x = (int)t->x;
		t->sent_w = (int)t->w;
		zwlr_foreign_toplevel_handle_v1_set_rectangle(t->handle, a->surface, (int)t->x,
			SURF_H - BAR_H + TASK_TOP, (int)t->w, TASK_H);
	}
}

static void redraw(struct app *a);
static void redraw(struct app *a);
static void relayout(struct app *a);
static void set_input_region(struct app *a);
/* Auto-hide and Keep on top: the bar reserves no room when it hides itself, and sits under windows when not kept on top */
static void apply_mode(struct app *a) {
	if (!a->layer_surface) return;
	bool hide = tb.autohide && !secondary;
	zwlr_layer_surface_v1_set_exclusive_zone(a->layer_surface, hide ? 0 : BAR_H);
	if (!hide) bar_hidden = false;
	if (tb.ontop != last_ontop) {
		last_ontop = tb.ontop;
		zwlr_layer_surface_v1_set_layer(a->layer_surface, tb.ontop ? ZWLR_LAYER_SHELL_V1_LAYER_TOP : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM);
	}
	if (a->configured) { set_input_region(a); redraw(a); }
}
static gboolean hide_fire(gpointer d) {
	struct app *a = d; hide_timer = 0;
	if (tb.autohide && !menu_is_open() && !a->ptr_surface) { bar_hidden = true; set_input_region(a); redraw(a); }
	return G_SOURCE_REMOVE;
}
static void bar_reveal(struct app *a) {
	if (hide_timer) { g_source_remove(hide_timer); hide_timer = 0; }
	if (bar_hidden) { bar_hidden = false; set_input_region(a); relayout(a); redraw(a); }
}
static void conf_changed(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer data);
static void relayout(struct app *a) {
	a->tasks_x0 = secondary ? 8 : nql() ? QL_X + qvis() * QL_CELL + (qchev() ? QL_CHEV_W : 0) + 24 : TASKS_X0;
	layout_tray(a);
	layout_tasks(a);
	send_task_rects(a);
}

static int cell_at(struct app *a, double px, double py) {
	double top = SURF_H - BAR_H;
	if (py < top || py >= top + BAR_H) return -1;
	for (int i = 0; i < a->n_cells; i++)
		if (px >= a->cells[i].x && px < a->cells[i].x + TRAY_CELL) return i;
	return -1;
}

/* Vista-style network icon: two little monitors (wired) or a monitor and signal bars (wireless);
 * disconnected gets a red cross. Drawn at 16x16 around (cx, cy). */
static void draw_monitor(cairo_t *cr, double x, double y, double w, double h, bool lit) {
	cairo_new_path(cr);
	cairo_rectangle(cr, x, y, w, h);
	cairo_set_source_rgba(cr, 0.10, 0.12, 0.16, 0.95);
	cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	if (lit) { cairo_pattern_add_color_stop_rgb(g, 0, 0.55, 0.80, 1.0); cairo_pattern_add_color_stop_rgb(g, 1, 0.10, 0.38, 0.85); }
	else { cairo_pattern_add_color_stop_rgb(g, 0, 0.70, 0.72, 0.75); cairo_pattern_add_color_stop_rgb(g, 1, 0.40, 0.42, 0.46); }
	cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 3);
	cairo_set_source(cr, g);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	cairo_rectangle(cr, x + w / 2 - 2, y + h - 2, 4, 1);
	cairo_set_source_rgba(cr, 0.75, 0.78, 0.82, 1);
	cairo_fill(cr);
	cairo_rectangle(cr, x + 1, y + h - 1, w - 2, 1);
	cairo_fill(cr);
}

static void draw_network_icon(cairo_t *cr, double cx, double cy, const struct tray_sys *sys) {
	double x = cx - 8, y = cy - 8;
	bool up = sys->net_connected || sys->net_connecting;
	if (sys->net_wireless) {
		draw_monitor(cr, x, y + 3, 10, 9, up);
		for (int i = 0; i < 4; i++) { /* signal bars */
			double h = 3 + i * 2.5;
			cairo_rectangle(cr, x + 10.5 + i * 1.5 + (i ? i * 0.2 : 0), y + 14 - h, 1.2, h);
			if (up) cairo_set_source_rgb(cr, 0.25, 0.75, 0.30);
			else cairo_set_source_rgba(cr, 0.6, 0.6, 0.6, 0.8);
			cairo_fill(cr);
		}
	} else {
		draw_monitor(cr, x + 0.5, y + 1, 9, 8, up);
		draw_monitor(cr, x + 6, y + 6, 9, 8, up);
	}
	if (!up) { /* red cross */
		cairo_new_path(cr);
		cairo_set_line_width(cr, 2.2);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		cairo_set_source_rgba(cr, 0.85, 0.12, 0.10, 1);
		cairo_move_to(cr, x + 8, y + 8); cairo_line_to(cr, x + 14.5, y + 14.5);
		cairo_move_to(cr, x + 14.5, y + 8); cairo_line_to(cr, x + 8, y + 14.5);
		cairo_stroke(cr);
	}
}

static cairo_surface_t *tray_png(const char *name);
/* the battery meter of the real Vista (batmeter.dll): a strip of 16x16 frames - 0..9 discharging by tenths, 16 low, 17 critical,
 * 32..42 on mains and charging by tenths (these come from the install image) */
static void draw_battery_icon(cairo_t *cr, double cx, double cy, const struct tray_sys *sys) {
	cairo_surface_t *strip = tray_png("battery");
	if (!strip) return;
	int pct = sys->bat_pct < 0 ? 0 : sys->bat_pct > 100 ? 100 : sys->bat_pct;
	int tenth = pct * 10 / 100;
	int frame = sys->bat_charging ? 32 + tenth : tenth > 9 ? 9 : tenth;
	if (!sys->bat_charging && pct <= 5) frame = 17;
	else if (!sys->bat_charging && pct <= 10) frame = 16;
	cairo_save(cr);
	cairo_rectangle(cr, cx - 8, cy - 8, 16, 16); cairo_clip(cr);
	cairo_set_source_surface(cr, strip, cx - 8 - frame * 16, cy - 8);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* the Bluetooth tray icon: a blue disc with the rune (grey when the adapter is off, dots when connected) */
static void draw_bluetooth_icon(cairo_t *cr, double cx, double cy) {
	bool on = bt_powered(), conn = bt_n_connected() > 0;
	cairo_surface_t *img = tray_png("bluetooth");     /* bthprops.cpl's icon from the install image */
	if (!img) return;
	cairo_set_source_surface(cr, img, cx - 8, cy - 8);
	cairo_paint_with_alpha(cr, on ? 1.0 : 0.45);
	if (conn) {                                       /* the two dots Vista shows while a device is connected */
		cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
		cairo_new_path(cr); cairo_arc(cr, cx - 6.5, cy, 0.9, 0, 2 * M_PI); cairo_arc(cr, cx + 6.5, cy, 0.9, 0, 2 * M_PI); cairo_fill(cr);
	}
}

static void draw_more_arrow(cairo_t *cr, double cx, double cy, bool open) {
	cairo_new_path(cr);
	cairo_set_line_width(cr, 1.8);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_set_source_rgba(cr, 0.92, 0.95, 1, 0.9);
	double d = open ? -1 : 1;                                             /* closed: points left ("show hidden icons"); open: points right */
	cairo_move_to(cr, cx + 2.5 * d, cy - 4);
	cairo_line_to(cr, cx - 2 * d, cy);
	cairo_line_to(cr, cx + 2.5 * d, cy + 4);
	cairo_stroke(cr);
}

static struct svgfile ctl_svg;
static bool have_ctl_svg;

/* the Vista speaker: control.svg "mute" = speaker with waves, "unmute" = red cross */
static void draw_speaker(cairo_t *cr, double cx, double cy, bool muted) {
	const char *id = muted ? "#unmute" : "#mute";
	struct rect src;
	if (!have_ctl_svg || !svg_element_rect(&ctl_svg, id, &src)) return;
	double sc = 16.0 / src.h;
	struct rect dst = { cx - src.w * sc / 2, cy - 8, src.w * sc, 16 };
	svg_draw_element(cr, &ctl_svg, id, src, dst);
}

static void draw_tray(cairo_t *cr, struct app *a) {
	if (!a->n_cells) return;
	double top = SURF_H - BAR_H;
	if (cls) ui_classic_edge(cr, a->tray_left - 4, top + 4, a->width - (a->tray_left - 4) - 2, 22, 2, false);   /* Classic: the sunken box */
	for (int i = 0; i < a->n_cells; i++) {
		struct tray_cell *c = &a->cells[i];
		if (a->hover_cell == i && !cls) {
			ui_glass_hover(cr, c->x, top + 3, TRAY_CELL, BAR_H - 6, 3, 2);
		}
		cairo_surface_t *ic = NULL;
		if (c->kind == C_SNI) ic = tray_item_icon(c->it, ICON_SZ);
		else if (c->kind == C_VOL && (ic = wh_tray_icon(c->kind))) { /* Vista's own speaker icons (tools/extract-tray-assets.sh) */ }
		else if (c->kind == C_NET && (ic = wh_tray_icon(c->kind))) { }
		else if (c->kind == C_BURN) { if (!(ic = tray_png("burn"))) ic = ui_icon("media-optical", ICON_SZ); }
		else if (c->kind == C_SAFE) { if (!(ic = tray_png("hotplug"))) ic = ui_icon("media-eject", ICON_SZ); }
		else if (c->kind == C_VOL) {
			const struct tray_sys *sys = tray_sys_state();
			if (have_ctl_svg) {
				draw_speaker(cr, c->x + TRAY_CELL / 2.0, top + BAR_H / 2.0, sys->muted || sys->volume == 0);
				continue;
			}
			ic = ui_icon(tray_volume_icon_name(), ICON_SZ);
		} else if (c->kind == C_WS) { /* the workspace number in a small tile */
			double cx = c->x + TRAY_CELL / 2.0, cy = top + BAR_H / 2.0;
			cairo_new_path(cr);
			cairo_rectangle(cr, cx - 8.5, cy - 7.5, 17, 15);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.22);
			cairo_fill_preserve(cr);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.7);
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
			char num[4];
			snprintf(num, sizeof num, "%d", ws_cur);
			ui_text(cr, ui_font_bold, num, cx - 8, cy - 8, 16, 1, 1, 1, 1, 1, true);
			continue;
		} else if (c->kind == C_LANG) {
			ui_text(cr, ui_font, lang_code, c->x - 4, top + (BAR_H - 16) / 2.0, TRAY_CELL + 8, 1, 1, 1, 1, 1, true);
			continue;
		} else if (c->kind == C_BT) {
			draw_bluetooth_icon(cr, c->x + TRAY_CELL / 2.0, top + BAR_H / 2.0);
			continue;
		} else if (c->kind == C_NET) {
			draw_network_icon(cr, c->x + TRAY_CELL / 2.0, top + BAR_H / 2.0, tray_sys_state());
			continue;
		} else if (c->kind == C_BAT) {
			draw_battery_icon(cr, c->x + TRAY_CELL / 2.0, top + BAR_H / 2.0, tray_sys_state());
			continue;
		} else { /* C_MORE */
			draw_more_arrow(cr, c->x + TRAY_CELL / 2.0, top + BAR_H / 2.0, a->tray_open);
			continue;
		}
		if (ic) {
			cairo_set_source_surface(cr, ic, c->x + (TRAY_CELL - ICON_SZ) / 2.0, top + (BAR_H - ICON_SZ) / 2.0);
			cairo_paint(cr);
		}
	}
}

static gboolean do_idle_redraw(gpointer d);

static void relayout_cb(void *user) {
	relayout(user);
	redraw(user);
}

static void conf_changed(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer data) {
	(void)m; (void)ev;
	struct app *a = data;
	char *n1 = f ? g_file_get_basename(f) : NULL, *n2 = other ? g_file_get_basename(other) : NULL;
	bool ours = (n1 && !strcmp(n1, "taskbar")) || (n2 && !strcmp(n2, "taskbar"));
	g_free(n1); g_free(n2);
	if (!ours) return;
	tbconf_load(&tb); tray_set_hide_inactive(tb.hideinactive);
	mpris_refresh();
	relayout(a);
	apply_mode(a);
	if (tb.autohide && !hide_timer) hide_timer = g_timeout_add(700, hide_fire, a);
	redraw(a);
}

static void on_tray_changed(void *user) {
	struct app *a = user;
	if (!a->idle_redraw) a->idle_redraw = g_idle_add(do_idle_redraw, a);
}

/* --- foreign-toplevel protocol --- */

static void redraw(struct app *app);

static void h_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title) {
	(void)h; struct task *t = d; free(t->title); t->title = strdup(title);
	t->icon_tried = false;                             /* boxes that share an app id are told by the title; the icons are cached */
}
static void h_app_id(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *id) {
	(void)h; struct task *t = d; free(t->app_id); t->app_id = strdup(id);
	t->icon = NULL;
	t->icon_tried = false;
}
static void h_output_enter(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
	(void)h;
	struct task *t = d;
	if (o == t->app->output) t->on_out = true;
}
static void h_output_leave(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
	(void)h;
	struct task *t = d;
	if (o == t->app->output) t->on_out = false;
}
static void h_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *st) {
	(void)h;
	struct task *t = d;
	t->active = t->minimized = t->maximized = false;
	uint32_t *s;
	wl_array_for_each(s, st) {
		if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) t->active = true;
		if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) t->minimized = true;
		if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) t->maximized = true;
	}
}
static void h_done(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
	(void)h; struct task *t = d; t->done = true; relayout(t->app); redraw(t->app);
}
static void h_closed(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
	struct task *t = d;
	struct app *a = t->app;
	if (a->hover_task == t) a->hover_task = NULL;
	if (a->press_task == t) a->press_task = NULL;
	wl_list_remove(&t->link);
	zwlr_foreign_toplevel_handle_v1_destroy(h);
	free(t->title); free(t->app_id); free(t);
	relayout(a);
	redraw(a);
}
static void h_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct zwlr_foreign_toplevel_handle_v1 *p) { (void)d; (void)h; (void)p; }

static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
	.title = h_title, .app_id = h_app_id, .output_enter = h_output_enter, .output_leave = h_output_leave,
	.state = h_state, .done = h_done, .closed = h_closed, .parent = h_parent,
};

static void mgr_toplevel(void *d, struct zwlr_foreign_toplevel_manager_v1 *m,
		struct zwlr_foreign_toplevel_handle_v1 *h) {
	(void)m;
	struct app *a = d;
	struct task *t = calloc(1, sizeof *t);
	t->app = a;
	t->handle = h;
	t->glow[0] = 0x33 / 255.0; t->glow[1] = 0xc2 / 255.0; t->glow[2] = 1.0;
	wl_list_insert(a->tasks.prev, &t->link); /* append */
	zwlr_foreign_toplevel_handle_v1_add_listener(h, &handle_listener, t);
}
static void mgr_finished(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener mgr_listener = {
	.toplevel = mgr_toplevel, .finished = mgr_finished,
};

/* ---------- drawing ---------- */

/* the notification-area icons of the real Vista, when they were extracted from the install image */
static cairo_surface_t *tray_png(const char *name) {
	static struct { char name[24]; cairo_surface_t *s; } cache[16];
	for (int i = 0; i < 16 && cache[i].name[0]; i++) if (!strcmp(cache[i].name, name)) return cache[i].s;
	char path[600];
	snprintf(path, sizeof path, "%s/tray/%s.png", ui_assets_dir(), name);
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(img); img = NULL; }
	for (int i = 0; i < 16; i++) if (!cache[i].name[0]) { snprintf(cache[i].name, sizeof cache[i].name, "%s", name); cache[i].s = img; break; }
	return img;
}

static cairo_surface_t *wh_tray_icon(enum cell_kind kind) {
	const struct tray_sys *sys = tray_sys_state();
	if (kind == C_VOL)
		return tray_png(sys->muted ? "vol_muted" : sys->volume == 0 ? "vol_0" : sys->volume < 34 ? "vol_1" : sys->volume < 67 ? "vol_2" : "vol_3");
	if (kind == C_NET)
		return tray_png(!sys->net_connected ? (sys->net_connecting ? "net_connecting" : "net_offline") : sys->net_wireless ? "net_wifi" : "net_online");
	return NULL;
}

/* build 4074's Aero with its compositor: every number measured on screenshots of it, against its wallpaper (a white or black film of that
 * strength over the desktop blurred by 2 px) */
static bool lhglass(void) { double c[3]; return ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("lhglass.on", c); }
static void film(cairo_t *cr, double x, double y, double w, double h, double grey, double a) { cairo_set_source_rgba(cr, grey, grey, grey, a); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static void lh_bar(cairo_t *cr, double top, int w) {
	film(cr, 0, top, w, 1, 0, 0.10); film(cr, 0, top + 1, w, 1, 1, 0.50); film(cr, 0, top + 2, w, 14, 1, 0.24);
	film(cr, 0, top + 16, w, 13, 1, 0.11); film(cr, 0, top + 29, w, 1, 1, 0.39);
}
static void pill_path(cairo_t *cr, double y, double w, double h) {       /* flat on the left, round on the right */
	double r = h / 2; cairo_new_path(cr); cairo_move_to(cr, -2, y); cairo_line_to(cr, w - r, y); cairo_arc(cr, w - r, y + r, r, -M_PI / 2, M_PI / 2); cairo_line_to(cr, -2, y + h); cairo_close_path(cr);
}
static void lh_start(cairo_t *cr, double top, bool hot, bool on) {
	cairo_save(cr); cairo_set_line_width(cr, 1);
	pill_path(cr, top + 1, 79, 28); cairo_set_source_rgba(cr, 0, 0, 0, on ? 0.78 : 0.62); cairo_fill(cr);
	pill_path(cr, top + 1, 79, 28); cairo_clip(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 79, 0); double k = hot || on ? 0.40 : 0.28;      /* the gloss: over a shallow curve, stronger to the right */
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.06); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, k);
	cairo_move_to(cr, 0, top); cairo_line_to(cr, 79, top); cairo_line_to(cr, 79, top + 15); cairo_curve_to(cr, 60, top + 10, 30, top + 12, 0, top + 15); cairo_close_path(cr);
	cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	if (hot || on) { g = cairo_pattern_create_radial(36, top + 30, 2, 36, top + 30, 44); cairo_pattern_add_color_stop_rgba(g, 0, 0.75, 0.92, 1, 0.45); cairo_pattern_add_color_stop_rgba(g, 1, 0.75, 0.92, 1, 0); cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g); }
	cairo_restore(cr); cairo_save(cr); cairo_set_line_width(cr, 1);
	pill_path(cr, top + 1.5, 78.5, 27); cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_stroke(cr);
	pill_path(cr, top + 2.5, 77.5, 25); cairo_set_source_rgba(cr, 1, 1, 1, 0.38); cairo_stroke(cr);
	cairo_surface_t *flag = ui_vstyle_part("lhglass/flag", NULL, NULL);
	if (flag) { cairo_translate(cr, 22.5, top + 3.5); cairo_scale(cr, 1.17, 1.17); cairo_set_source_surface(cr, flag, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); }
	cairo_restore(cr);
}
static void round_box(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2); cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI); cairo_close_path(cr);
}
static void lh_task(cairo_t *cr, double x, double y, double w, double h, bool active, bool hot, bool press) {
	double k = press ? 0.18 : active ? 0.52 : hot ? 0.46 : 0.32;
	cairo_save(cr); cairo_set_line_width(cr, 1);
	round_box(cr, x + 1, y + 1, w - 2, h - 2, 2.5); cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, k + 0.10); cairo_pattern_add_color_stop_rgba(g, 0.72, 1, 1, 1, k - 0.06); cairo_pattern_add_color_stop_rgba(g, 0.73, 1, 1, 1, k); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, k + 0.12);
	cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	round_box(cr, x + 0.5, y + 0.5, w - 1, h - 1, 3); cairo_set_source_rgba(cr, 0, 0, 0, 0.32); cairo_stroke(cr);
	round_box(cr, x + 1.5, y + 1.5, w - 3, h - 3, 2); cairo_set_source_rgba(cr, 1, 1, 1, active || hot ? 0.9 : 0.68); cairo_stroke(cr);
	cairo_restore(cr);
}

static double bar_op = 1.0;   /* appearance file, taskbar=: 1 is Vista's glass, less lets more of the desktop through */

static void draw_bar(cairo_t *cr, int w) {
	double top = SURF_H - BAR_H;
	cls = ui_scheme() >= UI_SCHEME_STANDARD;
	if (cls) {                                                     /* Classic: the 3D face with a light line along the top (VM) */
		double f[3]; ui_classic_face(f);
		cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, 0, top, w, BAR_H); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, top + 1, w, 1); cairo_fill(cr);
		return;
	}
	if (lhglass()) { lh_bar(cr, top, w); return; }
	{ int vm[4], vn; cairo_surface_t *vbg = ui_vstyle_part("taskbar/background", vm, &vn);   /* an imported visual style: its bar, opaque */
	  if (vbg) { ui_vstyle_draw(cr, vbg, vm, vn, 0, 0, top, w, BAR_H, bar_op < 0.999 ? bar_op : 1); return; } }
	if (ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("crystal.band", (double[3]){ 0 })) {   /* Crystal: the wallpaper shows through; a dark and a light line on top */
		cairo_pattern_t *cg = cairo_pattern_create_linear(0, top, 0, SURF_H);
		cairo_pattern_add_color_stop_rgba(cg, 0, 1, 1, 1, 0.26); cairo_pattern_add_color_stop_rgba(cg, 0.48, 1, 1, 1, 0.05);
		cairo_pattern_add_color_stop_rgba(cg, 0.5, 0, 0, 0, 0.30); cairo_pattern_add_color_stop_rgba(cg, 1, 0, 0, 0, 0.22);
		cairo_rectangle(cr, 0, top, w, BAR_H); cairo_set_source(cr, cg); cairo_fill(cr); cairo_pattern_destroy(cg);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.75); cairo_rectangle(cr, 0, top, w, 1); cairo_fill(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.60); cairo_rectangle(cr, 0, top + 1, w, 1); cairo_fill(cr);
		return;
	}
	if (bar_op < 0.999) cairo_push_group(cr);
	/* Aero glass, measured against the reference: the upper half is a light sheen over the blurred
	 * wallpaper (about 75% of its brightness at the top, 50% at the middle), the lower half a darker
	 * tint (about a third), with a crisp seam where they meet */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, top, 0, SURF_H);
	double bc[3];
	bool basic = ui_basic_theme(bc);                               /* Vista Basic: an opaque bar in the window colour */
	if (basic) {                                                   /* measured from a real Vista Basic: a pale grey highlight fading into charcoal */
		cairo_pattern_add_color_stop_rgb(g, 0.00, 180 / 255., 181 / 255., 181 / 255.);
		cairo_pattern_add_color_stop_rgb(g, 0.12, 137 / 255., 138 / 255., 138 / 255.);
		cairo_pattern_add_color_stop_rgb(g, 0.40, 77 / 255., 79 / 255., 79 / 255.);
		cairo_pattern_add_color_stop_rgb(g, 0.46, 27 / 255., 29 / 255., 31 / 255.);
		cairo_pattern_add_color_stop_rgb(g, 1.00, 19 / 255., 20 / 255., 21 / 255.);
	} else if (tint_on) { /* the chosen colour, kept dark like Vista's bar */
		double k1 = 0.16, k2 = 0.10;
		cairo_pattern_add_color_stop_rgba(g, 0.00, tint_r * k1, tint_g * k1, tint_b * k1, 0.20);
		cairo_pattern_add_color_stop_rgba(g, 0.48, tint_r * k1, tint_g * k1, tint_b * k1, 0.46);
		cairo_pattern_add_color_stop_rgba(g, 0.52, tint_r * k2, tint_g * k2, tint_b * k2, 0.66);
		cairo_pattern_add_color_stop_rgba(g, 1.00, tint_r * k2, tint_g * k2, tint_b * k2, 0.68);
	} else {
	cairo_pattern_add_color_stop_rgba(g, 0.00, 0.04, 0.05, 0.04, 0.14);
	cairo_pattern_add_color_stop_rgba(g, 0.48, 0.03, 0.04, 0.03, 0.40);
	cairo_pattern_add_color_stop_rgba(g, 0.52, 0.02, 0.03, 0.01, 0.64);
	cairo_pattern_add_color_stop_rgba(g, 1.00, 0.02, 0.03, 0.01, 0.66);
	}
	cairo_set_source(cr, g);
	cairo_rectangle(cr, 0, top, w, BAR_H);
	cairo_fill(cr);
	cairo_pattern_destroy(g);

	/* glossy upper-half sheen */
	if (!basic) {
	g = cairo_pattern_create_linear(0, top, 0, top + BAR_H / 2.0);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.34);
	cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.06);
	cairo_set_source(cr, g);
	cairo_rectangle(cr, 0, top, w, BAR_H / 2.0);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	}

	/* dark outer rim, then a light inner highlight line */
	cairo_set_line_width(cr, 1);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
	cairo_move_to(cr, 0, top + 0.5);
	cairo_line_to(cr, w, top + 0.5);
	cairo_stroke(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.38);
	cairo_move_to(cr, 0, top + 1.5);
	cairo_line_to(cr, w, top + 1.5);
	cairo_stroke(cr);
	/* faint light edge along the bottom */
	cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
	cairo_move_to(cr, 0, SURF_H - 0.5);
	cairo_line_to(cr, w, SURF_H - 0.5);
	cairo_stroke(cr);
	if (bar_op < 0.999) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, bar_op); }
}

static cairo_surface_t *orb_img; /* ~/.config/wayhorn/orb.png, else local-assets/wayhorn/orb.png, if present */
static int orb_fw = ORB_IMG_W, orb_fh = ORB_IMG_H;   /* one state's size inside the sheet */
static int orb_states = 3;                           /* 3 states (normal, hover, pressed), or 1: one picture for all */
static bool orb_horizontal;                          /* states side by side instead of stacked */
static double orb_scale = ORB_SCALE, orb_cx = ORB_SPR_CX, orb_cy = ORB_SPR_CY;
static double orb_r_eff = ORB_R;                     /* radius of what is drawn, for hit testing */
static bool orb_pill;                                /* a wide button (XP style "start" pill) instead of a round orb */
static double orb_pill_w, orb_pill_h;                /* its size on screen */
static int pill_x = 3;                               /* its left edge */
#define PILL_X pill_x
/* a Longhorn visual style's Start button (taskbar/startbutton: Start::Button, normal / hot / pressed): the green button
 * with the Windows flag at the bar's left edge, 80 x 30 as build 4074 draws it (measured in the VM) */
static int vs_start_w = 80;
#define VS_START_W vs_start_w
static bool crystal_on(void) { double c[3]; return !cls && ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("crystal.band", c); }
static int vs_label;                                 /* the word "start" on it: 1 build 4029 (a pale flag, no pill), 2 Beta 1 (a white flag on the dark pill) */
static bool vs_start_on;
static bool sm_open;                                 /* the Start menu is open (wayhorn-startmenu-open.<display>) */
static cairo_surface_t *vs_flag;
static long long orb_seen = -1;

static cairo_surface_t *load_png_ok(const char *path) {
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(img) == CAIRO_STATUS_SUCCESS) return img;
	cairo_surface_destroy(img);
	return NULL;
}

static long long file_stamp(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

static void orb_paths(char *tex, size_t n1, char *set, size_t n2) {
	const char *home = getenv("HOME");
	snprintf(tex, n1, "%s/.config/wayhorn/orb.png", home ? home : ".");
	snprintf(set, n2, "%s/.config/wayhorn/orb-settings", home ? home : ".");
}

/* The orb: a custom texture at ~/.config/wayhorn/orb.png (Taskbar and Start Menu Properties > Start Menu > Choose),
 * else the Vista sprite. A texture is three states stacked top to bottom (normal, hover, pressed), the format of
 * Classic Shell / Open-Shell orb PNGs and Windows 7 orb changers; three side by side and one single picture also work.
 * orb-settings has size=<pixels across>, 0 = the picture's own size (the Vista sprite: 40). */
static void load_assets(void) {
	char upath[700], spath[700], line[128];
	orb_paths(upath, sizeof upath, spath, sizeof spath);
	orb_seen = file_stamp(upath) ^ (file_stamp(spath) << 1);
	int size = 0;
	FILE *f = fopen(spath, "r");
	if (f) { while (fgets(line, sizeof line, f)) { int v; if (sscanf(line, "size=%d", &v) == 1) size = v; } fclose(f); }
	if (size < 0) size = 0;
	if (size > 64) size = 64;
	if (orb_img) { cairo_surface_destroy(orb_img); orb_img = NULL; }
	orb_fw = ORB_IMG_W; orb_fh = ORB_IMG_H; orb_states = 3; orb_horizontal = false;
	orb_scale = ORB_SCALE; orb_cx = ORB_SPR_CX; orb_cy = ORB_SPR_CY; orb_r_eff = ORB_R;
	orb_pill = false; ql_x_v = 62; pill_x = 3; vs_start_on = false;
	cairo_surface_t *custom = load_png_ok(upath), *stock = NULL;
	bool own_orb = custom != NULL;
	if (!custom) {                                     /* no orb of your own: the assets' orb.png, which a shell style may have replaced with any sheet */
		char path[1200]; ui_asset("orb.png", path, sizeof path);      /* the visual style's, when it has one (build 5259) */
		cairo_surface_t *img = load_png_ok(path);
		if (img && cairo_image_surface_get_width(img) == ORB_IMG_W && cairo_image_surface_get_height(img) == 3 * ORB_IMG_H) stock = img;
		else custom = img;
	}
	if (custom) {
		int w = cairo_image_surface_get_width(custom), h = cairo_image_surface_get_height(custom);
		/* Open-Shell textures are three equal frames stacked top to bottom (frames need not be square: 60x120 is
		 * three 60x40 frames); a wide strip is three side by side; anything not taller than wide is one picture */
		if (w >= 3 * h - 3) { orb_states = 3; orb_horizontal = true; orb_fw = w / 3; orb_fh = h; }
		else if (h > w) { orb_states = 3; orb_horizontal = false; orb_fw = w; orb_fh = h / 3; }
		else if (w > h + 2 && w <= 2 * h && h % 3 == 0) { orb_states = 3; orb_horizontal = false; orb_fw = w; orb_fh = h / 3; }   /* wide frames stacked: a "start" button */
		else { orb_states = 1; orb_fw = w; orb_fh = h; }
		double d = orb_fw < orb_fh ? orb_fw : orb_fh;
		orb_pill = orb_fw > 1.8 * orb_fh;
		if (orb_pill) {      /* a wide button: its height is the size (default: as drawn, at most the bar and a little), it sits at the left edge */
			double hh = size > 0 ? size : orb_fh > BAR_H + 6 ? BAR_H + 6 : orb_fh;
			orb_scale = hh / orb_fh;
			orb_pill_w = orb_fw * orb_scale; orb_pill_h = hh;
			orb_cx = 0; orb_cy = orb_fh / 2.0;
			orb_r_eff = orb_pill_h / 2.0;
			if (orb_pill_w + PILL_X + 6 > 62) ql_x_v = (int)ceil(orb_pill_w + PILL_X + 6);
		} else {
			orb_scale = size > 0 ? size / d : 1.0;
			orb_cx = orb_fw / 2.0; orb_cy = orb_fh / 2.0;
			orb_r_eff = d * orb_scale / 2.0;
		}
		orb_img = custom;
	} else if (stock) {
		orb_img = stock;
		if (size > 0) { orb_scale = size / 50.0; orb_r_eff = size / 2.0; }   /* the sprite's orb is 50 px across */
	} else if (size > 0) orb_r_eff = size / 2.0;                              /* the drawn orb */
	if (orb_r_eff < 12) orb_r_eff = 12;
	if (!own_orb && crystal_on()) {                                /* the Crystal style: a black "Start" button, drawn */
		vs_start_on = true; orb_pill = true; pill_x = 0; vs_start_w = 72;
		{ cairo_surface_t *s = ui_vstyle_part("crystal/startbutton", NULL, NULL); if (s) vs_start_w = cairo_image_surface_get_width(s); }
		if (vs_label != 3) { vs_label = 3; if (vs_flag) cairo_surface_destroy(vs_flag); vs_flag = NULL; }
		orb_pill_w = VS_START_W; orb_pill_h = BAR_H; orb_r_eff = BAR_H / 2.0; ql_x_v = VS_START_W + 6;
		if (!vs_flag) { char p[1024]; const char *dir = getenv("WAYHORN_ASSETS"); snprintf(p, sizeof p, "%s/classic/start_flag.png", dir ? dir : "local-assets/wayhorn"); vs_flag = load_png_ok(p); }
	}
	else if (!own_orb && !cls && ui_vstyle_part("taskbar/startbutton", NULL, NULL)) {   /* a Longhorn style: its Start button, unless you chose an orb */
		vs_start_on = true; orb_pill = true; pill_x = 0;
		double lc[3]; int lab = !ui_vstyle_color("taskbar/startbutton.label", lc) ? 0 : ui_vstyle_part("sidebar/background", NULL, NULL) ? 1 : 2;
		if (lab != vs_label) { vs_label = lab; if (vs_flag) cairo_surface_destroy(vs_flag); vs_flag = NULL; }
		vs_start_w = lab == 1 ? 68 : lab == 2 ? 90 : 80;
		orb_pill_w = VS_START_W; orb_pill_h = BAR_H; orb_r_eff = BAR_H / 2.0;
		ql_x_v = VS_START_W + 6;
		if (!vs_flag) {                                    /* build 4074's flag (cut from the VM, with its shadow), else Classic's */
			char p[1200]; const char *dir = getenv("WAYHORN_ASSETS");
			vs_flag = load_png_ok(ui_asset(vs_label == 1 ? "longhorn/plex_flag.png" : vs_label == 2 ? "longhorn/beta1_flag.png" : "longhorn/start_flag.png", p, sizeof p));   /* Plex's and Beta 1's come with their style */
			if (!vs_flag) { snprintf(p, sizeof p, "%s/classic/start_flag.png", dir ? dir : "local-assets/wayhorn"); vs_flag = load_png_ok(p); }
		}
		if (vs_label == 1 && vs_flag && cairo_image_surface_get_width(vs_flag) >= 50) { orb_pill_w = vs_start_w = cairo_image_surface_get_width(vs_flag) + 5; ql_x_v = VS_START_W + 6; }
	}
}

/* Original glossy orb (no trademarked logo): deep-blue sphere, bright rim,
 * soft green under-glow, specular cap. */
static cairo_surface_t *classic_flag;
static void crystal_start(cairo_t *cr, bool hover, bool down) {      /* black gloss, square, a light line on its right; blue light under the pointer */
	double y = SURF_H - BAR_H, w = VS_START_W, h = BAR_H; bool on = down || sm_open;
	{ int n; cairo_surface_t *s = ui_vstyle_part("crystal/startbutton", NULL, &n);      /* the style's own picture, with its flag and word; it sits on the bar's bottom */
	  if (s && n > 0) {
		int sw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s) / n, st = on ? 2 : hover ? 1 : 0; if (st >= n) st = n - 1;
		cairo_save(cr); cairo_rectangle(cr, 0, SURF_H - sh, sw, sh); cairo_clip(cr); cairo_set_source_surface(cr, s, 0, SURF_H - sh - st * sh); cairo_paint(cr); cairo_restore(cr);
		return;
	  } }
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgba(g, 0, 0.42, 0.44, 0.47, 0.95); cairo_pattern_add_color_stop_rgba(g, 0.48, 0.13, 0.14, 0.16, 0.95);
	cairo_pattern_add_color_stop_rgba(g, 0.5, 0, 0, 0, 0.95); cairo_pattern_add_color_stop_rgba(g, 1, 0.08, 0.09, 0.11, 0.95);
	cairo_rectangle(cr, 0, y, w, h); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	if (hover || on) {
		g = cairo_pattern_create_radial(w / 2, y + h + 4, 2, w / 2, y + h + 4, w * 0.62);
		cairo_pattern_add_color_stop_rgba(g, 0, 0.35, 0.72, 1, on ? 0.95 : 0.75); cairo_pattern_add_color_stop_rgba(g, 1, 0.10, 0.35, 0.85, 0);
		cairo_rectangle(cr, 0, y, w, h); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	}
	cairo_set_source_rgba(cr, 0, 0, 0, 0.9); cairo_rectangle(cr, 0, y, w, 1); cairo_rectangle(cr, w - 1, y, 1, h); cairo_fill(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_rectangle(cr, 0, y + 1, w - 1, 1); cairo_rectangle(cr, w - 2, y + 2, 1, h - 2); cairo_fill(cr);
	if (vs_flag) { double fh = cairo_image_surface_get_height(vs_flag); cairo_set_source_surface(cr, vs_flag, 7, round(y + (h - fh) / 2)); cairo_paint(cr); }
	ui_text(cr, "Segoe UI Semibold 10", "Start", 28, y + (h - 19) / 2, w - 30, 0, 1, 1, 1, 1, true);
}
#define CLS_START_X 2
#define CLS_START_W 50
static void draw_orb(cairo_t *cr, bool hover, bool down) {
	if (cls) {                                                     /* Classic: the "Start" button, 50 x 22, with the Windows flag (VM) */
		(void)hover;
		double y = SURF_H - BAR_H + 4, x = CLS_START_X;
		ui_classic_edge(cr, x, y, CLS_START_W, 22, down ? 1 : 0, true);
		if (!classic_flag) { char p[1024]; const char *dir = getenv("WAYHORN_ASSETS"); snprintf(p, sizeof p, "%s/classic/start_flag.png", dir ? dir : ""); classic_flag = load_png_ok(p); }
		double o = down ? 1 : 0;
		if (classic_flag) { cairo_set_source_surface(cr, classic_flag, x + 1 + o, y + 3 + o); cairo_paint(cr); }
		draw_text(cr, ui_font_bold, "Start", x + 18 + o, y + 3 + o, CLS_START_W - 20, PANGO_ALIGN_LEFT, 1.0);
		return;
	}
	if (vs_start_on && vs_label == 0 && lhglass()) { lh_start(cr, SURF_H - BAR_H, hover, down || sm_open); return; }
	if (vs_start_on && vs_label == 3) { crystal_start(cr, hover, down); return; }
	if (vs_start_on) {
		int m[4], n; cairo_surface_t *s = ui_vstyle_part("taskbar/startbutton", m, &n);
		if (s) {
			ui_vstyle_draw(cr, s, m, n, down || sm_open ? 2 : hover ? 1 : 0, 0, SURF_H - BAR_H, VS_START_W, BAR_H, 1);   /* pressed while the menu is open */
			if (vs_label == 2) {                                   /* Beta 1 (VM): the flag at 5,2, the word at 32 */
				double by = SURF_H - BAR_H;
				if (vs_flag) { cairo_set_source_surface(cr, vs_flag, 5, by + 2); cairo_paint(cr); }
				ui_text(cr, "Segoe UI 13", "start", 33, by + 3, VS_START_W - 36, 0, 0, 0, 0, 0.6, false);
				ui_text(cr, "Segoe UI 13", "start", 32, by + 2, VS_START_W - 36, 0, 1, 1, 1, 1, false);
				return;
			}
			if (vs_label) {                                        /* the flag as tall as the bar, cut by its left edge, and the word (VM) */
				double by = SURF_H - BAR_H;
				if (vs_flag && cairo_image_surface_get_width(vs_flag) >= 50) {      /* Protoplex's picture, the word in it: as it is */
					cairo_set_source_surface(cr, vs_flag, 2, by + round((BAR_H - cairo_image_surface_get_height(vs_flag)) / 2.0)); cairo_paint(cr); return;
				}
				if (vs_flag) {
					double k = (BAR_H - 2.0) / cairo_image_surface_get_height(vs_flag);
					cairo_save(cr); cairo_translate(cr, 0, by); cairo_scale(cr, k, k);
					cairo_set_source_surface(cr, vs_flag, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
				}
				ui_text(cr, "Franklin Gothic Medium, Tahoma 11", "start", 34, by + 6, VS_START_W - 32, 0, 1, 1, 1, 1, false);
				return;
			}
			if (vs_flag) {                                         /* the flag, whole pixels, never scaled */
				double fw = cairo_image_surface_get_width(vs_flag), fh = cairo_image_surface_get_height(vs_flag);
				cairo_set_source_surface(cr, vs_flag, round(39.5 - fw / 2.0), SURF_H - BAR_H + round(14.5 - fh / 2.0)); cairo_paint(cr);   /* VM: 31,5 for the 17 x 19 flag; it does not move when pressed */
			}
			return;
		}
	}
	if (orb_img) {
		int state = orb_states == 1 ? 0 : down ? 2 : hover ? 1 : 0;
		double ox = (orb_pill ? PILL_X : ORB_CX) - orb_cx * orb_scale, oy = SURF_H - BAR_H / 2.0 - orb_cy * orb_scale + (orb_states == 1 && down ? 1 : 0);
		double sx = orb_horizontal ? -state * orb_fw : 0, sy = orb_horizontal ? 0 : -state * orb_fh;
		cairo_save(cr);
		cairo_translate(cr, ox, oy);
		cairo_scale(cr, orb_scale, orb_scale);
		cairo_rectangle(cr, 0, 0, orb_fw, orb_fh);
		cairo_clip(cr);
		cairo_set_source_surface(cr, orb_img, sx, sy);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
		cairo_paint(cr);
		if (orb_states == 1 && (hover || down)) { /* one picture only: hover glows, pressed darkens */
			cairo_set_operator(cr, down ? CAIRO_OPERATOR_ATOP : CAIRO_OPERATOR_ADD);
			cairo_set_source_surface(cr, orb_img, 0, 0);
			if (down) { cairo_push_group(cr); cairo_set_source_rgba(cr, 0, 0, 0, 0.25); cairo_mask_surface(cr, orb_img, 0, 0); cairo_pop_group_to_source(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER); cairo_paint(cr); }
			else cairo_paint_with_alpha(cr, 0.22);
		}
		cairo_restore(cr);
		return;
	}
	double cx = ORB_CX, cy = SURF_H - BAR_H / 2.0, r = ORB_R - 1;
	double boost = down ? -0.12 : hover ? 0.14 : 0.0;

	/* drop shadow */
	cairo_pattern_t *p = cairo_pattern_create_radial(cx, cy + 2, r * 0.6, cx, cy + 2, r + 3);
	cairo_pattern_add_color_stop_rgba(p, 0, 0, 0, 0, 0.45);
	cairo_pattern_add_color_stop_rgba(p, 1, 0, 0, 0, 0);
	cairo_set_source(cr, p);
	cairo_arc(cr, cx, cy + 2, r + 3, 0, 2 * M_PI);
	cairo_fill(cr);
	cairo_pattern_destroy(p);

	/* body */
	p = cairo_pattern_create_radial(cx - r * 0.25, cy - r * 0.45, r * 0.1, cx, cy, r);
	cairo_pattern_add_color_stop_rgb(p, 0.0, 0.45 + boost, 0.75 + boost, 0.98);
	cairo_pattern_add_color_stop_rgb(p, 0.45, 0.10 + boost, 0.40 + boost, 0.78);
	cairo_pattern_add_color_stop_rgb(p, 1.0, 0.02, 0.14, 0.40);
	cairo_set_source(cr, p);
	cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
	cairo_fill(cr);
	cairo_pattern_destroy(p);

	/* green under-glow */
	p = cairo_pattern_create_radial(cx, cy + r * 0.95, 0, cx, cy + r * 0.95, r * 0.9);
	cairo_pattern_add_color_stop_rgba(p, 0, 0.45, 1.0, 0.55, 0.55 + boost);
	cairo_pattern_add_color_stop_rgba(p, 1, 0.45, 1.0, 0.55, 0);
	cairo_save(cr);
	cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
	cairo_clip(cr);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_restore(cr);
	cairo_pattern_destroy(p);

	/* rim */
	cairo_set_line_width(cr, 1.5);
	cairo_set_source_rgba(cr, 0.85, 0.95, 1.0, 0.85);
	cairo_arc(cr, cx, cy, r - 0.75, 0, 2 * M_PI);
	cairo_stroke(cr);

	/* centre mark: a simple pearl */
	p = cairo_pattern_create_radial(cx - 2, cy - 3, 0, cx, cy, 8);
	cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 1);
	cairo_pattern_add_color_stop_rgba(p, 1, 0.75, 0.9, 1, 0.9);
	cairo_set_source(cr, p);
	cairo_arc(cr, cx, cy, 7.5, 0, 2 * M_PI);
	cairo_fill(cr);
	cairo_pattern_destroy(p);

	/* specular cap */
	p = cairo_pattern_create_linear(0, cy - r, 0, cy - r * 0.1);
	cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.75);
	cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.0);
	cairo_set_source(cr, p);
	cairo_save(cr);
	cairo_translate(cr, cx, cy - r * 0.52);
	cairo_scale(cr, r * 0.78, r * 0.46);
	cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
	cairo_restore(cr);
	cairo_fill(cr);
	cairo_pattern_destroy(p);
}

/* a visual style with a light bar (build 5048's silver): the words on it are dark */
static bool light_bar(void) {
	static cairo_surface_t *seen; static bool light;
	cairo_surface_t *b = cls || lhglass() ? NULL : ui_vstyle_part("taskbar/background", NULL, NULL);
	if (b == seen) return b && light;
	seen = b; if (!b) return false;
	int w = cairo_image_surface_get_width(b), h = cairo_image_surface_get_height(b); cairo_format_t f = cairo_image_surface_get_format(b); double sum = 0;
	if (f != CAIRO_FORMAT_ARGB32 && f != CAIRO_FORMAT_RGB24) { light = false; return false; }
	cairo_surface_flush(b);
	for (int y = 0; y < h; y++) { const uint32_t *r = (const uint32_t *)(cairo_image_surface_get_data(b) + y * cairo_image_surface_get_stride(b)); for (int x = 0; x < w; x++) sum += (r[x] >> 8 & 255) / 255.0; }
	light = sum / (w * h) > 0.62;
	return light;
}
static void draw_text(cairo_t *cr, const char *font, const char *text,
		double x, double y, double w, PangoAlignment align, double alpha) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);
	pango_layout_set_font_description(layout, fd);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_alignment(layout, align);
	pango_layout_set_text(layout, text, -1);
	/* shadow, then text (Classic: plain black) */
	bool dkt = light_bar();
	if (!cls) {
		if (dkt) cairo_set_source_rgba(cr, 1, 1, 1, 0.55 * alpha); else cairo_set_source_rgba(cr, 0, 0, 0, 0.7 * alpha);
		cairo_move_to(cr, x + 1, y + 1);
		pango_cairo_show_layout(cr, layout);
	}
	if (cls) cairo_set_source_rgba(cr, 0, 0, 0, alpha); else if (dkt) cairo_set_source_rgba(cr, 0.10, 0.11, 0.14, alpha); else cairo_set_source_rgba(cr, 1, 1, 1, alpha);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(fd);
	g_object_unref(layout);
}

/* build 4074: with a Longhorn style the clock is the Sidebar's (its bottom tile); while the Sidebar runs the bar has none */
static bool lh_noclock;
static bool sidebar_running(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY"); char p[600]; int pid = 0;
	snprintf(p, sizeof p, "%s/wayhorn-sidebar.%s.pid", rt ? rt : "/tmp", disp ? disp : "wayland-0");
	FILE *f = fopen(p, "r"); if (!f) return false;
	if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f);
	return pid > 1 && kill(pid, 0) == 0;
}
static double clock_text_w(void) {
	if (lh_noclock) return 8 - CLOCK_RIGHT;                     /* no clock box: CLOCK_W comes to 0 */
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	char t[32];
	strftime(t, sizeof t, "%-I:%M %p", &tm);
	return ceil(ui_text_width(ui_font, t));
}

static void draw_clock(cairo_t *cr, int w, struct tm *tm) {
	if (lh_noclock) return;
	char t[32];
	strftime(t, sizeof t, "%-I:%M %p", tm); /* the date is in the tooltip, as in Vista */
	double x = w - CLOCK_RIGHT - clock_text_w(), top = SURF_H - BAR_H;
	(void)top;   /* Vista draws no divider before the clock (checked on the VM) */
	draw_text(cr, ui_font, t, x, top + (BAR_H - 16) / 2.0 + 1, clock_text_w() + 4, PANGO_ALIGN_LEFT, 1.0);
}

/* ---------- shm buffers ---------- */

struct buf { struct wl_buffer *buffer; void *data; size_t size; };

static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static gint64 last_draw_us;

static void redraw(struct app *app) {
	if (!app->configured || app->width <= 0) return;
	last_draw_us = g_get_monotonic_time();
	int w = app->width, h = SURF_H, stride = w * 4;
	size_t size = (size_t)stride * h;

	int fd = memfd_create("wayhorn-taskbar", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { perror("shm"); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->buffer = wb; buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);

	cairo_surface_t *cs = cairo_image_surface_create_for_data(data,
		CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	app->last_minute = tm.tm_min;

	if (bar_hidden) goto flush;
	draw_bar(cr, w);
	draw_clock(cr, w, &tm);
	if (!secondary) { draw_quicklaunch(cr, app); draw_tray(cr, app); draw_wmp(cr, app); }
	struct task *tk;
	wl_list_for_each(tk, &app->tasks, link) if (task_button(tk)) draw_task(cr, app, tk);
	if (!secondary) draw_orb(cr, app->orb_hover, app->orb_down);

flush:
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);

	wl_surface_attach(app->surface, wb, 0, 0);
	wl_surface_damage_buffer(app->surface, 0, 0, w, h);
	wl_surface_commit(app->surface);
	wl_display_flush(app->display);
}

/* ---------- input ---------- */

/* ---- tray dbusmenu popup ---- */

static void on_menu_activate(int id, void *user) {
	struct app *a = user;
	tray_menu_click(a->menu_bus, a->menu_path, id);
}

static void on_menu_ready(struct tray_item *it, struct tmenu *root, void *user) {
	struct app *a = user;
	if (root && root->kids && root->kids->len) {
		struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
		menu_open(&ctx, root, a->menu_anchor_x, on_menu_activate, a);
		return;
	}
	tmenu_free(root);
	/* no dbusmenu (or empty): let the app show its own menu */
	if (it) tray_item_context(it, a->menu_gx, a->menu_gy);
}

static void open_item_menu(struct app *a, struct tray_item *it, double anchor_x, int gx, int gy) {
	g_free(a->menu_bus); g_free(a->menu_path);
	a->menu_bus = g_strdup(it->bus);
	a->menu_path = g_strdup(it->menu);
	a->menu_anchor_x = anchor_x;
	a->menu_gx = gx; a->menu_gy = gy;
	tray_menu_fetch(it, on_menu_ready, a);
}

/* ---- hidden tray icons ("show hidden icons" arrow) ---- */

/* the arrow's right-click menu: every app icon, with a check on the ones kept in the bar (the others wait under the arrow) */
static void on_hidden_activate(int id, void *user) {
	struct app *a = user;
	if (id < 1 || id > a->n_hid) return;
	for (int i = 0; i < tray_n_all(); i++) {
		struct tray_item *it = tray_all(i);
		if (!strcmp(it->bus, a->hid_bus[id - 1]) && !strcmp(it->path, a->hid_path[id - 1])) { tray_toggle_pin(it); break; }
	}
	relayout(a); redraw(a);
}

static void open_hidden_menu(struct app *a, double anchor_x) {
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true;
	root->kids = g_ptr_array_new();
	for (int i = 0; i < a->n_hid; i++) { g_free(a->hid_bus[i]); g_free(a->hid_path[i]); }
	a->n_hid = 0;
	struct tmenu *hd = g_new0(struct tmenu, 1);                         /* a heading, as Customize Notification Icons has */
	hd->enabled = false; hd->visible = true; hd->label = g_strdup("Always show in the bar:");
	g_ptr_array_add(root->kids, hd);
	for (int i = 0; i < tray_n_all() && a->n_hid < 32; i++) {
		struct tray_item *it = tray_all(i);
		struct tmenu *k = g_new0(struct tmenu, 1);
		k->id = a->n_hid + 1;
		k->enabled = k->visible = true;
		k->toggle = 1; k->state = tray_pinned(it) ? 1 : 0;
		const char *name = it->title && *it->title ? it->title : (it->id ? it->id : "Item");
		k->label = g_strdup(name);
		g_ptr_array_add(root->kids, k);
		a->hid_bus[a->n_hid] = g_strdup(it->bus);
		a->hid_path[a->n_hid++] = g_strdup(it->path);
	}
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_hidden_activate, a);
}

/* ---- Bluetooth menu: power, paired devices (a check marks the connected ones), nearby devices, scan ---- */

static struct tmenu *bt_item(int id, const char *label, int toggle, bool on) {
	struct tmenu *k = g_new0(struct tmenu, 1);
	k->id = id;
	k->label = g_strdup(label);
	k->enabled = k->visible = true;
	k->toggle = toggle;
	k->state = on;
	return k;
}

static struct tmenu *bt_sep(void) {
	struct tmenu *k = g_new0(struct tmenu, 1);
	k->enabled = k->visible = k->separator = true;
	return k;
}

static void spawn_any(const char *cmd);

static void on_bt_activate(int id, void *user) {
	(void)user;
	if (id == 1) bt_set_powered(!bt_powered());
	else if (id == 2) spawn_any("wayhorn-explorer --btadd");
	else if (id == 3) spawn_any("wayhorn-explorer --bluetooth");
	else if (id >= 100) {
		const struct bt_dev *d = bt_device(id - 100);
		if (!d) return;
		if (d->connected) bt_disconnect(d); else bt_connect(d);
	}
}

static void open_bt_menu(struct app *a, double anchor_x) {
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true;
	root->kids = g_ptr_array_new();
	g_ptr_array_add(root->kids, bt_item(1, bt_powered() ? "Turn Bluetooth Off" : "Turn Bluetooth On", 0, false));
	if (bt_powered()) {
		bool any = false;
		for (int i = 0; i < bt_n_devices(); i++) {
			const struct bt_dev *d = bt_device(i);
			if (!d->paired || !bt_named(d)) continue;
			if (!any) { g_ptr_array_add(root->kids, bt_sep()); any = true; }
			g_ptr_array_add(root->kids, bt_item(100 + i, d->name, 1, d->connected));
		}
		g_ptr_array_add(root->kids, bt_sep());
		g_ptr_array_add(root->kids, bt_item(2, "Add a Bluetooth device...", 0, false));
	}
	g_ptr_array_add(root->kids, bt_item(3, "Bluetooth settings...", 0, false));
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_bt_activate, a);
}

static void on_sr_activate(int id, void *user) {
	(void)user;
	if (id >= 200 && sr_menu_drives && (guint)(id - 200) < sr_menu_drives->len) sr_remove(g_ptr_array_index(sr_menu_drives, id - 200));
}
static void open_sr_menu(struct app *a, double anchor_x) {
	if (sr_menu_drives) g_ptr_array_free(sr_menu_drives, TRUE);
	sr_menu_drives = g_ptr_array_new_with_free_func(g_object_unref);
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true;
	root->kids = g_ptr_array_new();
	if (!sr_mon) sr_mon = g_volume_monitor_get();
	GList *dl = g_volume_monitor_get_connected_drives(sr_mon);
	for (GList *l = dl; l; l = l->next) {
		if (!sr_wanted(l->data)) continue;
		char *lb = sr_label(l->data);
		g_ptr_array_add(root->kids, bt_item(200 + (int)sr_menu_drives->len, lb, 0, false));
		g_ptr_array_add(sr_menu_drives, g_object_ref(l->data)); g_free(lb);
	}
	g_list_free_full(dl, g_object_unref);
	if (!sr_menu_drives->len) { g_free(root); return; }
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_sr_activate, a);
}

static void spawn_sibling(const char *override_cmd, const char *name, const char *arg);
/* the icon's right-click: Vista's one item, which opens the Safely Remove Hardware dialog (wayhorn-explorer --safe-remove) */
static void on_sr_dialog(int id, void *user) { (void)user; if (id == 199) spawn_sibling(NULL, "wayhorn-explorer", "--safe-remove"); }
static void on_bat_menu(int id, void *user) {
	(void)user;
	if (id == 197) spawn_sibling(NULL, "wayhorn-explorer", "--power"); else if (id == 198) spawn_sibling(NULL, "wayhorn-mblctr", NULL);
}
static void open_bat_menu(struct app *a, double anchor_x) {           /* stobject.dll's */
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true;
	root->kids = g_ptr_array_new();
	g_ptr_array_add(root->kids, bt_item(197, "Power Options", 0, false));
	g_ptr_array_add(root->kids, bt_item(198, "Windows Mobility Center", 0, false));
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_bat_menu, a);
}
static void open_sr_dialog_menu(struct app *a, double anchor_x) {
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true;
	root->kids = g_ptr_array_new();
	g_ptr_array_add(root->kids, bt_item(199, "Safely Remove Hardware", 0, false));   /* stobject.dll's "&Safely Remove Hardware" */
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_sr_dialog, a);
}

/* ---- tooltips ---- */

static bool over_orb(struct app *a);
static bool over_clock(struct app *a);

/* thumbnail requests go to the compositor, which draws the preview */
#include <sys/socket.h>
#include <sys/un.h>

static void send_thumb(const char *msg) {
	static int fd = -1;
	if (fd < 0) fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return;
	const char *rt = getenv("XDG_RUNTIME_DIR");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	const char *disp = getenv("WAYLAND_DISPLAY");
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-compositor.%s.sock", rt ? rt : "/tmp", disp ? disp : "0");
	(void)!sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&addr, sizeof addr);
}

static int task_index(struct app *a, struct task *tk) {
	int i = 0;
	struct task *t;
	wl_list_for_each(t, &a->tasks, link) {
		if (!t->done) continue;
		if (t == tk) return i;
		i++;
	}
	return -1;
}

/* Media players: when a hovered window belongs to an MPRIS player, the compositor adds the Windows Media Player 11 style
 * toolbar (stop / previous / play-pause / next / mute) and the now-playing lines to its thumbnail. */
static void flat(char *s) { for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' '; }

/* the cover as a small PNG the compositor can load: a file:// art URL is converted, an http(s) one is fetched once (async,
 * so it shows on the next hover) into a cache and converted; returns "" when there is none yet */
static void media_art(const char *url, char *out, size_t n) {
	out[0] = 0;
	if (!url || !*url) return;
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char *src = NULL;
	if (!strncmp(url, "file://", 7)) src = g_filename_from_uri(url, NULL, NULL);
	else if (!strncmp(url, "http", 4)) {
		char *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, url, -1);
		src = g_strdup_printf("%s/wayhorn-art-%s.img", rt ? rt : "/tmp", sum);
		g_free(sum);
		if (!g_file_test(src, G_FILE_TEST_EXISTS)) {
			char *argv[] = { "curl", "-sL", "-m", "6", "-o", src, (char *)url, NULL };
			g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
			g_free(src);
			return;
		}
	}
	if (!src) return;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(src, 340, 340, TRUE, NULL);
	g_free(src);
	if (!pb) return;
	char *dst = g_strdup_printf("%s/wayhorn-mediaart.png", rt ? rt : "/tmp");
	if (gdk_pixbuf_save(pb, dst, "png", NULL, NULL)) g_strlcpy(out, dst, n);
	g_free(dst);
	g_object_unref(pb);
}

/* ---- the Windows Media Player toolbar: one of the MPRIS players on the bus. By default the one that is playing (else paused, else
 * stopped); the toolbar's arrows, its right-click menu and the mouse wheel pick another (YouTube Music, Firefox, ...). ---- */
#define MAXPL 8
struct mpl { char bus[160], name[64]; int status; char title[200], artist[200], album[200], art_url[400]; double len, pos; bool can_prev, can_next; };
static struct mpl pls[MAXPL]; static int n_pls;
static char mp_pick[160];          /* the player chosen by hand (its bus name); "" = the one that is playing */
static struct { bool present; char bus[160], name[64]; int status; char title[200], artist[200], album[200], art[400], art_url[400]; double len, pos; int idx, count; bool can_prev, can_next; } mp;

static bool wmp_visible(void) { return tb.wmp && mp.present && !secondary; }

static bool player_matches(const char *bus, const char *app_id) {
	if (!bus || !app_id || !*app_id) return false;
	char *aid = g_ascii_strdown(app_id, -1), *base = g_ascii_strdown(bus + 23, -1);
	char *dot = strstr(base, ".instance"); if (dot) *dot = 0;
	const char *last = strrchr(aid, '.');
	bool match = *base && (strstr(aid, base) || strstr(base, last ? last + 1 : aid));
	g_free(aid); g_free(base);
	return match;
}

static gint64 var_i64(GVariant *v) {
	if (!v) return 0;
	const char *t = g_variant_get_type_string(v);
	if (!strcmp(t, "x")) return g_variant_get_int64(v);
	if (!strcmp(t, "t")) return (gint64)g_variant_get_uint64(v);
	if (!strcmp(t, "i")) return g_variant_get_int32(v);
	if (!strcmp(t, "u")) return g_variant_get_uint32(v);
	if (!strcmp(t, "d")) return (gint64)g_variant_get_double(v);
	return 0;
}
/* the player's own name (its Identity), kept per bus name */
static const char *player_name(GDBusConnection *c, const char *bus) {
	static GHashTable *names;
	if (!names) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	char *n = g_hash_table_lookup(names, bus);
	if (n) return n;
	GVariant *r = g_dbus_connection_call_sync(c, bus, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
		g_variant_new("(ss)", "org.mpris.MediaPlayer2", "Identity"), G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 150, NULL, NULL);
	char *id = NULL;
	if (r) { GVariant *v, *i; g_variant_get(r, "(v)", &v); i = v; if (g_variant_is_of_type(i, G_VARIANT_TYPE_STRING)) id = g_strdup(g_variant_get_string(i, NULL)); g_variant_unref(v); g_variant_unref(r); }
	if (!id || !*id) {                                                   /* fall back to the bus name: org.mpris.MediaPlayer2.firefox.instance_1_2 -> Firefox */
		g_free(id); id = g_strdup(bus + 23); char *dot = strstr(id, ".instance"); if (dot) *dot = 0; if (id[0]) id[0] = g_ascii_toupper(id[0]);
	}
	g_hash_table_insert(names, g_strdup(bus), id);
	return id;
}

static int cmp_pl(const void *x, const void *y) { return strcmp(((const struct mpl *)x)->bus, ((const struct mpl *)y)->bus); }

/* look at the session bus: true when what the toolbar or its flyout shows changed */
static bool mpris_refresh(void) {
	struct mpl nl[MAXPL]; int nn = 0;
	GDBusConnection *c = tb.wmp ? g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL) : NULL;
	GVariant *names = c ? g_dbus_connection_call_sync(c, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
		"ListNames", NULL, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 150, NULL, NULL) : NULL;
	if (names) {
		GVariantIter *it;
		const char *nm;
		g_variant_get(names, "(as)", &it);
		while (g_variant_iter_next(it, "&s", &nm) && nn < MAXPL) {
			if (strncmp(nm, "org.mpris.MediaPlayer2.", 23)) continue;
			GVariant *r = g_dbus_connection_call_sync(c, nm, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "GetAll",
				g_variant_new("(s)", "org.mpris.MediaPlayer2.Player"), G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 150, NULL, NULL);
			if (!r) {               /* a busy player that answers late: it is still there, as it was (the toolbar does not blink away) */
				for (int k = 0; k < n_pls; k++) if (!strcmp(pls[k].bus, nm)) { nl[nn++] = pls[k]; break; }
				continue;
			}
			GVariant *props = g_variant_get_child_value(r, 0);
			struct mpl *q = &nl[nn++]; memset(q, 0, sizeof *q);
			g_strlcpy(q->bus, nm, sizeof q->bus); g_strlcpy(q->name, player_name(c, nm), sizeof q->name);
			GVariant *st = g_variant_lookup_value(props, "PlaybackStatus", G_VARIANT_TYPE_STRING);
			const char *sts = st ? g_variant_get_string(st, NULL) : "Stopped";
			q->status = !strcmp(sts, "Playing") ? 1 : !strcmp(sts, "Paused") ? 2 : 0;
			GVariant *v = g_variant_lookup_value(props, "Position", NULL);
			if (v) { q->pos = var_i64(v) / 1e6; g_variant_unref(v); }
			q->can_prev = q->can_next = true;                           /* (a player that does not say, can) */
			if ((v = g_variant_lookup_value(props, "CanGoPrevious", G_VARIANT_TYPE_BOOLEAN))) { q->can_prev = g_variant_get_boolean(v); g_variant_unref(v); }
			if ((v = g_variant_lookup_value(props, "CanGoNext", G_VARIANT_TYPE_BOOLEAN))) { q->can_next = g_variant_get_boolean(v); g_variant_unref(v); }
			GVariant *md = g_variant_lookup_value(props, "Metadata", G_VARIANT_TYPE("a{sv}"));
			if (md) {
				if ((v = g_variant_lookup_value(md, "xesam:title", G_VARIANT_TYPE_STRING))) { g_strlcpy(q->title, g_variant_get_string(v, NULL), sizeof q->title); g_variant_unref(v); }
				if ((v = g_variant_lookup_value(md, "xesam:album", G_VARIANT_TYPE_STRING))) { g_strlcpy(q->album, g_variant_get_string(v, NULL), sizeof q->album); g_variant_unref(v); }
				if ((v = g_variant_lookup_value(md, "xesam:artist", G_VARIANT_TYPE("as")))) {
					const char **ar = g_variant_get_strv(v, NULL);
					if (ar && ar[0]) g_strlcpy(q->artist, ar[0], sizeof q->artist);
					g_free(ar); g_variant_unref(v);
				}
				if ((v = g_variant_lookup_value(md, "mpris:artUrl", G_VARIANT_TYPE_STRING))) { g_strlcpy(q->art_url, g_variant_get_string(v, NULL), sizeof q->art_url); g_variant_unref(v); }
				if ((v = g_variant_lookup_value(md, "mpris:length", NULL))) { q->len = var_i64(v) / 1e6; g_variant_unref(v); }
				g_variant_unref(md);
			}
			flat(q->title); flat(q->artist); flat(q->album);
			if (st) g_variant_unref(st);
			g_variant_unref(props); g_variant_unref(r);
		}
		g_variant_iter_free(it);
		g_variant_unref(names);
	}
	qsort(nl, nn, sizeof *nl, cmp_pl);
	/* which one is shown: the one picked by hand while it exists, else the best (playing, paused, stopped) */
	int sel = -1, best = 0;
	if (mp_pick[0]) for (int i = 0; i < nn; i++) if (!strcmp(nl[i].bus, mp_pick)) sel = i;
	if (sel < 0) { mp_pick[0] = 0; for (int i = 0; i < nn; i++) { int rank = nl[i].status == 1 ? 3 : nl[i].status == 2 ? 2 : 1; if (rank > best) { best = rank; sel = i; } } }
	struct mpl cur; memset(&cur, 0, sizeof cur); if (sel >= 0) cur = nl[sel];
	bool changed = (sel >= 0) != mp.present || cur.status != mp.status || strcmp(cur.bus, mp.bus) || strcmp(cur.title, mp.title) || strcmp(cur.artist, mp.artist) ||
		strcmp(cur.album, mp.album) || strcmp(cur.art_url, mp.art_url) || nn != mp.count || sel != mp.idx || strcmp(cur.name, mp.name) || cur.can_prev != mp.can_prev || cur.can_next != mp.can_next ||
		(wmpfly_visible() && !mp.art[0] && (int)cur.pos != (int)mp.pos);                 /* the seek bar moves while the flyout is up */
	memcpy(pls, nl, sizeof nl); n_pls = nn;
	if (strcmp(cur.art_url, mp.art_url)) media_art(cur.art_url, mp.art, sizeof mp.art);
	else if (cur.art_url[0] && !mp.art[0]) { media_art(cur.art_url, mp.art, sizeof mp.art); if (mp.art[0]) changed = true; }   /* a web cover that has arrived */
	mp.present = sel >= 0; mp.status = cur.status; mp.idx = sel; mp.count = nn; mp.len = cur.len; mp.pos = cur.pos; mp.can_prev = cur.can_prev; mp.can_next = cur.can_next;
	g_strlcpy(mp.bus, cur.bus, sizeof mp.bus); g_strlcpy(mp.name, cur.name, sizeof mp.name); g_strlcpy(mp.title, cur.title, sizeof mp.title);
	g_strlcpy(mp.artist, cur.artist, sizeof mp.artist); g_strlcpy(mp.album, cur.album, sizeof mp.album); g_strlcpy(mp.art_url, cur.art_url, sizeof mp.art_url);
	if (!cur.art_url[0]) mp.art[0] = 0;
	return changed;
}

static void mpris_call(const char *method) {
	GDBusConnection *c = mp.bus[0] ? g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL) : NULL;
	if (c) g_dbus_connection_call(c, mp.bus, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", method, NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* the toolbar's button under (px, py): a UI_WMP_* button (or the volume slider while it is open), -2 on the frame, -1 not on the toolbar */
static int wmp_at(struct app *a, double px, double py) {
	if (!wmp_visible()) return -1;
	double top = SURF_H - BAR_H + (BAR_H - WMP_H) / 2.0;
	if (px < a->wmp_x || px >= a->wmp_x + WMP_W || py < top || py >= top + WMP_H) return -1;
	double x = px - a->wmp_x, y = py - top;
	if (a->wmp_vol_open) {
		struct rect r = ui_wmp_volume_rect();
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return UI_WMP_SLIDER;
	}
	int b = ui_wmp_hit(x, y);
	if (a->wmp_vol_open && b >= UI_WMP_STOP && b <= UI_WMP_NEXT) return -2;     /* covered by the slider */
	return b >= 0 ? b : -2;
}

static void draw_wmp(cairo_t *cr, struct app *a) {
	if (!wmp_visible()) return;
	ui_wmp_toolbar(cr, a->wmp_x, SURF_H - BAR_H + (BAR_H - WMP_H) / 2.0, mp.status, tray_sys_state()->muted, a->wmp_hover >= 0 ? a->wmp_hover : -1,
		a->wmp_down >= 0 && a->wmp_down == a->wmp_hover ? a->wmp_down : a->wmp_down == UI_WMP_SLIDER ? UI_WMP_SLIDER : -1,
		mp.can_prev, mp.can_next, a->wmp_vol_open ? tray_sys_state()->volume : -1);
}

static void wmp_flyout(struct app *a, bool show) {
	if (!show || !wmp_visible()) { wmpfly_hide(); return; }
	struct wmpfly_info fi = { mp.art, mp.title, mp.artist, mp.album, mp.name, mp.idx, mp.count, mp.len, mp.pos };
	if (wmpfly_visible()) { wmpfly_update(&fi); return; }
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	wmpfly_show(&ctx, a->wmp_x, a->width, &fi);
}

/* another player: dir -1 / +1 (the toolbar's arrows and the mouse wheel) */
static void wmp_switch(struct app *a, int dir) {
	if (n_pls < 2) return;
	int i = ((mp.idx < 0 ? 0 : mp.idx) + dir + n_pls) % n_pls;
	g_strlcpy(mp_pick, pls[i].bus, sizeof mp_pick);
	mpris_refresh(); relayout(a); redraw(a); wmp_flyout(a, a->wmp_hover != -1);
}
static char pm_bus[MAXPL][160];
static void on_player_pick(int id, void *user) {
	struct app *a = user;
	if (id < 1 || id > MAXPL || !pm_bus[id - 1][0]) return;
	g_strlcpy(mp_pick, pm_bus[id - 1], sizeof mp_pick);
	mpris_refresh(); relayout(a); redraw(a); wmp_flyout(a, a->wmp_hover != -1);
}
/* the toolbar's right-click menu: every player on the bus, the shown one marked */
static void open_player_menu(struct app *a, double anchor_x) {
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true; root->kids = g_ptr_array_new();
	for (int i = 0; i < n_pls; i++) {
		struct tmenu *k = g_new0(struct tmenu, 1);
		k->id = i + 1; k->enabled = k->visible = true; k->toggle = 2; k->state = i == mp.idx;
		char lab[300]; snprintf(lab, sizeof lab, "%s%s%s", pls[i].name, pls[i].title[0] ? " - " : "", pls[i].title);
		k->label = g_strdup(lab);
		g_ptr_array_add(root->kids, k);
		g_strlcpy(pm_bus[i], pls[i].bus, sizeof pm_bus[i]);
	}
	for (int i = n_pls; i < MAXPL; i++) pm_bus[i][0] = 0;
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_player_pick, a);
}

static void wmp_activate_player(struct app *a) {
	struct task *t;
	wl_list_for_each(t, &a->tasks, link)
		if (t->done && player_matches(mp.bus, t->app_id)) { zwlr_foreign_toplevel_handle_v1_activate(t->handle, a->seat); return; }
}

static void tip_cancel(struct app *a) {
	if (a->peek_timer) { g_source_remove(a->peek_timer); a->peek_timer = 0; }
	if (a->peek_up) { send_thumb("peek off"); a->peek_up = false; }
	if (a->thumb_up) { send_thumb("thumb off"); a->thumb_up = false; }
	a->tip_task_idx = -1;
	a->tip_peek_desktop = false;
	if (a->tip_timer) { g_source_remove(a->tip_timer); a->tip_timer = 0; }
	tooltip_hide();
	wl_display_flush(a->display);
	g_free(a->tip_key);
	a->tip_key = NULL;
}

/* Aero Peek on a window: a moment after its preview opened, show only that window */
static gboolean peek_fire(gpointer d) {
	struct app *a = d;
	a->peek_timer = 0;
	if (a->tip_task_idx < 0 || !a->thumb_up) return G_SOURCE_REMOVE;
	char msg[48];
	snprintf(msg, sizeof msg, "peek %d", a->tip_task_idx);
	send_thumb(msg);
	a->peek_up = true;
	return G_SOURCE_REMOVE;
}

static gboolean tip_fire(gpointer d) {
	struct app *a = d;
	a->tip_timer = 0;
	if (!a->tip_key || menu_is_open()) return G_SOURCE_REMOVE;
	if (a->tip_task_idx >= 0 && tb.thumbs) { /* a task button: the compositor shows a live preview */
		char msg[160];
		if (strchr(a->tip_idxs, ',')) {                                      /* a group of windows: all their previews at once */
			snprintf(msg, sizeof msg, "thumbs %d %s", (int)a->tip_x, a->tip_idxs); send_thumb(msg); a->thumb_up = true; return G_SOURCE_REMOVE;
		}
		snprintf(msg, sizeof msg, "thumb %d %d", a->tip_task_idx, (int)a->tip_x);
		send_thumb(msg);
		a->thumb_up = true;
		a->peek_timer = g_timeout_add(650, peek_fire, a);
		return G_SOURCE_REMOVE;
	}
	if (a->tip_peek_desktop) { /* Show desktop: peek at the desktop while it's hovered */
		send_thumb("peek desktop");
		a->peek_up = true;
	}
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	tooltip_show(&ctx, a->tip_key, a->tip_x, a->width);
	wl_display_flush(a->display);
	return G_SOURCE_REMOVE;
}

/* text for whatever is under the pointer, plus the x to centre the tooltip on */
static char *tip_text(struct app *a, double *anchor) {
	a->tip_task_idx = -1;
	a->tip_peek_desktop = false;
	if (over_orb(a)) { *anchor = orb_pill ? PILL_X + orb_pill_w / 2.0 : ORB_CX; return g_strdup("Start"); }
	if (over_clock(a)) {
		char buf[96];
		time_t now = time(NULL);
		struct tm tm;
		localtime_r(&now, &tm);
		strftime(buf, sizeof buf, "%A, %B %d, %Y", &tm);
		*anchor = a->width - CLOCK_RIGHT - clock_text_w() / 2.0;
		struct ui_xclock xc[2]; int nx = ui_extra_clocks(xc);
		if (!nx) return g_strdup(buf);
		GString *g = g_string_new(NULL);                               /* with additional clocks: each clock's name, then its day and time */
		char t[64]; strftime(t, sizeof t, "%A, %B %d, %Y %-I:%M %p", &tm);
		g_string_append_printf(g, "Local time\n%s", t);
		for (int i = 0; i < nx; i++) { struct tm z; ui_time_in_zone(xc[i].zone, &z); strftime(t, sizeof t, "%A %-I:%M %p", &z); g_string_append_printf(g, "\n%s\n%s", xc[i].name, t); }
		return g_string_free(g, FALSE);
	}
	int qi = ql_at(a, a->px, a->py);
	if (qi >= 0) {
		*anchor = QL_X + qi * QL_CELL + QL_CELL / 2.0;
		a->tip_peek_desktop = qls[qi].kind == QL_DESKTOP;
		return g_strdup(qls[qi].name);
	}
	int ci = cell_at(a, a->px, a->py);
	if (ci >= 0) {
		struct tray_cell *c = &a->cells[ci];
		*anchor = c->x + TRAY_CELL / 2.0;
		const struct tray_sys *sys = tray_sys_state();
		if (c->kind == C_MORE) return g_strdup(a->tray_open ? "Hide hidden icons" : "Show hidden icons");
		if (c->kind == C_WS) return g_strdup_printf("Workspace %d (click for the next one)", ws_cur);
		if (c->kind == C_LANG) return g_strdup_printf("Input language: %s", lang_name[0] ? lang_name : lang_code);
		if (c->kind == C_BT) {
			const struct bt_dev *d = bt_first_connected();
			if (d) return g_strdup_printf("Bluetooth: connected to %s", d->name);
			return g_strdup(bt_powered() ? "Bluetooth: on" : "Bluetooth: off");
		}
		if (c->kind == C_BURN) return g_strdup("You have files waiting to be burned to disc.");   /* shell32's string */
		if (c->kind == C_SAFE) return g_strdup("Safely Remove Hardware");
		if (c->kind == C_BAT)
			return g_strdup_printf("Battery: %d%%%s", sys->bat_pct, sys->bat_charging ? " (charging)" : " remaining");
		if (c->kind == C_VOL)
			return sys->muted ? g_strdup("Speakers: Muted") : g_strdup_printf("Speakers: %d%%", sys->volume);
		if (c->kind == C_NET)
			return g_strdup(sys->net_connected ? (sys->net_wireless ? "Wireless network: Connected" :
				"Network: Connected") : "Network: Not connected");
		const char *t = c->it->title && *c->it->title ? c->it->title : c->it->id;
		return t ? g_strdup(t) : NULL;
	}
	struct task *tk = task_at(a, a->px, a->py);
	if (tk && tk->title) {
		*anchor = tk->x + tk->w / 2.0;
		a->tip_task_idx = task_index(a, tk);
		a->tip_idxs[0] = 0;                                         /* a grouped button previews every window of its group */
		if (tk->gn > 1) { struct task *m; wl_list_for_each(m, &a->tasks, link) if ((m == tk || m->head == tk) && task_shown(m)) { char one[16]; snprintf(one, sizeof one, "%s%d", a->tip_idxs[0] ? "," : "", task_index(a, m)); if (strlen(a->tip_idxs) + strlen(one) < sizeof a->tip_idxs) strcat(a->tip_idxs, one); } }
		return g_strdup_printf("%s", tk->title);
	}
	return NULL;
}

static void tip_update(struct app *a) {
	double ax = 0;
	char *txt = tip_text(a, &ax);
	int task_idx = a->tip_task_idx;
	bool peek_desk = a->tip_peek_desktop;
	if (!txt) { tip_cancel(a); return; }
	if (a->tip_key && !strcmp(a->tip_key, txt) && a->tip_x == ax) { g_free(txt); return; }
	tip_cancel(a);
	a->tip_task_idx = task_idx;
	a->tip_peek_desktop = peek_desk;
	a->tip_key = txt;
	a->tip_x = ax;
	a->tip_timer = g_timeout_add(450, tip_fire, a);
}

static void spawn_any(const char *cmd);
static void spawn_sibling(const char *override_cmd, const char *name, const char *arg);

/* Launch wayhorn-<name> next to this executable. These flyouts toggle themselves:
 * running one again while it is open closes it. */
static void spawn_sibling(const char *override_cmd, const char *name, const char *arg) {
	if (override_cmd) { spawn_any(override_cmd); return; }
	char self[512] = "", cmd[600];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	snprintf(cmd, sizeof cmd, "%s/%s %s", self, name, arg ? arg : "");
	spawn_any(cmd);
}

static void spawn_any(const char *cmd) {
	char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}


static bool over_clock(struct app *a) {
	if (lh_noclock) return false;
	return a->px >= a->width - CLOCK_W - 8 - 4 && a->py >= SURF_H - BAR_H && a->py < SURF_H;
}

static void set_input_region(struct app *a) {
	struct wl_region *rg = wl_compositor_create_region(a->compositor);
	if (bar_hidden) wl_region_add(rg, 0, SURF_H - 2, a->width, 2);
	else wl_region_add(rg, 0, SURF_H - BAR_H, a->width, BAR_H);
	if (!secondary && !bar_hidden) {
		int rr = (int)ceil(orb_r_eff) + 2;
		if (orb_pill) wl_region_add(rg, PILL_X, SURF_H - BAR_H / 2 - rr, (int)ceil(orb_pill_w), 2 * rr);
		else wl_region_add(rg, ORB_CX - rr, SURF_H - BAR_H / 2 - rr, 2 * rr, 2 * rr);
	}
	wl_surface_set_input_region(a->surface, rg);
	wl_region_destroy(rg);
}

static bool over_orb(struct app *a) {
	if (secondary) return false;
	if (cls) return a->px >= CLS_START_X && a->px < CLS_START_X + CLS_START_W && a->py >= SURF_H - BAR_H + 2 && a->py < SURF_H - 2;
	double dx = a->px - ORB_CX, dy = a->py - (SURF_H - BAR_H / 2.0);
	if (orb_pill) return a->px >= PILL_X && a->px < PILL_X + orb_pill_w && fabs(dy) <= orb_pill_h / 2.0;
	return dx * dx + dy * dy <= orb_r_eff * orb_r_eff;
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf,
		wl_fixed_t x, wl_fixed_t y) {
	(void)p; (void)s;
	struct app *a = d; a->px = wl_fixed_to_double(x); a->py = wl_fixed_to_double(y);
	a->ptr_surface = sf;
	bar_reveal(a);
	if (menu_is_open() && sf == menu_surface()) menu_pointer_motion(a->px, a->py);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)p; (void)s; (void)sf;
	struct app *a = d;
	a->ptr_surface = NULL;
	if (tb.autohide && !hide_timer) hide_timer = g_timeout_add(500, hide_fire, a);
	if (a->wmp_hover != -1 || a->wmp_vol_open) { a->wmp_hover = -1; a->wmp_down = -1; a->wmp_vol_open = false; wmp_flyout(a, false); request_redraw(a); }
	tip_cancel(a);
	if (a->orb_hover || a->orb_down || a->hover_task || a->press_task || a->hover_cell >= 0 || a->hover_ql >= 0) {
		a->hover_cell = -1;
		a->hover_ql = -1;
		a->orb_hover = a->orb_down = false;
		a->hover_task = a->press_task = NULL;
		redraw(a);
	}
}
/* Pointer motion can arrive at 1000 Hz and the glow follows the pointer: draw at most about 60 times a second
 * instead of once per event (each draw repaints the whole bar). */
static guint draw_timer;

static gboolean draw_timer_cb(gpointer d) {
	draw_timer = 0;
	redraw(d);
	return G_SOURCE_REMOVE;
}

static void request_redraw(struct app *a) {
	if (draw_timer) return;
	gint64 wait = 16000 - (g_get_monotonic_time() - last_draw_us);
	if (wait <= 0) redraw(a);
	else draw_timer = g_timeout_add((guint)(wait / 1000) + 1, draw_timer_cb, a);
}

/* ---- right-click menus: a task button (the window menu), the empty bar / clock, the Start orb ---- */

static struct tmenu *rc_item(int id, const char *label, bool enabled, bool bold) {
	struct tmenu *k = bt_item(id, label, 0, false);
	k->enabled = enabled;
	k->bold = bold;
	return k;
}

static bool task_alive(struct app *a, struct task *t) {
	struct task *x;
	wl_list_for_each(x, &a->tasks, link) if (x == t && x->done) return true;
	return false;
}

static void ql_run(struct app *a, int i) {
	if (i < 0 || i >= n_ql) return;
	if (qls[i].kind == QL_DESKTOP) show_desktop(a);
	else if (qls[i].kind == QL_SWITCH) trigger_switcher();
	else if (qls[i].exec) spawn_any(qls[i].exec);
}

/* Pin a running app: its app_id is normally the .desktop file's name (firefox, kitty, org.gnome.Nautilus ...) */
static bool ql_pin_app(const char *app_id) {
	if (!app_id || !*app_id || n_ql >= MAX_QL) return false;
	for (int i = 0; i < n_ql; i++) if (qls[i].id && !g_ascii_strcasecmp(qls[i].id, app_id)) return false;
	int before = n_ql;
	char *low = g_ascii_strdown(app_id, -1);
	bool ok = add_app_ql(app_id) || add_app_ql(low);
	g_free(low);
	if (!ok || n_ql == before) return false;
	qls[n_ql - 1].img = ui_icon_or_app(qls[n_ql - 1].icon, ICON_SZ);
	return true;
}

static bool jump_activate(struct app *a, int id);
static void on_rc_activate(int id, void *user) {
	struct app *a = user;
	struct task *t = a->menu_task;
	bool ok = t && task_alive(a, t);
	if (jump_activate(a, id)) { a->menu_task = NULL; return; }
	switch (id) {
	case 1: /* Restore */
		if (!ok) break;
		if (t->maximized) zwlr_foreign_toplevel_handle_v1_unset_maximized(t->handle);
		zwlr_foreign_toplevel_handle_v1_activate(t->handle, a->seat);
		break;
	case 4: if (ok && !t->minimized) zwlr_foreign_toplevel_handle_v1_set_minimized(t->handle); break;
	case 5:
		if (!ok) break;
		zwlr_foreign_toplevel_handle_v1_set_maximized(t->handle);
		zwlr_foreign_toplevel_handle_v1_activate(t->handle, a->seat);
		break;
	case 6: if (ok) zwlr_foreign_toplevel_handle_v1_close(t->handle); break;
	case 10: show_desktop(a); break;
	case 11: spawn_any("wayhorn-taskmgr || plasma-systemmonitor || gnome-system-monitor || kitty btop"); break;
	case 12: spawn_any("kcmshell6 kcm_clock || systemsettings kcm_clock || gnome-control-center datetime"); break;
	case 20: case 21: spawn_any("xdg-open \"$HOME\""); break;
	case 30: tb.ql = !tb.ql; tbconf_save(&tb); relayout(a); redraw(a); break;
	case 34: tb.wmp = !tb.wmp; tbconf_save(&tb); mpris_refresh(); relayout(a); redraw(a); break;
	case 31: tb.lang = !tb.lang; tbconf_save(&tb); relayout(a); redraw(a); break;
	case 32: tb.lock = !tb.lock; tbconf_save(&tb); break;
	case 33: spawn_any("wayhorn-taskprops"); break;
	case 40: send_thumb("arrange cascade"); arrange_undo = 1; break;
	case 41: send_thumb("arrange stack"); arrange_undo = 2; break;
	case 42: send_thumb("arrange side"); arrange_undo = 3; break;
	case 43: send_thumb("arrange undo"); arrange_undo = 0; break;
	case 90:
		if (menu_ql >= 0 && menu_ql < n_ql && !tb.lock) {
			g_free(qls[menu_ql].name); g_free(qls[menu_ql].exec); g_free(qls[menu_ql].id);
			memmove(&qls[menu_ql], &qls[menu_ql + 1], sizeof(struct ql) * (n_ql - menu_ql - 1));
			n_ql--; ql_save(); relayout(a); redraw(a);
		}
		break;
	case 91: if (ok && ql_pin_app(t->app_id)) { ql_save(); relayout(a); redraw(a); } break;
	case 92: if (menu_ql >= 0 && menu_ql < n_ql) ql_run(a, menu_ql); break;
	case 60: case 61: case 64: {
		struct wmcfg wc = wmcfg_load();
		if (id == 60) wc.tiling = !wc.tiling; else if (id == 64) wc.numapps = !wc.numapps; else wc.follow = !wc.follow;
		wmcfg_save(&wc);
		send_thumb("wm reload");
		break;
	}
	case 71: case 72: case 73: case 74: case 75: case 76: case 77: case 78: case 79: {
		ws_send(id - 70);
		break;
	}
	case 62: send_thumb("scratch"); break;
	default: if (id >= 100 && id < 100 + MAX_QL) ql_run(a, id - 100); break;
	case 63: send_thumb("scratchsend"); break;
	}
	a->menu_task = NULL;
}

static void open_rc_menu(struct app *a, struct tmenu *root, double anchor_x) {
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, anchor_x, on_rc_activate, a);
}

static struct tmenu *rc_root(void) {
	struct tmenu *root = g_new0(struct tmenu, 1);
	root->enabled = root->visible = true;
	root->kids = g_ptr_array_new();
	return root;
}

/* right-click on a Quick Launch icon / the » chevron */
static bool open_jump_list(struct app *a, const char *app_id, struct task *t, int qi, double anchor);
static void open_ql_menu(struct app *a, int qi) {
	a->menu_task = NULL; menu_ql = qi;
	if (qls[qi].kind == QL_APP && open_jump_list(a, qls[qi].id, NULL, qi, QL_X + qi * QL_CELL + QL_CELL / 2.0)) return;
	struct tmenu *root = rc_root();
	g_ptr_array_add(root->kids, rc_item(92, "&Open", true, true));
	g_ptr_array_add(root->kids, bt_sep());
	g_ptr_array_add(root->kids, rc_item(90, "&Remove from Quick Launch", !tb.lock, false));
	open_rc_menu(a, root, QL_X + qi * QL_CELL + QL_CELL / 2.0);
}
static void open_ql_overflow(struct app *a) {
	a->menu_task = NULL; menu_ql = -1;
	struct tmenu *root = rc_root();
	for (int i = QL_VIS; i < n_ql; i++) {
		struct tmenu *k = rc_item(100 + i, qls[i].name ? qls[i].name : "?", true, false);
		if (qls[i].icon) k->icon = g_strdup(qls[i].icon);                  /* Vista lists the apps with their icons */
		g_ptr_array_add(root->kids, k);
	}
	menu_align_left_next();
	open_rc_menu(a, root, QL_X + QL_VIS * QL_CELL - 2);
}

/* Vista's window menu. Move and Size belong to the window's own frame, so they are shown but unavailable here. */
static void open_task_menu(struct app *a, struct task *t) {
	a->menu_task = t;
	if (open_jump_list(a, t->app_id, t, -1, t->x + t->w / 2.0)) return;
	struct tmenu *root = rc_root();
	bool restore = t->maximized || t->minimized;
	struct tmenu *items[6] = {
		rc_item(1, "&Restore", restore, restore && t->minimized),     /* a minimized window: Restore is the default action, as in Vista */
		rc_item(2, "&Move", false, false), rc_item(3, "&Size", false, false),
		rc_item(4, "Mi&nimize", !t->minimized, false), rc_item(5, "Ma&ximize", !t->maximized, false),
		rc_item(6, "&Close", true, !(restore && t->minimized)),
	};
	int glyphs[6] = { 1, 0, 0, 2, 3, 4 };
	for (int i = 0; i < 6; i++) {
		items[i]->glyph = glyphs[i];
		if (i == 5) {
			items[i]->shortcut = g_strdup("Alt+F4");
			g_ptr_array_add(root->kids, bt_sep());
			g_ptr_array_add(root->kids, rc_item(91, "Pin to &Quick Launch", !secondary && tb.ql && n_ql < MAX_QL && t->app_id && t->app_id[0], false));
			g_ptr_array_add(root->kids, bt_sep());
		}
		g_ptr_array_add(root->kids, items[i]);
	}
	open_rc_menu(a, root, t->x + t->w / 2.0);
}

/* clicking a group button lists its windows; picking one brings it forward */
static struct task *grp_members[32]; static int n_grp;
static void on_group_activate(int id, void *user) {
	struct app *a = user;
	if (id >= 0 && id < n_grp && task_alive(a, grp_members[id])) zwlr_foreign_toplevel_handle_v1_activate(grp_members[id]->handle, a->seat);
}
static void open_group_menu(struct app *a, struct task *head) {
	struct tmenu *root = rc_root(); struct task *t; n_grp = 0;
	wl_list_for_each(t, &a->tasks, link) if ((t == head || t->head == head) && task_shown(t) && n_grp < 32) {
		grp_members[n_grp] = t;
		char label[160]; snprintf(label, sizeof label, "%s", t->title && t->title[0] ? t->title : group_name(t));
		struct tmenu *it = bt_item(n_grp, label, 0, false); if (t->active && !t->minimized) it->bold = true;
		g_ptr_array_add(root->kids, it); n_grp++;
	}
	struct menu_ctx ctx = { a->compositor, a->shm, a->layer_shell, a->output, BAR_H };
	menu_open(&ctx, root, head->x + head->w / 2.0, on_group_activate, a);
}

static struct tmenu *rc_sub(const char *label) {
	struct tmenu *k = g_new0(struct tmenu, 1);
	k->label = g_strdup(label);
	k->enabled = k->visible = true;
	k->kids = g_ptr_array_new();
	return k;
}

static int open_window_count(struct app *a) {
	int n = 0;
	struct task *t;
	wl_list_for_each(t, &a->tasks, link) if (t->done && !t->minimized) n++;
	return n;
}

/* Vista's taskbar menu (verified against a real Vista): Toolbars, the window arrangements, Show the Desktop,
 * Task Manager, Lock the Taskbar, Properties. Toolbars that need an Explorer shell (Address, Links, ...) are listed
 * greyed out. */
static void open_bar_menu(struct app *a, bool clock) {
	a->menu_task = NULL;
	struct tmenu *root = rc_root();
	if (clock) {
		g_ptr_array_add(root->kids, rc_item(12, "Adjust Date/Time", true, false));
		g_ptr_array_add(root->kids, bt_sep());
	}
	struct tmenu *tbs = rc_sub("Toolbars");
	g_ptr_array_add(tbs->kids, rc_item(50, "Address", false, false));
	g_ptr_array_add(tbs->kids, bt_item(34, "Wayhorn Media Player", 1, tb.wmp));
	g_ptr_array_add(tbs->kids, rc_item(52, "Links", false, false));
	g_ptr_array_add(tbs->kids, rc_item(53, "Tablet PC Input Panel", false, false));
	g_ptr_array_add(tbs->kids, rc_item(54, "Desktop", false, false));
	g_ptr_array_add(tbs->kids, bt_item(30, "Quick Launch", 1, tb.ql));
	g_ptr_array_add(tbs->kids, bt_item(31, "Language bar", 1, tb.lang));
	g_ptr_array_add(tbs->kids, bt_sep());
	g_ptr_array_add(tbs->kids, rc_item(55, "New Toolbar...", false, false));
	g_ptr_array_add(root->kids, tbs);
	g_ptr_array_add(root->kids, bt_sep());
	bool any = open_window_count(a) > 0;
	g_ptr_array_add(root->kids, rc_item(40, "Cascade Windows", any, false));
	g_ptr_array_add(root->kids, rc_item(41, "Show Windows Stacked", any, false));
	g_ptr_array_add(root->kids, rc_item(42, "Show Windows Side by Side", any, false));
	g_ptr_array_add(root->kids, rc_item(10, a->desktop_shown ? "Show Open Windows" : "Show the Desktop", true, false));
	if (arrange_undo)
		g_ptr_array_add(root->kids, rc_item(43, arrange_undo == 1 ? "Undo Cascade" : arrange_undo == 2 ? "Undo Show Windows Stacked" : "Undo Show Windows Side by Side", true, false));
	g_ptr_array_add(root->kids, bt_sep());
	g_ptr_array_add(root->kids, rc_item(11, "Task Manager", true, false));
	g_ptr_array_add(root->kids, bt_sep());
	{ /* window-manager mode (tiling, focus follows mouse, workspaces): extra to Vista's menu, so a submenu */
		struct wmcfg wc = wmcfg_load();
		struct tmenu *wmm = rc_sub("Window Manager");
		g_ptr_array_add(wmm->kids, bt_item(60, "Tiling Mode", 1, wc.tiling));
		g_ptr_array_add(wmm->kids, bt_item(61, "Focus Follows Mouse", 1, wc.follow));
		g_ptr_array_add(wmm->kids, bt_item(64, "Win+1 to 9 Opens Programs", 1, wc.numapps));
		g_ptr_array_add(wmm->kids, bt_sep());
		g_ptr_array_add(wmm->kids, rc_item(62, "Show / Hide Scratchpad", true, false));
		g_ptr_array_add(wmm->kids, rc_item(63, "Move Window to Scratchpad", true, false));
		g_ptr_array_add(wmm->kids, bt_sep());
		struct tmenu *wsm = rc_sub("Workspace");
		for (int i = 1; i <= 9; i++) {
			char lab[24];
			snprintf(lab, sizeof lab, "Workspace %d%s", i, (ws_used & (1 << (i - 1))) ? "  \xe2\x80\xa2" : "");
			g_ptr_array_add(wsm->kids, bt_item(70 + i, lab, 2, i == ws_cur));
		}
		g_ptr_array_add(wmm->kids, wsm);
		g_ptr_array_add(root->kids, wmm);
		g_ptr_array_add(root->kids, bt_sep());
	}
	g_ptr_array_add(root->kids, bt_item(32, "Lock the Taskbar", 1, tb.lock));
	g_ptr_array_add(root->kids, rc_item(33, "Properties", true, false));
	open_rc_menu(a, root, a->px);
}

static void open_orb_menu(struct app *a) {
	a->menu_task = NULL;
	struct tmenu *root = rc_root();
	g_ptr_array_add(root->kids, rc_item(20, "Open", true, true));
	g_ptr_array_add(root->kids, rc_item(21, "Explore", true, false));
	g_ptr_array_add(root->kids, bt_sep());
	g_ptr_array_add(root->kids, rc_item(33, "Properties", true, false));
	open_rc_menu(a, root, a->px);
}

/* ---- jump lists: what Windows 7 has on a right click, as one of Vista's menus. Ids: 200 + n an item, 190 a new window,
 * 191 close every window of the button ---- */

static GPtrArray *jl_list; static char *jl_cur;

static bool open_jump_list(struct app *a, const char *app_id, struct task *t, int qi, double anchor) {
	const char *id = jl_id(app_id);
	if (!id) return false;                          /* a window of no known program keeps Vista's window menu */
	g_free(jl_cur); jl_cur = g_strdup(id);
	if (jl_list) g_ptr_array_unref(jl_list);
	jl_list = jl_items(id);
	struct tmenu *root = rc_root();
	static const char *const head[] = { "Pinned", "Recent", "Places", "Tasks" }; int kind = -1;
	for (guint i = 0; i < jl_list->len; i++) {
		struct jl_item *it = g_ptr_array_index(jl_list, i);
		if (it->kind != kind) { kind = it->kind; struct tmenu *h = rc_item(0, head[kind], false, false); h->heading = true; g_ptr_array_add(root->kids, h); }
		char **amp = g_strsplit(it->label, "&", -1), *lab = g_strjoinv("&&", amp); g_strfreev(amp);
		struct tmenu *k = rc_item(200 + (int)i, lab, true, false); g_free(lab);
		k->icon = g_strdup(it->icon); if (it->uri) k->pin = it->kind == JL_PINNED ? 2 : 1;
		g_ptr_array_add(root->kids, k);
	}
	if (jl_list->len) g_ptr_array_add(root->kids, bt_sep());
	char *nm = jl_name(id), **amp = g_strsplit(nm, "&", -1), *lab = g_strjoinv("&&", amp);
	struct tmenu *run = rc_item(190, lab, true, qi >= 0); run->icon = jl_icon(id);
	if (!run->icon || !ui_icon(run->icon, 16)) { g_free(run->icon); run->icon = g_strdup_printf("%s/icons/app.png", ui_assets_dir()); } g_ptr_array_add(root->kids, run);
	g_free(lab); g_strfreev(amp); g_free(nm);
	if (qi >= 0) g_ptr_array_add(root->kids, rc_item(90, "&Remove from Quick Launch", !tb.lock, false));
	else {
		bool there = false; for (int i = 0; i < n_ql; i++) if (same_program(qls[i].id, id)) there = true;
		if (!secondary && !there) g_ptr_array_add(root->kids, rc_item(91, "Pin to &Quick Launch", tb.ql && n_ql < MAX_QL, false));
	}
	if (t && t->gn > 1) {
		char b[60]; snprintf(b, sizeof b, "&Close %d Windows", t->gn);
		g_ptr_array_add(root->kids, bt_sep()); g_ptr_array_add(root->kids, rc_item(191, b, true, false));
	} else if (t) {
		struct tmenu *win = rc_sub("&Window");
		struct tmenu *items[5] = { rc_item(1, "&Restore", t->maximized || t->minimized, false), rc_item(2, "&Move", false, false), rc_item(3, "&Size", false, false),
			rc_item(4, "Mi&nimize", !t->minimized, false), rc_item(5, "Ma&ximize", !t->maximized, false) };
		int glyphs[5] = { 1, 0, 0, 2, 3 };
		for (int i = 0; i < 5; i++) { items[i]->glyph = glyphs[i]; g_ptr_array_add(win->kids, items[i]); }
		g_ptr_array_add(root->kids, win); g_ptr_array_add(root->kids, bt_sep());
		struct tmenu *cl = rc_item(6, "&Close", true, true); cl->glyph = 4; cl->shortcut = g_strdup("Alt+F4"); g_ptr_array_add(root->kids, cl);
	}
	open_rc_menu(a, root, anchor);
	return true;
}
static bool jump_activate(struct app *a, int id) {
	int n = (id & ~MENU_PIN) - 200;
	if (!jl_cur) return false;
	if (id == 190) { jl_launch(jl_cur); return true; }
	if (id == 191) {
		struct task *t = a->menu_task, *m;
		if (t && task_alive(a, t)) wl_list_for_each(m, &a->tasks, link) if ((m == t || m->head == t) && task_shown(m)) zwlr_foreign_toplevel_handle_v1_close(m->handle);
		return true;
	}
	if (n < 0 || !jl_list || n >= (int)jl_list->len) return false;
	struct jl_item *it = g_ptr_array_index(jl_list, n);
	if (id & MENU_PIN) jl_pin(jl_cur, it->uri, it->kind != JL_PINNED); else jl_run(jl_cur, it);
	return true;
}

/* ---- Win+1 ... 9 (the compositor sends "num N"): the Quick Launch programs, then the other running ones ---- */

static void win_number(struct app *a, int n) {
	const char *key = NULL; int qi = -1; struct task *t, *u;
	for (int i = 0; i < nql() && !key; i++) if (qls[i].kind == QL_APP && --n == 0) { key = qls[i].id; qi = i; }
	if (!key) wl_list_for_each(t, &a->tasks, link) {
		if (!t->done || !t->app_id) continue;
		bool seen = false;
		for (int i = 0; i < nql(); i++) if (qls[i].kind == QL_APP && same_program(qls[i].id, t->app_id)) seen = true;
		wl_list_for_each(u, &a->tasks, link) { if (u == t) break; if (u->done && same_program(u->app_id, t->app_id)) { seen = true; break; } }
		if (!seen && --n == 0) { key = t->app_id; break; }
	}
	if (!key) return;
	struct task *first = NULL, *next = NULL, *act = NULL; int count = 0;
	wl_list_for_each(t, &a->tasks, link) if (t->done && same_program(t->app_id, key)) {
		count++; if (!first) first = t;
		if (act && !next) next = t;
		if (t->active && !t->minimized) act = t;
	}
	if (!count) { ql_run(a, qi); return; }
	if (act && count == 1) { zwlr_foreign_toplevel_handle_v1_set_minimized(act->handle); return; }
	zwlr_foreign_toplevel_handle_v1_activate((next ? next : first)->handle, a->seat);
}
static gboolean tb_msg(int fd, GIOCondition c, gpointer user) {
	(void)c; char b[64]; ssize_t n = recv(fd, b, sizeof b - 1, MSG_DONTWAIT); int k;
	if (n > 0) { b[n] = 0; if (sscanf(b, "num %d", &k) == 1 && k >= 1 && k <= 9) win_number(user, k); }
	return G_SOURCE_CONTINUE;
}
static void tb_listen(struct app *a) {
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0); if (fd < 0) return;
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY"); struct sockaddr_un addr = { .sun_family = AF_UNIX };
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-taskbar.%s.sock", rt ? rt : "/tmp", disp ? disp : "0"); unlink(addr.sun_path);
	if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) { close(fd); return; }
	g_unix_fd_add(fd, G_IO_IN, tb_msg, a);
}

static void prog_free(gpointer d) { struct prog *p = d; if (p->watch) g_bus_unwatch_name(p->watch); g_free(p->sender); g_free(p->app); g_free(p->title); g_free(p); }
static void prog_gone(GDBusConnection *c, const char *name, gpointer user) {     /* the program ended: so did its progress */
	(void)c; bool any = false;
	for (guint i = progs->len; i-- > 0;) { struct prog *p = g_ptr_array_index(progs, i); if (!strcmp(p->sender, name)) { any = true; g_ptr_array_remove_index(progs, i); } }
	if (any) request_redraw(user);
}
static void prog_update(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *sig, GVariant *v, gpointer user) {
	(void)path; (void)iface; (void)sig;
	if (!sender || !g_variant_is_of_type(v, G_VARIANT_TYPE("(sa{sv})"))) return;
	const char *uri; GVariant *d; g_variant_get(v, "(&s@a{sv})", &uri, &d);
	const char *app = g_str_has_prefix(uri, "application://") ? uri + 14 : uri; struct prog *p = NULL;
	char *base = g_strdup(app); if (g_str_has_suffix(base, ".desktop")) base[strlen(base) - 8] = 0;
	for (guint i = 0; i < progs->len; i++) { struct prog *x = g_ptr_array_index(progs, i); if (!strcmp(x->sender, sender) && !strcmp(x->app, base)) p = x; }
	if (!p && progs->len < 64) {
		p = g_new0(struct prog, 1); p->sender = g_strdup(sender); p->app = g_strdup(base); g_ptr_array_add(progs, p);
		p->watch = g_bus_watch_name_on_connection(c, sender, G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, prog_gone, user, NULL);
	}
	if (p) {
		gboolean b; const char *t;
		g_variant_lookup(d, "progress", "d", &p->f); if (!(p->f >= 0)) p->f = 0; if (p->f > 1) p->f = 1;
		if (g_variant_lookup(d, "progress-visible", "b", &b)) p->visible = b;
		if (g_variant_lookup(d, "wayhorn-title", "&s", &t)) { g_free(p->title); p->title = g_strdup(t); }
		request_redraw(user);
	}
	g_free(base); g_variant_unref(d);
}
static void prog_init(struct app *a) {
	progs = g_ptr_array_new_with_free_func(prog_free);
	GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!c) return;
	g_dbus_connection_signal_subscribe(c, NULL, "com.canonical.Unity.LauncherEntry", "Update", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, prog_update, a, NULL);
}

static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)p; (void)t;
	struct app *a = d; a->px = wl_fixed_to_double(x); a->py = wl_fixed_to_double(y);
	if (menu_is_open() && a->ptr_surface == menu_surface()) { menu_pointer_motion(a->px, a->py); return; }
	if (ql_press >= 0) {                                                      /* dragging a Quick Launch icon */
		if (!ql_dragging && !tb.lock && fabs(a->px - ql_press_x) > 6) { ql_dragging = true; tip_cancel(a); }
		if (ql_dragging) {
			ql_drag_x = a->px;
			int t = (int)floor((a->px - QL_X) / QL_CELL); ql_target = t < 0 ? 0 : t >= qvis() ? qvis() - 1 : t;
			request_redraw(a);
		}
		return;
	}
	tip_update(a);
	{ /* the Windows Media Player toolbar: its hover state, and the Now Playing flyout while the pointer is on it */
		int wh = wmp_at(a, a->px, a->py);
		if (a->wmp_down == UI_WMP_SLIDER) {                /* dragging the volume thumb */
			int v = ui_wmp_volume_at(a->px - a->wmp_x);
			if (v != tray_sys_state()->volume) { tray_volume_set(v); request_redraw(a); }
		}
		if (wh == -1 && a->wmp_vol_open && a->wmp_down != UI_WMP_SLIDER) { a->wmp_vol_open = false; request_redraw(a); }   /* the pointer left the toolbar */
		if (wh != a->wmp_hover) {
			a->wmp_hover = wh;
			wmp_flyout(a, wh != -1);
			request_redraw(a);
		}
	}
	bool hov = over_orb(a);
	struct task *ht = hov ? NULL : task_at(a, a->px, a->py);
	int hc = hov ? -1 : cell_at(a, a->px, a->py);
	int hq = hov ? -1 : ql_at(a, a->px, a->py);
	if (hq < 0 && !hov && ql_chev_at(a->px, a->py)) hq = -2;
	/* the glow follows the pointer, so redraw on any motion over a task */
	if (hov != a->orb_hover || ht != a->hover_task || ht || hc != a->hover_cell || hq != a->hover_ql) {
		a->hover_ql = hq;
		a->orb_hover = hov;
		a->hover_task = ht;
		a->hover_cell = hc;
		request_redraw(a);
	}
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t,
		uint32_t button, uint32_t state) {
	(void)p; (void)serial; (void)t;
	struct app *a = d;
	if (menu_is_open() && a->ptr_surface == menu_surface()) {
		if (button == BTN_LEFT || button == BTN_RIGHT)
			menu_pointer_button(state == WL_POINTER_BUTTON_STATE_PRESSED);
		return;
	}
	tip_cancel(a);
	{ /* the Windows Media Player toolbar */
		int wi = wmp_at(a, a->px, a->py);
		if (a->wmp_down == UI_WMP_SLIDER && button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { a->wmp_down = -1; redraw(a); return; }
		if (wi != -1) {
			if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_RELEASED) { open_player_menu(a, a->wmp_x + WMP_W / 2.0); return; }
			if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED) {
				a->wmp_down = wi;
				if (wi == UI_WMP_SLIDER) tray_volume_set(ui_wmp_volume_at(a->px - a->wmp_x));
				redraw(a);
				return;
			}
			if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) {
				int pressed = a->wmp_down; a->wmp_down = -1;
				if (pressed == wi) switch (wi) {
				case UI_WMP_STOP: mpris_call("Stop"); break;
				case UI_WMP_PREV: mpris_call("Previous"); break;
				case UI_WMP_PLAY: mpris_call("PlayPause"); break;
				case UI_WMP_NEXT: mpris_call("Next"); break;
				case UI_WMP_MUTE: tray_volume_toggle_mute(); break;
				case UI_WMP_VOLUME: a->wmp_vol_open = !a->wmp_vol_open; break;      /* the arrow: the volume slider */
				case UI_WMP_SWITCH:                /* the upper small button: the next player (with only one, the player's window) */
					if (n_pls > 1) wmp_switch(a, 1); else wmp_activate_player(a);
					break;
				case UI_WMP_ICON: case UI_WMP_RESTORE: wmp_activate_player(a); break;   /* the player's icon and the restore button */
				default: break;
				}
				mpris_refresh();               /* show the new state at once */
				redraw(a);
			}
			return;
		}
	}
	int ci = cell_at(a, a->px, a->py);
	if (ci >= 0 && state == WL_POINTER_BUTTON_STATE_RELEASED) {
		struct tray_cell *c = &a->cells[ci];
		int gx = (int)(c->x + TRAY_CELL / 2), gy = 0;
		if (c->kind == C_SNI) {
			bool want_menu = button == BTN_RIGHT || (button == BTN_LEFT && c->it->is_menu);
			if (want_menu && c->it->menu) open_item_menu(a, c->it, c->x + TRAY_CELL / 2.0, gx, gy);
			else if (button == BTN_LEFT) tray_item_activate(c->it, gx, gy);
			else if (button == BTN_RIGHT) tray_item_context(c->it, gx, gy);
			else if (button == BTN_MIDDLE) tray_item_secondary(c->it, gx, gy);
		} else if (c->kind == C_MORE) {
			if (button == BTN_LEFT) { a->tray_open = !a->tray_open; relayout(a); redraw(a); }
			else if (button == BTN_RIGHT) open_hidden_menu(a, c->x + TRAY_CELL / 2.0);
		} else if (c->kind == C_WS) {
			if (button == BTN_LEFT) ws_send(ws_cur % 9 + 1);
		} else if (c->kind == C_LANG) {
			if (button == BTN_LEFT || button == BTN_RIGHT) send_thumb("layout next");
		} else if (c->kind == C_BT) {
			if (button == BTN_LEFT || button == BTN_RIGHT) open_bt_menu(a, c->x + TRAY_CELL / 2.0);
		} else if (c->kind == C_SAFE) {
			if (button == BTN_LEFT) open_sr_menu(a, c->x + TRAY_CELL / 2.0);
			else if (button == BTN_RIGHT) open_sr_dialog_menu(a, c->x + TRAY_CELL / 2.0);
		} else if (c->kind == C_BURN) {
			if (button == BTN_LEFT && burn_dev[0]) { char arg[32]; snprintf(arg, sizeof arg, "burn:%s", burn_dev); spawn_sibling(NULL, "wayhorn-explorer", arg); }
		} else if (c->kind == C_BAT) {
			char anchor[32]; snprintf(anchor, sizeof anchor, "%d", gx);
			if (button == BTN_LEFT) spawn_sibling(NULL, "wayhorn-battery", anchor);
			else if (button == BTN_RIGHT) open_bat_menu(a, c->x + TRAY_CELL / 2.0);
		} else if (c->kind == C_VOL) {
			char anchor[32];
			snprintf(anchor, sizeof anchor, "%d", gx);
			if (button == BTN_LEFT) spawn_sibling(getenv("WAYHORN_VOLUME_CMD"), "wayhorn-volume", anchor);
			else if (button == BTN_RIGHT) spawn_any("pavucontrol || pwvucontrol || helvum");
			else if (button == BTN_MIDDLE) tray_volume_toggle_mute();
		} else {
			char anchor[32];
			snprintf(anchor, sizeof anchor, "%d", gx);
			if (button == BTN_LEFT) spawn_sibling(getenv("WAYHORN_NETWORK_CMD"), "wayhorn-network", anchor);
			else if (button == BTN_RIGHT) spawn_any("nm-connection-editor || kcmshell6 kcm_networkmanagement");
		}
		return;
	}
	if (ci >= 0) return;
	int qi = ql_at(a, a->px, a->py);
	if (!secondary && qi < 0 && ql_chev_at(a->px, a->py)) {
		if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) open_ql_overflow(a);
		return;
	}
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED && qi >= 0 && !secondary) { ql_press = qi; ql_press_x = a->px; ql_dragging = false; return; }
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED && ql_press >= 0) {
		int from = ql_press, to = ql_target;
		bool drag = ql_dragging;
		ql_press = ql_target = -1; ql_dragging = false;
		if (drag) {
			if (!tb.lock) { ql_move(from, to); ql_save(); relayout(a); }      /* Lock the taskbar keeps the icons where they are */
			redraw(a);
			return;
		}
		qi = from;
		if (qls[qi].kind == QL_DESKTOP) show_desktop(a);
		else if (qls[qi].kind == QL_SWITCH) trigger_switcher();
		else if (qls[qi].exec) spawn_any(qls[qi].exec);
		return;
	}
	if (qi >= 0) {
		if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) {
			if (qls[qi].kind == QL_DESKTOP) show_desktop(a);
			else if (qls[qi].kind == QL_SWITCH) trigger_switcher();
			else if (qls[qi].exec) spawn_any(qls[qi].exec);
		} else if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_RELEASED) open_ql_menu(a, qi);
		return;
	}
	if (over_clock(a)) {
		if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED)
			if (!secondary) spawn_sibling(getenv("WAYHORN_CLOCK_CMD"), "wayhorn-clock", NULL);
		if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_RELEASED) open_bar_menu(a, true);
		return;
	}
	struct task *tk = task_at(a, a->px, a->py);
	if (button == BTN_MIDDLE && state == WL_POINTER_BUTTON_STATE_PRESSED && tk) {
		zwlr_foreign_toplevel_handle_v1_close(tk->handle);
		return;
	}
	if (button == BTN_RIGHT) {
		if (state != WL_POINTER_BUTTON_STATE_RELEASED || a->py < SURF_H - BAR_H) return;
		if (tk) open_task_menu(a, tk);
		else if (over_orb(a)) open_orb_menu(a);
		else open_bar_menu(a, false);
		return;
	}
	if (button != BTN_LEFT) return;
	if (tk) {
		if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
			a->press_task = tk; redraw(a);
		} else if (a->press_task) {
			struct task *pt = a->press_task;
			a->press_task = NULL;
			if (pt == tk) {
				/* Vista: clicking the active window's button minimizes it */
				if (pt->gn > 1) open_group_menu(a, pt);
				else if (pt->active && !pt->minimized)
					zwlr_foreign_toplevel_handle_v1_set_minimized(pt->handle);
				else
					zwlr_foreign_toplevel_handle_v1_activate(pt->handle, a->seat);
			}
			redraw(a);
		}
		return;
	}
	if (state == WL_POINTER_BUTTON_STATE_RELEASED && a->press_task) {
		a->press_task = NULL; redraw(a);
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED && over_orb(a)) {
		a->orb_down = true; redraw(a);
	} else if (state == WL_POINTER_BUTTON_STATE_RELEASED && a->orb_down) {
		a->orb_down = false; redraw(a);
		if (over_orb(a)) {
			spawn_sibling(getenv("WAYHORN_START_CMD"), "wayhorn-startmenu", NULL);
		}
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)p; (void)t;
	struct app *a = d;
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && wmp_at(a, a->px, a->py) != -1) { wmp_switch(a, wl_fixed_to_double(v) > 0 ? 1 : -1); return; }       /* the wheel over the toolbar: another player */
	int ci = cell_at(a, a->px, a->py);
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && ci >= 0 && a->cells[ci].kind == C_VOL)
		tray_volume_step(wl_fixed_to_double(v) > 0 ? -5 : 5);
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }

static const struct wl_pointer_listener pointer_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
	.button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
	.axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop,
	.axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	struct app *a = d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !a->pointer) {
		a->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(a->pointer, &pointer_listener, a);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

/* ---------- layer surface + registry ---------- */

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t w, uint32_t h) {
	(void)h;
	struct app *a = d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	if (a->configured && (int)w == a->width) { /* the compositor re-sends configures after any layer change */
		wl_surface_commit(a->surface);
		return;
	}
	a->width = w;
	a->configured = true;
	/* only the bar and the orb take input; the transparent overhang above the
	 * bar must let clicks through to windows underneath */
	set_input_region(a);
	relayout(a);
	redraw(a);
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	((struct app *)d)->running = false;
}
static const struct zwlr_layer_surface_v1_listener ls_listener = {
	.configure = ls_configure, .closed = ls_closed,
};

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	struct app *a = d;
	if (!strcmp(iface, wl_compositor_interface.name))
		a->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		a->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		a->seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(a->seat, &seat_listener, a);
	} else if (!strcmp(iface, wl_output_interface.name))
		ui_output_bind(r, name, ver);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		a->layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 2);
	else if (!strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
		a->toplevel_mgr = wl_registry_bind(r, name,
			&zwlr_foreign_toplevel_manager_v1_interface, ver < 3 ? ver : 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(a->toplevel_mgr, &mgr_listener, a);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static gboolean do_idle_redraw(gpointer d) {
	struct app *a = d;
	a->idle_redraw = 0;
	relayout(a);
	redraw(a);
	return G_SOURCE_REMOVE;
}

static gboolean wayland_ready(gint fd, GIOCondition cond, gpointer d) {
	(void)fd;
	struct app *a = d;
	if (cond & (G_IO_ERR | G_IO_HUP)) { g_main_loop_quit(a->loop); return G_SOURCE_REMOVE; }
	if (!wl_loop_prepare(a->display)) { g_main_loop_quit(a->loop); return G_SOURCE_REMOVE; }
	wl_display_flush(a->display);
	if (wl_display_read_events(a->display) < 0) { g_main_loop_quit(a->loop); return G_SOURCE_REMOVE; }
	if (wl_display_dispatch_pending(a->display) < 0) { g_main_loop_quit(a->loop); return G_SOURCE_REMOVE; }
	wl_display_flush(a->display);
	if (!a->running) { g_main_loop_quit(a->loop); return G_SOURCE_REMOVE; }
	return G_SOURCE_CONTINUE;
}

/* the glass colour chosen in Window Color and Appearance tints the bar too */
static bool tint_reload(void) {
	const char *home = getenv("HOME");
	char p[600], line[128];
	struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", home ? home : ".");
	long long m = stat(p, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
	if (m == tint_seen) return false;
	tint_seen = m;
	tint_on = false;
	bar_op = 1.0;
	FILE *f = m ? fopen(p, "r") : NULL;
	if (!f) return true;
	double h = 0.585, s = 0.44, v = 0.89;
	while (fgets(line, sizeof line, f)) { double x; if (sscanf(line, "hue=%lf", &x) == 1) h = x; else if (sscanf(line, "sat=%lf", &x) == 1) s = x; else if (sscanf(line, "bri=%lf", &x) == 1) v = x; else if (sscanf(line, "taskbar=%lf", &x) == 1) bar_op = x < 0.05 ? 0.05 : x > 1 ? 1 : x; }
	fclose(f);
	double hh = (h - floor(h)) * 6, ff = hh - (int)hh, pp = v * (1 - s), qq = v * (1 - s * ff), tt = v * (1 - s * (1 - ff));
	double r = v, g = v, b = v;
	switch ((int)hh % 6) { case 0: r = v; g = tt; b = pp; break; case 1: r = qq; g = v; b = pp; break; case 2: r = pp; g = v; b = tt; break;
	case 3: r = pp; g = qq; b = v; break; case 4: r = tt; g = pp; b = v; break; default: r = v; g = pp; b = qq; }
	tint_r = r; tint_g = g; tint_b = b; tint_on = true;
	return true;
}

/* Safely Remove Hardware follows GIO's drive events (no polling): the icon comes and goes as the drive does */
static void on_sr_drives(GVolumeMonitor *m, GDrive *d, gpointer u) {
	(void)m; (void)d; struct app *a = u;
	if (sr_check() && a->configured) { relayout(a); redraw(a); }
}
static void sr_watch(struct app *a) {
	if (!sr_mon) sr_mon = g_volume_monitor_get();
	static const char *sig[] = { "drive-connected", "drive-disconnected", "drive-changed", NULL };
	for (int i = 0; sig[i]; i++) g_signal_connect(sr_mon, sig[i], G_CALLBACK(on_sr_drives), a);
	sr_check();
}

static gboolean clock_tick(gpointer d) {
	struct app *a = d;
	if (tint_reload()) redraw(a);
	{ bool nc = vs_start_on && vs_label < 2 && !secondary && sidebar_running();   /* the Sidebar came or went */
	  if (nc != lh_noclock) { lh_noclock = nc; relayout_cb(a); redraw(a); } }
	{ /* a new orb texture or size was chosen in Taskbar and Start Menu Properties */
		char tp[700], sp[700];
		orb_paths(tp, sizeof tp, sp, sizeof sp);
		static int st_seen = -1; int st = crystal_on() ? 2 : !cls && ui_vstyle_part("taskbar/startbutton", NULL, NULL) ? 1 : 0;   /* the Start button the style asks for */
		if (!st) { char op[1200]; if (strstr(ui_asset("orb.png", op, sizeof op), "/assets/orb.png")) st = 3; }
		if ((file_stamp(tp) ^ (file_stamp(sp) << 1)) != orb_seen || st != st_seen) { st_seen = st; load_assets(); if (a->configured) { relayout(a); set_input_region(a); } redraw(a); }
	}
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	if (tb.wmp || mp.present) { /* the Windows Media Player toolbar follows the player */
		if (mpris_refresh()) { if (a->configured) { relayout(a); redraw(a); } wmp_flyout(a, a->wmp_hover != -1); }
	}
	if (tm.tm_min != a->last_minute) { if (a->configured) relayout(a); redraw(a); }   /* the clock may change width (9:59 to 10:00) */
	if (!secondary && now % 2 == 0 && burn_check() && a->configured) { relayout(a); redraw(a); }
	if (!secondary) tray_publish();
	if (!secondary && a->configured) { static int seen = -1; int h = tray_n_hidden(); if (h != seen) { seen = h; relayout(a); redraw(a); } }   /* an icon went inactive: under the arrow */
	return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv) {
	secondary = argc > 1 && !strcmp(argv[1], "--secondary");
	tbconf_load(&tb); tray_set_hide_inactive(tb.hideinactive);
	tint_reload();
	if (secondary) { /* ~/.config/wayhorn/taskbar: secondary=all (default) or secondary=local */
		const char *home = getenv("HOME");
		char path[512], line[128];
		snprintf(path, sizeof path, "%s/.config/wayhorn/taskbar", home ? home : ".");
		FILE *f = fopen(path, "r");
		if (f) {
			while (fgets(line, sizeof line, f)) if (!strncmp(line, "secondary=local", 15)) local_only = true;
			fclose(f);
		}
	}
	signal(SIGCHLD, SIG_DFL); /* inherited SIG_IGN would break g_subprocess/g_spawn */
	struct app app = { .running = true, .last_minute = -1 };
	wl_list_init(&app.tasks);
	app.hover_cell = -1;
	app.wmp_hover = -1;
	app.wmp_down = -1;
	app.hover_ql = -1;
	app.tip_task_idx = -1;
	if (!secondary) load_quicklaunch();
	load_assets();
	ui_init();
	have_tasks_svg = svg_open(&tasks_svg, "tasks.svg");
	have_ctl_svg = svg_open(&ctl_svg, "volume/control.svg");
	app.display = wl_display_connect(NULL);
	if (!app.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	menu_init(app.display);
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &reg_listener, &app);
	wl_display_roundtrip(app.display);
	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "compositor lacks wl_compositor/wl_shm/wlr-layer-shell\n");
		return 1;
	}

	app.output = ui_output_pick(app.display, !secondary); /* a secondary bar sits on the output $WAYHORN_OUTPUT names */
	app.surface = wl_compositor_create_surface(app.compositor);
	app.layer_surface = zwlr_layer_shell_v1_get_layer_surface(app.layer_shell,
		app.surface, app.output, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "wayhorn-taskbar");
	zwlr_layer_surface_v1_set_size(app.layer_surface, 0, SURF_H);
	zwlr_layer_surface_v1_set_anchor(app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
	zwlr_layer_surface_v1_set_exclusive_zone(app.layer_surface, BAR_H);
	zwlr_layer_surface_v1_add_listener(app.layer_surface, &ls_listener, &app);
	apply_mode(&app);
	if (tb.autohide && !secondary) bar_hidden = true;
	wl_surface_commit(app.surface);

	if (!secondary) { /* the tray (status notifier host, volume, network, Bluetooth, layout) exists once, on the primary bar */
	tray_init(on_tray_changed, &app);
	bt_init(on_tray_changed, &app);
	lang_load();
	ws_load();
	{ /* watch the runtime directory: the compositor replaces the file by renaming it */
		const char *rt = getenv("XDG_RUNTIME_DIR");
		GFile *dir = g_file_new_for_path(rt ? rt : "/tmp");
		GFileMonitor *mon = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, NULL, NULL);
		if (mon) g_signal_connect(mon, "changed", G_CALLBACK(lang_changed), &app);
		g_object_unref(dir);
	}
	}

	{ /* the Properties dialog edits the settings file: pick the changes up at once */
		char cp[600];
		tbconf_path(cp, sizeof cp);
		char *slash = strrchr(cp, '/');
		*slash = 0;
		g_mkdir_with_parents(cp, 0755);
		GFile *dir = g_file_new_for_path(cp);
		GFileMonitor *mon = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, NULL, NULL);
		if (mon) g_signal_connect(mon, "changed", G_CALLBACK(conf_changed), &app);
		g_object_unref(dir);
	}

	/* GLib main loop: Wayland fd + 1s clock tick (+ D-Bus for the tray) */
	wl_display_flush(app.display); /* push the initial commit before sleeping */
	app.loop = g_main_loop_new(NULL, FALSE);
	g_unix_fd_add(wl_display_get_fd(app.display), G_IO_IN | G_IO_ERR | G_IO_HUP, wayland_ready, &app);
	g_timeout_add_seconds(1, clock_tick, &app);
	if (!secondary) { sr_watch(&app); tb_listen(&app); }
	prog_init(&app);
	g_main_loop_run(app.loop);
	return 0;
}
