#define _GNU_SOURCE
#include <getopt.h>
#include <signal.h>
#include <pthread.h>
#include <sys/resource.h>
#include <stdio.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#else                                    /* musl (Alpine) has no execinfo: no stack traces there */
static inline int backtrace(void **b, int n) { (void)b; (void)n; return 0; }
static inline void backtrace_symbols_fd(void *const *b, int n, int fd) { (void)b; (void)n; (void)fd; }
#endif
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <sys/stat.h>
#include "../shell/wstyle.h"
#include "wayhorn.h"
#include "../shell/ui.h"

pid_t spawn(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	return pid;
}

static pid_t greeter_pid;

/* greeter mode: when the greeter process ends (login done, or it died) we are done too */
static int on_sigchld(int signo, void *data) {
	(void)signo;
	struct wl_display *display = data;
	int st;
	pid_t p;
	while ((p = waitpid(-1, &st, WNOHANG)) > 0)
		if (p == greeter_pid) wl_display_terminate(display);
	return 0;
}

static void self_dir(char *out, size_t n) {
	ssize_t r = readlink("/proc/self/exe", out, n - 1);
	if (r <= 0) { out[0] = 0; return; }
	out[r] = 0;
	char *slash = strrchr(out, '/');
	if (slash) *slash = 0;
}

/* Everything we start (the shell, the Start menu's commands) finds the binaries next to the compositor on PATH,
 * which is also where the shell's own programs live. */
static void path_add_self(void) {
	char dir[512], *path;
	self_dir(dir, sizeof dir);
	if (!dir[0]) return;
	const char *old = getenv("PATH");
	char want[1100]; snprintf(want, sizeof want, "%s:%s/../tools", dir, dir);
	size_t wn = strlen(want);
	if (old && !strncmp(old, want, wn) && (old[wn] == ':' || !old[wn])) return;   /* already first (ui.c's constructor put them there) */
	if (asprintf(&path, "%s:%s/../tools:%s", dir, dir, old && *old ? old : "/usr/local/bin:/usr/bin:/bin") < 0) return;   /* ../tools: the helper scripts when run from a checkout */
	setenv("PATH", path, 1);
	free(path);
}

/* Launch a wayhorn-* binary that lives next to the compositor. */
/* the first session since the computer started: the kernel's boot id differs from the one the last session wrote down */
static bool first_session_of_boot(void) {
	char now[64] = "", was[64] = "", p[600];
	FILE *f = fopen("/proc/sys/kernel/random/boot_id", "r");
	if (!f) return false;
	if (!fgets(now, sizeof now, f)) now[0] = 0;
	fclose(f);
	const char *h = getenv("HOME");
	snprintf(p, sizeof p, "%s/.cache/wayhorn-boot-id", h ? h : "/tmp");
	if ((f = fopen(p, "r"))) { if (!fgets(was, sizeof was, f)) was[0] = 0; fclose(f); }
	if (!strcmp(now, was)) return false;
	if ((f = fopen(p, "w"))) { fputs(now, f); fclose(f); }
	return true;
}

void spawn_sibling(const char *name) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	char cmd[640];
	snprintf(cmd, sizeof cmd, "%s/%s", self, name);
	spawn(cmd);
}

static struct wh_server *g_server;

/* Log Off (the Start menu) and `kill` end the session cleanly: the shell clients go, SDDM takes over */
static int on_quit(int signo, void *data) {
	(void)signo;
	if (endsession_hold_quit(false)) return 0;                              /* powering off: SDDM must not flash its greeter */
	wl_display_terminate(data);
	return 0;
}

static int on_sigusr1(int signo, void *data) {
	(void)signo; (void)data;
	if (g_server) flip3d_toggle(g_server);
	return 0;
}

static int on_sigusr2(int signo, void *data) {
	(void)signo; (void)data;
	if (g_server) flip3d_next(g_server);
	return 0;
}

static void reap_children(int sig) {
	(void)sig;
	int saved = errno;
	while (waitpid(-1, NULL, WNOHANG) > 0) {}
	errno = saved;
}

/* ---- crash handling ----
 * The compositor runs as a child of a thin supervisor (the same binary, before it touches the display): if it dies
 * from a signal the supervisor starts it again, so a crash costs you the open windows (every Wayland client dies with
 * the compositor, nothing can change that) but not the login session, and you land back on a working desktop. At most
 * three restarts a minute, then it gives up so a crash on startup cannot loop. The child writes a stack trace first. */

static char crash_path[600];

static void crash_handler(int sig) {
	void *bt[64];
	int n = backtrace(bt, 64);
	int fd = open(crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	static const char head[] = "wayhorn-compositor crashed; stack trace (resolve with: addr2line -f -e build/wayhorn-compositor <offsets>)\n";
	if (fd >= 0) { if (write(fd, head, sizeof head - 1)) {} backtrace_symbols_fd(bt, n, fd); close(fd); }
	backtrace_symbols_fd(bt, n, 2);
	signal(sig, SIG_DFL);
	if (!getenv("WAYHORN_CORE")) { struct rlimit rl = { 0, 0 }; setrlimit(RLIMIT_CORE, &rl); }   /* a core file is 300 MB; the trace above is what is needed (WAYHORN_CORE=1 keeps it) */
	raise(sig);
}

static void install_crash_handler(void) {
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char dir[500];
	if (state) snprintf(dir, sizeof dir, "%s/wayhorn", state);
	else snprintf(dir, sizeof dir, "%s/.local/state/wayhorn", home ? home : ".");
	for (char *c = dir + 1; *c; c++)                 /* mkdir -p: the whole path, wherever HOME points */
		if (*c == '/') { *c = 0; mkdir(dir, 0755); *c = '/'; }
	mkdir(dir, 0755);
	snprintf(crash_path, sizeof crash_path, "%s/crash-%ld.txt", dir, (long)time(NULL));
	setenv("WAYHORN_CRASH_FILE", crash_path, 1);
	void *warm[1];
	backtrace(warm, 1);   /* loads libgcc now: the handler itself must not allocate */
	struct sigaction sa = { .sa_handler = crash_handler, .sa_flags = SA_RESETHAND };
	sigemptyset(&sa.sa_mask);
	int sigs[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL };
	for (unsigned i = 0; i < sizeof sigs / sizeof *sigs; i++) sigaction(sigs[i], &sa, NULL);
}

static volatile pid_t sup_child;
static void sup_forward(int sig) { if (sup_child > 0) kill(sup_child, sig); }

/* returns >= 0: the exit status of the whole thing (supervisor); -1: this is the compositor, carry on */
static int supervise(void) {
	struct sigaction sa = { .sa_handler = sup_forward };
	sigemptyset(&sa.sa_mask);
	int fwd[] = { SIGTERM, SIGINT, SIGHUP, SIGUSR1, SIGUSR2 };
	time_t stamps[3] = { 0, 0, 0 };
	int n = 0;
	for (;;) {
		pid_t pid = fork();
		if (pid < 0) return 1;
		if (pid == 0) {
			for (unsigned i = 0; i < sizeof fwd / sizeof *fwd; i++) signal(fwd[i], SIG_DFL);
			setenv("WAYHORN_CHILD", "1", 1);
			return -1;
		}
		sup_child = pid;
		for (unsigned i = 0; i < sizeof fwd / sizeof *fwd; i++) sigaction(fwd[i], &sa, NULL);
		int st = 0;
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
		sup_child = 0;
		if (WIFEXITED(st)) return WEXITSTATUS(st);
		int sig = WIFSIGNALED(st) ? WTERMSIG(st) : 0;
		if (sig == SIGTERM || sig == SIGINT || sig == SIGHUP || sig == SIGKILL) return 128 + sig;   /* asked to stop */
		time_t now = time(NULL);
		fprintf(stderr, "wayhorn-compositor: crashed (signal %d), restarting\n", sig);
		{ /* turn the crash file's offsets into function names and lines now, while this binary is still the one that crashed */
			char exe[512];
			ssize_t en = readlink("/proc/self/exe", exe, sizeof exe - 1);
			const char *home = getenv("HOME");
			if (en > 0 && home) {
				exe[en] = 0;
				char cmd[1800];
				snprintf(cmd, sizeof cmd,
					"d=\"${XDG_STATE_HOME:-%s/.local/state}/wayhorn\"; f=$(ls -t \"$d\"/crash-*.txt 2>/dev/null | head -1); "
					"[ -n \"$f\" ] && { echo; echo 'resolved:'; grep -o 'wayhorn-compositor(+0x[0-9a-f]*)' \"$f\" | sed 's/.*(+\\(.*\\))/\\1/' | "
					"xargs -r addr2line -f -C -i -e '%s'; } >> \"$f\" 2>/dev/null", home, exe);
				if (system(cmd) < 0) { }
			}
		}
		if (stamps[n % 3] && now - stamps[n % 3] < 60) { fprintf(stderr, "wayhorn-compositor: crashing too often, giving up\n"); return 1; }
		stamps[n++ % 3] = now;
		setenv("WAYHORN_RESTARTED", "1", 1);
		sleep(1);
	}
}

/* The seat can vanish while we run (the login manager ends the session, a VT switch fails): wlroots then destroys the backend from inside
 * its own event handler and asserts that nothing is still listening to it, which used to abort the compositor with a 300 MB core dump and
 * a pointless restart. Let go of the backend's signals and leave the main loop cleanly instead. */
static struct wl_listener backend_gone_l;
/* wlroots asserts that nothing still listens to the backend when it is destroyed: let go before every wlr_backend_destroy */
static void detach_backend_listeners(struct wh_server *sv) {
	if (backend_gone_l.link.next) { wl_list_remove(&backend_gone_l.link); wl_list_init(&backend_gone_l.link); }
	if (sv->new_output.link.next) { wl_list_remove(&sv->new_output.link); wl_list_init(&sv->new_output.link); }
	if (sv->new_input.link.next) { wl_list_remove(&sv->new_input.link); wl_list_init(&sv->new_input.link); }
}
static bool backend_gone;
static void on_backend_gone(struct wl_listener *l, void *data) {
	(void)l; (void)data;
	backend_gone = true;
	wl_list_remove(&backend_gone_l.link); wl_list_init(&backend_gone_l.link);
	wl_list_remove(&g_server->new_output.link); wl_list_init(&g_server->new_output.link);
	wl_list_remove(&g_server->new_input.link); wl_list_init(&g_server->new_input.link);
	if (endsession_hold_quit(true)) { wlr_log(WLR_INFO, "the session is gone while powering off: staying until the display manager is"); return; }
	wlr_log(WLR_INFO, "the session is gone: shutting down");
	wl_display_terminate(g_server->display);
}

/* The project used to be called "vista-shell". Carry over what an older install left behind: the VISTA_* variables of a login
 * script (the children inherit the WAYHORN_ copies) and the settings / data / state / cache folders, which are renamed once. */
static void legacy_migrate(void) {
	extern char **environ;
	char *old[256]; int n = 0;
	for (char **e = environ; e && *e && n < 256; e++)
		if (!strncmp(*e, "VISTA_", 6)) old[n++] = strdup(*e);
	for (int i = 0; i < n; i++) {
		char *eq = strchr(old[i], '=');
		if (eq) { *eq = 0; char name[200]; snprintf(name, sizeof name, "WAYHORN_%s", old[i] + 6); setenv(name, eq + 1, 0); }
		free(old[i]);
	}
	const char *home = getenv("HOME");
	if (!home) return;
	static const struct { const char *env, *rel; } bases[] = {
		{ "XDG_CONFIG_HOME", ".config" }, { "XDG_DATA_HOME", ".local/share" },
		{ "XDG_STATE_HOME", ".local/state" }, { "XDG_CACHE_HOME", ".cache" } };
	for (unsigned i = 0; i < sizeof bases / sizeof *bases; i++) {
		const char *b = getenv(bases[i].env); char base[512], from[560], to[560]; struct stat st;
		if (b && *b) snprintf(base, sizeof base, "%s", b); else snprintf(base, sizeof base, "%s/%s", home, bases[i].rel);
		snprintf(from, sizeof from, "%s/vista-shell", base); snprintf(to, sizeof to, "%s/wayhorn", base);
		if (stat(from, &st) == 0 && stat(to, &st) != 0 && rename(from, to) == 0)
			fprintf(stderr, "wayhorn: moved %s to %s\n", from, to);
	}
}

static void child_unblock_signals(void) {
	sigset_t none; sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
}

int main(int argc, char *argv[]) {
	/* wl_event_loop_add_signal blocks these signals in the compositor, and a blocked mask survives fork and exec: every
	   program started from here (the shell clients, what they start in turn) would ignore SIGTERM. Unblock in each child. */
	pthread_atfork(NULL, NULL, child_unblock_signals);

	bool autostarted = false;
	legacy_migrate();
	path_add_self();
	{ const char *ab = getenv("WAYHORN_ASSETS"); if (!ws_prepare(ab ? ab : "local-assets/wayhorn")) fprintf(stderr, "wayhorn: could not prepare the shell style assets, using the stock art\n"); }
	if (!getenv("WAYHORN_KEEP_QT_THEME")) { /* Qt apps in this session get a plain light look, not the dark qt6ct/portal scheme */
		setenv("QT_QPA_PLATFORMTHEME", "generic", 1);
		setenv("QT_STYLE_OVERRIDE", "Fusion", 1);
	}
	wlr_log_init(getenv("WAYHORN_DEBUG") ? WLR_DEBUG : WLR_INFO, NULL);
	char *startup_cmd = NULL;
	int c;
	bool greeter = false;
	static const struct option longopts[] = {
		{ "greeter", no_argument, NULL, 'g' }, { "startup", required_argument, NULL, 's' },
		{ "help", no_argument, NULL, 'h' }, { 0 } };
	while ((c = getopt_long(argc, argv, "gs:h", longopts, NULL)) != -1) {
		switch (c) {
		case 's': startup_cmd = optarg; break;
		case 'g': greeter = true; break;
		default:
			printf("Usage: %s [-g|--greeter] [-s startup command]\n  -g  greeter mode: no shortcuts, exit when the startup command exits\n", argv[0]);
			return c == 'h' ? 0 : 1;
		}
	}
	if (!greeter && !getenv("WAYHORN_CHILD") && !getenv("WAYHORN_NO_SUPERVISE")) {
		int rc = supervise();
		if (rc >= 0) return rc;
	}
	if (!greeter) install_crash_handler();
	if (!greeter) { /* greeter mode needs to see the greeter exit */
		/* Reap children with a handler rather than SIG_IGN: an ignored SIGCHLD is inherited through exec, which makes
		 * every child (Xwayland waiting for xkbcomp, Steam, shells...) fail to wait on its own children. */
		struct sigaction sa = { .sa_handler = reap_children, .sa_flags = SA_RESTART | SA_NOCLDSTOP };
		sigemptyset(&sa.sa_mask);
		sigaction(SIGCHLD, &sa, NULL);
	}

	gpu_prepare();
	struct wh_server server = {0};
	server.kiosk = greeter;
	server.display = wl_display_create();
#if WAYLAND_VERSION_MAJOR > 1 || (WAYLAND_VERSION_MAJOR == 1 && WAYLAND_VERSION_MINOR >= 23)
	/* a program busy for a moment (a big picture, a slow disk) does not read what we tell it, and a 1000 Hz mouse fills libwayland's 4 KB
	 * in half a second: then the program was cut off, which looked like a crash. A megabyte is minutes of mouse. */
	wl_display_set_default_max_buffer_size(server.display, 1024 * 1024);
#endif
	server.backend = wlr_backend_autocreate(
		wl_display_get_event_loop(server.display), &server.session);   /* the session: Ctrl+Alt+F1..F12 switch VT */
	if (!server.backend) {
		wlr_log(WLR_ERROR, "failed to create backend");
		return 1;
	}

	/* scenefx renderer: gives us blur, shadows and rounded corners */
	server.renderer = fx_renderer_create(server.backend);
	if (!server.renderer) {
		wlr_log(WLR_ERROR, "failed to create scenefx renderer");
		gpu_retry_in_software(&server, argv);
		return 1;
	}
	wlr_renderer_init_wl_display(server.renderer, server.display);
	server.allocator = wlr_allocator_autocreate(server.backend, server.renderer);
	if (server.allocator) gpu_probe(&server);

	server.compositor = wlr_compositor_create(server.display, 5, server.renderer);
	wlr_subcompositor_create(server.display);
	wlr_fractional_scale_manager_v1_create(server.display, 1); /* 125%, 150%: programs that can draw at that size stay sharp */
	wlr_viewporter_create(server.display);                  /* the Start menu's click-catcher is a scaled 1x1 */
	wlr_single_pixel_buffer_manager_v1_create(server.display);
	wlr_screencopy_manager_v1_create(server.display);       /* grim, wf-recorder */
	/* the newer capture protocol: xdg-desktop-portal-wlr 0.8 prefers it for OBS and browsers (frames only when the screen changes) */
	wlr_ext_image_copy_capture_manager_v1_create(server.display, 1);
	wlr_ext_output_image_capture_source_manager_v1_create(server.display, 1);
	wincap_init(&server);                                   /* and single windows */
	wlr_data_device_manager_create(server.display);
	wlr_data_control_manager_v1_create(server.display);       /* wl-paste / wl-copy and the shell clients can read and set the clipboard without focus */

	server.output_layout = wlr_output_layout_create(server.display);
	wl_list_init(&server.outputs);
	server.new_output.notify = server_new_output;
	wl_signal_add(&server.backend->events.new_output, &server.new_output);

	wlr_xdg_output_manager_v1_create(server.display, server.output_layout); /* grim, wlr-randr */
	output_manager_init(&server);                                          /* wlr-randr / kanshi / Display Settings can change the monitors */
	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene,
		server.output_layout);
	/* Clients (Mesa EGL, kitty, ...) need zwp_linux_dmabuf_v1 to init */
	struct wlr_linux_dmabuf_v1 *dmabuf =
		wlr_linux_dmabuf_v1_create_with_renderer(server.display, 5, server.renderer);
	if (dmabuf) wlr_scene_set_linux_dmabuf_v1(server.scene, dmabuf);
	else wlr_log(WLR_ERROR, "renderer has no dmabuf support; GPU clients will fail");

	/* Aero glass look: moderate blur, slightly boosted saturation */
	int blur_passes = 1, blur_radius = 3;          /* measured on a real Vista: a blur of about 3 px (sigma) behind the glass */
	if (gpu_light()) blur_passes = 0;              /* a Raspberry Pi, a virtual machine: clear glass (gpu.c) */
	{	/* ~/.config/wayhorn/compositor: performance=auto|full|lite|basic (lite: a smaller blur radius, for integrated GPUs; basic: no blur and no
		   window animations, what auto picks for slow graphics), blur_passes=N, blur_radius=N */
		const char *home = getenv("HOME"); char path[600]; snprintf(path, sizeof path, "%s/.config/wayhorn/compositor", home ? home : ".");
		FILE *cf = fopen(path, "r"); char line[160];
		while (cf && fgets(line, sizeof line, cf)) {
			if (!strncmp(line, "performance=lite", 16)) { blur_passes = 1; blur_radius = 2; gpu_set_light(false); }
			else if (!strncmp(line, "performance=full", 16)) { blur_passes = 1; blur_radius = 3; gpu_set_light(false); }
			else if (!strncmp(line, "performance=basic", 17)) { blur_passes = 0; gpu_set_light(true); }
			else if (!strncmp(line, "blur_passes=", 12)) { int v = atoi(line + 12); if (v >= 1 && v <= 5) blur_passes = v; }
			else if (!strncmp(line, "blur_radius=", 12)) { int v = atoi(line + 12); if (v >= 1 && v <= 16) blur_radius = v; }
		}
		if (cf) fclose(cf);
		const char *e = getenv("WAYHORN_BLUR_PASSES"); if (e && atoi(e) >= 1 && atoi(e) <= 5) blur_passes = atoi(e);
	}
	wlr_log(WLR_INFO, "graphics: %s", blur_passes ? gpu_light() ? "light, with blur" : "full" : "light: glass without blur, no window animations");
	wlr_scene_set_blur_num_passes(server.scene, blur_passes);
	wlr_scene_set_blur_radius(server.scene, blur_radius);
	wlr_scene_set_blur_saturation(server.scene, 1.25f);
	wlr_scene_set_blur_brightness(server.scene, 1.05f);

	server_init_layers(&server);
	server_init_lock(&server);
	thumb_init(&server);
	anim_init(&server);
	server_init_views(&server);
	wm_init(&server);
	power_init(&server);
	server_init_input(&server);
	server_init_xwayland(&server);
	protocols_init(&server);
	winicon_init(&server);                                  /* the icons windows bring themselves */

	const char *socket = wl_display_add_socket_auto(server.display);
	if (!socket) {
		detach_backend_listeners(&server);
		wlr_backend_destroy(server.backend);
		return 1;
	}
	if (!wlr_backend_start(server.backend)) {
		detach_backend_listeners(&server);
		wlr_backend_destroy(server.backend);
		wl_display_destroy(server.display);
		return 1;
	}
	setenv("WAYLAND_DISPLAY", socket, true);
	thumb_listen(&server);
	input_layout_ready(&server);
	shell_ready(&server); /* publish the primary output now that the socket name is known */
	if (greeter) {
		if (!startup_cmd) { wlr_log(WLR_ERROR, "greeter mode needs -s <greeter command>"); return 1; }
		wl_event_loop_add_signal(wl_display_get_event_loop(server.display), SIGCHLD, on_sigchld, server.display);
		greeter_pid = spawn(startup_cmd);
	} else if (startup_cmd) spawn(startup_cmd);
	else if (!getenv("WAYHORN_NO_AUTOSTART")) { /* a normal session: bring up the shell */
		shell_enable(&server);
		autostarted = true;
		ui_play_sound(first_session_of_boot() ? "Startup" : "WindowsLogon");   /* Vista: the startup sound once per boot */
	}

	g_server = &server;
	backend_gone_l.notify = on_backend_gone;
	wl_signal_add(&server.backend->events.destroy, &backend_gone_l);
	wl_event_loop_add_signal(wl_display_get_event_loop(server.display), SIGTERM, on_quit, server.display);
	wl_event_loop_add_signal(wl_display_get_event_loop(server.display), SIGINT, on_quit, server.display);
	wl_event_loop_add_signal(wl_display_get_event_loop(server.display), SIGUSR1, on_sigusr1, NULL);
	wl_event_loop_add_signal(wl_display_get_event_loop(server.display), SIGUSR2, on_sigusr2, NULL);
	/* the taskbar's "Switch between windows" button signals us through this pid file */
	char pidpath[512] = "";
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(pidpath, sizeof pidpath, "%s/wayhorn-compositor.%s.pid", rt ? rt : "/tmp", socket);
	FILE *pf = fopen(pidpath, "w");
	if (pf) { fprintf(pf, "%d\n", getpid()); fclose(pf); }
	/* tells wayhorn-endsession that this compositor shows Vista's "Logging off..." itself (an older one would ignore it) */
	char espath[512];
	snprintf(espath, sizeof espath, "%s/wayhorn-endsession.%s", rt ? rt : "/tmp", socket);
	FILE *ef = fopen(espath, "w");
	if (ef) fclose(ef);

	wlr_log(WLR_INFO, "wayhorn-compositor running on WAYLAND_DISPLAY=%s", socket);
	wl_display_run(server.display);
	input_quiet = true;
	if (autostarted) {                         /* Shut Down and Restart played Exit Windows already and left this file */
		char q[512]; const char *r2 = getenv("XDG_RUNTIME_DIR");
		snprintf(q, sizeof q, "%s/wayhorn-quiet-exit", r2 ? r2 : "/tmp");
		if (unlink(q) != 0) ui_play_sound("WindowsLogoff");
	}

	shell_disable();
	if (*pidpath) unlink(pidpath);
	unlink(espath);
	wl_display_destroy_clients(server.display);

	/* wlroots asserts that nothing is still listening when objects are destroyed */
	wl_list_remove(&server.new_output.link);
	wl_list_remove(&server.new_input.link);
	wl_list_remove(&server.request_cursor.link);
	wl_list_remove(&server.request_set_selection.link);
	wl_list_remove(&server.cursor_motion.link);
	wl_list_remove(&server.cursor_motion_abs.link);
	wl_list_remove(&server.cursor_button.link);
	wl_list_remove(&server.cursor_axis.link);
	wl_list_remove(&server.cursor_frame.link);
	wl_list_remove(&server.new_xdg_toplevel.link);
	wl_list_remove(&server.new_xdg_popup.link);
	wl_list_remove(&server.new_decoration.link);
	wl_list_remove(&server.new_layer_surface.link);
	wl_list_remove(&server.new_lock.link);
	power_fini();
	output_manager_fini();   /* its listener on the output layout's change: wlr_output_layout_destroy asserts on it */
	input_extras_fini();
	inputdev_fini();
	if (server.xwayland) {
		wl_list_remove(&server.new_xwayland_surface.link);
		wl_list_remove(&server.xwayland_ready.link);
		wlr_xwayland_destroy(server.xwayland);
	}
	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_xcursor_manager_destroy(server.xcursor_mgr);
	wlr_cursor_destroy(server.cursor);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	if (!backend_gone) { wl_list_remove(&backend_gone_l.link); wlr_backend_destroy(server.backend); }
	wincap_fini();
	wl_display_destroy(server.display);
	return 0;
}
