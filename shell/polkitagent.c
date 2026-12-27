/* wayhorn-polkit-agent: the session's polkit authentication agent. When something asks for administrator rights
 * (pkexec, a settings tool, a package manager, an application's "unlock" button) polkit sends the request here and the
 * answer comes from the Vista UAC dialog (wayhorn-uac): it is shown, the password the user types is fed to polkit's
 * helper, and a wrong password brings the dialog back with "Incorrect password". Esc / Cancel cancels the request.
 *
 * This process only speaks GLib and D-Bus; the dialog is a separate Wayland program (wayhorn-uac) whose stdout carries
 * the answer ("OK\n<password>\n" or "CANCEL\n"), so the two event loops never meet. The shell supervisor starts it. */
#define _GNU_SOURCE
#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE
#include <gio/gio.h>
#include <glib.h>
#include <polkit/polkit.h>
#include <polkitagent/polkitagent.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

typedef struct { PolkitAgentListener parent; } WhAgent;
typedef struct { PolkitAgentListenerClass parent_class; } WhAgentClass;
G_DEFINE_TYPE(WhAgent, wh_agent, POLKIT_AGENT_TYPE_LISTENER)

typedef struct {
	GTask *task;
	char *action_id, *message, *icon, *program, *cookie, *user;
	PolkitIdentity *identity;
	PolkitAgentSession *session;
	GCancellable *cancellable;
	gulong cancel_id;
	GSubprocess *dialog;
	char *error;                      /* shown on the next dialog: "Incorrect password..." */
	gboolean cancelled, finished;
} Req;

static char *dialog_path(void) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n > 0) {
		self[n] = 0;
		char *slash = strrchr(self, '/');
		if (slash) {
			*slash = 0;
			char *p = g_strdup_printf("%s/wayhorn-uac", self);
			if (g_file_test(p, G_FILE_TEST_IS_EXECUTABLE)) return p;
			g_free(p);
		}
	}
	return g_strdup("wayhorn-uac");
}

/* the user to ask for: ourselves when polkit allows it, else the first user it offers */
static PolkitIdentity *pick_identity(GList *identities) {
	PolkitIdentity *first = NULL;
	for (GList *l = identities; l; l = l->next) {
		if (!POLKIT_IS_UNIX_USER(l->data)) continue;
		if (!first) first = l->data;
		if (polkit_unix_user_get_uid(POLKIT_UNIX_USER(l->data)) == getuid()) return l->data;
	}
	return first;
}

static void req_free(Req *r) {
	if (r->cancel_id) g_cancellable_disconnect(r->cancellable, r->cancel_id);
	if (r->session) g_object_unref(r->session);
	if (r->dialog) g_object_unref(r->dialog);
	if (r->identity) g_object_unref(r->identity);
	if (r->cancellable) g_object_unref(r->cancellable);
	g_free(r->action_id); g_free(r->message); g_free(r->icon); g_free(r->program); g_free(r->cookie);
	g_free(r->user); g_free(r->error);
	g_free(r);
}

static void req_finish(Req *r) {
	if (r->finished) return;
	r->finished = TRUE;
	g_task_return_boolean(r->task, TRUE);   /* polkit itself learns the outcome from the cookie; this only ends the request */
	g_object_unref(r->task);
	req_free(r);
}

static void start_session(Req *r);

static void on_completed(PolkitAgentSession *s, gboolean gained, gpointer data) {
	(void)s;
	Req *r = data;
	if (gained || r->cancelled || g_cancellable_is_cancelled(r->cancellable)) { req_finish(r); return; }
	g_free(r->error);
	r->error = g_strdup("Incorrect password. Please try again.");
	start_session(r);                       /* a fresh session: the dialog comes back with the message */
}

static void dialog_done(GObject *src, GAsyncResult *res, gpointer data) {
	Req *r = data;
	/* the dialog has ended: read what it said, without waiting for the pipe to close. A helper it started for its pictures (glycin,
	 * where gdk-pixbuf uses it: Alpine) may outlive it and hold the other end, and the password would never go through */
	char *out = g_malloc0(4096); gsize n = 0; gssize k;
	GInputStream *in = g_subprocess_get_stdout_pipe(G_SUBPROCESS(src));
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	while (in && n < 4095 && (k = g_pollable_input_stream_read_nonblocking(G_POLLABLE_INPUT_STREAM(in), out + n, 4095 - n, NULL, NULL)) > 0) n += (gsize)k;
	g_clear_object(&r->dialog);
	if (r->finished) { g_free(out); return; }
	if (out && g_str_has_prefix(out, "OK\n")) {
		char *pw = g_strdup(out + 3);
		pw[strcspn(pw, "\n")] = 0;
		polkit_agent_session_response(r->session, pw);
		memset(pw, 0, strlen(pw));         /* do not leave the password around */
		g_free(pw);
	} else {
		r->cancelled = TRUE;
		polkit_agent_session_cancel(r->session);
	}
	if (out) { memset(out, 0, strlen(out)); g_free(out); }
}

/* PAM wants an answer: show the dialog */
static void on_request(PolkitAgentSession *s, const gchar *request, gboolean echo_on, gpointer data) {
	(void)s; (void)echo_on;
	Req *r = data;
	if (r->dialog) return;
	char *bin = dialog_path();
	GPtrArray *argv = g_ptr_array_new_with_free_func(NULL);
	g_ptr_array_add(argv, bin);
	const char *pairs[][2] = {
		{ "--action", r->action_id }, { "--message", r->message }, { "--program", r->program },
		{ "--user", r->user }, { "--icon", r->icon }, { "--error", r->error },
	};
	for (unsigned i = 0; i < G_N_ELEMENTS(pairs); i++)
		if (pairs[i][1] && *pairs[i][1]) { g_ptr_array_add(argv, (gpointer)pairs[i][0]); g_ptr_array_add(argv, (gpointer)pairs[i][1]); }
	/* PAM's own prompt ("Password: ") is not a sentence; the dialog has its own wording unless it is something else */
	if (request && *request && !g_str_has_prefix(request, "Password") && !g_str_has_prefix(request, "password")) {
		g_ptr_array_add(argv, (gpointer)"--prompt"); g_ptr_array_add(argv, (gpointer)request);
	}
	g_ptr_array_add(argv, NULL);
	GError *err = NULL;
	r->dialog = g_subprocess_newv((const gchar *const *)argv->pdata, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &err);
	g_ptr_array_free(argv, TRUE);
	g_free(bin);
	if (!r->dialog) {
		g_printerr("wayhorn-polkit-agent: cannot start the dialog: %s\n", err ? err->message : "?");
		g_clear_error(&err);
		r->cancelled = TRUE;
		polkit_agent_session_cancel(r->session);
		return;
	}
	g_subprocess_wait_async(r->dialog, NULL, dialog_done, r);
}

static void on_show_text(PolkitAgentSession *s, const gchar *text, gpointer data) { (void)s; (void)data; (void)text; }

static void start_session(Req *r) {
	if (r->session) { g_object_unref(r->session); r->session = NULL; }
	r->session = polkit_agent_session_new(r->identity, r->cookie);
	g_signal_connect(r->session, "request", G_CALLBACK(on_request), r);
	g_signal_connect(r->session, "show-error", G_CALLBACK(on_show_text), r);
	g_signal_connect(r->session, "show-info", G_CALLBACK(on_show_text), r);
	g_signal_connect(r->session, "completed", G_CALLBACK(on_completed), r);
	polkit_agent_session_initiate(r->session);
}

/* polkit gave up on the request (the program that asked went away): drop the dialog */
static void on_cancelled(GCancellable *c, gpointer data) {
	(void)c;
	Req *r = data;
	r->cancelled = TRUE;
	if (r->dialog) g_subprocess_force_exit(r->dialog);
	if (r->session) polkit_agent_session_cancel(r->session);
	req_finish(r);
}

static void wh_initiate(PolkitAgentListener *listener, const gchar *action_id, const gchar *message, const gchar *icon_name,
		PolkitDetails *details, const gchar *cookie, GList *identities, GCancellable *cancellable,
		GAsyncReadyCallback callback, gpointer user_data) {
	Req *r = g_new0(Req, 1);
	r->task = g_task_new(listener, cancellable, callback, user_data);
	r->action_id = g_strdup(action_id);
	r->message = g_strdup(message);
	r->icon = g_strdup(icon_name);
	r->cookie = g_strdup(cookie);
	const char *prog = details ? polkit_details_lookup(details, "program") : NULL;
	if (!prog && details) prog = polkit_details_lookup(details, "command_line");
	r->program = g_strdup(prog);
	PolkitIdentity *id = pick_identity(identities);
	if (!id) {
		g_task_return_new_error(r->task, G_IO_ERROR, G_IO_ERROR_FAILED, "no usable identity");
		g_object_unref(r->task);
		req_free(r);
		return;
	}
	r->identity = g_object_ref(id);
	char *s = polkit_identity_to_string(id);
	r->user = g_strdup(strchr(s, ':') ? strchr(s, ':') + 1 : s);
	g_free(s);
	if (cancellable) {
		r->cancellable = g_object_ref(cancellable);
		r->cancel_id = g_cancellable_connect(cancellable, G_CALLBACK(on_cancelled), r, NULL);
	}
	start_session(r);
}

static gboolean wh_finish(PolkitAgentListener *listener, GAsyncResult *res, GError **error) {
	(void)listener;
	return g_task_propagate_boolean(G_TASK(res), error);
}

static void wh_agent_init(WhAgent *self) { (void)self; }
static void wh_agent_class_init(WhAgentClass *klass) {
	PolkitAgentListenerClass *lc = (PolkitAgentListenerClass *)klass;
	lc->initiate_authentication = wh_initiate;
	lc->initiate_authentication_finish = wh_finish;
}

int main(void) {
	/* this process has no Wayland connection to notice the desktop ending: leave with the compositor that started us,
	 * or the session would keep an agent registered that has nowhere to show its dialog */
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() == 1) return 0;
	GError *err = NULL;
	PolkitSubject *subject = polkit_unix_session_new_for_process_sync(getpid(), NULL, &err);
	if (!subject) {   /* not in a logind session (a bare dev session): register for this process instead */
		g_clear_error(&err);
		subject = polkit_unix_process_new_for_owner(getpid(), 0, getuid());
	}
	PolkitAgentListener *listener = g_object_new(wh_agent_get_type(), NULL);
	if (!polkit_agent_listener_register(listener, POLKIT_AGENT_REGISTER_FLAGS_NONE, subject, "/org/wayhorn/PolicyKit1/AuthenticationAgent", NULL, &err)) {
		g_printerr("wayhorn-polkit-agent: cannot register (another agent running?): %s\n", err ? err->message : "?");
		for (;;) pause();   /* stay quiet and alive: the shell would restart an exiting agent in a loop */
	}
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
