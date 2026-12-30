/* wayhorn-cmd: the Vista Command Prompt (conhost), native: libvterm for the terminal, Wayhorn's own drawing for the window
 * (no GTK, no VTE). Measured in the VM (docs/reference-notepad-cmd.md in the dev tree):
 *   80 x 25 cells of 8 x 12 (Vista's Terminal raster font, converted to local-assets/wayhorn/fonts/wayhorn-raster-8x12.ttf),
 *   (192,192,192) on black, the 16 console colours, a small underline cursor, the scroll bar on the right, 300 lines kept;
 *   a selection is a rectangle drawn in inverted colours, and the title reads "Mark ...", "Select ..." or "Scroll ..." while
 *   one is on; right-click opens the Edit menu (Mark, Copy, Paste, Select All, Scroll, Find).
 * It runs bash or zsh underneath (your login shell when it is zsh; WAYHORN_CMD_SHELL=bash|zsh picks one) with a private
 * start-up file that gives the C:\Users\Name> prompt, cls, dir and the banner, so everything Linux keeps working.
 *   wayhorn-cmd --run "command line"              the Start menu's search: waits for Enter when the command was over at once
 *   wayhorn-cmd [--cwd DIR] [command args...]     a command instead of the shell (the window closes when it ends)
 * Ctrl + wheel, Ctrl++ and Ctrl+- make the text larger and smaller (kept for the next windows), Ctrl+0 puts it back.
 * Keys: Ctrl+Shift+C / Ctrl+Insert copy, Ctrl+Shift+V / Shift+Insert paste, Shift+PgUp/PgDn scroll, Alt+Enter full screen. */
#define _GNU_SOURCE
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vterm.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static void col(cairo_t *cr, uint32_t rgb) { cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0); }
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

static int CW = 8, CH = 12;                   /* a cell: the font's */
#define SB_W 17

/* ---------- settings (the Properties dialog; ~/.config/wayhorn/cmd) ---------- */
static struct conf {
	char font[32];                            /* "raster" or "Lucida Console" */
	int mult;                                 /* the raster font enlarged this many times (Ctrl + wheel) */
	int rw, rh, tt_size;                      /* the raster size (8x12), the TrueType size in pixels */
	int cursor;                               /* 0 small (25%), 1 medium (50%), 2 large (100%) */
	int hist_size, hist_bufs, discard_dups, quickedit, insert;
	int buf_w, buf_h, win_w, win_h;
	int scr_text, scr_bg, pop_text, pop_bg;   /* console colour indices (0 black, 1 navy... 15 white) */
	uint32_t pal[16];                         /* in the console's order */
} C = { "raster", 1, 8, 12, 14, 0, 50, 4, 0, 0, 1, 80, 300, 80, 25, 7, 0, 5, 15,
	{ 0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xc0c0c0, 0x808080, 0x0000ff, 0x00ff00, 0x00ffff, 0xff0000, 0xff00ff, 0xffff00, 0xffffff } };
static const int con2ansi[16] = { 0, 4, 2, 6, 1, 5, 3, 7, 8, 12, 10, 14, 9, 13, 11, 15 };   /* the console's colour order to ANSI's */
static void conf_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/cmd", g_get_home_dir()); }
static void conf_load(void) {
	char p[600], l[256]; conf_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0; int v, a, b; unsigned int x;
		if (!strncmp(l, "font=", 5)) snprintf(C.font, sizeof C.font, "%s", l + 5);
		else if (sscanf(l, "raster=%dx%d", &a, &b) == 2) { C.rw = a; C.rh = b; }
		else if (sscanf(l, "size=%d", &v) == 1) C.tt_size = v;
		else if (sscanf(l, "mult=%d", &v) == 1) C.mult = v < 1 ? 1 : v > 4 ? 4 : v;
		else if (sscanf(l, "cursor=%d", &v) == 1) C.cursor = v;
		else if (sscanf(l, "histsize=%d", &v) == 1) C.hist_size = v;
		else if (sscanf(l, "histbufs=%d", &v) == 1) C.hist_bufs = v;
		else if (sscanf(l, "discarddups=%d", &v) == 1) C.discard_dups = v;
		else if (sscanf(l, "quickedit=%d", &v) == 1) C.quickedit = v;
		else if (sscanf(l, "insert=%d", &v) == 1) C.insert = v;
		else if (sscanf(l, "buffer=%dx%d", &a, &b) == 2) { C.buf_w = a; C.buf_h = b; }
		else if (sscanf(l, "window=%dx%d", &a, &b) == 2) { C.win_w = a; C.win_h = b; }
		else if (sscanf(l, "screen=%d,%d", &a, &b) == 2) { C.scr_text = a & 15; C.scr_bg = b & 15; }
		else if (sscanf(l, "popup=%d,%d", &a, &b) == 2) { C.pop_text = a & 15; C.pop_bg = b & 15; }
		else if (sscanf(l, "color%d=%x", &v, &x) == 2 && v >= 0 && v < 16) C.pal[v] = x & 0xffffff;
	}
	fclose(f);
	if (C.buf_h < 25) C.buf_h = 25;
	if (C.buf_h > 9999) C.buf_h = 9999;
}
static void conf_save(void) {
	char p[600]; conf_path(p, sizeof p); char *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0755); g_free(d);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "font=%s\nraster=%dx%d\nmult=%d\nsize=%d\ncursor=%d\nhistsize=%d\nhistbufs=%d\ndiscarddups=%d\nquickedit=%d\ninsert=%d\nbuffer=%dx%d\nwindow=%dx%d\nscreen=%d,%d\npopup=%d,%d\n",
		C.font, C.rw, C.rh, C.mult, C.tt_size, C.cursor, C.hist_size, C.hist_bufs, C.discard_dups, C.quickedit, C.insert, C.buf_w, C.buf_h, C.win_w, C.win_h, C.scr_text, C.scr_bg, C.pop_text, C.pop_bg);
	for (int i = 0; i < 16; i++) fprintf(f, "color%d=%06x\n", i, C.pal[i]);
	fclose(f);
}
static uint32_t pal[16];                       /* ANSI order, from C.pal */
static void pal_sync(void) { for (int i = 0; i < 16; i++) pal[con2ansi[i]] = C.pal[i]; }


static struct {
	struct wl_display *dpy; struct wl_compositor *comp; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *ptr; struct wl_keyboard *kbd; struct xdg_wm_base *wm;
	struct wl_data_device_manager *ddm; struct wl_data_device *ddev;
	struct wl_surface *surf; struct xdg_surface *xs; struct xdg_toplevel *top;
	int w, h; bool configured, dirty, running, fullscreen, activated;
} G;
static uint32_t last_serial;

/* ---------- the terminal ---------- */

static VTerm *vt; static VTermScreen *vs; static int cols = 80, rows = 25;
static int pty_fd = -1; static pid_t child;
struct sbline { int n; VTermScreenCell *c; };
static struct sbline *sb; static int sb_n, sb_head, SB_MAX = 275;   /* a ring: the oldest at sb_head; the screen buffer less the window */
static int vofs;                                /* lines scrolled back from the bottom */
static VTermPos cpos; static bool cvis = true, cblink_on = true; static long cblink_t;
static int mouse_mode;
static char base_title[512] = "Command Prompt";
static int mode;                                /* 0, 1 Mark, 2 Select, 3 Scroll */

static struct sbline *sb_at(int i) { return &sb[(sb_head + i) % SB_MAX]; }   /* 0 = the oldest kept */
static int cb_damage(VTermRect r, void *u) { (void)r; (void)u; G.dirty = true; return 1; }
static int cb_movecursor(VTermPos p, VTermPos o, int visible, void *u) { (void)o; (void)u; cpos = p; cvis = visible; cblink_on = true; cblink_t = now_ms(); G.dirty = true; return 1; }
static int cb_settermprop(VTermProp p, VTermValue *v, void *u) {
	(void)u;
	if (p == VTERM_PROP_CURSORVISIBLE) cvis = v->boolean;
	else if (p == VTERM_PROP_MOUSE) mouse_mode = v->number;
	G.dirty = true; return 1;
}
static int cb_bell(void *u) { (void)u; return 1; }
static int cb_pushline(int n, const VTermScreenCell *cells, void *u) {
	(void)u;
	struct sbline *l;
	if (sb_n < SB_MAX) l = sb_at(sb_n++);
	else { l = sb_at(0); free(l->c); sb_head = (sb_head + 1) % SB_MAX; l = sb_at(SB_MAX - 1); }
	l->n = n; l->c = malloc(sizeof *cells * (size_t)n); memcpy(l->c, cells, sizeof *cells * (size_t)n);
	if (vofs) vofs = vofs + 1 > sb_n ? sb_n : vofs + 1;   /* a view scrolled back stays on the same lines */
	return 1;
}
static int cb_popline(int n, VTermScreenCell *cells, void *u) {
	(void)u;
	if (!sb_n) return 0;
	struct sbline *l = sb_at(sb_n - 1);
	for (int i = 0; i < n; i++) { if (i < l->n) cells[i] = l->c[i]; else { memset(&cells[i], 0, sizeof cells[i]); cells[i].width = 1; cells[i].fg = l->n ? l->c[0].fg : cells[i].fg; } }
	free(l->c); l->c = NULL; sb_n--;
	return 1;
}
static int cb_sbclear(void *u) { (void)u; for (int i = 0; i < sb_n; i++) { free(sb_at(i)->c); sb_at(i)->c = NULL; } sb_n = sb_head = 0; vofs = 0; return 1; }
static const VTermScreenCallbacks scb = { .damage = cb_damage, .movecursor = cb_movecursor, .settermprop = cb_settermprop, .bell = cb_bell,
	.sb_pushline = cb_pushline, .sb_popline = cb_popline, .sb_clear = cb_sbclear };
static void out_cb(const char *s, size_t n, void *u) {
	(void)u;
	while (n > 0 && pty_fd >= 0) { ssize_t w = write(pty_fd, s, n); if (w < 0) { if (errno == EINTR || errno == EAGAIN) { struct pollfd pf = { pty_fd, POLLOUT, 0 }; poll(&pf, 1, 100); continue; } break; } s += w; n -= (size_t)w; }
}
static void term_resize(int c, int r) {
	if (c < 2) c = 2;
	if (r < 1) r = 1;
	if (c == cols && r == rows) return;
	cols = c; rows = r;
	vterm_set_size(vt, rows, cols);
	struct winsize ws = { (unsigned short)rows, (unsigned short)cols, (unsigned short)(cols * CW), (unsigned short)(rows * CH) };
	if (pty_fd >= 0) ioctl(pty_fd, TIOCSWINSZ, &ws);
	G.dirty = true;
}

/* the shell's start-up file: the user's own bashrc first, then the Command Prompt prompt, aliases and banner */
static char *write_rc(void) {
	const char *rt = g_get_user_runtime_dir();
	char *p = g_strdup_printf("%s/wayhorn-cmd-%d.rc", rt ? rt : "/tmp", (int)getpid());
	FILE *f = fopen(p, "w");
	if (!f) { g_free(p); return NULL; }
	fputs(
		"[ -f ~/.bashrc ] && . ~/.bashrc\n"
		"__wh_prompt() {\n"
		"  local p=\"$PWD\"\n"
		"  case \"$p\" in \"$HOME\"|\"$HOME\"/*) p=\"C:\\\\Users\\\\${USER^}${p#$HOME}\";; *) p=\"C:$p\";; esac\n"
		"  p=\"${p//\\//\\\\}\"\n"
		"  [ \"$p\" = \"C:\" ] && p='C:\\'\n"
		"  __wh_p=\"$p\"; PS1='${__wh_p}>'\n"   /* by name: a folder called $(...) must not run */
		"}\n"
		"PROMPT_COMMAND=__wh_prompt\n"
		"alias cls=clear dir='ls -la --color=never' md=mkdir rd=rmdir ren=mv copy=cp move=mv del=rm type=cat\n"
		"bind 'set completion-ignore-case on' 2>/dev/null\n"
		"shopt -s nocaseglob 2>/dev/null\n"
		"cd() { builtin cd \"$@\" 2>/dev/null && return 0; local d; d=$(find . -maxdepth 1 -type d -iname \"${1%/}\" 2>/dev/null | head -1); "
		"if [ -n \"$d\" ]; then builtin cd \"$d\"; else builtin cd \"$@\"; fi; }\n"
		"printf 'Microsoft Windows [Version 6.0.6000]\\nCopyright (c) 2006 Microsoft Corporation.  All rights reserved.\\n\\n'\n"
		"rm -f \"${BASH_SOURCE[0]}\"\n", f);
	fprintf(f, "HISTSIZE=%d\n%s", C.hist_size, C.discard_dups ? "HISTCONTROL=erasedups\n" : "");   /* Command History, from the Properties */
	fclose(f);
	return p;
}
/* zsh: a private ZDOTDIR whose files load the user's own first and then add the Command Prompt look (deleted once read) */
static char *write_zdotdir(void) {
	const char *rt = g_get_user_runtime_dir();
	char *dir = g_strdup_printf("%s/wayhorn-cmd-zsh-XXXXXX", rt ? rt : "/tmp");
	if (!mkdtemp(dir)) { g_free(dir); return NULL; }
	char *p = g_build_filename(dir, ".zshenv", NULL); FILE *f = fopen(p, "w"); g_free(p);
	if (!f) return dir;
	fputs("[[ -f \"$HOME/.zshenv\" ]] && source \"$HOME/.zshenv\"\n", f); fclose(f);
	p = g_build_filename(dir, ".zshrc", NULL); f = fopen(p, "w"); g_free(p);
	if (!f) return dir;
	fputs(
		"_wh_dir=\"$ZDOTDIR\"\n"
		"export ZDOTDIR=\"$HOME\"\n"
		"[[ -f \"$HOME/.zshrc\" ]] && source \"$HOME/.zshrc\"\n"
		"setopt PROMPT_SUBST NO_CASE_GLOB\n"
		"__wh_prompt() {\n"
		"  local p=\"$PWD\" u=\"${(C)USER}\"\n"
		"  case \"$p\" in \"$HOME\"|\"$HOME\"/*) p=\"C:\\\\Users\\\\${u}${p#$HOME}\";; *) p=\"C:$p\";; esac\n"
		"  p=\"${p//\\//\\\\}\"\n"
		"  [[ \"$p\" == 'C:' ]] && p='C:\\'\n"
		"  __wh_p=\"${p//\\%/%%}\"; PROMPT='${__wh_p}>'; RPROMPT=''; RPS1=''\n"
		"}\n"
		"precmd_functions=(${precmd_functions:#__wh_prompt} __wh_prompt)\n"
		"alias cls=clear dir='ls -la --color=never' md=mkdir rd=rmdir ren=mv copy=cp move=mv del=rm type=cat\n"
		"zstyle ':completion:*' matcher-list 'm:{a-zA-Z}={A-Za-z}' 2>/dev/null\n"
		"cd() { builtin cd \"$@\" 2>/dev/null && return 0; local d; d=$(find . -maxdepth 1 -type d -iname \"${1%/}\" 2>/dev/null | head -1); "
		"if [[ -n \"$d\" ]]; then builtin cd \"$d\"; else builtin cd \"$@\"; fi; }\n"
		"printf 'Microsoft Windows [Version 6.0.6000]\\nCopyright (c) 2006 Microsoft Corporation.  All rights reserved.\\n\\n'\n"
		"rm -rf \"$_wh_dir\"; unset _wh_dir\n", f);
	fprintf(f, "HISTSIZE=%d\n%s", C.hist_size, C.discard_dups ? "setopt HIST_IGNORE_ALL_DUPS\n" : "");
	fclose(f);
	return dir;
}
static bool want_zsh(void) {
	const char *e = getenv("WAYHORN_CMD_SHELL");
	char *z = g_find_program_in_path("zsh"); bool have = z != NULL; g_free(z);
	if (e && *e) return !strcmp(e, "zsh") && have;
	const char *sh = getenv("SHELL");
	return sh && g_str_has_suffix(sh, "/zsh") && have;
}
static void spawn_shell(const char *dir, char **cmd) {
	struct winsize ws = { (unsigned short)rows, (unsigned short)cols, (unsigned short)(cols * CW), (unsigned short)(rows * CH) };
	char *zdir = NULL, *rc = NULL; bool zsh = false;
	if (!cmd) { zsh = want_zsh(); if (zsh) zdir = write_zdotdir(); else rc = write_rc(); }
	child = forkpty(&pty_fd, NULL, NULL, &ws);
	if (child == 0) {
		if (dir && chdir(dir) != 0) { if (chdir(g_get_home_dir()) != 0) {} } else if (!dir && chdir(g_get_home_dir()) != 0) {}
		setenv("TERM", "xterm-256color", 1); setenv("COLORTERM", "truecolor", 1);
		unsetenv("WAYHORN_CMD_SHELL");
		signal(SIGPIPE, SIG_DFL);
		if (cmd) { execvp(cmd[0], cmd); _exit(127); }
		if (zsh) { if (zdir) setenv("ZDOTDIR", zdir, 1); execlp("zsh", "zsh", "-i", (char *)NULL); }
		execlp("bash", "bash", "--rcfile", rc ? rc : "/dev/null", "-i", (char *)NULL);
		execl("/bin/sh", "sh", "-i", (char *)NULL);
		_exit(127);
	}
	g_free(zdir); g_free(rc);
	if (pty_fd >= 0) fcntl(pty_fd, F_SETFL, fcntl(pty_fd, F_GETFL) | O_NONBLOCK);
}

/* ---------- a cell of the view (the scroll-back above the screen) ---------- */

static int total_lines(void) { return sb_n + rows; }
static bool cell_at(int line, int c, VTermScreenCell *out) {   /* line: 0 = the oldest kept */
	memset(out, 0, sizeof *out); out->width = 1;
	if (line < sb_n) { struct sbline *l = sb_at(line); if (c < l->n) { *out = l->c[c]; return true; } return false; }
	VTermPos p = { line - sb_n, c }; if (p.row >= rows || c >= cols) return false;
	vterm_screen_get_cell(vs, p, out); return true;
}
static uint32_t rgb_of(VTermColor *c, bool fg, bool bold) {
	if (VTERM_COLOR_IS_DEFAULT_FG(c) && fg) return C.pal[bold && C.scr_text < 8 ? C.scr_text + 8 : C.scr_text];   /* Screen Text, Screen Background */
	if (VTERM_COLOR_IS_DEFAULT_BG(c) && !fg) return C.pal[C.scr_bg];
	if (VTERM_COLOR_IS_INDEXED(c)) { int i = c->indexed.idx; if (i < 16) return pal[fg && bold && i < 8 ? i + 8 : i]; }
	VTermColor x = *c; vterm_screen_convert_color_to_rgb(vs, &x);
	return (uint32_t)x.rgb.red << 16 | (uint32_t)x.rgb.green << 8 | x.rgb.blue;
}

/* ---------- selection (a rectangle, as conhost's) ---------- */

static bool sel_on; static int sel_l0, sel_c0, sel_l1, sel_c1;   /* lines in the view's numbering, columns */
static bool in_sel(int line, int c) {
	if (!sel_on) return false;
	int la = sel_l0 < sel_l1 ? sel_l0 : sel_l1, lb = sel_l0 < sel_l1 ? sel_l1 : sel_l0, ca = sel_c0 < sel_c1 ? sel_c0 : sel_c1, cb = sel_c0 < sel_c1 ? sel_c1 : sel_c0;
	return line >= la && line <= lb && c >= ca && c <= cb;
}
static char *sel_text(void) {
	int la = sel_l0 < sel_l1 ? sel_l0 : sel_l1, lb = sel_l0 < sel_l1 ? sel_l1 : sel_l0, ca = sel_c0 < sel_c1 ? sel_c0 : sel_c1, cb = sel_c0 < sel_c1 ? sel_c1 : sel_c0;
	GString *s = g_string_new(NULL);
	for (int l = la; l <= lb; l++) {
		GString *line = g_string_new(NULL);
		for (int c = ca; c <= cb; c++) {
			VTermScreenCell cell; cell_at(l, c, &cell);
			if (!cell.chars[0]) g_string_append_c(line, ' ');
			else for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k]; k++) g_string_append_unichar(line, cell.chars[k]);
			if (cell.width > 1) c += cell.width - 1;
		}
		while (line->len && line->str[line->len - 1] == ' ') g_string_truncate(line, line->len - 1);   /* conhost trims the line ends */
		g_string_append(s, line->str); if (l < lb) g_string_append(s, "\n");
		g_string_free(line, TRUE);
	}
	return g_string_free(s, FALSE);
}

/* ---------- clipboard ---------- */

static struct wl_data_offer *sel_offer; static struct wl_data_source *clip_src; static char *clip_own;
static void offer_mime(void *d, struct wl_data_offer *o, const char *m) { (void)d; (void)o; (void)m; }
static void offer_src(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_act(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_l = { offer_mime, offer_src, offer_act };
static void dd_offer(void *d, struct wl_data_device *dv, struct wl_data_offer *o) { (void)d; (void)dv; wl_data_offer_add_listener(o, &offer_l, NULL); }
static void dd_enter(void *d, struct wl_data_device *dv, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) { (void)d; (void)dv; (void)s; (void)sf; (void)x; (void)y; (void)o; }
static void dd_leave(void *d, struct wl_data_device *dv) { (void)d; (void)dv; }
static void dd_motion(void *d, struct wl_data_device *dv, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)dv; (void)t; (void)x; (void)y; }
static void dd_drop(void *d, struct wl_data_device *dv) { (void)d; (void)dv; }
static void dd_selection(void *d, struct wl_data_device *dv, struct wl_data_offer *o) { (void)d; (void)dv; if (sel_offer && sel_offer != o) wl_data_offer_destroy(sel_offer); sel_offer = o; }
static const struct wl_data_device_listener dd_l = { dd_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };
static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *m, int fd) { (void)d; (void)s; (void)m; if (clip_own) { size_t n = strlen(clip_own), off = 0; while (off < n) { ssize_t w = write(fd, clip_own + off, n - off); if (w <= 0) break; off += (size_t)w; } } close(fd); }
static void src_cancelled(void *d, struct wl_data_source *s) { (void)d; if (s == clip_src) clip_src = NULL; wl_data_source_destroy(s); }
static void src_noop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_l = { src_target, src_send, src_cancelled, src_noop, src_noop, src_action };
static void set_title(void);
static void copy_selection(void) {
	if (!sel_on || !G.ddm || !G.ddev) return;
	g_free(clip_own); clip_own = sel_text();
	clip_src = wl_data_device_manager_create_data_source(G.ddm); wl_data_source_add_listener(clip_src, &src_l, NULL);
	static const char *mimes[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING" };
	for (int i = 0; i < 5; i++) wl_data_source_offer(clip_src, mimes[i]);
	wl_data_device_set_selection(G.ddev, clip_src, last_serial);
	sel_on = false; mode = 0; set_title(); G.dirty = true;     /* copying ends the selection, as Enter does in conhost */
}
static void paste(void) {
	char *s = NULL;
	if (clip_src && clip_own) s = g_strdup(clip_own);
	else if (sel_offer) {
		int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return;
		wl_data_offer_receive(sel_offer, "text/plain;charset=utf-8", fds[1]); close(fds[1]); wl_display_flush(G.dpy);
		GString *o = g_string_new(NULL); long until = now_ms() + 1500;
		for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; long left = until - now_ms(); if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break; char b[4096]; ssize_t n = read(fds[0], b, sizeof b); if (n <= 0) break; g_string_append_len(o, b, n); }
		close(fds[0]); s = g_string_free(o, FALSE);
	}
	if (!s) return;
	vterm_keyboard_start_paste(vt);
	for (const char *p = s; *p; p = g_utf8_next_char(p)) { gunichar c = g_utf8_get_char_validated(p, -1); if (c == (gunichar)-1 || c == (gunichar)-2) break; if (c == '\n') { if (p > s && p[-1] == '\r') continue; c = '\r'; } vterm_keyboard_unichar(vt, c, VTERM_MOD_NONE); }
	vterm_keyboard_end_paste(vt);
	g_free(s); vofs = 0; G.dirty = true;
}

/* ---------- drawing ---------- */

struct buf { void *data; size_t size; struct wl_buffer *wb; };
static void buf_release(void *d, struct wl_buffer *b) { struct buf *bf = d; munmap(bf->data, bf->size); wl_buffer_destroy(b); free(bf); }
static const struct wl_buffer_listener buf_listener = { buf_release };
static PangoFontDescription *fdesc; static cairo_font_options_t *fopts;
static void colors_apply(void) {               /* the palette and the screen's colours to the terminal */
	pal_sync();
	VTermState *st = vterm_obtain_state(vt);
	for (int i = 0; i < 16; i++) { VTermColor c; vterm_color_rgb(&c, (pal[i] >> 16) & 255, (pal[i] >> 8) & 255, pal[i] & 255); vterm_state_set_palette_color(st, i, &c); }
	VTermColor fg, bg; uint32_t f = C.pal[C.scr_text], b = C.pal[C.scr_bg];
	vterm_color_rgb(&fg, (f >> 16) & 255, (f >> 8) & 255, f & 255); vterm_color_rgb(&bg, (b >> 16) & 255, (b >> 8) & 255, b & 255);
	vterm_screen_set_default_colors(vs, &fg, &bg);
	G.dirty = true;
}

/* Vista's raster console fonts, read from the .fon files themselves (local-assets/wayhorn/fonts): every glyph a bitmap,
 * drawn pixel for pixel. Code page 850 maps the 256 codes to Unicode; what the font lacks is drawn with a fallback. */
static cairo_surface_t *ratlas; static int r_ascent; static uint8_t r_code[65536]; static bool r_has[65536];
static const char *raster_file(int w, int h) {
	if (w == 8 && h == 12) return "vga850.fon";
	if (w == 8 && h == 8) return "cga80850.fon";
	if (w == 16 && h == 8) return "cga40850.fon";
	if (w == 16 && h == 12) return "ega40850.fon";
	return "app850.fon";                        /* 4x6, 5x12, 6x8, 7x12, 10x18, 12x16 */
}
static cairo_surface_t *fon_atlas(int want_w, int want_h, int *asc_out, bool map) {   /* the glyphs of one size, 256 cells in a row */
	cairo_surface_t *atlas = NULL;
	char p[700]; snprintf(p, sizeof p, "%s/fonts/%s", ui_assets_dir(), raster_file(want_w, want_h));
	gchar *d = NULL; gsize n = 0; if (!g_file_get_contents(p, &d, &n, NULL)) return NULL;
	const unsigned char *u = (const unsigned char *)d; bool ok = false;
	for (gsize off = 0; off + 0x80 < n && !ok; off++) {       /* each FNT resource: version 2 or 3, a consistent glyph table */
		if (!(u[off] == 0 && (u[off + 1] == 2 || u[off + 1] == 3))) continue;
		uint32_t size = u[off + 2] | u[off + 3] << 8 | u[off + 4] << 16 | (uint32_t)u[off + 5] << 24;
		if (size <= 0x100 || size > n - off) continue;
		int v = u[off + 1], pw = u[off + 0x56] | u[off + 0x57] << 8, ph = u[off + 0x58] | u[off + 0x59] << 8, asc = u[off + 0x4a] | u[off + 0x4b] << 8;
		int first = u[off + 0x5f], last = u[off + 0x60];
		if (ph < 4 || ph > 40 || first > last || pw != want_w || ph != want_h) continue;
		int hdr = v == 2 ? 118 : 148, step = v == 2 ? 4 : 6; bool good = true;
		for (int c = first; c <= last && good; c++) { const unsigned char *e = u + off + hdr + step * (c - first); int w = e[0] | e[1] << 8; uint32_t o = v == 2 ? (uint32_t)(e[2] | e[3] << 8) : (uint32_t)(e[2] | e[3] << 8 | e[4] << 16 | (uint32_t)e[5] << 24); if (w > 64 || o + (uint32_t)((w + 7) / 8 * ph) > size) good = false; }
		if (!good) continue;
		atlas = cairo_image_surface_create(CAIRO_FORMAT_A8, 256 * pw, ph);
		unsigned char *a = cairo_image_surface_get_data(atlas); int as = cairo_image_surface_get_stride(atlas);
		cairo_surface_flush(atlas);
		if (map) memset(r_has, 0, sizeof r_has);
		for (int c = first; c <= last; c++) {
			const unsigned char *e = u + off + hdr + step * (c - first); int w = e[0] | e[1] << 8; uint32_t o = v == 2 ? (uint32_t)(e[2] | e[3] << 8) : (uint32_t)(e[2] | e[3] << 8 | e[4] << 16 | (uint32_t)e[5] << 24);
			for (int y = 0; y < ph; y++) for (int x = 0; x < w && x < pw; x++) if (u[off + o + (x / 8) * ph + y] & (0x80 >> (x % 8))) a[y * as + c * pw + x] = 255;
			if (!map || c < 32 || c == 127) continue;
			char b = (char)c; gsize un = 0; char *utf = g_convert(&b, 1, "UTF-8", "CP850", NULL, &un, NULL);
			if (utf) { gunichar uc = g_utf8_get_char(utf); if (uc < 65536) { r_code[uc] = (uint8_t)c; r_has[uc] = true; } g_free(utf); }
		}
		if (map) { r_has[0xa0] = true; r_code[0xa0] = ' '; }
		cairo_surface_mark_dirty(atlas);
		if (asc_out) *asc_out = asc;
		ok = true;
	}
	g_free(d);
	return atlas;
}
static bool raster_load(int want_w, int want_h) {
	int asc = 0; cairo_surface_t *a = fon_atlas(want_w, want_h, &asc, true);
	if (!a) return false;
	int k = C.mult < 1 ? 1 : C.mult;
	if (k > 1) {                              /* enlarged by whole pixels: as sharp as the original */
		cairo_surface_t *b = cairo_image_surface_create(CAIRO_FORMAT_A8, 256 * want_w * k, want_h * k); cairo_t *cr = cairo_create(b);
		cairo_scale(cr, k, k); cairo_set_source_surface(cr, a, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_paint(cr); cairo_destroy(cr); cairo_surface_destroy(a); a = b;
	}
	if (ratlas) cairo_surface_destroy(ratlas);
	ratlas = a; r_ascent = asc * k; CW = want_w * k; CH = want_h * k;
	return true;
}
static bool use_raster;
static void font_apply(void) {                 /* the font of the settings: the cell size follows it */
	use_raster = !strcmp(C.font, "raster") && raster_load(C.rw, C.rh);
	if (fdesc) pango_font_description_free(fdesc);
	if (use_raster) { fdesc = pango_font_description_from_string("monospace"); pango_font_description_set_absolute_size(fdesc, CH * PANGO_SCALE * 0.8); return; }
	if (!strcmp(C.font, "raster")) { snprintf(C.font, sizeof C.font, "Lucida Console"); }   /* the .fon files are missing: TrueType */
	fdesc = pango_font_description_from_string(C.font); pango_font_description_set_absolute_size(fdesc, (C.tt_size > 4 ? C.tt_size : 14) * PANGO_SCALE);
	cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_A8, 4, 4); cairo_t *cr = cairo_create(t);
	PangoLayout *l = pango_cairo_create_layout(cr); pango_layout_set_font_description(l, fdesc);
	PangoFontMetrics *m = pango_context_get_metrics(pango_layout_get_context(l), fdesc, NULL);
	CW = PANGO_PIXELS_CEIL(pango_font_metrics_get_approximate_char_width(m)); CH = PANGO_PIXELS_CEIL(pango_font_metrics_get_ascent(m)) + PANGO_PIXELS_CEIL(pango_font_metrics_get_descent(m));
	if (CW < 2) CW = 8;
	if (CH < 4) CH = 12;
	pango_font_metrics_unref(m); g_object_unref(l); cairo_destroy(cr); cairo_surface_destroy(t);
}
static PangoLayout *glyph_layout(cairo_t *cr) {
	static PangoLayout *l; static cairo_t *for_cr;
	if (l && for_cr == cr) return l;
	if (l) g_object_unref(l);
	l = pango_cairo_create_layout(cr); for_cr = cr;
	if (use_raster) pango_cairo_context_set_font_options(pango_layout_get_context(l), fopts);   /* the fallback for what the raster lacks */
	pango_layout_set_font_description(l, fdesc);
	return l;
}
static void paint(void) {
	if (!G.configured) return;
	int w = G.w, h = G.h, stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-cmd", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; bf->wb = wb; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_RGB24, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	col(cr, C.pal[C.scr_bg]); cairo_paint(cr);
	PangoLayout *ly = glyph_layout(cr);
	int first = total_lines() - rows - vofs;      /* the view's first line */
	for (int r = 0; r < rows; r++) {
		int line = first + r;
		for (int c = 0; c < cols; c++) {
			VTermScreenCell cell; cell_at(line, c, &cell);
			bool bold = cell.attrs.bold, rev = cell.attrs.reverse ^ in_sel(line, c);
			uint32_t fg = rgb_of(&cell.fg, true, bold), bg = rgb_of(&cell.bg, false, false);
			if (rev) { uint32_t t = fg; fg = bg; bg = t; }
			int cw = cell.width > 1 ? cell.width : 1;
			if (bg != C.pal[C.scr_bg]) { col(cr, bg); cairo_rectangle(cr, c * CW, r * CH, cw * CW, CH); cairo_fill(cr); }
			uint32_t ch0 = cell.chars[0];
			if (use_raster && ch0 && ch0 < 65536 && r_has[ch0] && !cell.chars[1] && !cell.attrs.conceal && ch0 != ' ') {   /* the raster glyph, as is */
				col(cr, fg); cairo_save(cr); cairo_rectangle(cr, c * CW, r * CH, CW, CH); cairo_clip(cr);
				cairo_mask_surface(cr, ratlas, c * CW - r_code[ch0] * CW, r * CH); cairo_restore(cr);
			} else if (ch0 && ch0 != ' ' && !cell.attrs.conceal) {
				char u[32]; int n = 0; for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k] && n < 24; k++) n += g_unichar_to_utf8(cell.chars[k], u + n); u[n] = 0;
				pango_layout_set_text(ly, u, n);
				int pw, ph; pango_layout_get_pixel_size(ly, &pw, &ph);
				col(cr, fg); cairo_save(cr); cairo_rectangle(cr, c * CW, r * CH, cw * CW, CH); cairo_clip(cr);
				cairo_move_to(cr, c * CW + (pw > cw * CW ? 0 : (cw * CW - pw) / 2), r * CH + (CH - ph) / 2); pango_cairo_show_layout(cr, ly); cairo_restore(cr);
			}
			if (cell.attrs.underline) { col(cr, fg); cairo_rectangle(cr, c * CW, r * CH + CH - 1, cw * CW, 1); cairo_fill(cr); }
			c += cw - 1;
		}
	}
	/* the cursor: an underline, blinking; Small is a quarter of the cell, Medium half, Large all of it */
	if (cvis && !vofs && !mode && cblink_on && G.activated) { int chh = C.cursor == 2 ? CH : C.cursor == 1 ? CH / 2 : (CH + 3) / 4; col(cr, 0xc0c0c0); cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE); cairo_rectangle(cr, cpos.col * CW, cpos.row * CH + CH - chh, CW, chh); cairo_fill(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER); }
	if (mode == 1 && !sel_on) { col(cr, 0xffffff); cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE); cairo_rectangle(cr, sel_c1 * CW, (sel_l1 - first) * CH, CW, CH); cairo_fill(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER); }   /* Mark's block cursor */
	/* the scroll bar */
	double sx = w - SB_W, track = h - 2 * SB_W, tot = total_lines(), th = tot > rows ? fmax(17, track * rows / tot) : 0, ty = tot > rows ? (track - th) * (sb_n - vofs) / (double)sb_n : 0;
	ui_scrollbar_v(cr, sx, 0, h, ty, th, false);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surf, wb, 0, 0); wl_surface_damage_buffer(G.surf, 0, 0, w, h); wl_surface_commit(G.surf);
	G.dirty = false;
}
static void set_title(void) {
	char t[600]; snprintf(t, sizeof t, "%s%s", mode == 1 ? "Mark " : mode == 2 ? "Select " : mode == 3 ? "Scroll " : "", base_title);
	if (G.top) xdg_toplevel_set_title(G.top, t);
}

/* ---------- the Edit menu (right-click) ---------- */

enum { A_MARK = 1, A_COPY, A_PASTE, A_SELALL, A_SCROLL, A_FIND, A_PROPS };
struct mitem { const char *label, *key; int act; bool en; };
static struct { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; struct mitem it[8]; int n, w, h, hover; bool configured; } P;
#define ROW_H 20
static void paint_pop(void) {
	if (!P.configured) return;
	int stride = P.w * 4; size_t size = (size_t)stride * P.h; int fd = memfd_create("wayhorn-cmd-menu", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, P.w, P.h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; bf->wb = wb; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, P.w, P.h, stride); cairo_t *cr = cairo_create(cs);
	col(cr, 0x979797); cairo_paint(cr); col(cr, 0xf0f0f0); cairo_rectangle(cr, 1, 1, P.w - 2, P.h - 2); cairo_fill(cr);   /* conhost's menus: the classic look */
	for (int i = 0; i < P.n; i++) {
		double y = 2 + i * ROW_H; bool hot = i == P.hover && P.it[i].en;
		if (hot) { col(cr, 0x3399ff); cairo_rectangle(cr, 2, y, P.w - 4, ROW_H); cairo_fill(cr); }
		double g = !P.it[i].en ? 0.55 : hot ? 1 : 0;
		ui_text_mn(cr, ui_font, P.it[i].label, 20, y + 2, P.w - 60, 0, g, g, g, 1, false);
		if (P.it[i].key) ui_text(cr, ui_font, P.it[i].key, 20, y + 2, P.w - 34, 2, g, g, g, 1, false);
	}
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(P.surf, wb, 0, 0); wl_surface_damage_buffer(P.surf, 0, 0, P.w, P.h); wl_surface_commit(P.surf);
}
static void close_pop(void) { if (!P.surf) return; xdg_popup_destroy(P.xp); xdg_surface_destroy(P.xs); wl_surface_destroy(P.surf); memset(&P, 0, sizeof P); }
static void pop_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void pop_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pop(); }
static const struct xdg_popup_listener pop_l = { pop_configure, pop_done, NULL };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); P.configured = true; paint_pop(); }
static const struct xdg_surface_listener pxs_l = { pxs_configure };
static void open_menu(double x, double y) {
	close_pop();
	int n = 0;
	P.it[n++] = (struct mitem){ "Mar&k", NULL, A_MARK, true };
	P.it[n++] = (struct mitem){ "Cop&y", "Enter", A_COPY, sel_on };
	P.it[n++] = (struct mitem){ "&Paste", NULL, A_PASTE, true };
	P.it[n++] = (struct mitem){ "&Select All", NULL, A_SELALL, true };
	P.it[n++] = (struct mitem){ "Sc&roll", NULL, A_SCROLL, true };
	P.it[n++] = (struct mitem){ "&Find...", NULL, A_FIND, true };
	P.it[n++] = (struct mitem){ "Pr&operties", NULL, A_PROPS, true };   /* Vista has it in the window menu, which the compositor draws */
	P.n = n; P.w = 128; P.h = n * ROW_H + 4; P.hover = -1;
	P.surf = wl_compositor_create_surface(G.comp); P.xs = xdg_wm_base_get_xdg_surface(G.wm, P.surf); xdg_surface_add_listener(P.xs, &pxs_l, NULL);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, P.w, P.h); xdg_positioner_set_anchor_rect(pos, (int)x, (int)y, 1, 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT); xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
	P.xp = xdg_surface_get_popup(P.xs, G.xs, pos); xdg_positioner_destroy(pos);
	xdg_popup_add_listener(P.xp, &pop_l, NULL); xdg_popup_grab(P.xp, G.seat, last_serial);
	wl_surface_commit(P.surf);
}
static void find_open(void); static void props_open(void);
static void action(int a) {
	int first = total_lines() - rows - vofs;
	switch (a) {
	case A_MARK: mode = 1; sel_on = false; sel_l1 = sel_l0 = first; sel_c1 = sel_c0 = 0; break;   /* a block cursor at the top left, moved with the arrows */
	case A_COPY: copy_selection(); break;
	case A_PASTE: paste(); break;
	case A_SELALL: mode = 2; sel_on = true; sel_l0 = 0; sel_c0 = 0; sel_l1 = total_lines() - 1; sel_c1 = cols - 1; break;
	case A_SCROLL: mode = 3; break;
	case A_FIND: find_open(); return;
	case A_PROPS: props_open(); return;
	}
	set_title(); G.dirty = true;
}

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static int rep_fd = -1, rep_rate = 30, rep_delay = 400; static uint32_t rep_key;
static struct wl_surface *ptr_surf; static double px, py; static bool lbtn; static int sb_drag; static double drag_y0; static int drag_vofs;
static bool modk(const char *m) { return xkb_st && xkb_state_mod_name_is_active(xkb_st, m, XKB_STATE_MODS_EFFECTIVE) > 0; }
static VTermModifier vmods(void) { return (modk(XKB_MOD_NAME_SHIFT) ? VTERM_MOD_SHIFT : 0) | (modk(XKB_MOD_NAME_ALT) ? VTERM_MOD_ALT : 0) | (modk(XKB_MOD_NAME_CTRL) ? VTERM_MOD_CTRL : 0); }
static void scroll_view(int d) { vofs += d; if (vofs > sb_n) vofs = sb_n; if (vofs < 0) vofs = 0; G.dirty = true; }
#include "conprops.c"
/* ---------- larger and smaller text ---------- */
static bool maximized; static int out_w, out_h;                /* the monitor the window is on */
static int keep_c, keep_r;                                     /* the columns and rows it had before the monitor became too small for them */
static void zoom(int dir) {                                    /* 1 larger, -1 smaller, 0 as it was */
	int ow = CW, oh = CH; struct conf was = C;
	if (use_raster) {                                      /* Vista's own sizes with its usual shape, then whole multiples of them */
		static const int L[][3] = { { 6, 8, 1 }, { 8, 12, 1 }, { 10, 18, 1 }, { 8, 12, 2 }, { 10, 18, 2 }, { 8, 12, 4 } }; enum { N = sizeof L / sizeof *L };
		int k = -1;
		if (dir > 0) { for (int i = N - 1; i >= 0; i--) if (L[i][1] * L[i][2] > CH) k = i; }
		else if (dir < 0) { for (int i = 0; i < N; i++) if (L[i][1] * L[i][2] < CH) k = i; }
		else k = 1;
		if (k < 0) return;
		C.rw = L[k][0]; C.rh = L[k][1]; C.mult = L[k][2];
	} else { C.tt_size = dir ? C.tt_size + dir * (C.tt_size >= 24 ? 4 : 2) : 14; if (C.tt_size < 8) C.tt_size = 8; if (C.tt_size > 72) C.tt_size = 72; }
	font_apply();
	if (CW == ow && CH == oh) { if (memcmp(&was, &C, sizeof C)) conf_save(); return; }
	conf_save();
	if (!maximized && !G.fullscreen) {                     /* the window grows with its text, as conhost's, but not past the monitor */
		if (!keep_c) { keep_c = cols; keep_r = rows; }
		int c = keep_c, r = keep_r;
		if (out_w > 0 && c * CW + SB_W > out_w - 40) c = (out_w - 40 - SB_W) / CW;
		if (out_h > 0 && r * CH > out_h - 100) r = (out_h - 100) / CH;
		G.w = c * CW + SB_W; G.h = r * CH;
	}
	xdg_toplevel_set_min_size(G.top, 20 * CW + SB_W, 3 * CH);
	sel_on = false; if (mode) { mode = 0; set_title(); }
	term_resize((G.w - SB_W) / CW, G.h / CH); G.dirty = true;
}
struct outp { struct wl_output *o; int w, h; }; static struct outp outs[8]; static int n_outs;
static void out_geom(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t a, int32_t b, int32_t c, const char *m, const char *n, int32_t t) { (void)d; (void)o; (void)x; (void)y; (void)a; (void)b; (void)c; (void)m; (void)n; (void)t; }
static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) { (void)o; (void)r; struct outp *p = d; if (f & WL_OUTPUT_MODE_CURRENT) { p->w = w; p->h = h; } }
static const struct wl_output_listener out_l = { .geometry = out_geom, .mode = out_mode };
static void surf_enter(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; for (int i = 0; i < n_outs; i++) if (outs[i].o == o) { out_w = outs[i].w; out_h = outs[i].h; } }
static void surf_leave(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; (void)o; }
static const struct wl_surface_listener surf_l = { .enter = surf_enter, .leave = surf_leave };

static void key_press(uint32_t key) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool ctrl = modk(XKB_MOD_NAME_CTRL), shift = modk(XKB_MOD_NAME_SHIFT), alt = modk(XKB_MOD_NAME_ALT);
	if (ctrl && shift && (sym == XKB_KEY_C || sym == XKB_KEY_c)) { copy_selection(); return; }
	if (ctrl && shift && (sym == XKB_KEY_V || sym == XKB_KEY_v)) { paste(); return; }
	if (ctrl && !alt && (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_KP_Add)) { zoom(1); return; }
	if (ctrl && !alt && (sym == XKB_KEY_minus || sym == XKB_KEY_KP_Subtract)) { zoom(-1); return; }
	if (ctrl && !alt && (sym == XKB_KEY_0 || sym == XKB_KEY_KP_0)) { zoom(0); return; }
	if (ctrl && sym == XKB_KEY_Insert) { copy_selection(); return; }
	if (shift && sym == XKB_KEY_Insert) { paste(); return; }
	if (alt && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) { if (G.fullscreen) xdg_toplevel_unset_fullscreen(G.top); else xdg_toplevel_set_fullscreen(G.top, NULL); return; }
	if (shift && (sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down)) { scroll_view(sym == XKB_KEY_Page_Up ? rows - 1 : -(rows - 1)); return; }
	if (mode) {                                       /* Mark, Select, Scroll: the keys move the view or the selection */
		if (sym == XKB_KEY_Escape) { mode = 0; sel_on = false; set_title(); G.dirty = true; return; }
		if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && sel_on) { copy_selection(); return; }
		int dl = 0, dc = 0;
		switch (sym) { case XKB_KEY_Up: dl = -1; break; case XKB_KEY_Down: dl = 1; break; case XKB_KEY_Left: dc = -1; break; case XKB_KEY_Right: dc = 1; break;
			case XKB_KEY_Page_Up: dl = -(rows - 1); break; case XKB_KEY_Page_Down: dl = rows - 1; break; case XKB_KEY_Home: dc = -cols; break; case XKB_KEY_End: dc = cols; break; }
		if (mode == 3) { scroll_view(-dl); return; }
		if (shift) { if (!sel_on) { sel_on = true; sel_l0 = sel_l1; sel_c0 = sel_c1; mode = 2; set_title(); } }
		else if (sel_on) { sel_on = false; mode = 1; set_title(); }
		sel_l1 += dl; sel_c1 += dc;
		sel_l1 = sel_l1 < 0 ? 0 : sel_l1 >= total_lines() ? total_lines() - 1 : sel_l1;
		sel_c1 = sel_c1 < 0 ? 0 : sel_c1 >= cols ? cols - 1 : sel_c1;
		int first = total_lines() - rows - vofs;     /* keep it on screen */
		if (sel_l1 < first) scroll_view(first - sel_l1); else if (sel_l1 >= first + rows) scroll_view(-(sel_l1 - first - rows + 1));
		G.dirty = true; return;
	}
	if (sel_on && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) { copy_selection(); return; }   /* Enter copies a mouse selection */
	if (sel_on) { sel_on = false; G.dirty = true; }
	VTermModifier m = vmods(); VTermKey k = VTERM_KEY_NONE;
	switch (sym) {
	case XKB_KEY_Return: k = VTERM_KEY_ENTER; break; case XKB_KEY_KP_Enter: k = VTERM_KEY_KP_ENTER; break;
	case XKB_KEY_Tab: case XKB_KEY_ISO_Left_Tab: k = VTERM_KEY_TAB; break; case XKB_KEY_BackSpace: k = VTERM_KEY_BACKSPACE; break;
	case XKB_KEY_Escape: k = VTERM_KEY_ESCAPE; break; case XKB_KEY_Up: k = VTERM_KEY_UP; break; case XKB_KEY_Down: k = VTERM_KEY_DOWN; break;
	case XKB_KEY_Left: k = VTERM_KEY_LEFT; break; case XKB_KEY_Right: k = VTERM_KEY_RIGHT; break; case XKB_KEY_Insert: k = VTERM_KEY_INS; break;
	case XKB_KEY_Delete: k = VTERM_KEY_DEL; break; case XKB_KEY_Home: k = VTERM_KEY_HOME; break; case XKB_KEY_End: k = VTERM_KEY_END; break;
	case XKB_KEY_Page_Up: k = VTERM_KEY_PAGEUP; break; case XKB_KEY_Page_Down: k = VTERM_KEY_PAGEDOWN; break;
	default: if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F12) k = VTERM_KEY_FUNCTION(sym - XKB_KEY_F1 + 1);
	}
	if (k != VTERM_KEY_NONE) { vterm_keyboard_key(vt, k, m); vofs = 0; G.dirty = true; return; }
	uint32_t u = xkb_state_key_get_utf32(xkb_st, key + 8);
	if (ctrl || alt) {                                 /* Ctrl+letter, Alt+letter: the plain letter with the modifier, as xterm sends */
		xkb_keysym_t ls = xkb_state_key_get_one_sym(xkb_st, key + 8); uint32_t lu = xkb_keysym_to_utf32(ls);
		if (lu >= 'A' && lu <= 'Z') lu += 32;
		if (lu) u = lu;
		if (ctrl && u >= 0x20 && u < 0x80) m &= ~VTERM_MOD_SHIFT;
	} else m &= ~VTERM_MOD_SHIFT;
	if (u) { vterm_keyboard_unichar(vt, u, m); vofs = 0; G.dirty = true; }
}
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL; munmap(map, size); } }
	close(fd);
}
static void rep_stop(void) { if (rep_fd >= 0) { struct itimerspec z = { { 0, 0 }, { 0, 0 } }; timerfd_settime(rep_fd, 0, &z, NULL); } rep_key = 0; }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)keys; last_serial = s; kb_surf = sf; G.activated = sf == G.surf; G.dirty = true; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; rep_stop(); G.activated = false; G.dirty = true; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; rep_rate = r; rep_delay = del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)t; last_serial = serial;
	if (!xkb_st) return;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_stop(); return; }
	if (P.surf) { xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
		if (sym == XKB_KEY_Escape) close_pop();
		else if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) { int h = P.hover; for (int i = 0; i < P.n; i++) { h = (h + (sym == XKB_KEY_Down ? 1 : P.n - 1) + P.n) % P.n; if (P.it[h].en) break; } P.hover = h; paint_pop(); }
		else if (sym == XKB_KEY_Return && P.hover >= 0) { int a = P.it[P.hover].act; close_pop(); action(a); }
		return; }
	if (D.surf && kb_surf == D.surf) { char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); dialog_key(xkb_state_key_get_one_sym(xkb_st, key + 8), u); if (D.surf) paint_dialog(); return; }
	key_press(key);
	if (xkb_keymap_key_repeats(xkb_map, key + 8) && rep_rate > 0 && rep_fd >= 0) {
		rep_key = key; struct itimerspec it = { { 0, 1000000000L / rep_rate }, { rep_delay / 1000, (rep_delay % 1000) * 1000000L } }; timerfd_settime(rep_fd, 0, &it, NULL);
	}
}
static const struct wl_keyboard_listener kb_l = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static void cell_of(double x, double y, int *line, int *c) {
	int r = (int)floor(y / CH); if (r < 0) r = 0; if (r >= rows) r = rows - 1;
	*c = (int)floor(x / CW); if (*c < 0) *c = 0; if (*c >= cols) *c = cols - 1;
	*line = total_lines() - rows - vofs + r;
}
static bool app_mouse(void) { return mouse_mode && !modk(XKB_MOD_NAME_SHIFT) && !vofs; }   /* Shift selects even then, as in xterm */
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; last_serial = s; ptr_surf = sf;
	if (D.surf && sf == D.surf) { dx = wl_fixed_to_double(x); dy = wl_fixed_to_double(y); D.dirty = true; return; }
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (sf == P.surf) { P.hover = (int)((py - 2) / ROW_H); paint_pop(); }
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; ptr_surf = NULL; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	if (D.surf && ptr_surf == D.surf) { dx = wl_fixed_to_double(x); dy = wl_fixed_to_double(y); D.dirty = true; return; }
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (ptr_surf == P.surf && P.surf) { int h = (int)((py - 2) / ROW_H); if (h < 0 || h >= P.n) h = -1; if (h != P.hover) { P.hover = h; paint_pop(); } return; }
	if (sb_drag && lbtn) { double track = G.h - 2 * SB_W, tot = total_lines(), th = fmax(17, track * rows / tot); if (track - th > 0 && sb_n) { vofs = drag_vofs - (int)lround((py - drag_y0) / (track - th) * sb_n); if (vofs < 0) vofs = 0; if (vofs > sb_n) vofs = sb_n; G.dirty = true; } return; }
	if (app_mouse() && px < cols * CW) { vterm_mouse_move(vt, (int)(py / CH), (int)(px / CW), vmods()); return; }
	if (lbtn && px < G.w - SB_W) { int l, c; cell_of(px, py, &l, &c); if (!sel_on) { sel_on = true; if (!mode) mode = 2; set_title(); } sel_l1 = l; sel_c1 = c; G.dirty = true; }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (ptr_surf == P.surf && P.surf) { if (!down && P.hover >= 0 && P.it[P.hover].en) { int a = P.it[P.hover].act; close_pop(); action(a); } return; }
	if (D.surf && ptr_surf == D.surf) { if (button == BTN_LEFT) { dbtn = down; if (!down) dialog_click(); D.dirty = true; } return; }
	if (button == BTN_LEFT) lbtn = down;
	if (!down) { sb_drag = 0; return; }
	if (px >= G.w - SB_W) {                          /* the scroll bar */
		double track = G.h - 2 * SB_W, tot = total_lines(), th = tot > rows ? fmax(17, track * rows / tot) : 0, ty = SB_W + (tot > rows ? (track - th) * (sb_n - vofs) / (double)sb_n : 0);
		if (py < SB_W) scroll_view(1); else if (py >= G.h - SB_W) scroll_view(-1);
		else if (py >= ty && py < ty + th) { sb_drag = 1; drag_y0 = py; drag_vofs = vofs; }
		else scroll_view(py < ty ? rows - 1 : -(rows - 1));
		return;
	}
	if (app_mouse()) { int b = button == BTN_LEFT ? 1 : button == BTN_MIDDLE ? 2 : button == BTN_RIGHT ? 3 : 0; if (b) { vterm_mouse_move(vt, (int)(py / CH), (int)(px / CW), vmods()); vterm_mouse_button(vt, b, true, vmods()); } return; }
	if (button == BTN_RIGHT) {                         /* QuickEdit: right-click copies the selection, or pastes; else the Edit menu */
		if (C.quickedit) { if (sel_on) copy_selection(); else paste(); return; }
		open_menu(px, py); return;
	}
	if (button == BTN_MIDDLE) { paste(); return; }
	if (button == BTN_LEFT) { int l, c; cell_of(px, py, &l, &c); sel_on = false; if (mode != 1) mode = 0; sel_l0 = sel_l1 = l; sel_c0 = sel_c1 = c; set_title(); G.dirty = true; }
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL || ptr_surf != G.surf) return;
	double dv = wl_fixed_to_double(v);
	static double za; if (modk(XKB_MOD_NAME_CTRL)) { za += dv; if (fabs(za) >= 10) { zoom(za < 0 ? 1 : -1); za = 0; } return; }   /* a notch is 15; a touchpad sends many small ones */
	za = 0;
	if (app_mouse()) { vterm_mouse_move(vt, (int)(py / CH), (int)(px / CW), vmods()); vterm_mouse_button(vt, dv < 0 ? 4 : 5, true, vmods()); return; }
	scroll_view(dv < 0 ? 3 : -3);
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_l = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis,
	.frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.ptr) { G.ptr = wl_seat_get_pointer(s); wl_pointer_add_listener(G.ptr, &ptr_l, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.kbd) { G.kbd = wl_seat_get_keyboard(s); wl_keyboard_add_listener(G.kbd, &kb_l, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_l = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t s) { (void)d; xdg_wm_base_pong(wm, s); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); G.configured = true; G.dirty = true; }
static const struct xdg_surface_listener xs_l = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) {
	(void)d; (void)t;
	G.fullscreen = maximized = false;
	uint32_t *s; wl_array_for_each(s, st) { if (*s == XDG_TOPLEVEL_STATE_FULLSCREEN) G.fullscreen = true; if (*s == XDG_TOPLEVEL_STATE_MAXIMIZED) maximized = true; }
	if (w > 0 && h > 0) { if (w != G.w || h != G.h) keep_c = keep_r = 0; G.w = w; G.h = h; term_resize((w - SB_W) / CW, h / CH); }
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_l = { .configure = top_configure, .close = top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_output_interface.name) && n_outs < 8) { struct outp *o = &outs[n_outs++]; o->o = wl_registry_bind(r, name, &wl_output_interface, 1); wl_output_add_listener(o->o, &out_l, o); }
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) { G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1); xdg_wm_base_add_listener(G.wm, &wm_l, NULL); }
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_l, NULL); }
	else if (!strcmp(iface, wl_data_device_manager_interface.name)) G.ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

int main(int argc, char **argv) {
	setlocale(LC_ALL, "");
	ui_init();
	const char *dir = NULL;
	if (argc > 2 && !strcmp(argv[1], "--cwd")) { dir = argv[2]; argv += 2; argc -= 2; }
	char **cmd = argc > 1 ? argv + 1 : NULL;
	char *run_argv[6] = { NULL };
	if (argc > 2 && !strcmp(argv[1], "--run")) {
		static char script[] = "s=$(date +%s); eval \"$1\"; [ $(($(date +%s) - s)) -lt 3 ] && { echo; echo 'Press Enter to close'; read x; }";
		run_argv[0] = (char *)"sh"; run_argv[1] = (char *)"-c"; run_argv[2] = script; run_argv[3] = (char *)"sh"; run_argv[4] = argv[2]; cmd = run_argv;
		snprintf(base_title, sizeof base_title, "Command Prompt - %s", argv[2]);
	} else if (cmd) { char *j = g_strjoinv(" ", cmd); snprintf(base_title, sizeof base_title, "Command Prompt - %s", j); g_free(j); }
	conf_load(); pal_sync();
	cols = C.win_w > 10 ? C.win_w : 80; rows = C.win_h > 2 ? C.win_h : 25; SB_MAX = C.buf_h - rows > 0 ? C.buf_h - rows : 1;
	sb = calloc((size_t)SB_MAX, sizeof *sb);
	fopts = cairo_font_options_create(); cairo_font_options_set_antialias(fopts, CAIRO_ANTIALIAS_NONE); cairo_font_options_set_hint_style(fopts, CAIRO_HINT_STYLE_NONE); cairo_font_options_set_hint_metrics(fopts, CAIRO_HINT_METRICS_ON);
	font_apply();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	vt = vterm_new(rows, cols); vterm_set_utf8(vt, 1);
	vterm_output_set_callback(vt, out_cb, NULL);
	vs = vterm_obtain_screen(vt);
	vterm_screen_set_callbacks(vs, &scb, NULL);
	vterm_screen_enable_altscreen(vs, 1);
	vterm_screen_set_damage_merge(vs, VTERM_DAMAGE_SCROLL);
	vterm_state_set_bold_highbright(vterm_obtain_state(vt), 1);
	colors_apply();
	vterm_screen_reset(vs, 1);
	G.dpy = wl_display_connect(NULL);
	if (!G.dpy) { fprintf(stderr, "wayhorn-cmd: no Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.dpy); wl_registry_add_listener(reg, &reg_l, NULL); wl_display_roundtrip(G.dpy);
	if (!G.comp || !G.shm || !G.wm) { fprintf(stderr, "wayhorn-cmd: missing Wayland globals\n"); return 1; }
	if (G.ddm && G.seat) { G.ddev = wl_data_device_manager_get_data_device(G.ddm, G.seat); wl_data_device_add_listener(G.ddev, &dd_l, NULL); }
	wl_display_roundtrip(G.dpy);                           /* the monitors' sizes: a window with large text opens no larger than the smallest */
	int mw = 0, mh = 0; for (int i = 0; i < n_outs; i++) if (outs[i].w > 0) { if (!mw || outs[i].w < mw) mw = outs[i].w; if (!mh || outs[i].h < mh) mh = outs[i].h; }
	int c0 = cols, r0 = rows; if (mw && c0 * CW + SB_W > mw - 40) c0 = (mw - 40 - SB_W) / CW;
	if (mh && r0 * CH > mh - 100) r0 = (mh - 100) / CH;
	if (c0 != cols || r0 != rows) { keep_c = cols; keep_r = rows; term_resize(c0, r0); }
	G.w = cols * CW + SB_W; G.h = rows * CH;
	G.surf = wl_compositor_create_surface(G.comp); wl_surface_add_listener(G.surf, &surf_l, NULL);
	G.xs = xdg_wm_base_get_xdg_surface(G.wm, G.surf); xdg_surface_add_listener(G.xs, &xs_l, NULL);
	G.top = xdg_surface_get_toplevel(G.xs); xdg_toplevel_add_listener(G.top, &top_l, NULL);
	xdg_toplevel_set_app_id(G.top, "wayhorn-cmd");
	xdg_toplevel_set_min_size(G.top, 20 * CW + SB_W, 3 * CH);
	set_title();
	wl_surface_commit(G.surf);
	spawn_shell(dir, cmd);
	rep_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	G.running = true; cblink_t = now_ms();
	char buf[65536];
	while (G.running) {
		if (!wl_loop_prepare(G.dpy)) break;
		wl_display_flush(G.dpy);
		struct pollfd pf[3] = { { wl_display_get_fd(G.dpy), POLLIN, 0 }, { pty_fd, POLLIN, 0 }, { rep_fd, POLLIN, 0 } };
		long blink = 530 - (now_ms() - cblink_t); if (blink < 0) blink = 0;
		if (poll(pf, 3, G.dirty ? 0 : (int)blink) < 0 && errno != EINTR) { wl_display_cancel_read(G.dpy); break; }
		if (pf[0].revents & POLLIN) wl_display_read_events(G.dpy); else wl_display_cancel_read(G.dpy);
		if (wl_display_dispatch_pending(G.dpy) < 0) break;
		if (pf[1].revents & (POLLIN | POLLHUP)) {
			ssize_t n = read(pty_fd, buf, sizeof buf);
			if (n > 0) { vterm_input_write(vt, buf, (size_t)n); vterm_screen_flush_damage(vs); }
			else if (n == 0 || (errno != EAGAIN && errno != EINTR)) G.running = false;   /* the shell ended: the window closes, as cmd's */
		}
		if (pf[2].revents & POLLIN) { uint64_t x; if (read(rep_fd, &x, sizeof x) > 0 && rep_key) key_press(rep_key); }
		if (now_ms() - cblink_t >= 530) { cblink_on = !cblink_on; cblink_t = now_ms(); G.dirty = true; }
		if (G.dirty) paint();
		if (D.surf && D.dirty) paint_dialog();
	}
	if (child > 0) { kill(child, SIGHUP); waitpid(child, NULL, WNOHANG); }
	return 0;
}
