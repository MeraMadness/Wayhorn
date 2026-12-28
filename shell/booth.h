/* booth.h: the picture side of Photo Booth: the camera (V4L2, read straight from the kernel in a thread) and the effects.
 * Frames are 0x00RRGGBB, one uint32_t per pixel. Included once, by photobooth.c. */
#pragma once
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <jpeglib.h>

struct frame { int w, h; uint32_t *px; size_t cap; };
static bool frame_size(struct frame *f, int w, int h) {
	if (w < 16 || h < 16 || w > 7680 || h > 4320) return false;
	size_t n = (size_t)w * h;
	if (n > f->cap) { uint32_t *p = realloc(f->px, n * 4); if (!p) return false; f->px = p; f->cap = n; }
	f->w = w; f->h = h; return true;
}

/* ---------- decoding ---------- */

struct jerr { struct jpeg_error_mgr m; jmp_buf jb; };
static void jerr_exit(j_common_ptr c) { longjmp(((struct jerr *)c->err)->jb, 1); }
static void jerr_quiet(j_common_ptr c, int level) { if (level < 0) c->err->num_warnings++; }          /* -1: damaged data */
static void jerr_msg(j_common_ptr c) { (void)c; }
static long jpeg_warned;                                                      /* damage found in the last one */
static bool jpeg_to_frame(const uint8_t *d, size_t n, struct frame *f) {      /* a webcam's MJPEG frame; a broken one is skipped */
	struct jpeg_decompress_struct c; struct jerr e;
	c.err = jpeg_std_error(&e.m); e.m.error_exit = jerr_exit; e.m.emit_message = jerr_quiet; e.m.output_message = jerr_msg;
	if (setjmp(e.jb)) { jpeg_destroy_decompress(&c); return false; }
	jpeg_create_decompress(&c); jpeg_mem_src(&c, d, n);
	if (jpeg_read_header(&c, TRUE) != JPEG_HEADER_OK) { jpeg_destroy_decompress(&c); return false; }
	c.out_color_space = JCS_EXT_BGRX; c.dct_method = JDCT_IFAST; c.do_fancy_upsampling = FALSE;
	jpeg_start_decompress(&c);
	if (!frame_size(f, c.output_width, c.output_height)) { jpeg_destroy_decompress(&c); return false; }
	while (c.output_scanline < c.output_height) { JSAMPROW r = (JSAMPROW)(f->px + (size_t)c.output_scanline * f->w); jpeg_read_scanlines(&c, &r, 1); }
	jpeg_finish_decompress(&c); jpeg_warned = e.m.num_warnings; jpeg_destroy_decompress(&c); return true;
}
static inline int c8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static inline uint32_t yuv(int y, int u, int v) {                             /* BT.601, limited range: what webcams send */
	y = 298 * (y - 16) + 128; u -= 128; v -= 128;
	return (uint32_t)c8((y + 409 * v) >> 8) << 16 | (uint32_t)c8((y - 100 * u - 208 * v) >> 8) << 8 | (uint32_t)c8((y + 516 * u) >> 8);
}
static bool yuyv_to_frame(const uint8_t *d, size_t n, int w, int h, int stride, struct frame *f) {
	if (stride < w * 2 || n < (size_t)stride * h || !frame_size(f, w, h)) return false;
	for (int y = 0; y < h; y++) { const uint8_t *s = d + (size_t)y * stride; uint32_t *o = f->px + (size_t)y * w; for (int x = 0; x + 1 < w; x += 2, s += 4) { o[x] = yuv(s[0], s[1], s[3]); o[x + 1] = yuv(s[2], s[1], s[3]); } }
	return true;
}
static bool nv12_to_frame(const uint8_t *d, size_t n, int w, int h, int stride, struct frame *f) {
	if (stride < w || n < (size_t)stride * h * 3 / 2 || !frame_size(f, w, h)) return false;
	for (int y = 0; y < h; y++) { const uint8_t *s = d + (size_t)y * stride, *c = d + (size_t)stride * (h + y / 2); uint32_t *o = f->px + (size_t)y * w; for (int x = 0; x < w; x++) o[x] = yuv(s[x], c[x & ~1], c[x | 1]); }
	return true;
}

/* ---------- the camera ---------- */

struct camdev { char path[32], name[40]; bool grabber; };
static int xioctl(int fd, unsigned long r, void *a) { int n; do n = ioctl(fd, r, a); while (n < 0 && errno == EINTR); return n; }
static uint32_t cam_format(int fd, uint32_t but) {                            /* the format to ask for (not "but"), 0 for none we can read */
	bool mj = false, yu = false, nv = false;
	for (struct v4l2_fmtdesc d = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE }; !xioctl(fd, VIDIOC_ENUM_FMT, &d); d.index++) {
		if (d.pixelformat == but) continue;
		mj |= d.pixelformat == V4L2_PIX_FMT_MJPEG; yu |= d.pixelformat == V4L2_PIX_FMT_YUYV; nv |= d.pixelformat == V4L2_PIX_FMT_NV12;
	}
	return mj ? V4L2_PIX_FMT_MJPEG : yu ? V4L2_PIX_FMT_YUYV : nv ? V4L2_PIX_FMT_NV12 : 0;
}
static long cam_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
static int cam_list(struct camdev *l, int max) {                              /* cameras first, HDMI capture boxes after them */
	int n = 0;
	for (int pass = 0; pass < 2; pass++) for (int i = 0; i < 64 && n < max; i++) {
		char p[32]; snprintf(p, sizeof p, "/dev/video%d", i); int fd = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC); if (fd < 0) continue;
		struct v4l2_capability c = { 0 };
		if (!xioctl(fd, VIDIOC_QUERYCAP, &c)) {
			uint32_t k = c.capabilities & V4L2_CAP_DEVICE_CAPS ? c.device_caps : c.capabilities;
			bool g = strcasestr((char *)c.card, "elgato") || strcasestr((char *)c.card, "capture") || strcasestr((char *)c.card, "cam link") || strcasestr((char *)c.card, "hdmi");
			if (g == (pass == 1) && k & V4L2_CAP_VIDEO_CAPTURE && k & V4L2_CAP_STREAMING && cam_format(fd, 0)) {
				memcpy(l[n].path, p, sizeof p); snprintf(l[n].name, sizeof l[n].name, "%.32s", (char *)c.card); l[n].grabber = g;
				char *co = strchr(l[n].name, ':'); if (co) *co = 0;           /* "Integrated Camera: Integrated C" */
				n++;
			}
		}
		close(fd);
	}
	return n;
}

static struct {
	pthread_t th; bool on; volatile bool stop; int efd;                       /* efd: a new frame, or a new state */
	pthread_mutex_t mu; struct frame ready; bool fresh; char path[1024], err[160];
} cam = { .mu = PTHREAD_MUTEX_INITIALIZER, .efd = -1 };
static void cam_say(const char *e) { pthread_mutex_lock(&cam.mu); snprintf(cam.err, sizeof cam.err, "%s", e); pthread_mutex_unlock(&cam.mu); eventfd_write(cam.efd, 1); }
static void cam_give(struct frame *f) { pthread_mutex_lock(&cam.mu); struct frame t = cam.ready; cam.ready = *f; *f = t; cam.fresh = true; cam.err[0] = 0; pthread_mutex_unlock(&cam.mu); eventfd_write(cam.efd, 1); }
static bool cam_take(struct frame *f) { pthread_mutex_lock(&cam.mu); bool n = cam.fresh; if (n) { struct frame t = cam.ready; cam.ready = *f; *f = t; cam.fresh = false; } pthread_mutex_unlock(&cam.mu); return n; }

static void *cam_file(void *u) {                                              /* a file of JPEG frames in a row (ffmpeg -c:v mjpeg -f mjpeg): for tests, no camera is opened */
	(void)u; FILE *fp = fopen(cam.path, "rb"); if (!fp) { cam_say("The file could not be opened."); return NULL; }
	fseek(fp, 0, SEEK_END); long n = ftell(fp); rewind(fp); uint8_t *d = n > 0 ? malloc(n) : NULL; struct frame f = { 0 };
	if (d && fread(d, 1, n, fp) == (size_t)n) for (long at = 0; !cam.stop;) {
		long e = at + 2; while (e + 1 < n && !(d[e] == 0xff && d[e + 1] == 0xd8)) e++;
		if (e + 1 >= n) e = n;
		if (jpeg_to_frame(d + at, e - at, &f)) cam_give(&f);
		at = e >= n ? 0 : e; usleep(33000);
	}
	free(d); free(f.px); fclose(fp); return NULL;
}
/* One go at the camera. 0: asked to stop, 1: it was unplugged, 2: another program has it, -1: it refused or sent nothing usable, -2: nearly all damaged. */
static int cam_try(uint32_t want, int first, bool *worked, long wait, long limit) {      /* wait: ms for the first picture; limit: stop after so many ms (0: never) */
	long t_on = 0, t_first = -1; int n_buf = 0, n_flag = 0, n_ok = 0, n_bad = 0; uint32_t big = 0; long at[3] = { 0 };       /* at: when the last picture of each grade came */
	int fd = open(cam.path, O_RDWR | O_NONBLOCK | O_CLOEXEC), res = -1; struct frame f = { 0 }; struct { void *p; size_t n; } b[4] = { 0 }; unsigned nb = 0; bool streaming = false, set = false;
	if (fd < 0) return errno == EBUSY ? 2 : errno == ENODEV || errno == ENXIO || errno == ENOENT ? 1 : -1;
	struct v4l2_format fm = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	static const int size[][2] = { { 1280, 720 }, { 640, 480 } };
	for (int i = first; i < 2 && !set; i++) {
		fm.fmt.pix = (struct v4l2_pix_format){ .width = size[i][0], .height = size[i][1], .pixelformat = want, .field = V4L2_FIELD_ANY };
		if (!xioctl(fd, VIDIOC_S_FMT, &fm)) set = true;
		else if (errno == EBUSY) { res = 2; goto out; }
		else fprintf(stderr, "photo booth: format %dx%d: %s\n", size[i][0], size[i][1], strerror(errno));
	}
	if (!set) goto out;
	want = fm.fmt.pix.pixelformat;
	struct v4l2_streamparm sp = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE }; sp.parm.capture.timeperframe = (struct v4l2_fract){ 1, 30 }; xioctl(fd, VIDIOC_S_PARM, &sp);
	struct v4l2_requestbuffers rq = { .count = 4, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	if (xioctl(fd, VIDIOC_REQBUFS, &rq) || rq.count < 2) { if (errno == EBUSY) res = 2; fprintf(stderr, "photo booth: buffers: %s\n", strerror(errno)); goto out; }
	for (nb = 0; nb < rq.count && nb < 4; nb++) {
		struct v4l2_buffer v = { .type = rq.type, .memory = V4L2_MEMORY_MMAP, .index = nb };
		if (xioctl(fd, VIDIOC_QUERYBUF, &v)) break;
		b[nb].p = mmap(NULL, v.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, v.m.offset); if (b[nb].p == MAP_FAILED) { b[nb].p = NULL; break; }
		b[nb].n = v.length; if (xioctl(fd, VIDIOC_QBUF, &v)) { nb++; break; }
	}
	int t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (nb < 2 || xioctl(fd, VIDIOC_STREAMON, &t)) { if (nb >= 2 && errno == EBUSY) res = 2; fprintf(stderr, "photo booth: start: %s\n", strerror(errno)); goto out; }
	streaming = true; t_on = cam_ms();
	long good = t_on;                                                 /* the last usable picture */
	while (!cam.stop) {
		if (cam_ms() - good > (*worked ? 5000 : wait)) goto out;
		if (limit && cam_ms() - t_on > limit) { res = 0; goto out; }
		struct pollfd p = { fd, POLLIN, 0 }; if (poll(&p, 1, 200) <= 0) continue;
		int last = -1; uint32_t used = 0; bool gone = false, flag = false;
		for (;;) {                                                    /* only the newest picture is decoded */
			struct v4l2_buffer v = { .type = rq.type, .memory = V4L2_MEMORY_MMAP };
			if (xioctl(fd, VIDIOC_DQBUF, &v)) { gone = errno == ENODEV || (errno != EAGAIN && p.revents & (POLLERR | POLLHUP)); break; }
			if (v.index >= nb) break;
			if (last >= 0) { struct v4l2_buffer q = { .type = rq.type, .memory = V4L2_MEMORY_MMAP, .index = last }; xioctl(fd, VIDIOC_QBUF, &q); }
			last = v.index; used = v.bytesused; n_buf++; flag = v.flags & V4L2_BUF_FLAG_ERROR; n_flag += flag;
			if (t_first < 0) t_first = cam_ms() - t_on;
			if (used > big) big = used;
		}
		if (gone) { res = 1; goto out; }
		if (last < 0) { usleep(5000); continue; }
		if (used > b[last].n) used = b[last].n;
		int w = fm.fmt.pix.width, h = fm.fmt.pix.height, st = fm.fmt.pix.bytesperline;
		bool ok = used && (want == V4L2_PIX_FMT_YUYV ? yuyv_to_frame(b[last].p, used, w, h, st ? st : w * 2, &f) : want == V4L2_PIX_FMT_NV12 ? nv12_to_frame(b[last].p, used, w, h, st ? st : w, &f) : jpeg_to_frame(b[last].p, used, &f));
		struct v4l2_buffer q = { .type = rq.type, .memory = V4L2_MEMORY_MMAP, .index = last }; xioctl(fd, VIDIOC_QBUF, &q);
		if (!ok) continue;
		/* pieces get lost on a busy USB hub, and the picture comes out in shifted blocks. 2: whole, 1: flagged by the driver yet it reads well
		 * (some webcams flag them all), 0: damaged. A lesser one is shown only when nothing better came for a second. */
		int g = want == V4L2_PIX_FMT_MJPEG && jpeg_warned ? 0 : flag ? 1 : 2; long now = cam_ms(); at[g] = good = now; n_ok++; n_bad += !g;
		bool better = false; for (int k = g + 1; k < 3; k++) better |= at[k] && now - at[k] < 1000;
		if (better || (!g && now - t_on < 1000)) continue;
		cam_give(&f); *worked = true;
		if (!g && !limit && first == 0 && now - t_on > 2500 && n_bad * 4 > n_ok * 3) { res = -2; goto out; }        /* most are damaged: a smaller picture has less to lose */
	}
	res = 0;
out:
	if (streaming) fprintf(stderr, "photo booth: %.4s %dx%d: first after %ld ms, %d received, %d flagged, %d usable, %d of them damaged, largest %u bytes\n", (char *)&want, fm.fmt.pix.width, fm.fmt.pix.height, t_first, n_buf, n_flag, n_ok, n_bad, big);
	if (streaming) { int ty = V4L2_BUF_TYPE_VIDEO_CAPTURE; xioctl(fd, VIDIOC_STREAMOFF, &ty); }
	for (unsigned i = 0; i < 4; i++) if (b[i].p) munmap(b[i].p, b[i].n);
	free(f.px); close(fd); return res;
}
/* Some webcams refuse the first command after sleeping (a protocol error, -71 in the kernel's log), others only fail in one format:
 * it is tried again, closed in between, smaller and then uncompressed, before giving up. */
static void *cam_run(void *u) {
	(void)u; int fd = open(cam.path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) { cam_say(errno == EACCES ? "You are not allowed to use the camera: your account must be in the \"video\" group." : "The camera could not be opened."); return NULL; }
	uint32_t f1 = cam_format(fd, 0), f2 = cam_format(fd, f1); if (!f2) f2 = f1;                    /* fd stays open: the camera does not fall asleep between two goes */
	bool worked = false; int r = -1, small = 0, hurt = 0;
	for (int go = 0; go < 6 && !cam.stop; go++) {
		uint32_t want = go < 4 ? f1 : f2;
		r = cam_try(want, want == V4L2_PIX_FMT_MJPEG && go < 3 ? small : 1, &worked, go ? 5000 : 8000, 0);
		if (r == -2) { small = hurt++ > 0; worked = false; go = -1; usleep(300000); continue; }       /* a fresh start often cures it; then the smaller size */       /* uncompressed 720p is slow over USB 2: 640 x 480 there */
		if (r == 0 || r == 1 || (r == 2 && go >= 2)) break;
		if (worked) { worked = false; go = 0; }                                    /* it had been running: from the start again */
		for (int i = 0; i < 8 + go * 6 && !cam.stop; i++) usleep(50000);
	}
	close(fd);
	if (!cam.stop && r) cam_say(r == 1 ? "The camera was disconnected." : r == 2 ? "Another program is using the camera. Close it, then try again." : "The camera is not sending a picture. Unplug it and plug it in again, then try again.");
	return NULL;
}
/* --check: what each camera does, in numbers; no picture is shown or kept */
static int cam_check(void) {
	struct camdev l[8]; int n = cam_list(l, 8), any = 0; if (!n) printf("no camera found\n");
	for (int i = 0; i < n; i++) {
		if (l[i].grabber) { printf("%s %s: capture box, skipped\n", l[i].path, l[i].name); continue; }
		printf("%s %s\n", l[i].path, l[i].name); fflush(stdout); snprintf(cam.path, sizeof cam.path, "%s", l[i].path);
		int fd = open(cam.path, O_RDWR | O_NONBLOCK | O_CLOEXEC); if (fd < 0) { perror(cam.path); continue; }
		uint32_t f1 = cam_format(fd, 0), f2 = cam_format(fd, f1); if (!f2) f2 = f1;
		for (int go = 0; go < 4; go++) { bool w = false; int r = cam_try(go < 3 ? f1 : f2, go < 2 ? 0 : 1, &w, 8000, 3000); printf("  go %d: %s\n", go + 1, w ? "works" : r == 2 ? "in use by another program" : r == 1 ? "gone" : "no picture"); fflush(stdout); any |= w; usleep(700000); }
		close(fd);
	}
	return !any;
}
static void cam_stop(void) { if (!cam.on) return; cam.stop = true; pthread_join(cam.th, NULL); cam.on = false; pthread_mutex_lock(&cam.mu); cam.fresh = false; pthread_mutex_unlock(&cam.mu); }
static void cam_start(const char *path) {
	cam_stop(); snprintf(cam.path, sizeof cam.path, "%s", path); cam.stop = false; cam.err[0] = 0;
	cam.on = !pthread_create(&cam.th, NULL, strncmp(path, "/dev/", 5) ? cam_file : cam_run, NULL);
}

/* ---------- the effects ---------- */

enum { E_NORMAL, E_SEPIA, E_BW, E_GLOW, E_COMIC, E_PENCIL, E_THERMAL, E_XRAY, E_POP, E_BULGE, E_DENT, E_TWIRL, E_SQUEEZE, E_MIRROR, E_TUNNEL, E_FISH, E_STRETCH, N_FX };
static const char *const fx_name[N_FX] = { "Normal", "Sepia", "Black and White", "Glow", "Comic Book", "Colored Pencil", "Thermal Camera", "X-Ray", "Pop Art", "Bulge", "Dent", "Twirl", "Squeeze", "Mirror", "Light Tunnel", "Fish Eye", "Stretch" };
static inline int luma(uint32_t p) { return ((p >> 16 & 255) * 77 + (p >> 8 & 255) * 150 + (p & 255) * 29) >> 8; }

static void fx_map(int e, int w, int h, int32_t *m) {                         /* where each pixel comes from */
	double cx = (w - 1) / 2.0, cy = (h - 1) / 2.0, R = fmin(w, h) * 0.5;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		double dx = (x - cx) / R, dy = (y - cy) / R, r = sqrt(dx * dx + dy * dy), sx = dx, sy = dy, k = 1;
		switch (e) {
		case E_BULGE: if (r < 1) k = 0.45 + 0.55 * r * r; sx = dx * k; sy = dy * k; break;
		case E_DENT: if (r < 1) k = 1 + 1.1 * (1 - r) * (1 - r); sx = dx * k; sy = dy * k; break;
		case E_TWIRL: { double a = r < 1.2 ? 3.4 * (1 - r / 1.2) * (1 - r / 1.2) : 0; sx = dx * cos(a) - dy * sin(a); sy = dx * sin(a) + dy * cos(a); break; }
		case E_SQUEEZE: sx = dx * (1 + 1.3 * exp(-dx * dx * 5)); break;
		case E_MIRROR: sx = -fabs(dx); break;
		case E_TUNNEL: if (r > 0.55) { sx = dx * 0.55 / r; sy = dy * 0.55 / r; } break;
		case E_FISH: { double D = sqrt((double)w * w + (double)h * h) / 2 / R, q = r / D; k = 0.42 + 0.58 * q * q; sx = dx * k; sy = dy * k; break; }
		case E_STRETCH: sx = dx * (fabs(dx) < 0.9 ? 0.35 + 0.65 * fabs(dx) / 0.9 : 1); break;
		}
		int ix = (int)lround(cx + sx * R), iy = (int)lround(cy + sy * R);
		ix = ix < 0 ? 0 : ix >= w ? w - 1 : ix; iy = iy < 0 ? 0 : iy >= h ? h - 1 : iy; m[(size_t)y * w + x] = iy * w + ix;
	}
}
static uint32_t heat[256], sepia[256]; static uint8_t post[256];
static void fx_tables(void) {
	static const struct { int at, r, g, b; } k[] = { { 0, 0, 0, 40 }, { 50, 20, 0, 170 }, { 95, 170, 0, 170 }, { 140, 235, 60, 20 }, { 195, 255, 190, 0 }, { 255, 255, 255, 210 } };
	for (int i = 0; i < 256; i++) {
		int j = 0; while (j < 4 && i > k[j + 1].at) j++;
		double t = (double)(i - k[j].at) / (k[j + 1].at - k[j].at);
		heat[i] = (uint32_t)(k[j].r + t * (k[j + 1].r - k[j].r)) << 16 | (uint32_t)(k[j].g + t * (k[j + 1].g - k[j].g)) << 8 | (uint32_t)(k[j].b + t * (k[j + 1].b - k[j].b));
		sepia[i] = (uint32_t)c8(i * 1.08 + 14) << 16 | (uint32_t)c8(i * 0.93 + 2) << 8 | (uint32_t)c8(i * 0.72);
		post[i] = i < 40 ? 20 : i < 95 ? 80 : i < 150 ? 140 : i < 205 ? 200 : 250;
	}
}
static void blur(const uint32_t *s, uint32_t *o, int w, int h, int r) {         /* a box, both ways */
	uint32_t *t = malloc((size_t)w * h * 4); if (!t) { memcpy(o, s, (size_t)w * h * 4); return; }
	for (int pass = 0; pass < 2; pass++) {
		const uint32_t *a = pass ? t : s; uint32_t *z = pass ? o : t; int n = pass ? h : w, m = pass ? w : h, st = pass ? w : 1, ln = pass ? 1 : w, d = 2 * r + 1;
		for (int j = 0; j < m; j++) {
			const uint32_t *p = a + (size_t)j * ln; uint32_t *q = z + (size_t)j * ln; int R = 0, G_ = 0, B = 0;
#define AT(i) p[(size_t)((i) < 0 ? 0 : (i) >= n ? n - 1 : (i)) * st]
			for (int i = -r; i <= r; i++) { uint32_t v = AT(i); R += v >> 16 & 255; G_ += v >> 8 & 255; B += v & 255; }
			for (int i = 0; i < n; i++) { q[(size_t)i * st] = (uint32_t)(R / d) << 16 | (uint32_t)(G_ / d) << 8 | (uint32_t)(B / d); uint32_t v = AT(i + r + 1), u = AT(i - r); R += (int)(v >> 16 & 255) - (int)(u >> 16 & 255); G_ += (int)(v >> 8 & 255) - (int)(u >> 8 & 255); B += (int)(v & 255) - (int)(u & 255); }
#undef AT
		}
	}
	free(t);
}
/* s to o, both w x h */
static void fx_apply(int e, const uint32_t *s, uint32_t *o, int w, int h) {
	size_t n = (size_t)w * h;
	if (e >= E_BULGE && e < N_FX) {
		static struct { int w, h; int32_t *m; } c[N_FX][2]; int k = w > 480;          /* one map for the grid's size, one for the big picture's */
		if (c[e][k].w != w || c[e][k].h != h) { free(c[e][k].m); c[e][k].m = malloc(n * 4); if (!c[e][k].m) { c[e][k].w = 0; memcpy(o, s, n * 4); return; } c[e][k].w = w; c[e][k].h = h; fx_map(e, w, h, c[e][k].m); }
		const int32_t *m = c[e][k].m; for (size_t i = 0; i < n; i++) o[i] = s[m[i]];
		return;
	}
	switch (e) {
	case E_SEPIA: for (size_t i = 0; i < n; i++) o[i] = sepia[luma(s[i])]; break;
	case E_BW: for (size_t i = 0; i < n; i++) o[i] = (uint32_t)luma(s[i]) * 0x010101u; break;
	case E_THERMAL: for (size_t i = 0; i < n; i++) o[i] = heat[luma(s[i])]; break;
	case E_XRAY: for (size_t i = 0; i < n; i++) { int v = 255 - luma(s[i]); o[i] = (uint32_t)(v * 200 / 255) << 16 | (uint32_t)(v * 225 / 255) << 8 | (uint32_t)v; } break;
	case E_GLOW: blur(s, o, w, h, w / 60 + 2);
		for (size_t i = 0; i < n; i++) { uint32_t a = s[i], b = o[i], r = 0; for (int k = 0; k < 24; k += 8) { int p = a >> k & 255, q = b >> k & 255; r |= (uint32_t)(255 - (255 - p) * (255 - q * 3 / 4) / 255) << k; } o[i] = r; } break;
	case E_COMIC: case E_PENCIL:
		for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
			int x0 = x ? x - 1 : 0, x1 = x + 1 < w ? x + 1 : x, y0 = y ? y - 1 : 0, y1 = y + 1 < h ? y + 1 : y; size_t i = (size_t)y * w + x;
			int g = abs(luma(s[(size_t)y * w + x1]) - luma(s[(size_t)y * w + x0])) + abs(luma(s[(size_t)y1 * w + x]) - luma(s[(size_t)y0 * w + x])); uint32_t p = s[i];
			if (e == E_COMIC) o[i] = g > 46 ? 0x101010 : (uint32_t)post[p >> 16 & 255] << 16 | (uint32_t)post[p >> 8 & 255] << 8 | post[p & 255];
			else { int k = c8(255 - g * 4); uint32_t r = 0; for (int c = 0; c < 24; c += 8) { int v = 150 + (int)(p >> c & 255) * 105 / 255; r |= (uint32_t)(v * k / 255) << c; } o[i] = r; }
		} break;
	case E_POP: {                                                         /* four small ones, each in two inks */
		static const uint32_t ink[4][3] = { { 0x2a0a5e, 0xff3f8e, 0xffe600 }, { 0x0b3d2e, 0x00a6d6, 0xffd9ec }, { 0x5a1212, 0xff7a00, 0xc8ff4a }, { 0x101a4a, 0xa030ff, 0x7dffe9 } };
		for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { int q = (y >= h / 2) * 2 + (x >= w / 2), sx = x * 2 % w, sy = y * 2 % h, l = luma(s[(size_t)sy * w + sx]); o[(size_t)y * w + x] = ink[q][l > 150 ? 2 : l > 75]; } break; }
	default: memcpy(o, s, n * 4);
	}
}
static bool frame_jpeg(const struct frame *f, const char *path) {              /* written beside, then moved into place */
	char tmp[1100]; snprintf(tmp, sizeof tmp, "%s.part", path); FILE *fp = fopen(tmp, "wbx"); if (!fp) return false;
	struct jpeg_compress_struct c; struct jerr e; c.err = jpeg_std_error(&e.m); e.m.error_exit = jerr_exit; e.m.output_message = jerr_msg;
	if (setjmp(e.jb)) { jpeg_destroy_compress(&c); fclose(fp); unlink(tmp); return false; }
	jpeg_create_compress(&c); jpeg_stdio_dest(&c, fp); c.image_width = f->w; c.image_height = f->h; c.input_components = 4; c.in_color_space = JCS_EXT_BGRX;
	jpeg_set_defaults(&c); jpeg_set_quality(&c, 92, TRUE); jpeg_start_compress(&c, TRUE);
	while (c.next_scanline < c.image_height) { JSAMPROW r = (JSAMPROW)(f->px + (size_t)c.next_scanline * f->w); jpeg_write_scanlines(&c, &r, 1); }
	jpeg_finish_compress(&c); jpeg_destroy_compress(&c);
	if (fclose(fp)) { unlink(tmp); return false; }
	if (link(tmp, path) && errno == EEXIST) { unlink(tmp); return false; }          /* never over another picture */
	if (access(path, F_OK)) return !rename(tmp, path);                            /* a disk without hard links */
	unlink(tmp); return true;
}
