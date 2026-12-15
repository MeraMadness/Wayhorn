/* wayhorn-endsession logoff|restart|shutdown: Log Off, Restart and Shut Down as Vista shows them. The compositor does
 * the work (src/endsession.c: the windows close, then "Logging off..." / "Shutting down..." on the logon background);
 * this only asks it to. With no compositor to ask, it does what the menus used to do directly. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static const char *fallback(const char *what) {
	if (!strcmp(what, "logoff"))
		return "kill -TERM \"$(cat \"$XDG_RUNTIME_DIR/wayhorn-compositor.$WAYLAND_DISPLAY.pid\")\" || loginctl terminate-user \"$USER\"";
	if (!strcmp(what, "restart"))
		return "wayhorn-sound SystemExit --wait 5000; touch \"$XDG_RUNTIME_DIR/wayhorn-quiet-exit\"; loginctl reboot || systemctl reboot";
	return "wayhorn-sound SystemExit --wait 5000; touch \"$XDG_RUNTIME_DIR/wayhorn-quiet-exit\"; loginctl poweroff || systemctl poweroff";
}

int main(int argc, char **argv) {
	const char *what = argc > 1 ? argv[1] : "";
	if (strcmp(what, "logoff") && strcmp(what, "restart") && strcmp(what, "shutdown")) {
		fprintf(stderr, "usage: wayhorn-endsession logoff|restart|shutdown\n");
		return 2;
	}
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char mark[600];
	snprintf(mark, sizeof mark, "%s/wayhorn-endsession.%s", rt ? rt : "/tmp", disp ? disp : "");
	if (rt && disp && access(mark, F_OK) == 0) {            /* a compositor that knows "endsession" (src/main.c) */
		struct sockaddr_un addr = { .sun_family = AF_UNIX };
		snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-compositor.%s.sock", rt, disp);
		char msg[64]; snprintf(msg, sizeof msg, "endsession %s", what);
		int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		if (fd >= 0 && sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&addr, sizeof addr) == (ssize_t)strlen(msg)) return 0;
	}
	execl("/bin/sh", "sh", "-c", fallback(what), (char *)NULL);
	return 127;
}
