/* The buffers of a window that repaints whole: up to three, used again once the compositor lets them go, instead of a new
 * memfd, mapping and wl_buffer (and every page faulted in) at each repaint. A buffer comes back cleared, as a new one is. */
#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

struct winbuf { struct wl_buffer *wb; void *data; size_t size; int w, h; bool busy; };
static struct winbuf winbufs[3];
static void winbuf_release(void *d, struct wl_buffer *b) { (void)b; ((struct winbuf *)d)->busy = false; }
static const struct wl_buffer_listener winbuf_listener = { .release = winbuf_release };
/* NULL when all three are still in use (or without memory): the caller makes a one-off buffer, as before */
static struct winbuf *winbuf_get(struct wl_shm *shm, const char *name, int w, int h) {
	struct winbuf *f = NULL;
	for (int i = 0; i < 3; i++) {
		struct winbuf *b = &winbufs[i];
		if (b->busy) continue;
		if (b->wb && (b->w != w || b->h != h)) { wl_buffer_destroy(b->wb); munmap(b->data, b->size); memset(b, 0, sizeof *b); }
		if (b->wb) { memset(b->data, 0, b->size); b->busy = true; return b; }
		if (!f) f = b;
	}
	if (!f) return NULL;
	size_t size = (size_t)w * 4 * h;
	int fd = memfd_create(name, MFD_CLOEXEC);
	if (fd < 0) return NULL;
	if (ftruncate(fd, size) < 0) { close(fd); return NULL; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) { close(fd); return NULL; }
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	f->wb = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	f->data = data; f->size = size; f->w = w; f->h = h; f->busy = true;
	wl_buffer_add_listener(f->wb, &winbuf_listener, f);
	return f;
}
