/* wayhorn-uac: User Account Control, as Vista draws it. A full-screen dim ("the secure desktop") with the consent
 * dialog on top: title bar, the teal "Windows needs your permission to continue" banner with the shield, the program,
 * Details, Continue / Cancel. polkit needs a password, so it is the credential variant: the same dialog plus the user
 * and a password field (Vista's own for a standard user), with OK / Cancel.
 *
 *   wayhorn-uac --message TEXT [--action ID] [--program PATH] [--user NAME] [--icon NAME] [--error TEXT] [--prompt TEXT]
 *
 * The answer goes to stdout: "OK\n<password>\n" or "CANCEL\n" (wayhorn-polkit-agent reads it). Enter continues,
 * Esc cancels. The artwork (the shield) comes from your own Vista install: local-assets/wayhorn/uac/shield.png. */
#define _GNU_SOURCE
#include <cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "overlay.h"
#include "ui.h"

#define DW 456
#define BANNER_Y 36
#define BANNER_H 42

static struct {
	char *action, *message, *program, *user, *icon, *error, *prompt;
	bool details;
	char pw[160];
	int pwlen; bool sel;       /* sel: Ctrl+A, all of it selected */
	int hover;                       /* 1 Continue, 2 Cancel, 3 details, 4 close, 0 none */
	double ox, oy, ow, oh;           /* the dialog rectangle, set while drawing */
	cairo_surface_t *shield;
} U;

static const char *base_name(const char *p) {
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void text(cairo_t *cr, const char *font, const char *s, double x, double y, double w, int align, double r, double g, double b) {
	ui_text(cr, font, s, x, y, w, align, r, g, b, 1, false);
}

/* layout (dialog coordinates): the body grows with the credential block and the details */
static double details_h(void) { return U.details ? 74 : 0; }
static double cred_y(void) { return 150; }
static double cred_h(void) { return 104; }
static double strip_y(void) { return cred_y() + cred_h() + details_h(); }
static double dlg_h(void) { return strip_y() + 56 + 28; }

static void btn_rect(int which, double *x, double *y, double *w, double *h) {   /* 1 OK/Continue, 2 Cancel */
	*w = 79; *h = 23; *y = U.oy + strip_y() + 11;
	*x = U.ox + DW - 14 - (which == 2 ? 79 : 79 * 2 + 9);
}

static void button(cairo_t *cr, int which, const char *label, bool def) {
	double x, y, w, h;
	btn_rect(which, &x, &y, &w, &h);
	ui_button_frame(cr, x, y, w, h, ui_button_state(true, U.hover == which, false, def));
	text(cr, ui_font, label, x, y + 4, w, 1, 0, 0, 0);
}

static void draw(cairo_t *cr, int sw, int sh, void *user) {
	(void)user;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.58);          /* the dimmed screen (an explicit rectangle: the overlay measures the ink it draws) */
	cairo_rectangle(cr, 0, 0, sw, sh);
	cairo_fill(cr);

	double H = dlg_h();
	U.ox = floor((sw - DW) / 2.0); U.oy = floor((sh - H) / 2.0); U.ow = DW; U.oh = H;
	double X = U.ox, Y = U.oy;

	/* shadow + glass frame + title bar */
	for (int i = 6; i >= 1; i--) {
		rounded(cr, X - i, Y - i + 3, DW + 2 * i, H + 2 * i, 6 + i);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.05);
		cairo_fill(cr);
	}
	rounded(cr, X, Y, DW, H, 6);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, Y, 0, Y + BANNER_Y);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.70, 0.80, 0.92);
	cairo_pattern_add_color_stop_rgb(g, 1, 0.86, 0.91, 0.97);
	cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	rounded(cr, X + 0.5, Y + 0.5, DW - 1, H - 1, 6);
	cairo_set_source_rgb(cr, 0.35, 0.45, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	text(cr, ui_font, "User Account Control", X + 12, Y + 9, 300, 0, 0, 0, 0);
	/* close button */
	{
		double cx = X + DW - 8 - 42, cy = Y + 2;
		rounded(cr, cx + 0.5, cy + 0.5, 41, 17, 3);
		cairo_pattern_t *cg = cairo_pattern_create_linear(0, cy, 0, cy + 18);
		cairo_pattern_add_color_stop_rgb(cg, 0, U.hover == 4 ? 0.95 : 0.85, 0.45, 0.40);
		cairo_pattern_add_color_stop_rgb(cg, 1, 0.70, 0.20, 0.15);
		cairo_set_source(cr, cg); cairo_fill_preserve(cr); cairo_pattern_destroy(cg);
		cairo_set_source_rgb(cr, 0.4, 0.15, 0.12); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 2);
		cairo_move_to(cr, cx + 16, cy + 5); cairo_line_to(cr, cx + 26, cy + 13);
		cairo_move_to(cr, cx + 26, cy + 5); cairo_line_to(cr, cx + 16, cy + 13);
		cairo_stroke(cr);
	}

	/* the client area is white with the teal banner on top */
	cairo_rectangle(cr, X + 7, Y + BANNER_Y, DW - 14, H - BANNER_Y - 7);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	g = cairo_pattern_create_linear(X + 7, 0, X + DW - 7, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 4 / 255.0, 81 / 255.0, 130 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1, 28 / 255.0, 119 / 255.0, 133 / 255.0);
	cairo_rectangle(cr, X + 7, Y + BANNER_Y, DW - 14, BANNER_H);
	cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	if (U.shield) {
		double iw = cairo_image_surface_get_width(U.shield), ih = cairo_image_surface_get_height(U.shield);
		cairo_set_source_surface(cr, U.shield, X + 15, Y + BANNER_Y + (BANNER_H - ih) / 2);
		cairo_paint(cr);
		(void)iw;
	}
	text(cr, "Segoe UI 12", "Windows needs your permission to continue", X + 56, Y + BANNER_Y + 9, DW - 70, 0, 1, 1, 1);

	/* what is asking */
	text(cr, ui_font, "If you started this action, continue.", X + 22, Y + 92, DW - 40, 0, 0, 0, 0);
	cairo_surface_t *ic = ui_icon_or_app(U.icon ? U.icon : "", 32);
	if (ic) { cairo_set_source_surface(cr, ic, X + 46, Y + 114); cairo_paint(cr); }
	const char *name = U.program && *U.program ? base_name(U.program) : (U.message ? U.message : "A program");
	text(cr, ui_font, name, X + 102, Y + 114, DW - 120, 0, 0, 0, 0);
	text(cr, ui_font, U.program && *U.program ? "Unverified publisher" : "Administrative task", X + 102, Y + 131, DW - 120, 0, 0.1, 0.1, 0.1);

	/* credentials: polkit asks for a password */
	double cy = Y + cred_y();
	cairo_rectangle(cr, X + 7, cy, DW - 14, 1);
	cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_fill(cr);
	text(cr, ui_font, U.prompt && *U.prompt ? U.prompt : "To continue, type your password, and then click OK.", X + 22, cy + 10, DW - 44, 0, 0, 0, 0);
	cairo_surface_t *uic = ui_icon_or_app("user-identity", 32);
	if (uic) { cairo_set_source_surface(cr, uic, X + 26, cy + 38); cairo_paint(cr); }
	text(cr, ui_font_bold, U.user ? U.user : "", X + 70, cy + 36, 150, 0, 0, 0, 0);
	double fx = X + 70, fy = cy + 55, fw = 230, fh = 22;
	cairo_rectangle(cr, fx + 0.5, fy + 0.5, fw, fh);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.55, 0.62, 0.72); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (U.pwlen == 0) text(cr, ui_font, "Password", fx + 6, fy + 3, fw - 8, 0, 0.55, 0.55, 0.55);
	else {
		char dots[200] = "";
		for (int i = 0; i < U.pwlen && i < 40; i++) strcat(dots, "\xe2\x97\x8f");
		if (U.sel) { ui_set_highlight(cr); cairo_rectangle(cr, fx + 4, fy + 3, fmin(ui_text_width(ui_font, dots) + 4, fw - 7), fh - 5); cairo_fill(cr); }
		text(cr, ui_font, dots, fx + 6, fy + 3, fw - 8, 0, U.sel, U.sel, U.sel);
	}
	if (U.error && *U.error) text(cr, ui_font, U.error, X + 70, cy + 82, DW - 90, 0, 0.78, 0.12, 0.10);

	/* details */
	double sy = Y + strip_y();
	if (U.details) {
		cairo_rectangle(cr, X + 7, Y + cred_y() + cred_h(), DW - 14, details_h());
		cairo_set_source_rgb(cr, 0.98, 0.98, 0.98); cairo_fill(cr);
		double dy = Y + cred_y() + cred_h() + 8;
		char line[480];
		snprintf(line, sizeof line, "Action: %s", U.action ? U.action : "");
		text(cr, ui_font, line, X + 22, dy, DW - 44, 0, 0.1, 0.1, 0.1);
		snprintf(line, sizeof line, "Program: %s", U.program && *U.program ? U.program : "(not specified)");
		text(cr, ui_font, line, X + 22, dy + 20, DW - 44, 0, 0.1, 0.1, 0.1);
		snprintf(line, sizeof line, "%s", U.message ? U.message : "");
		text(cr, ui_font, line, X + 22, dy + 40, DW - 44, 0, 0.1, 0.1, 0.1);
	}
	/* the grey strip: Details, OK, Cancel */
	cairo_rectangle(cr, X + 7, sy, DW - 14, 45);
	ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, X + 7, sy, DW - 14, 1);
	cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_fill(cr);
	{ /* the round Details chevron */
		double cx = X + 22, cyc = sy + 22.5;
		cairo_new_path(cr);
		cairo_arc(cr, cx, cyc, 8.5, 0, 2 * M_PI);
		cairo_pattern_t *dg = cairo_pattern_create_linear(0, cyc - 9, 0, cyc + 9);
		cairo_pattern_add_color_stop_rgb(dg, 0, 1, 1, 1);
		cairo_pattern_add_color_stop_rgb(dg, 1, U.hover == 3 ? 0.80 : 0.86, 0.90, 0.97);
		cairo_set_source(cr, dg); cairo_fill_preserve(cr); cairo_pattern_destroy(dg);
		cairo_set_source_rgb(cr, 0.45, 0.50, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.15, 0.20, 0.30); cairo_set_line_width(cr, 2);
		if (U.details) { cairo_move_to(cr, cx - 3.5, cyc + 2); cairo_line_to(cr, cx, cyc - 2); cairo_line_to(cr, cx + 3.5, cyc + 2); }
		else { cairo_move_to(cr, cx - 3.5, cyc - 2); cairo_line_to(cr, cx, cyc + 2); cairo_line_to(cr, cx + 3.5, cyc - 2); }
		cairo_stroke(cr);
	}
	text(cr, ui_font, "Details", X + 38, sy + 14, 80, 0, 0, 0, 0);
	button(cr, 1, "OK", U.pwlen > 0);
	button(cr, 2, "Cancel", U.pwlen == 0);
	/* footer */
	cairo_rectangle(cr, X + 7, sy + 45, DW - 14, 1);
	cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_fill(cr);
	cairo_rectangle(cr, X + 7, sy + 46, DW - 14, 28 + 6);
	ui_set_face(cr); cairo_fill(cr);
	text(cr, ui_font, "User Account Control helps stop unauthorized changes to your computer.", X + 15, sy + 55, DW - 30, 0, 0, 0, 0);
}

static bool in(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static int hit(double x, double y) {
	double bx, by, bw, bh;
	btn_rect(1, &bx, &by, &bw, &bh); if (in(x, y, bx, by, bw, bh)) return 1;
	btn_rect(2, &bx, &by, &bw, &bh); if (in(x, y, bx, by, bw, bh)) return 2;
	if (in(x, y, U.ox + 12, U.oy + strip_y() + 8, 90, 28)) return 3;
	if (in(x, y, U.ox + DW - 50, U.oy + 2, 42, 18)) return 4;
	return 0;
}

static void answer_ok(void) {
	if (U.pwlen == 0) return;
	printf("OK\n%s\n", U.pw);
	fflush(stdout);
	overlay_quit();
}
static void answer_cancel(void) {
	printf("CANCEL\n");
	fflush(stdout);
	overlay_quit();
}

static void motion(double x, double y, void *user) {
	(void)user;
	int h = hit(x, y);
	if (h != U.hover) { U.hover = h; overlay_redraw(); }
}

static void on_button(bool pressed, uint32_t button, double x, double y, void *user) {
	(void)user; (void)button;
	if (!pressed) return;
	int h = hit(x, y);
	if (h == 1) answer_ok();
	else if (h == 2 || h == 4) answer_cancel();
	else if (h == 3) { U.details = !U.details; overlay_redraw(); }
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *user) {
	(void)user;
	bool ctrl = overlay_mods() & 1, back = sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete;
	if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) { U.sel = U.pwlen > 0; overlay_redraw(); }
	else if ((ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U || sym == XKB_KEY_BackSpace)) || (U.sel && back)) { explicit_bzero(U.pw, sizeof U.pw); U.pwlen = 0; U.sel = false; overlay_redraw(); }   /* all of it at once */
	else if (sym == XKB_KEY_Escape) answer_cancel();
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) answer_ok();
	else if (sym == XKB_KEY_BackSpace) {
		while (U.pwlen > 0 && (U.pw[U.pwlen - 1] & 0xc0) == 0x80) U.pwlen--;   /* a UTF-8 character at a time */
		if (U.pwlen > 0) U.pwlen--;
		U.pw[U.pwlen] = 0;
		overlay_redraw();
	} else if (!ctrl && utf8 && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f) {
		if (U.sel) { explicit_bzero(U.pw, sizeof U.pw); U.pwlen = 0; U.sel = false; }
		size_t n = strlen(utf8);
		if (U.pwlen + n < sizeof U.pw - 1) { memcpy(U.pw + U.pwlen, utf8, n); U.pwlen += n; U.pw[U.pwlen] = 0; overlay_redraw(); }
	}
}

int main(int argc, char **argv) {
	for (int i = 1; i + 1 < argc; i += 2) {
		char *v = argv[i + 1];
		if (!strcmp(argv[i], "--action")) U.action = v;
		else if (!strcmp(argv[i], "--message")) U.message = v;
		else if (!strcmp(argv[i], "--program")) U.program = v;
		else if (!strcmp(argv[i], "--user")) U.user = v;
		else if (!strcmp(argv[i], "--icon")) U.icon = v;
		else if (!strcmp(argv[i], "--error")) U.error = v;
		else if (!strcmp(argv[i], "--prompt")) U.prompt = v;
	}
	ui_init();
	ui_play_sound("WindowsUAC");
	char p[700];
	snprintf(p, sizeof p, "%s/uac/shield.png", ui_assets_dir());
	U.shield = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(U.shield) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(U.shield); U.shield = NULL; }
	static const struct overlay_ops ops = { .draw = draw, .motion = motion, .button = on_button, .key = on_key };
	int rc = overlay_main("uac", "uac", 3, &ops, NULL);   /* the overlay layer; "uac" has no wayhorn- prefix: no blur behind the dim */
	return rc;
}
