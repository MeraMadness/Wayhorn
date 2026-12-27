/* frutiger-gen WIDTH HEIGHT meadow.png lagoon.png aurora.png dew.png: draws the Frutiger Aero wallpapers (shell/frutiger.h).
 * Run by the build (meson.build); the program itself is not installed. */
#define _GNU_SOURCE                                  /* M_PI */
#include <stdio.h>
#include <stdlib.h>
#include "../shell/frutiger.h"

int main(int argc, char **argv) {
	if (argc != 3 + FR_N) { fprintf(stderr, "usage: frutiger-gen WIDTH HEIGHT"); for (int v = 0; v < FR_N; v++) fprintf(stderr, " %s.png", fr_name[v]); fprintf(stderr, "\n"); return 2; }
	int w = atoi(argv[1]), h = atoi(argv[2]); if (w < 16 || h < 16 || w > 16384 || h > 16384) return 2;
	for (int v = 0; v < FR_N; v++) {
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h); cairo_t *cr = cairo_create(s);
		fr_scene(cr, w, h, 7, v); cairo_status_t st = cairo_status(cr); cairo_destroy(cr);
		if (st == CAIRO_STATUS_SUCCESS) st = cairo_surface_write_to_png(s, argv[3 + v]);
		cairo_surface_destroy(s); if (st != CAIRO_STATUS_SUCCESS) { fprintf(stderr, "%s: %s\n", argv[3 + v], cairo_status_to_string(st)); return 1; }
	}
	return 0;
}
