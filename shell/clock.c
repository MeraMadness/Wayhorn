/* wayhorn-clock: the taskbar clock flyout (calendar + analog clock), laid out
 * after Vista's: long date on top, month calendar left, analog clock right
 * with the digital time under it, "Change date and time settings..." footer. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "overlay.h"
#include "ui.h"

#define BAR_H   30
#define FW      344
#define FH      247
#define CAL_W   192
#define CAL_H   150
#define HEAD_H  24      /* month title + arrows */
#define WDAY_H  18
#define ROW_H   17.5
#define FOOT_H  40

enum kind { K_NONE, K_FLYOUT, K_HEAD, K_MONTH, K_PREV, K_NEXT, K_DAY, K_LINK };
struct hit { enum kind k; int idx; struct rect r; };

static struct svgfile svg_dialog, svg_clock;
static bool have_svg;
static const char *font_head, *font_small;

static int view_year, view_month;   /* month shown by the calendar (month 0-11) */
static int week_start;              /* 0 = Sunday, 1 = Monday */
static struct hit hits[64];
static int n_hits;
static struct hit hover;
static double clock_px = -1, clock_py = -1;   /* last pointer position */

static void add_hit(enum kind k, int idx, struct rect r) {
	if (n_hits < 64) hits[n_hits++] = (struct hit){ k, idx, r };
}
static bool inside(struct rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
static bool is_hover(enum kind k, int idx) { return hover.k == k && hover.idx == idx; }

static void reset_to_today(void) {
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	view_year = tm.tm_year + 1900;
	view_month = tm.tm_mon;
}

static void step_month(int d) {
	view_month += d;
	while (view_month < 0) { view_month += 12; view_year--; }
	while (view_month > 11) { view_month -= 12; view_year++; }
	if (view_year < 1900) { view_year = 1900; view_month = 0; }
	if (view_year > 9998) { view_year = 9998; view_month = 11; }
}

/* ---------- drawing ---------- */

static void draw_arrow(cairo_t *cr, bool right, bool active, struct rect box) {
	double cx = box.x + box.w / 2, cy = box.y + box.h / 2, hw = 3.0, hh = 5.0;
	cairo_new_path(cr);
	if (right) { cairo_move_to(cr, cx - hw, cy - hh); cairo_line_to(cr, cx + hw, cy); cairo_line_to(cr, cx - hw, cy + hh); }
	else { cairo_move_to(cr, cx + hw, cy - hh); cairo_line_to(cr, cx - hw, cy); cairo_line_to(cr, cx + hw, cy + hh); }
	cairo_close_path(cr);
	if (active) cairo_set_source_rgb(cr, 0.05, 0.45, 0.95);
	else cairo_set_source_rgb(cr, 0.16, 0.16, 0.18);
	cairo_fill(cr);
}

static void draw_calendar(cairo_t *cr, double X, double Y, const struct tm *today) {
	/* month title + prev/next */
	char title[64];
	struct tm first = { .tm_year = view_year - 1900, .tm_mon = view_month, .tm_mday = 1, .tm_hour = 12 };
	mktime(&first);
	strftime(title, sizeof title, "%B, %Y", &first);
	struct rect tr = { X + 24, Y, CAL_W - 48, HEAD_H };
	add_hit(K_MONTH, 0, tr);
	bool th = is_hover(K_MONTH, 0);
	ui_text(cr, font_head, title, X + 24, Y + 3, CAL_W - 48, 1,      /* centred, the arrows at both ends like Vista */
		th ? 0.0 : 0.10, th ? 0.40 : 0.10, th ? 0.80 : 0.10, 1, false);
	struct rect pr = { X - 2, Y + 1, 22, 22 }, nr = { X + CAL_W - 20, Y + 1, 22, 22 };
	add_hit(K_PREV, 0, pr);
	add_hit(K_NEXT, 0, nr);
	draw_arrow(cr, false, is_hover(K_PREV, 0), pr);
	draw_arrow(cr, true, is_hover(K_NEXT, 0), nr);

	/* weekday letters */
	static const char *names[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
	double cw = CAL_W / 7.0;
	for (int c = 0; c < 7; c++)
		ui_text(cr, font_small, names[(c + week_start) % 7], X + c * cw, Y + HEAD_H + 1, cw, 1,
			0.40, 0.40, 0.42, 1, false);
	cairo_set_source_rgba(cr, 0.80, 0.82, 0.85, 1);
	cairo_rectangle(cr, X + 3, Y + HEAD_H + WDAY_H - 1, CAL_W - 6, 1);
	cairo_fill(cr);

	/* day grid: 6 weeks, normalised through mktime so overflow days land in the
	 * neighbouring months */
	int offset = (first.tm_wday - week_start + 7) % 7;
	double gy = Y + HEAD_H + WDAY_H + 2;
	for (int r = 0; r < 6; r++)
		for (int c = 0; c < 7; c++) {
			int idx = r * 7 + c;
			struct tm d = { .tm_year = view_year - 1900, .tm_mon = view_month,
				.tm_mday = idx - offset + 1, .tm_hour = 12 };
			mktime(&d);
			bool current = d.tm_mon == view_month;
			bool is_today = d.tm_year == today->tm_year && d.tm_mon == today->tm_mon &&
				d.tm_mday == today->tm_mday;
			struct rect cell = { X + c * cw, gy + r * ROW_H, cw, ROW_H };
			add_hit(K_DAY, idx, cell);
			bool hv = is_hover(K_DAY, idx);
			if (is_today || hv) {
				cairo_new_path(cr);
				double bx = cell.x + 2, by = cell.y + 0.5, bw = cell.w - 4, bh = cell.h - 1;
				cairo_move_to(cr, bx + 2, by);
				cairo_arc(cr, bx + bw - 2, by + 2, 2, -M_PI / 2, 0);
				cairo_arc(cr, bx + bw - 2, by + bh - 2, 2, 0, M_PI / 2);
				cairo_arc(cr, bx + 2, by + bh - 2, 2, M_PI / 2, M_PI);
				cairo_arc(cr, bx + 2, by + 2, 2, M_PI, 3 * M_PI / 2);
				cairo_close_path(cr);
				if (is_today) { cairo_set_source_rgba(cr, 0.0, 0.40, 0.80, 0.10); cairo_fill_preserve(cr); }
				cairo_set_source_rgba(cr, 0.0, 0.40, 0.80, is_today ? 1.0 : 0.5);
				cairo_set_line_width(cr, 1);
				cairo_stroke(cr);
			}
			char num[8];
			snprintf(num, sizeof num, "%d", d.tm_mday);
			double a = current ? 1.0 : 0.5;
			bool blue = is_today || hv;
			ui_text(cr, font_small, num, cell.x, cell.y + 1, cell.w, 1,
				blue ? 0.0 : 0.10, blue ? 0.40 : 0.10, blue ? 0.80 : 0.10, a, false);
		}
}

static void draw_flyout(cairo_t *cr, int W, int H, void *user) {
	(void)user;
	n_hits = 0;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);

	double FX = W - FW - 4, FY = H - BAR_H - FH - 2;
	if (FX < 2) FX = 2;
	struct rect dlg = { FX, FY, FW, FH };
	add_hit(K_FLYOUT, 0, dlg);

	/* margins come from the dialog SVG's hint-* elements */
	double ml = 8, mr = 8, mt = 8, mb = 8;
	struct rect hr;
	if (have_svg) {
		if (svg_element_rect(&svg_dialog, "#hint-left-margin", &hr)) ml = hr.w;
		if (svg_element_rect(&svg_dialog, "#hint-right-margin", &hr)) mr = hr.w;
		if (svg_element_rect(&svg_dialog, "#hint-top-margin", &hr)) mt = hr.h;
		if (svg_element_rect(&svg_dialog, "#hint-bottom-margin", &hr)) mb = hr.h;
		cairo_surface_t *f = svg_frame(&svg_dialog, "", FW, FH);
		cairo_set_source_surface(cr, f, FX, FY);
		cairo_paint(cr);
	} else {
		cairo_rectangle(cr, FX, FY, FW, FH);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_fill(cr);
	}

	double x0 = FX + ml + 12, x1 = FX + FW - mr - 12;
	double y0 = FY + mt + 12;
	double foot_y = FY + FH - mb - FOOT_H - 0.5;

	/* long date (blue; click returns the calendar to today) */
	char longdate[96];
	strftime(longdate, sizeof longdate, "%A, %B %d, %Y", &tm);
	struct rect head = { x0, y0, x1 - x0, 20 };
	add_hit(K_HEAD, 0, head);
	bool hh = is_hover(K_HEAD, 0);
	int tw = ui_text(cr, font_head, longdate, x0, y0, x1 - x0, 1, 0.0, 0.40, 0.80, 1, false);
	if (hh) {
		cairo_set_source_rgba(cr, 0.0, 0.40, 0.80, 1);
		cairo_rectangle(cr, (x0 + x1) / 2 - tw / 2.0, y0 + 17, tw, 1);
		cairo_fill(cr);
	}

	double body_y = y0 + 20;
	double slot_h = foot_y - 12 - body_y;
	draw_calendar(cr, x0, body_y + 8, &tm);

	/* analog clock + digital time in the right-hand slot */
	double slot_x = x0 + CAL_W, slot_w = x1 - slot_x;
	ui_analog_clock(cr, &svg_clock, have_svg, slot_x + slot_w / 2 + 8, body_y + slot_h / 2 - 8, 128, &tm);
	char tstr[32];
	strftime(tstr, sizeof tstr, "%-I:%M:%S %p", &tm);
	ui_text(cr, font_small, tstr, slot_x + 16, body_y + slot_h - 8, slot_w - 16, 1,
		0.10, 0.10, 0.10, 1, false);

	/* footer */
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941);
	cairo_rectangle(cr, FX + ml, foot_y, FW - ml - mr, FOOT_H + 0.5);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.867, 0.878, 0.886);
	cairo_rectangle(cr, FX + ml, foot_y, FW - ml - mr, 1);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_rectangle(cr, FX + ml, foot_y + 1, FW - ml - mr, 1);
	cairo_fill(cr);
	struct rect link = { FX + ml, foot_y + 2, FW - ml - mr, FOOT_H - 2 };
	add_hit(K_LINK, 0, link);
	const char *label = "Change date and time settings...";
	int lw = ui_text(cr, font_head, label, FX + ml, foot_y + 13, FW - ml - mr, 1, 0.267, 0.396, 0.635, 1, false);
	if (is_hover(K_LINK, 0)) {
		cairo_set_source_rgb(cr, 0.267, 0.396, 0.635);
		cairo_rectangle(cr, FX + FW / 2.0 - lw / 2.0, foot_y + 13 + 16, lw, 1);
		cairo_fill(cr);
	}

	/* hover is resolved against this frame's hit list */
	hover = (struct hit){ K_NONE, 0, {0} };
	for (int i = n_hits - 1; i >= 0; i--)
		if (inside(hits[i].r, clock_px, clock_py)) { hover = hits[i]; break; }
}

/* ---------- input ---------- */

static struct hit pressed;

static void on_motion(double x, double y, void *u) {
	(void)u;
	clock_px = x; clock_py = y;
	struct hit old = hover;
	overlay_redraw();
	if (old.k != hover.k || old.idx != hover.idx) overlay_redraw(); /* show the new highlight now */
}

static void spawn_settings(void) {
	const char *cmd = getenv("WAYHORN_DATETIME_CMD");
	if (!cmd) cmd = "wayhorn-explorer --datetime";
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u; (void)x; (void)y;
	if (button != BTN_LEFT) return;
	if (down) {
		pressed = hover;
		if (hover.k == K_NONE) overlay_quit(); /* outside the flyout */
		return;
	}
	struct hit p = pressed;
	pressed = (struct hit){ K_NONE, 0, {0} };
	if (p.k != hover.k || p.idx != hover.idx) return; /* released elsewhere */
	switch (p.k) {
	case K_HEAD: case K_MONTH: reset_to_today(); break;
	case K_PREV: step_month(-1); break;
	case K_NEXT: step_month(1); break;
	case K_LINK: spawn_settings(); overlay_quit(); return;
	default: break;
	}
	overlay_redraw();
}

static void on_axis(double dy, void *u) {
	(void)u;
	if (hover.k == K_DAY || hover.k == K_MONTH || hover.k == K_PREV || hover.k == K_NEXT) {
		step_month(dy > 0 ? 1 : -1);
		overlay_redraw();
	}
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)utf8; (void)u;
	switch (sym) {
	case XKB_KEY_Escape: overlay_quit(); return;
	case XKB_KEY_Left: case XKB_KEY_Page_Up: step_month(-1); break;
	case XKB_KEY_Right: case XKB_KEY_Page_Down: step_month(1); break;
	case XKB_KEY_Home: reset_to_today(); break;
	default: return;
	}
	overlay_redraw();
}

static void on_tick(void *u) { (void)u; }

int main(void) {
	ui_init();
	/* a slightly larger size for the date/title text, as Plasma's heading level 5 */
	bool segoe = strstr(ui_font, "Segoe") != NULL;
	font_head = segoe ? "Segoe UI 10" : "Sans 10";
	font_small = ui_font;
	have_svg = svg_open(&svg_dialog, "clock/dialog.svg") && svg_open(&svg_clock, "clock/clock.svg");
	if (!have_svg) fprintf(stderr, "clock: textures missing under %s/clock, using plain drawing\n", ui_assets_dir());
	const char *ws = getenv("WAYHORN_WEEK_START");
	week_start = ws ? atoi(ws) % 7 : 0;
	reset_to_today();

	static const struct overlay_ops ops = {
		.draw = draw_flyout, .motion = on_motion, .button = on_button,
		.axis = on_axis, .key = on_key, .tick = on_tick,
	};
	return overlay_main("clock", "clock-flyout", 2 /* ZWLR_LAYER_SHELL_V1_LAYER_TOP */, &ops, NULL);
}
