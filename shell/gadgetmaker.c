/* wayhorn-gadgetmaker: make a Sidebar gadget without writing one. The gadget's details (name, description, author, height,
 * how often it updates, its background) on the left with its elements, the chosen element's settings in the middle, a
 * live preview on the right drawn by the Sidebar's own code (shell/gplugdraw.c). Elements are the add-on gadget format's
 * (shell/gplugin.c): a text, which may hold commands ("$(date +%H:%M)"), a bar whose value a command prints (0 to 1, or
 * a percentage), a picture, a box. Save writes ~/.local/share/wayhorn/gadgets/<id>/: gadget.ini, gadget.sh (the script
 * that prints the picture), the pictures and design.txt, which this program opens again (Open, or its folder as the
 * argument). The Sidebar's gadget gallery lists it from then on.
 *     wayhorn-gadgetmaker [gadget folder] */
#define _GNU_SOURCE
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include "keyrep.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "gplugdraw.h"
#include "xdg-shell-client-protocol.h"

#define W 780
#define H 560

static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm;
	struct wl_surface *surface; struct xdg_surface *xsurf; struct xdg_toplevel *top;
	bool configured, running, dirty;
} G;

/* ---------- the gadget being made ---------- */

enum { E_TEXT, E_BAR, E_IMAGE, E_BOX };
static const char *kind_name[4] = { "Text", "Bar", "Picture", "Box" };
struct elem { int kind; char text[256], cmd[256], file[512], x[8], y[8], w[8], h[8], size[8], color[16], radius[8]; bool bold; int align; };
#define MAX_E 24
static struct { char name[64], desc[160], author[64], height[8], refresh[8]; int panel; struct elem e[MAX_E]; int n; } D;
static int sel = -1;                                  /* the element shown in the middle */
static char folder[1024];                             /* where it was opened from or saved to ("" new) */
static char status[300];

static void defaults(void) {
	memset(&D, 0, sizeof D);
	snprintf(D.name, sizeof D.name, "My Gadget"); snprintf(D.height, sizeof D.height, "80"); snprintf(D.refresh, sizeof D.refresh, "5");
	snprintf(D.author, sizeof D.author, "%s", g_get_real_name() && strcmp(g_get_real_name(), "Unknown") ? g_get_real_name() : g_get_user_name());
	D.panel = 0;
}
static void add_elem(int kind) {
	if (D.n >= MAX_E) return;
	struct elem *e = &D.e[D.n]; memset(e, 0, sizeof *e); e->kind = kind;
	int y = 8; for (int i = 0; i < D.n; i++) { int b = atoi(D.e[i].y) + (D.e[i].kind == E_TEXT ? atoi(D.e[i].size) * 2 : atoi(D.e[i].h)) + 6; if (b > y) y = b; }
	int eh = kind == E_TEXT ? 20 : kind == E_BAR ? 8 : kind == E_IMAGE ? 32 : 20;   /* below the others; at the bottom when they fill it */
	if (y + eh > atoi(D.height) - 4) { y = atoi(D.height) - eh - 8; if (y < 4) y = 4; }
	snprintf(e->x, sizeof e->x, "8"); snprintf(e->y, sizeof e->y, "%d", y); snprintf(e->w, sizeof e->w, "114");
	switch (kind) {
	case E_TEXT: snprintf(e->text, sizeof e->text, D.n ? "$(date +%%H:%%M)" : "%s", D.name); snprintf(e->size, sizeof e->size, D.n ? "16" : "10"); snprintf(e->color, sizeof e->color, "#ffffff"); e->bold = true; e->align = D.n ? 1 : 0; break;
	case E_BAR: snprintf(e->cmd, sizeof e->cmd, "free | awk '/Mem:/{print $3/$2}'"); snprintf(e->h, sizeof e->h, "8"); snprintf(e->color, sizeof e->color, "#59d94a"); break;
	case E_IMAGE: snprintf(e->w, sizeof e->w, "32"); snprintf(e->h, sizeof e->h, "32"); break;
	case E_BOX: snprintf(e->h, sizeof e->h, "20"); snprintf(e->color, sizeof e->color, "#ffffff30"); snprintf(e->radius, sizeof e->radius, "4"); break;
	}
	sel = D.n++;
}

/* the script: one printf per element, the text's $(...) run by the shell */
static gchar *sq(const char *s) { return g_shell_quote(s); }
static GString *script(void) {
	GString *o = g_string_new("#!/bin/sh\n# made with Wayhorn's Gadget Maker (wayhorn-gadgetmaker): it prints the gadget's picture, one element a line\n# (see shell/gplugin.c for the format). Opened again by the Gadget Maker from design.txt, not from here.\n");
	for (int i = 0; i < D.n; i++) {
		struct elem *e = &D.e[i];
		switch (e->kind) {
		case E_TEXT: {
			GString *t = g_string_new(NULL);               /* inside double quotes: $(...) and $VAR work, the rest is literal */
			for (const char *c = e->text; *c; c++) { if (*c == '"' || *c == '\\' || *c == '`') g_string_append_c(t, '\\'); g_string_append_c(t, *c); }
			g_string_append_printf(o, "printf 'text|%d|%d|%d|%c|%d|%d|%s|%%s\\n' \"%s\"\n", atoi(e->x), atoi(e->y), atoi(e->w), "lcr"[e->align % 3],
				atoi(e->size) ? atoi(e->size) : 9, e->bold, e->color[0] ? e->color : "#ffffff", t->str);
			g_string_free(t, TRUE); break; }
		case E_BAR:
			g_string_append_printf(o, "v=$( %s )\nprintf 'bar|%d|%d|%d|%d|%%s|%s\\n' \"$(awk -v v=\"$v\" 'BEGIN{v+=0; if (v > 1) v /= 100; printf \"%%.3f\", v}')\"\n",
				e->cmd[0] ? e->cmd : "echo 0", atoi(e->x), atoi(e->y), atoi(e->w), atoi(e->h) ? atoi(e->h) : 8, e->color[0] ? e->color : "#59d94a");
			break;
		case E_IMAGE: if (e->file[0]) { gchar *b = g_path_get_basename(e->file); g_string_append_printf(o, "echo 'image|%d|%d|%d|%d|%s'\n", atoi(e->x), atoi(e->y), atoi(e->w), atoi(e->h), b); g_free(b); } break;
		case E_BOX: g_string_append_printf(o, "echo 'rect|%d|%d|%d|%d|%s|%d'\n", atoi(e->x), atoi(e->y), atoi(e->w), atoi(e->h), e->color[0] ? e->color : "#ffffff30", atoi(e->radius)); break;
		}
	}
	return o;
}
static void write_design(const char *dir) {
	char p[1200]; snprintf(p, sizeof p, "%s/design.txt", dir);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "# Wayhorn Gadget Maker\nname=%s\ndescription=%s\nauthor=%s\nheight=%s\nrefresh=%s\npanel=%d\n", D.name, D.desc, D.author, D.height, D.refresh, D.panel);
	for (int i = 0; i < D.n; i++) {
		struct elem *e = &D.e[i]; gchar *b = e->file[0] ? g_path_get_basename(e->file) : g_strdup("");
		fprintf(f, "[element]\nkind=%d\ntext=%s\ncmd=%s\nfile=%s\nx=%s\ny=%s\nw=%s\nh=%s\nsize=%s\ncolor=%s\nradius=%s\nbold=%d\nalign=%d\n",
			e->kind, e->text, e->cmd, b, e->x, e->y, e->w, e->h, e->size, e->color, e->radius, e->bold, e->align);
		g_free(b);
	}
	fclose(f);
}
static bool read_design(const char *dir) {
	char p[1200]; snprintf(p, sizeof p, "%s/design.txt", dir);
	FILE *f = fopen(p, "r"); if (!f) return false;
	defaults(); D.name[0] = 0; char line[600]; struct elem *e = NULL;
	#define S(field) snprintf(field, sizeof field, "%s", v)
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strcmp(line, "[element]")) { if (D.n < MAX_E) { e = &D.e[D.n++]; memset(e, 0, sizeof *e); } continue; }
		char *v = strchr(line, '='); if (!v || line[0] == '#') continue; *v++ = 0;
		if (!e) {
			if (!strcmp(line, "name")) S(D.name); else if (!strcmp(line, "description")) S(D.desc); else if (!strcmp(line, "author")) S(D.author);
			else if (!strcmp(line, "height")) S(D.height); else if (!strcmp(line, "refresh")) S(D.refresh); else if (!strcmp(line, "panel")) D.panel = atoi(v);
		} else {
			if (!strcmp(line, "kind")) e->kind = atoi(v) & 3; else if (!strcmp(line, "text")) S(e->text); else if (!strcmp(line, "cmd")) S(e->cmd);
			else if (!strcmp(line, "file")) { if (v[0]) snprintf(e->file, sizeof e->file, "%s/%s", dir, v); }
			else if (!strcmp(line, "x")) S(e->x); else if (!strcmp(line, "y")) S(e->y); else if (!strcmp(line, "w")) S(e->w); else if (!strcmp(line, "h")) S(e->h);
			else if (!strcmp(line, "size")) S(e->size); else if (!strcmp(line, "color")) S(e->color); else if (!strcmp(line, "radius")) S(e->radius);
			else if (!strcmp(line, "bold")) e->bold = atoi(v); else if (!strcmp(line, "align")) e->align = atoi(v) % 3;
		}
	}
	#undef S
	fclose(f);
	snprintf(folder, sizeof folder, "%s", dir); sel = D.n ? 0 : -1;
	return true;
}
static void gadget_id(char *out, size_t n) {                     /* the folder name: the name, lower case, letters and digits */
	size_t j = 0;
	for (const char *c = D.name; *c && j < n - 1; c++) { char ch = g_ascii_tolower(*c); if (g_ascii_isalnum(ch)) out[j++] = ch; else if (j && out[j - 1] != '-') out[j++] = '-'; }
	while (j && out[j - 1] == '-') j--;
	out[j] = 0; if (!j) snprintf(out, n, "gadget");
}
static void copy_file(const char *from, const char *to) {
	if (!strcmp(from, to)) return;
	gchar *d = NULL; gsize n = 0; if (g_file_get_contents(from, &d, &n, NULL)) { g_file_set_contents(to, d, (gssize)n, NULL); g_free(d); }
}
/* the folder as the Sidebar wants it; for the preview a private one in the runtime folder */
static bool write_gadget(const char *dir, bool for_preview) {
	if (g_mkdir_with_parents(dir, 0755) != 0) return false;
	GString *s = script(); char p[1200];
	snprintf(p, sizeof p, "%s/gadget.sh", dir); bool ok = g_file_set_contents(p, s->str, -1, NULL); g_string_free(s, TRUE); chmod(p, 0755);
	for (int i = 0; i < D.n; i++) if (D.e[i].kind == E_IMAGE && D.e[i].file[0]) { gchar *b = g_path_get_basename(D.e[i].file); snprintf(p, sizeof p, "%s/%s", dir, b); copy_file(D.e[i].file, p); g_free(b); }
	if (for_preview) return ok;
	char id[64]; gadget_id(id, sizeof id);
	int h = atoi(D.height); if (h < 40) h = 40; if (h > 400) h = 400; int r = atoi(D.refresh); if (r < 1) r = 1; if (r > 3600) r = 3600;
	GString *ini = g_string_new(NULL);
	g_string_append_printf(ini, "[gadget]\nname=%s\nid=%s\nversion=1.0.0.0\ndescription=%s\nauthor=%s\ncopyright=(c) %d %s\nheight=%d\nrefresh=%d\npanel=%s\ncommand=./gadget.sh\n",
		D.name, id, D.desc, D.author, g_date_time_get_year(g_date_time_new_now_local()), D.author, h, r, (const char *[]){ "dark", "glass", "none" }[D.panel % 3]);
	for (int i = 0; i < D.n; i++) if (D.e[i].kind == E_IMAGE && D.e[i].file[0]) { gchar *b = g_path_get_basename(D.e[i].file); g_string_append_printf(ini, "icon=%s\n", b); g_free(b); break; }
	snprintf(p, sizeof p, "%s/gadget.ini", dir); ok = ok && g_file_set_contents(p, ini->str, -1, NULL); g_string_free(ini, TRUE);
	write_design(dir);
	return ok;
}
static void save(void) {
	char id[64], dir[1200]; gadget_id(id, sizeof id);
	if (folder[0]) snprintf(dir, sizeof dir, "%s", folder);
	else { const char *x = getenv("XDG_DATA_HOME"); snprintf(dir, sizeof dir, "%s/wayhorn/gadgets/%s", x && *x ? x : g_build_filename(g_get_home_dir(), ".local/share", NULL), id); }
	if (write_gadget(dir, false)) { snprintf(folder, sizeof folder, "%s", dir); snprintf(status, sizeof status, "Saved to %s. Add it from the Sidebar's gadget gallery.", dir); }
	else snprintf(status, sizeof status, "Could not save to %s.", dir);
}

/* ---------- the preview: the script run in a private folder, its output drawn as the Sidebar draws it ---------- */
static char pv_dir[600], *pv_out;
static long pv_next, pv_changed;
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
static void preview_run(void) {
	if (!pv_dir[0]) { const char *rt = getenv("XDG_RUNTIME_DIR"); snprintf(pv_dir, sizeof pv_dir, "%s/wayhorn-gadgetmaker-%d", rt ? rt : "/tmp", (int)getpid()); }
	write_gadget(pv_dir, true);
	gchar *q = sq(pv_dir); char cmd[800]; snprintf(cmd, sizeof cmd, "cd %s && timeout 3 sh ./gadget.sh 2>/dev/null", q); g_free(q);
	FILE *p = popen(cmd, "r"); GString *o = g_string_new(NULL); char b[4096]; size_t n;
	if (p) { while ((n = fread(b, 1, sizeof b, p)) > 0 && o->len < 16384) g_string_append_len(o, b, n); pclose(p); }
	free(pv_out); pv_out = g_string_free(o, FALSE);
	int r = atoi(D.refresh); if (r < 1) r = 1;
	pv_next = now_ms() + r * 1000L; G.dirty = true;
}
static void changed(void) { pv_changed = now_ms() + 350; G.dirty = true; }   /* run the preview again shortly after typing stops */

/* ---------- fields ---------- */

struct field { char *buf; size_t cap; struct rect r; bool num; };
static struct field F[24]; static int nf, focus = -1;
static double px = -1, py = -1; static bool mdown;
static bool in(struct rect r) { return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h; }
static void field(cairo_t *cr, char *buf, size_t cap, double x, double y, double w, bool num) {
	if (nf >= 24) return;
	int i = nf; F[nf++] = (struct field){ buf, cap, { x, y, w, 21 }, num };
	bool f = focus == i;
	ui_list_box(cr, x, y, w, 21);
	if (f) { cairo_set_source_rgb(cr, 0.24, 0.48, 0.68); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, 20); cairo_stroke(cr); }
	cairo_save(cr); cairo_rectangle(cr, x + 2, y, w - 4, 21); cairo_clip(cr);
	int tw = ui_text_width(ui_font, buf); double tx = x + 4; if (f && tw > w - 10) tx = x + w - 8 - tw;
	ui_text(cr, ui_font, buf, tx, y + 2, tw + 8, 0, 0, 0, 0, 1, false);
	if (f) { cairo_set_source_rgb(cr, 0, 0, 0); double cx = tx + tw + 1; if (ui_dark()) cairo_set_source_rgb(cr, 0.9, 0.9, 0.9); cairo_rectangle(cr, cx, y + 4, 1, 13); cairo_fill(cr); }
	cairo_restore(cr);
}
static void label(cairo_t *cr, const char *t, double x, double y) { ui_text(cr, ui_font, t, x, y + 2, 200, 0, 0, 0, 0, 1, false); }

/* ---------- buttons ---------- */

enum { B_TEXT, B_BAR, B_IMAGE, B_BOX, B_REMOVE, B_UP, B_DOWN, B_PICK, B_NEW, B_OPEN, B_SAVE, B_CLOSE, B_PANEL0, B_PANEL1, B_PANEL2, B_BOLD, B_AL0, B_AL1, B_AL2, NB };
static struct rect BR[NB]; static bool benabled[NB];
static void button(cairo_t *cr, int id, const char *t, double x, double y, double w, bool en, bool def) {
	BR[id] = (struct rect){ x, y, w, 23 }; benabled[id] = en;
	bool h = en && in(BR[id]);
	ui_button_frame(cr, x, y, w, 23, ui_button_state(en, h, h && mdown, def));
	double g = en ? 0 : 0.55; ui_text(cr, ui_font, t, x, y + 4, w, 1, g, g, g, 1, false);
}
static void radio(cairo_t *cr, int id, const char *t, double x, double y, bool on) {
	BR[id] = (struct rect){ x - 2, y - 2, ui_text_width(ui_font, t) + 22, 18 }; benabled[id] = true;
	ui_radio(cr, x, y, on, true, in(BR[id]), false); ui_text(cr, ui_font, t, x + 17, y - 2, 120, 0, 0, 0, 0, 1, false);
}

/* ---------- drawing ---------- */

static void draw(cairo_t *cr) {
	nf = 0; memset(benabled, 0, sizeof benabled);
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, "Segoe UI 12", "Create a gadget for the Sidebar", 16, 12, 500, 0, 0, 0.2, 0.6, 1, false);

	/* the gadget */
	double y = 48;
	label(cr, "Name:", 16, y); field(cr, D.name, sizeof D.name, 100, y, 216, false); y += 28;
	label(cr, "Description:", 16, y); field(cr, D.desc, sizeof D.desc, 100, y, 216, false); y += 28;
	label(cr, "Author:", 16, y); field(cr, D.author, sizeof D.author, 100, y, 216, false); y += 28;
	label(cr, "Height:", 16, y); field(cr, D.height, sizeof D.height, 100, y, 44, true); label(cr, "px", 148, y);
	label(cr, "Update every:", 176, y); field(cr, D.refresh, sizeof D.refresh, 262, y, 34, true); label(cr, "s", 300, y); y += 32;
	label(cr, "Background:", 16, y); radio(cr, B_PANEL0, "Dark", 102, y + 3, D.panel == 0); radio(cr, B_PANEL1, "Glass", 162, y + 3, D.panel == 1); radio(cr, B_PANEL2, "None", 226, y + 3, D.panel == 2);
	y += 30;
	label(cr, "Elements:", 16, y); y += 22;
	ui_list_box(cr, 16, y, 300, 152);
	for (int i = 0; i < D.n && i < 8; i++) {
		struct rect r = { 18, y + 2 + i * 18.5, 296, 18 };
		if (i == sel) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 2, 1); else if (in(r)) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 2, 0);
		struct elem *e = &D.e[i]; char t[300];
		snprintf(t, sizeof t, "%s: %s", kind_name[e->kind], e->kind == E_TEXT ? e->text : e->kind == E_BAR ? e->cmd : e->kind == E_IMAGE ? (e->file[0] ? e->file : "(no picture)") : e->color);
		ui_text(cr, ui_font, t, r.x + 4, r.y + 1, r.w - 8, 0, 0, 0, 0, 1, false);
	}
	if (!D.n) ui_text(cr, ui_font, "Add a text, a bar, a picture or a box.", 22, y + 6, 290, 0, 0.45, 0.45, 0.45, 1, false);
	y += 160;
	button(cr, B_TEXT, "Text", 16, y, 70, D.n < MAX_E, false); button(cr, B_BAR, "Bar", 92, y, 70, D.n < MAX_E, false);
	button(cr, B_IMAGE, "Picture", 168, y, 70, D.n < MAX_E, false); button(cr, B_BOX, "Box", 244, y, 72, D.n < MAX_E, false); y += 29;
	button(cr, B_REMOVE, "Remove", 16, y, 90, sel >= 0, false); button(cr, B_UP, "Move up", 112, y, 98, sel > 0, false); button(cr, B_DOWN, "Move down", 216, y, 100, sel >= 0 && sel < D.n - 1, false);

	/* the element */
	double ex = 340; y = 48;
	if (sel >= 0 && sel < D.n) {
		struct elem *e = &D.e[sel];
		ui_text(cr, ui_font_bold, kind_name[e->kind], ex, y, 200, 0, 0, 0, 0, 1, false); y += 24;
		if (e->kind == E_TEXT) {
			label(cr, "Text:", ex, y); field(cr, e->text, sizeof e->text, ex + 60, y, 180, false); y += 24;
			ui_text(cr, ui_font, "Commands in $( ) are run: $(date +%H:%M)", ex, y, 240, 0, 0.42, 0.42, 0.42, 1, false); y += 24;
		} else if (e->kind == E_BAR) {
			label(cr, "Value:", ex, y); field(cr, e->cmd, sizeof e->cmd, ex + 60, y, 180, false); y += 24;
			ui_text(cr, ui_font, "A command printing 0 to 1, or a percentage", ex, y, 240, 0, 0.42, 0.42, 0.42, 1, false); y += 24;
		} else if (e->kind == E_IMAGE) {
			label(cr, "Picture:", ex, y); field(cr, e->file, sizeof e->file, ex + 60, y, 120, false); button(cr, B_PICK, "Browse...", ex + 186, y - 1, 74, true, false); y += 30;
		}
		label(cr, "Left:", ex, y); field(cr, e->x, sizeof e->x, ex + 60, y, 44, true); label(cr, "Top:", ex + 120, y); field(cr, e->y, sizeof e->y, ex + 180, y, 44, true); y += 28;
		label(cr, "Width:", ex, y); field(cr, e->w, sizeof e->w, ex + 60, y, 44, true);
		if (e->kind != E_TEXT) { label(cr, "Height:", ex + 120, y); field(cr, e->h, sizeof e->h, ex + 180, y, 44, true); }
		y += 28;
		if (e->kind == E_TEXT) {
			label(cr, "Size:", ex, y); field(cr, e->size, sizeof e->size, ex + 60, y, 44, true);
			BR[B_BOLD] = (struct rect){ ex + 118, y + 2, 70, 18 }; benabled[B_BOLD] = true;
			ui_checkbox(cr, ex + 120, y + 4, e->bold, true, in(BR[B_BOLD]), false); ui_text(cr, ui_font, "Bold", ex + 138, y + 2, 60, 0, 0, 0, 0, 1, false); y += 28;
			label(cr, "Align:", ex, y); radio(cr, B_AL0, "Left", ex + 62, y + 3, e->align == 0); radio(cr, B_AL1, "Centre", ex + 116, y + 3, e->align == 1); radio(cr, B_AL2, "Right", ex + 184, y + 3, e->align == 2); y += 28;
		}
		if (e->kind == E_BOX) { label(cr, "Corners:", ex, y); field(cr, e->radius, sizeof e->radius, ex + 60, y, 44, true); y += 28; }
		if (e->kind != E_IMAGE) {
			label(cr, "Colour:", ex, y); field(cr, e->color, sizeof e->color, ex + 60, y, 90, false);
			double r, g, b; unsigned v = 0; const char *c = e->color[0] == '#' ? e->color + 1 : e->color; int n = (int)strlen(c);
			if ((n == 6 || n == 8) && sscanf(c, "%x", &v) == 1) { if (n == 8) v >>= 8; r = ((v >> 16) & 255) / 255.0; g = ((v >> 8) & 255) / 255.0; b = (v & 255) / 255.0;
				cairo_set_source_rgb(cr, r, g, b); cairo_rectangle(cr, ex + 158, y + 2, 26, 17); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.45, 0.45, 0.45); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
			ui_text(cr, ui_font, "#rrggbb, or #rrggbbaa", ex, y + 24, 240, 0, 0.42, 0.42, 0.42, 1, false);
		}
	} else ui_text(cr, ui_font, "Choose an element on the left to change it.", ex, y, 240, 0, 0.45, 0.45, 0.45, 1, false);

	/* the preview: a strip of the Sidebar's dark glass, the gadget on it */
	double vx = 612, vy = 48, vw = 152, vh = 440;
	ui_text(cr, ui_font, "Preview", vx, vy - 22, vw, 0, 0, 0, 0, 1, false);
	cairo_pattern_t *bg = cairo_pattern_create_linear(0, vy, 0, vy + vh);
	cairo_pattern_add_color_stop_rgb(bg, 0, 0.16, 0.30, 0.46); cairo_pattern_add_color_stop_rgb(bg, 1, 0.05, 0.12, 0.22);
	cairo_rectangle(cr, vx, vy, vw, vh); cairo_set_source(cr, bg); cairo_fill(cr); cairo_pattern_destroy(bg);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.35); cairo_rectangle(cr, vx, vy, vw, vh); cairo_fill(cr);
	int gh = atoi(D.height); if (gh < 40) gh = 40; if (gh > 400) gh = 400;
	ui_dark_text(false);                                      /* the gadget as the Sidebar draws it, whatever the mode */
	gplug_render(cr, pv_out, pv_dir, D.panel, vx + 11, vy + 12, 130, gh);
	ui_dark_text(true);

	/* the bottom */
	cairo_set_source_rgb(cr, 0.86, 0.86, 0.86); cairo_rectangle(cr, 0, H - 46, W, 1); cairo_fill(cr);
	button(cr, B_NEW, "New", 16, H - 35, 75, true, false); button(cr, B_OPEN, "Open...", 97, H - 35, 75, true, false);
	if (status[0]) ui_text(cr, ui_font, status, 184, H - 31, W - 184 - 180, 0, 0.3, 0.3, 0.3, 1, false);
	button(cr, B_SAVE, "Save", W - 166, H - 35, 75, true, true); button(cr, B_CLOSE, "Close", W - 85, H - 35, 75, true, false);
}

/* ---------- the window ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *bf = data; wl_buffer_destroy(b); munmap(bf->data, bf->size); free(bf); }
static const struct wl_buffer_listener buffer_listener = { buffer_release };
static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4; size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-gadgetmaker", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride);
	cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0); wl_surface_damage_buffer(G.surface, 0, 0, W, H); wl_surface_commit(G.surface);
	G.dirty = false;
}

/* the Open and Browse dialogs: Explorer's chooser, read without stopping this window */
static pid_t ch_pid; static int ch_fd = -1, ch_for; static GString *ch_out;
static void chooser(int forwhat) {
	if (ch_pid) return;
	int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return;
	const char *x = getenv("XDG_DATA_HOME"); char dir[800];
	if (forwhat == B_OPEN) snprintf(dir, sizeof dir, "%s/wayhorn/gadgets", x && *x ? x : g_build_filename(g_get_home_dir(), ".local/share", NULL));
	else snprintf(dir, sizeof dir, "%s", g_get_user_special_dir(G_USER_DIRECTORY_PICTURES) ? g_get_user_special_dir(G_USER_DIRECTORY_PICTURES) : g_get_home_dir());
	g_mkdir_with_parents(dir, 0755);
	pid_t p = fork();
	if (p == 0) { dup2(fds[1], 1); execlp("wayhorn-explorer", "wayhorn-explorer", "--open", "--title", forwhat == B_OPEN ? "Open a gadget's design.txt" : "Choose a picture", dir, (char *)NULL); _exit(127); }
	close(fds[1]); if (p < 0) { close(fds[0]); return; }
	ch_pid = p; ch_fd = fds[0]; ch_for = forwhat; ch_out = g_string_new(NULL);
}
static void chooser_done(void) {
	char *line = ch_out->str; line[strcspn(line, "\r\n")] = 0;
	char *file = line[0] ? g_filename_from_uri(line, NULL, NULL) : NULL; if (!file && line[0] == '/') file = g_strdup(line);
	g_string_free(ch_out, TRUE); ch_out = NULL;
	if (!file) return;
	if (ch_for == B_OPEN) {
		gchar *d = g_str_has_suffix(file, "design.txt") ? g_path_get_dirname(file) : g_strdup(file);
		if (read_design(d)) snprintf(status, sizeof status, "Opened %s.", d); else snprintf(status, sizeof status, "No Gadget Maker design in %s.", d);
		g_free(d);
	} else if (sel >= 0 && D.e[sel].kind == E_IMAGE) snprintf(D.e[sel].file, sizeof D.e[sel].file, "%s", file);
	g_free(file); changed();
}

static void click(void) {
	int b = -1; for (int i = 0; i < NB; i++) if (benabled[i] && in(BR[i])) b = i;
	for (int i = 0; i < nf; i++) if (in(F[i].r)) { focus = i; G.dirty = true; return; }
	focus = -1;
	if (px >= 18 && px < 314 && py >= 48 + 28 * 3 + 32 + 30 + 22 + 2) {   /* the element list */
		int i = (int)((py - (48 + 28 * 3 + 32 + 30 + 22 + 2)) / 18.5);
		if (py < 48 + 28 * 3 + 32 + 30 + 22 + 150 && i < D.n && b < 0) { sel = i; G.dirty = true; return; }
	}
	switch (b) {
	case B_TEXT: case B_BAR: case B_IMAGE: case B_BOX: add_elem(b - B_TEXT); changed(); break;
	case B_REMOVE: memmove(&D.e[sel], &D.e[sel + 1], (size_t)(D.n - sel - 1) * sizeof *D.e); D.n--; if (sel >= D.n) sel = D.n - 1; changed(); break;
	case B_UP: { struct elem t = D.e[sel]; D.e[sel] = D.e[sel - 1]; D.e[sel - 1] = t; sel--; changed(); break; }
	case B_DOWN: { struct elem t = D.e[sel]; D.e[sel] = D.e[sel + 1]; D.e[sel + 1] = t; sel++; changed(); break; }
	case B_PICK: chooser(B_PICK); break;
	case B_NEW: defaults(); folder[0] = 0; sel = -1; status[0] = 0; changed(); break;
	case B_OPEN: chooser(B_OPEN); break;
	case B_SAVE: save(); G.dirty = true; break;
	case B_CLOSE: G.running = false; break;
	case B_PANEL0: case B_PANEL1: case B_PANEL2: D.panel = b - B_PANEL0; changed(); break;
	case B_BOLD: D.e[sel].bold = !D.e[sel].bold; changed(); break;
	case B_AL0: case B_AL1: case B_AL2: D.e[sel].align = b - B_AL0; changed(); break;
	default: G.dirty = true;
	}
}

static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map); munmap(map, size); }
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { kr_stop(); (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
static void key_one(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE);
	if (ctrl && (sym == XKB_KEY_s || sym == XKB_KEY_S)) { save(); G.dirty = true; return; }
	if (focus < 0 || focus >= nf) { if (sym == XKB_KEY_Escape) G.running = false; return; }
	struct field *f = &F[focus]; size_t n = strlen(f->buf);
	if (sym == XKB_KEY_Tab) { focus = (focus + 1) % nf; G.dirty = true; return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_Escape) { focus = -1; G.dirty = true; return; }
	if (sym == XKB_KEY_BackSpace) { if (n) { size_t j = n - 1; while (j && ((unsigned char)f->buf[j] & 0xC0) == 0x80) j--; f->buf[j] = 0; changed(); } return; }
	char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (!u[0] || (unsigned char)u[0] < 32) return;
	if (f->num && !(g_ascii_isdigit(u[0]) || (u[0] == '-' && !n))) return;
	if (n + strlen(u) < f->cap) { strcat(f->buf, u); changed(); }
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	key_one(d, k, serial, time, key, state);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) kr_up(key); else if (focus >= 0) kr_press(xkb_map, xkb_st, key); else kr_stop();
}
static void key_again(void) { uint32_t k = kr_due(); if (k && (focus >= 0)) key_one(NULL, NULL, 0, 0, k, WL_KEYBOARD_KEY_STATE_PRESSED); else if (k) kr_stop(); }      /* held down, in a text box */
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); G.dirty = true; }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; G.dirty = true; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); G.dirty = true; }
static void ptr_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)s; (void)t;
	if (button != BTN_LEFT) return;
	mdown = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (!mdown) click();
	G.dirty = true;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete };
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; G.dirty = true; }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	ui_init(); ui_dark_text(true);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	defaults();
	if (argc > 1 && !read_design(argv[1])) snprintf(status, sizeof status, "No Gadget Maker design in %s: a new gadget.", argv[1]);
	if (!D.n && !folder[0]) { add_elem(E_TEXT); add_elem(E_TEXT); sel = 0; }
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface); xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf); xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Gadget Maker"); xdg_toplevel_set_app_id(G.top, "wayhorn-gadgetmaker");
	xdg_toplevel_set_min_size(G.top, W, H); xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
	preview_run();
	while (G.running) {
		if (!wl_loop_prepare(G.display)) break;
		wl_display_flush(G.display);
		struct pollfd pf[2] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { ch_fd, POLLIN, 0 } };
		if (poll(pf, ch_fd >= 0 ? 2 : 1, kr_wait(100)) < 0 && errno != EINTR) { wl_display_cancel_read(G.display); break; }
		if (pf[0].revents & POLLIN) wl_display_read_events(G.display); else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		key_again();
		if (ch_fd >= 0 && (pf[1].revents & (POLLIN | POLLHUP))) {
			char b[1024]; ssize_t n = read(ch_fd, b, sizeof b);
			if (n > 0) g_string_append_len(ch_out, b, n);
			else { close(ch_fd); ch_fd = -1; waitpid(ch_pid, NULL, 0); ch_pid = 0; chooser_done(); }
		}
		long t = now_ms();
		if ((pv_changed && t >= pv_changed) || t >= pv_next) { pv_changed = 0; preview_run(); }
		if (G.dirty) redraw();
	}
	if (pv_dir[0]) { gchar *q = g_shell_quote(pv_dir); char c[700]; snprintf(c, sizeof c, "rm -rf %s", q); g_free(q); if (system(c)) {} }
	return 0;
}
