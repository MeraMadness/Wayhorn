/* wayhorn-cmd: a terminal that looks like the Windows Vista Command Prompt (cmd.exe).
 * Black screen, the 16 classic console colours, Vista's own 8x12 raster font (converted by tools/fon2ttf.py),
 * a small underline cursor, 80x25, the banner and a C:\Users\Name> prompt. It runs bash underneath, so ls, git, ssh and
 * the rest keep working; `cls` clears, `dir` lists. It runs zsh when that is your login shell (WAYHORN_CMD_SHELL=bash|zsh picks one),
 * each with a private startup file used by this terminal only. Right click copies a selection or pastes, like cmd's QuickEdit mode.
 *   wayhorn-cmd [command args...]     run a command instead of the shell (the window closes when it ends) */
#define _GNU_SOURCE
#include <fontconfig/fontconfig.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vte/vte.h>

static GtkWidget *win;

/* the console palette (index = ANSI colour: black red green yellow blue magenta cyan white, then the bright row) */
static const struct { guint8 r, g, b; } pal[16] = {
	{ 0, 0, 0 }, { 128, 0, 0 }, { 0, 128, 0 }, { 128, 128, 0 }, { 0, 0, 128 }, { 128, 0, 128 }, { 0, 128, 128 }, { 192, 192, 192 },
	{ 128, 128, 128 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 }, { 0, 0, 255 }, { 255, 0, 255 }, { 0, 255, 255 }, { 255, 255, 255 },
};

static char *assets_dir(void) {
	const char *e = getenv("WAYHORN_ASSETS");
	if (e && *e) return g_strdup(e);
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n > 0) {
		self[n] = 0;
		char *dir = g_path_get_dirname(self);
		char *p = g_build_filename(dir, "..", "local-assets", "vista", NULL);
		g_free(dir);
		if (g_file_test(p, G_FILE_TEST_IS_DIR)) return p;
		g_free(p);
	}
	return g_strdup("local-assets/wayhorn");
}

static void child_exited(VteTerminal *t, gint status, gpointer data) { (void)t; (void)status; (void)data; gtk_window_close(GTK_WINDOW(win)); }

/* right click: copy a selection, or paste (cmd's QuickEdit) */
static void right_click(GtkGestureClick *g, gint n, gdouble x, gdouble y, gpointer data) {
	(void)g; (void)n; (void)x; (void)y;
	VteTerminal *t = VTE_TERMINAL(data);
	if (vte_terminal_get_has_selection(t)) { vte_terminal_copy_clipboard_format(t, VTE_FORMAT_TEXT); vte_terminal_unselect_all(t); }
	else vte_terminal_paste_clipboard(t);
}

/* larger text, as in the native one: Ctrl + wheel, Ctrl++, Ctrl+-, Ctrl+0. Whole multiples only, so the raster font stays sharp;
 * the choice is kept in ~/.config/wayhorn/cmd-zoom */
static int zoom_k = 1;
static char *zoom_path(void) { return g_build_filename(g_get_user_config_dir(), "wayhorn", "cmd-zoom", NULL); }
static void zoom_load(void) {
	char *p = zoom_path(), *d = NULL;
	if (g_file_get_contents(p, &d, NULL, NULL)) { zoom_k = CLAMP(atoi(d), 1, 4); g_free(d); }
	g_free(p);
}
/* the window for so many columns and rows, no larger than the monitor */
static void window_fit(int cols, int rows) {
	int w = cols * 8 * zoom_k + 17, h = rows * 12 * zoom_k;
	GdkSurface *sf = gtk_native_get_surface(GTK_NATIVE(win));
	GListModel *ms = gdk_display_get_monitors(gdk_display_get_default());
	GdkMonitor *m = sf ? gdk_display_get_monitor_at_surface(gdk_display_get_default(), sf) : NULL;
	if (m) g_object_ref(m); else m = g_list_model_get_item(ms, 0);
	if (m) {
		GdkRectangle g; gdk_monitor_get_geometry(m, &g); g_object_unref(m);
		if (w > g.width - 40) w = (g.width - 40 - 17) / (8 * zoom_k) * 8 * zoom_k + 17;
		if (h > g.height - 100) h = (g.height - 100) / (12 * zoom_k) * 12 * zoom_k;
	}
	gtk_window_set_default_size(GTK_WINDOW(win), w, h);
}
static void zoom_to(VteTerminal *t, int k) {
	k = CLAMP(k, 1, 4); if (k == zoom_k) return;
	int cols = (int)vte_terminal_get_column_count(t), rows = (int)vte_terminal_get_row_count(t);
	zoom_k = k; vte_terminal_set_font_scale(t, k);
	if (!gtk_window_is_maximized(GTK_WINDOW(win)) && !gtk_window_is_fullscreen(GTK_WINDOW(win))) window_fit(cols, rows);
	char *p = zoom_path(), *d = g_path_get_dirname(p), b[8]; g_mkdir_with_parents(d, 0755);
	g_snprintf(b, sizeof b, "%d\n", k); g_file_set_contents(p, b, -1, NULL); g_free(d); g_free(p);
}
static gboolean wheel(GtkEventControllerScroll *c, gdouble dx, gdouble dy, gpointer data) {
	(void)dx; static double acc;
	if (!(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c)) & GDK_CONTROL_MASK)) { acc = 0; return FALSE; }
	acc += gtk_event_controller_scroll_get_unit(c) == GDK_SCROLL_UNIT_SURFACE ? dy / 15 : dy;
	if (acc >= 0.9 || acc <= -0.9) { zoom_to(VTE_TERMINAL(data), zoom_k + (acc < 0 ? 1 : -1)); acc = 0; }
	return TRUE;
}

static gboolean key_pressed(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType st, gpointer data) {
	(void)c; (void)keycode;
	VteTerminal *t = VTE_TERMINAL(data);
	if ((st & GDK_CONTROL_MASK) && (st & GDK_SHIFT_MASK)) {
		if (keyval == GDK_KEY_C || keyval == GDK_KEY_c) { vte_terminal_copy_clipboard_format(t, VTE_FORMAT_TEXT); return TRUE; }
		if (keyval == GDK_KEY_V || keyval == GDK_KEY_v) { vte_terminal_paste_clipboard(t); return TRUE; }
	}
	if ((st & GDK_CONTROL_MASK) && !(st & GDK_ALT_MASK)) {
		if (keyval == GDK_KEY_plus || keyval == GDK_KEY_equal || keyval == GDK_KEY_KP_Add) { zoom_to(t, zoom_k + 1); return TRUE; }
		if (keyval == GDK_KEY_minus || keyval == GDK_KEY_KP_Subtract) { zoom_to(t, zoom_k - 1); return TRUE; }
		if (keyval == GDK_KEY_0 || keyval == GDK_KEY_KP_0) { zoom_to(t, 1); return TRUE; }
	}
	if ((st & GDK_ALT_MASK) && (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)) { /* Alt+Enter: full screen, as cmd does */
		if (gtk_window_is_fullscreen(GTK_WINDOW(win))) gtk_window_unfullscreen(GTK_WINDOW(win)); else gtk_window_fullscreen(GTK_WINDOW(win));
		return TRUE;
	}
	return FALSE;
}

/* the shell's start-up file: the user's own bashrc first, then the Command Prompt prompt, aliases and banner */
static char *write_rc(void) {
	const char *rt = g_get_user_runtime_dir();
	char *path = g_strdup_printf("%s/wayhorn-cmd-%d.rc", rt ? rt : "/tmp", (int)getpid());
	FILE *f = fopen(path, "w");
	if (!f) { g_free(path); return NULL; }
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
		"bind 'set completion-ignore-case on' 2>/dev/null\n"       /* cmd does not care about case */
		"shopt -s nocaseglob 2>/dev/null\n"
		"cd() { builtin cd \"$@\" 2>/dev/null && return 0; local d; d=$(find . -maxdepth 1 -type d -iname \"${1%/}\" 2>/dev/null | head -1); "
		"if [ -n \"$d\" ]; then builtin cd \"$d\"; else builtin cd \"$@\"; fi; }\n"
		"printf 'Microsoft Windows [Version 6.0.6000]\\nCopyright (c) 2006 Microsoft Corporation.  All rights reserved.\\n\\n'\n"
		"rm -f \"${BASH_SOURCE[0]}\"\n", f);
	fclose(f);
	return path;
}

/* zsh: a private ZDOTDIR holding a .zshenv and .zshrc that load the user's own files first and then add the Command Prompt
 * look. It exists only for this terminal (the variable is set in the child's environment alone), so a zsh started anywhere else,
 * on Hyprland say, never sees any of it. Returns the directory, which the .zshrc deletes once it has run. */
static char *write_zdotdir(void) {
	const char *rt = g_get_user_runtime_dir();
	char *dir = g_strdup_printf("%s/wayhorn-cmd-zsh-XXXXXX", rt ? rt : "/tmp");
	if (!mkdtemp(dir)) { g_free(dir); return NULL; }
	char *p = g_build_filename(dir, ".zshenv", NULL);
	FILE *f = fopen(p, "w");
	g_free(p);
	if (!f) return dir;
	fputs("[[ -f \"$HOME/.zshenv\" ]] && source \"$HOME/.zshenv\"\n", f);     /* ZDOTDIR points here, so the user's .zshenv is read by hand */
	fclose(f);
	p = g_build_filename(dir, ".zshrc", NULL);
	f = fopen(p, "w");
	g_free(p);
	if (!f) return dir;
	fputs(
		"_wh_dir=\"$ZDOTDIR\"\n"
		"export ZDOTDIR=\"$HOME\"                    # anything started from here on (a nested zsh) uses the normal setup\n"
		"[[ -f \"$HOME/.zshrc\" ]] && source \"$HOME/.zshrc\"\n"
		"setopt PROMPT_SUBST NO_CASE_GLOB\n"
		"__wh_prompt() {\n"
		"  local p=\"$PWD\" u=\"${(C)USER}\"\n"
		"  case \"$p\" in \"$HOME\"|\"$HOME\"/*) p=\"C:\\\\Users\\\\${u}${p#$HOME}\";; *) p=\"C:$p\";; esac\n"
		"  p=\"${p//\\//\\\\}\"\n"
		"  [[ \"$p\" == 'C:' ]] && p='C:\\\\'\n"
		"  __wh_p=\"${p//\\%/%%}\"; PROMPT='${__wh_p}>'; RPROMPT=''; RPS1=''\n"
		"}\n"
		"precmd_functions=(${precmd_functions:#__wh_prompt} __wh_prompt)     # last, so a prompt theme cannot override it\n"
		"alias cls=clear dir='ls -la --color=never' md=mkdir rd=rmdir ren=mv copy=cp move=mv del=rm type=cat\n"
		"zstyle ':completion:*' matcher-list 'm:{a-zA-Z}={A-Za-z}' 2>/dev/null\n"
		"cd() { builtin cd \"$@\" 2>/dev/null && return 0; local d; d=$(find . -maxdepth 1 -type d -iname \"${1%/}\" 2>/dev/null | head -1); "
		"if [[ -n \"$d\" ]]; then builtin cd \"$d\"; else builtin cd \"$@\"; fi; }\n"
		"printf 'Microsoft Windows [Version 6.0.6000]\\nCopyright (c) 2006 Microsoft Corporation.  All rights reserved.\\n\\n'\n"
		"rm -rf \"$_wh_dir\"; unset _wh_dir\n", f);
	fclose(f);
	return dir;
}

/* the shell to run: $WAYHORN_CMD_SHELL, else the user's login shell when it is zsh, else bash */
static bool want_zsh(void) {
	const char *e = getenv("WAYHORN_CMD_SHELL");
	if (e && *e) return !strcmp(e, "zsh") && g_find_program_in_path("zsh");
	const char *sh = getenv("SHELL");
	return sh && g_str_has_suffix(sh, "/zsh") && g_find_program_in_path("zsh");
}

static const char *start_dir;                     /* --cwd: where the shell starts */
static void activate(GtkApplication *app, gpointer data) {
	char **cmd = data;
	char *assets = assets_dir();
	char *font = g_build_filename(assets, "fonts", "wayhorn-raster-8x12.ttf", NULL);
	FcConfigAppFontAddFile(NULL, (const FcChar8 *)font);
	g_free(font); g_free(assets);

	win = gtk_application_window_new(app);
	gtk_window_set_title(GTK_WINDOW(win), "Command Prompt");
	gtk_window_set_icon_name(GTK_WINDOW(win), "wayhorn-cmd");
	gtk_window_set_decorated(GTK_WINDOW(win), FALSE);              /* the compositor draws the Vista frame */
	zoom_load(); window_fit(80, 25);                               /* 80 x 25 cells of the 8x12 font, plus the scroll bar */

	GtkCssProvider *css = gtk_css_provider_new();
	gtk_css_provider_load_from_string(css,
		"window, vte-terminal { background: #000000; }"
		"scrollbar { background: #f0f0f0; min-width: 17px; border: none; }"
		"scrollbar slider { background: linear-gradient(to right, #e8ecf3, #c7cfdd); border: 1px solid #7c8591; border-radius: 2px; min-width: 13px; min-height: 24px; margin: 1px; }"
		"scrollbar slider:hover { background: linear-gradient(to right, #f2f7fd, #d3deee); border-color: #3c7fb1; }");
	gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

	GtkWidget *term = vte_terminal_new();
	VteTerminal *t = VTE_TERMINAL(term);
	GdkRGBA fg = { 192 / 255.0f, 192 / 255.0f, 192 / 255.0f, 1 }, bg = { 0, 0, 0, 1 }, pl[16];
	for (int i = 0; i < 16; i++) pl[i] = (GdkRGBA){ pal[i].r / 255.0f, pal[i].g / 255.0f, pal[i].b / 255.0f, 1 };
	vte_terminal_set_colors(t, &fg, &bg, pl, 16);
	vte_terminal_set_color_cursor(t, &fg);
	vte_terminal_set_color_cursor_foreground(t, &bg);
	PangoFontDescription *fd = pango_font_description_from_string("Vista Raster 9");
	vte_terminal_set_font(t, fd);
	pango_font_description_free(fd);
	cairo_font_options_t *fo = cairo_font_options_create();      /* pixel-exact: no smoothing, no hinting tricks */
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_NONE);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_ON);
	vte_terminal_set_font_options(t, fo);
	cairo_font_options_destroy(fo);
	vte_terminal_set_bold_is_bright(t, TRUE);                    /* bold text takes the bright colours, as in the console */
	vte_terminal_set_cursor_shape(t, VTE_CURSOR_SHAPE_UNDERLINE);
	vte_terminal_set_cursor_blink_mode(t, VTE_CURSOR_BLINK_ON);
	vte_terminal_set_scrollback_lines(t, 9999);
	vte_terminal_set_scroll_on_keystroke(t, TRUE);
	vte_terminal_set_scroll_on_output(t, FALSE);
	vte_terminal_set_audible_bell(t, FALSE);
	vte_terminal_set_allow_hyperlink(t, FALSE);
	vte_terminal_set_enable_sixel(t, FALSE);
	vte_terminal_set_font_scale(t, zoom_k);
	vte_terminal_set_size(t, 80, 25);

	GtkWidget *sw = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_ALWAYS);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(sw), FALSE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), term);
	gtk_window_set_child(GTK_WINDOW(win), sw);

	GtkGesture *rc = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
	g_signal_connect(rc, "pressed", G_CALLBACK(right_click), t);
	gtk_widget_add_controller(term, GTK_EVENT_CONTROLLER(rc));
	GtkEventController *kc = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
	g_signal_connect(kc, "key-pressed", G_CALLBACK(key_pressed), t);
	gtk_widget_add_controller(win, kc);
	GtkEventController *wc = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
	gtk_event_controller_set_propagation_phase(wc, GTK_PHASE_CAPTURE);
	g_signal_connect(wc, "scroll", G_CALLBACK(wheel), t);
	gtk_widget_add_controller(win, wc);
	g_signal_connect(t, "child-exited", G_CALLBACK(child_exited), NULL);

	char *rc_path = NULL;
	char **argv, **envp = NULL;
	if (cmd && cmd[0]) argv = cmd;
	else if (want_zsh()) {
		char *zdir = write_zdotdir();
		static char *sh[3];
		sh[0] = g_find_program_in_path("zsh"); sh[1] = (char *)"-i"; sh[2] = NULL;
		argv = sh;
		if (zdir) { envp = g_get_environ(); envp = g_environ_setenv(envp, "ZDOTDIR", zdir, TRUE); }
	} else if (!g_find_program_in_path("bash")) {                /* Alpine without bash: the plain sh, with the same look as far as it goes */
		char *rc = g_strdup_printf("%s/wayhorn-cmd-%d.rc", g_get_user_runtime_dir(), (int)getpid());
		FILE *f = fopen(rc, "w");
		if (f) {
			fprintf(f, "rm -f '%s'; unset ENV\nPS1='C:$PWD>'\nalias cls=clear dir='ls -la --color=never' md=mkdir rd=rmdir ren=mv copy=cp move=mv del=rm type=cat\n"
				"printf 'Microsoft Windows [Version 6.0.6000]\\nCopyright (c) 2006 Microsoft Corporation.  All rights reserved.\\n\\n'\n", rc);
			fclose(f); envp = g_environ_setenv(g_get_environ(), "ENV", rc, TRUE);
		}
		static char *sh[3] = { (char *)"/bin/sh", (char *)"-i", NULL };
		argv = sh;
	} else {
		rc_path = write_rc();
		static char *sh[5];
		sh[0] = (char *)(g_find_program_in_path("bash") ? g_find_program_in_path("bash") : "/bin/bash");
		sh[1] = (char *)"--rcfile"; sh[2] = rc_path ? rc_path : (char *)"/dev/null"; sh[3] = (char *)"-i"; sh[4] = NULL;
		argv = sh;
	}
	vte_terminal_spawn_async(t, VTE_PTY_DEFAULT, start_dir ? start_dir : g_get_home_dir(), argv, envp, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, -1, NULL, NULL, NULL);
	gtk_window_present(GTK_WINDOW(win));
}

/* `wayhorn-cmd --cwd DIR [command]`: start in DIR (what "Command Prompt Here" uses); without it, in the home folder */
int main(int argc, char **argv) {
	g_set_prgname("wayhorn-cmd");
	if (argc > 2 && !strcmp(argv[1], "--cwd")) { start_dir = argv[2]; argv += 2; argc -= 2; argv[0] = (char *)"wayhorn-cmd"; }
	GtkApplication *app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
	char **cmd = argc > 1 ? argv + 1 : NULL;
	/* --run "LINE": a whole shell line, as shell/console.c takes it; the window waits when it ends at once */
	static char *run_argv[6];
	if (argc > 2 && !strcmp(argv[1], "--run")) {
		static char script[] = "s=$(date +%s); eval \"$1\"; [ $(($(date +%s) - s)) -lt 3 ] && { echo; echo 'Press Enter to close'; read x; }";
		run_argv[0] = (char *)"sh"; run_argv[1] = (char *)"-c"; run_argv[2] = script; run_argv[3] = (char *)"sh"; run_argv[4] = argv[2];
		cmd = run_argv;
	}
	g_signal_connect(app, "activate", G_CALLBACK(activate), cmd);
	/* handled through "activate": drop the command line from GApplication's own parsing */
	int fake_argc = 1;
	char *fake_argv[] = { argv[0], NULL };
	int rc = g_application_run(G_APPLICATION(app), fake_argc, fake_argv);
	g_object_unref(app);
	return rc;
}
