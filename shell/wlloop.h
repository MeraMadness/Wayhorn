/* wlloop.h : the start of a program's event loop. When the compositor goes away (log off, a crash) wl_display_dispatch_pending fails
   for ever: a loop that ignores it never ends, and a program that keeps drawing then queues buffers until the memory is full. */
#pragma once
#include <stdbool.h>
#include <wayland-client.h>

/* like wl_display_prepare_read in its usual loop; false = the connection is gone, leave the main loop */
static inline bool wl_loop_prepare(struct wl_display *d) {
	while (wl_display_prepare_read(d) != 0) if (wl_display_dispatch_pending(d) < 0) return false;
	if (wl_display_get_error(d)) { wl_display_cancel_read(d); return false; }
	return true;
}
