/* wayhorn-volume: the speaker flyout. A vertical slider (Vista groove + handle),
 * the speaker/mute button and a Mixer link. Usage: wayhorn-volume [anchor_x] */
#define _GNU_SOURCE
#include <cairo.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "overlay.h"
#include "ui.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define BAR_H    30
#define FW       162
#define FH       262
#define TRACK_W  9
#define TRACK_L  150

enum kind { K_NONE, K_FLYOUT, K_TRACK, K_MUTE, K_MIXER, K_PIN };

static struct svgfile svg_dialog, svg_slider, svg_ctl;
static bool have_dialog, have_slider, have_ctl;
static double anchor_x = -1;
static int hover_kind;
static double px = -1, py = -1;

static double FX, FY;            /* flyout origin (set while drawing) */
static struct rect r_mixer, r_flyout;

/* two columns, as on the VM: the default speaker (wedge slider) and the default microphone (straight slider) */
struct col {
	const char *node;
	int vol;                       /* percent */
	bool muted, wedge;
	double cx;
	struct rect r_track, r_mute;
};
static struct col cols[2] = {
	{ "@DEFAULT_AUDIO_SINK@", 50, false, true, 0, {0, 0, 0, 0}, {0, 0, 0, 0} },
	{ "@DEFAULT_AUDIO_SOURCE@", 50, false, false, 0, {0, 0, 0, 0}, {0, 0, 0, 0} },
};
static int drag_col = -1;
static int hover_col = -1;
static int hover_mute = -1;
static bool pinned;                  /* the pin keeps the flyout open: no click-away dismissal, no keyboard grab */
static struct rect r_pin;

static bool inside(struct rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* ---------- audio state through wpctl; changes run in a child so the flyout never stalls ---------- */

static void run_async(const char *cmd) {
	if (fork() == 0) {
		int nul = open("/dev/null", O_RDWR);
		if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

static void read_state(void) {
	for (int i = 0; i < 2; i++) {
		char cmd[160];
		snprintf(cmd, sizeof cmd, "wpctl get-volume %s 2>/dev/null", cols[i].node);
		FILE *p = popen(cmd, "r");
		if (!p) continue;
		char buf[128] = "";
		if (fgets(buf, sizeof buf, p)) {
			double v;
			if (sscanf(buf, "Volume: %lf", &v) == 1) cols[i].vol = (int)(v * 100 + 0.5);
			cols[i].muted = strstr(buf, "[MUTED]") != NULL;
		}
		pclose(p);
	}
}

static void set_volume(int i, int pct) {
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	if (pct == cols[i].vol) return;
	cols[i].vol = pct;
	char cmd[160];
	snprintf(cmd, sizeof cmd, "wpctl set-volume -l 1.0 %s %d%%", cols[i].node, pct);
	run_async(cmd);
}

static void toggle_mute(int i) {
	char cmd[120];
	snprintf(cmd, sizeof cmd, "wpctl set-mute %s toggle", cols[i].node);
	run_async(cmd);
	cols[i].muted = !cols[i].muted;
}

/* ---------- drawing ---------- */

static void draw_glyph(cairo_t *cr, bool is_muted, double cx, double cy, double h) {
	/* control.svg names are by action: "mute" = speaker with waves (sound on),
	 * "unmute" = speaker with the red cross (currently muted) */
	const char *id = is_muted ? "#unmute" : "#mute";
	struct rect src;
	if (!have_ctl || !svg_element_rect(&svg_ctl, id, &src)) return;
	double s = h / src.h;
	struct rect dst = { cx - src.w * s / 2, cy - h / 2, src.w * s, h };
	svg_draw_element(cr, &svg_ctl, id, src, dst);
}

static void microphone(cairo_t *cr, double cx, double y, double alpha) {
	/* the desk microphone from mmsys.cpl, the picture Vista's volume window uses */
	static cairo_surface_t *mic; static bool tried;
	if (!tried) {
		tried = true;
		char p[700]; snprintf(p, sizeof p, "%s/icons/microphone.png", ui_assets_dir());
		mic = cairo_image_surface_create_from_png(p);
		if (cairo_surface_status(mic) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(mic); mic = NULL; }
	}
	if (!mic) return;
	double w = cairo_image_surface_get_width(mic);
	cairo_set_source_surface(cr, mic, cx - w / 2, y - 2);
	cairo_paint_with_alpha(cr, alpha);
}

static void draw_column(cairo_t *cr, int i, double top) {
	struct col *c = &cols[i];
	double alpha = c->muted ? 0.5 : 1.0;
	double tx = c->cx - 8, ty = top + 52, tl = TRACK_L - 28;
	c->r_track = (struct rect){ c->cx - 20, ty - 8, 40, tl + 16 };
	double hy = ty + tl * (1.0 - c->vol / 100.0);

	if (i == 0) { /* the speaker picture on top (cut from the real flyout) */
		static cairo_surface_t *spk; static bool spk_tried;
		if (!spk_tried) {
			spk_tried = true;
			char sp[700]; snprintf(sp, sizeof sp, "%s/icons/speaker_big.png", ui_assets_dir());
			spk = cairo_image_surface_create_from_png(sp);
			if (cairo_surface_status(spk) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(spk); spk = NULL; }
		}
		if (spk) {
			double sw = cairo_image_surface_get_width(spk);
			cairo_set_source_surface(cr, spk, c->cx - sw / 2, top + 8);
			cairo_paint_with_alpha(cr, alpha);
		}
	} else microphone(cr, c->cx, top + 10, alpha);

	/* the track: a wedge, wide at the top (100%), for the speaker; a plain groove for the microphone */
	cairo_push_group(cr);
	if (ui_classic()) {                                       /* classic (the VM): a pale wedge, a sunken channel, a raised arrow thumb */
		if (c->wedge) { cairo_move_to(cr, tx + 4, ty); cairo_line_to(cr, tx + 18, ty); cairo_line_to(cr, tx + 18, ty + tl); cairo_line_to(cr, tx + 6, ty + tl); cairo_close_path(cr); cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill(cr); }
		ui_classic_field(cr, tx, ty - 4, 4, tl + 8, false);
		double f[3]; ui_classic_face(f);
		cairo_move_to(cr, tx - 6, hy - 5); cairo_line_to(cr, tx + 12, hy - 5); cairo_line_to(cr, tx + 17, hy); cairo_line_to(cr, tx + 12, hy + 5); cairo_line_to(cr, tx - 6, hy + 5); cairo_close_path(cr);
		cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_fill(cr);
		cairo_set_line_width(cr, 1);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, tx - 5.5, hy + 4.5); cairo_line_to(cr, tx - 5.5, hy - 4.5); cairo_line_to(cr, tx + 11.5, hy - 4.5); cairo_line_to(cr, tx + 16, hy); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_move_to(cr, tx - 6, hy + 5.5); cairo_line_to(cr, tx + 12, hy + 5.5); cairo_line_to(cr, tx + 17.5, hy); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_move_to(cr, tx - 5, hy + 4.5); cairo_line_to(cr, tx + 11.5, hy + 4.5); cairo_line_to(cr, tx + 16, hy); cairo_stroke(cr);
		goto track_done;
	}
	if (c->wedge) { cairo_move_to(cr, tx, ty); cairo_line_to(cr, tx + 16, ty); cairo_line_to(cr, tx + 16, ty + tl); cairo_line_to(cr, tx + 12, ty + tl); cairo_close_path(cr); }
	else cairo_rectangle(cr, tx + 2, ty, 12, tl);
	cairo_pattern_t *wg = cairo_pattern_create_linear(tx, 0, tx + 16, 0);
	cairo_pattern_add_color_stop_rgb(wg, 0, 0.80, 0.83, 0.86); cairo_pattern_add_color_stop_rgb(wg, 1, 0.90, 0.92, 0.94);
	cairo_set_source(cr, wg); cairo_fill_preserve(cr); cairo_pattern_destroy(wg);
	cairo_set_source_rgb(cr, 0.66, 0.69, 0.73); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.9); cairo_rectangle(cr, tx + 2, ty + tl / 2, 14, 1); cairo_fill(cr);
	cairo_move_to(cr, tx - 4, hy); cairo_line_to(cr, tx + 2, hy - 6); cairo_line_to(cr, tx + 20, hy - 6); cairo_line_to(cr, tx + 20, hy + 6); cairo_line_to(cr, tx + 2, hy + 6); cairo_close_path(cr);
	cairo_pattern_t *tg = cairo_pattern_create_linear(0, hy - 6, 0, hy + 6);
	cairo_pattern_add_color_stop_rgb(tg, 0, 0.99, 0.99, 1); cairo_pattern_add_color_stop_rgb(tg, 1, 0.80, 0.84, 0.89);
	cairo_set_source(cr, tg); cairo_fill_preserve(cr); cairo_pattern_destroy(tg);
	cairo_set_source_rgb(cr, 0.47, 0.52, 0.58); cairo_stroke(cr);
	track_done:
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alpha);

	/* speaker / mute button: a small boxed button */
	double by = ty + tl + 14;
	c->r_mute = (struct rect){ c->cx - 12, by, 24, 22 };
	bool hot = hover_mute == i;
	cairo_new_path(cr);
	if (ui_classic()) ui_classic_edge(cr, c->r_mute.x, c->r_mute.y, c->r_mute.w, c->r_mute.h, 0, true);
	else {
	cairo_rectangle(cr, c->r_mute.x + 0.5, c->r_mute.y + 0.5, c->r_mute.w - 1, c->r_mute.h - 1);
	cairo_pattern_t *bg = cairo_pattern_create_linear(0, by, 0, by + 22);
	cairo_pattern_add_color_stop_rgb(bg, 0, hot ? 0.92 : 0.96, 0.96, 1);
	cairo_pattern_add_color_stop_rgb(bg, 1, 0.80, 0.84, 0.88);
	cairo_set_source(cr, bg); cairo_fill_preserve(cr); cairo_pattern_destroy(bg);
	cairo_set_source_rgb(cr, 0.40, 0.44, 0.50); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	draw_glyph(cr, c->muted, c->r_mute.x + c->r_mute.w / 2, c->r_mute.y + c->r_mute.h / 2, 14);
}

static void draw_pin(cairo_t *cr, double cx, double cy) {
	cairo_save(cr);
	cairo_translate(cr, cx, cy); cairo_rotate(cr, pinned ? 0 : 0.6);   /* upright when pinned */
	if (pinned) cairo_set_source_rgb(cr, 0.12, 0.40, 0.80); else if (hover_kind == K_PIN) cairo_set_source_rgb(cr, 0.20, 0.30, 0.45); else cairo_set_source_rgb(cr, 0.35, 0.40, 0.46);
	cairo_rectangle(cr, -3, -6, 6, 7); cairo_fill(cr);
	cairo_rectangle(cr, -5, 1, 10, 2); cairo_fill(cr);
	cairo_move_to(cr, 0, 3); cairo_line_to(cr, 0, 8); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
	cairo_restore(cr);
}

static void draw_flyout(cairo_t *cr, int W, int H, void *user) {
	(void)user;
	FX = anchor_x >= 0 ? anchor_x - FW / 2.0 : W - FW - 60;
	if (FX > W - FW - 4) FX = W - FW - 4;
	if (FX < 4) FX = 4;
	FY = H - BAR_H - FH - 2;
	r_flyout = (struct rect){ FX, FY, FW, FH };

	struct ui_margins m;
	ui_dialog(cr, &svg_dialog, have_dialog, FX, FY, FW, FH, &m);
	if (ui_dark()) { cairo_set_source_rgb(cr, 0.10, 0.10, 0.11); cairo_rectangle(cr, FX + m.l, FY + m.t, FW - m.l - m.r, FH - m.t - m.b); cairo_fill(cr); }   /* the dialog picture is white inside */

	cols[0].cx = FX + FW * 0.27; cols[1].cx = FX + FW * 0.73;
	bool xc = ui_classic();
	if (xc) {                                                                        /* classic: the Mixer band is face, under an etched line */
		double by0 = FY + m.t + 52 + TRACK_L - 28 + 14 + 28;
		ui_set_face(cr); cairo_rectangle(cr, FX + 3, by0, FW - 6, FY + FH - 3 - by0); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, FX + 3, by0, FW - 6, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, FX + 3, by0 + 1, FW - 6, 1); cairo_fill(cr);
	}
	cairo_set_source_rgb(cr, 0.84, 0.86, 0.89);                                      /* the divider between the two */
	cairo_rectangle(cr, FX + FW / 2.0, FY + m.t + 6, 1, 190); cairo_fill(cr);
	draw_column(cr, 0, FY + m.t);
	draw_column(cr, 1, FY + m.t);

	/* Mixer link, and the pin */
	double by = cols[0].r_mute.y;
	if (!xc) { cairo_rectangle(cr, FX + m.l, by + 28, FW - m.l - m.r, 1);   /* the divider above the Mixer link */
	cairo_set_source_rgb(cr, 0.84, 0.86, 0.89); cairo_fill(cr); }
	r_mixer = (struct rect){ FX + m.l, by + 30, FW - m.l - m.r, 20 };
	int tw = xc ? ui_text(cr, ui_font, "Mixer", r_mixer.x, r_mixer.y + 2, r_mixer.w, 1, 0, 0, 0.5, 1, false)
	            : ui_text(cr, ui_font, "Mixer", r_mixer.x, r_mixer.y + 2, r_mixer.w, 1, 0.208, 0.576, 1.0, 1, false);
	if (hover_kind == K_MIXER) {
		cairo_set_source_rgb(cr, 0.208, 0.576, 1.0);
		cairo_rectangle(cr, FX + FW / 2.0 - tw / 2.0, r_mixer.y + 18, tw, 1);
		cairo_fill(cr);
	}
	r_pin = (struct rect){ FX + FW - m.r - 24, r_mixer.y, 24, 20 };
	draw_pin(cr, r_pin.x + 12, r_pin.y + 10);
}

/* ---------- input ---------- */

static void hit(double x, double y, int *track, int *mute) {
	*track = *mute = -1;
	for (int i = 0; i < 2; i++) {
		if (inside(cols[i].r_mute, x, y)) *mute = i;
		else if (inside(cols[i].r_track, x, y)) *track = i;
	}
}

static int kind_at(double x, double y) {
	int t, mu;
	hit(x, y, &t, &mu);
	if (mu >= 0) return K_MUTE;
	if (inside(r_pin, x, y)) return K_PIN;
	if (inside(r_mixer, x, y)) return K_MIXER;
	if (t >= 0) return K_TRACK;
	if (inside(r_flyout, x, y)) return K_FLYOUT;
	return K_NONE;
}

static void drag_to(double y) {
	if (drag_col < 0) return;
	double ty = cols[drag_col].r_track.y + 8;
	set_volume(drag_col, (int)lround((1.0 - (y - ty) / (TRACK_L - 28)) * 100.0));
}

static void on_motion(double x, double y, void *u) {
	(void)u;
	px = x; py = y;
	int t, mu;
	hit(x, y, &t, &mu);
	hover_col = t; hover_mute = mu;
	hover_kind = kind_at(x, y);
	if (drag_col >= 0) drag_to(y);
	overlay_redraw();
}

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u;
	if (button != BTN_LEFT) return;
	int k = kind_at(x, y), t, mu;
	hit(x, y, &t, &mu);
	if (down) {
		if (k == K_NONE) { if (!pinned) overlay_quit(); return; }
		if (k == K_TRACK) { drag_col = t; drag_to(y); overlay_redraw(); }
		return;
	}
	if (drag_col >= 0) { drag_col = -1; ui_play_sound("Ding"); overlay_redraw(); return; }
	if (k == K_PIN) {
		pinned = !pinned;
		if (pinned) { overlay_set_input_rect((int)r_flyout.x, (int)r_flyout.y, (int)r_flyout.w, (int)r_flyout.h); overlay_set_keyboard(false); }
		else { overlay_set_input_rect(0, 0, 0, 0); overlay_set_keyboard(true); }
		overlay_redraw();
	}
	else if (k == K_MUTE) { toggle_mute(mu); overlay_redraw(); }
	else if (k == K_MIXER) {
		char self[512];
		ssize_t sn = readlink("/proc/self/exe", self, sizeof self - 1);
		if (sn > 0) {
			self[sn] = 0;
			char *slash = strrchr(self, '/');
			if (slash) *slash = 0;
			char path[640];
			snprintf(path, sizeof path, "%s/wayhorn-mixer", self);
			if (fork() == 0) { setsid(); execl(path, path, (char *)NULL); _exit(127); }   /* the Volume Mixer */
		}
		overlay_quit();
	}
}

static int key_col(void) { return hover_col >= 0 ? hover_col : hover_mute >= 0 ? hover_mute : 0; }

static void on_axis(double dy, void *u) {
	(void)u;
	int i = key_col();
	set_volume(i, cols[i].vol + (dy > 0 ? -5 : 5));
	overlay_redraw();
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)utf8; (void)u;
	int i = key_col();
	switch (sym) {
	case XKB_KEY_Escape: overlay_quit(); return;
	case XKB_KEY_Up: case XKB_KEY_Right: set_volume(i, cols[i].vol + 5); break;
	case XKB_KEY_Down: case XKB_KEY_Left: set_volume(i, cols[i].vol - 5); break;
	case XKB_KEY_m: case XKB_KEY_M: toggle_mute(i); break;
	default: return;
	}
	overlay_redraw();
}

static void on_tick(void *u) { (void)u; if (drag_col < 0) read_state(); }

int main(int argc, char **argv) {
	if (argc > 1) anchor_x = atof(argv[1]);
	ui_init(); ui_dark_text(true);
	have_dialog = svg_open(&svg_dialog, "clock/dialog.svg");
	have_slider = svg_open(&svg_slider, "volume/slider.svg");
	have_ctl = svg_open(&svg_ctl, "volume/control.svg");
	read_state();
	static const struct overlay_ops ops = {
		.draw = draw_flyout, .motion = on_motion, .button = on_button,
		.axis = on_axis, .key = on_key, .tick = on_tick,
	};
	return overlay_main("volume", "volume-flyout", 2, &ops, NULL);
}
