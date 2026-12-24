#pragma once
#include <stdbool.h>
#include <stdint.h>
struct wl_display; struct wl_surface; struct xdg_toplevel; struct wl_seat; struct wl_array;
void ui_glass_top(struct wl_display *dpy, struct wl_surface *sf, int px);   /* wayhorn-glass-v1: px of glass at the top */
void ui_glass_press(struct xdg_toplevel *top, struct wl_seat *seat, uint32_t serial, uint32_t time_ms, double x, double y, bool maximized);   /* the glass is the caption */
bool ui_states_maximized(struct wl_array *states);                     /* a configure's states say maximized */
