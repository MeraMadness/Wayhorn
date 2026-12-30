#ifndef WAYHORN_H
#define WAYHORN_H

#include <stdbool.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon.h>

#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <wlr/render/allocator.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/xwayland.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/util/log.h>
/* scenefx's scene API replaces wlr_scene.h; never include both. */
#include <scenefx/types/wlr_scene.h>
#include <scenefx/render/fx_renderer/fx_renderer.h>

/* Aero frame metrics (logical pixels) */
#define FRAME_BORDER   8
#define FRAME_TITLE    27   /* measured on a real Vista window at 96 dpi: client area starts 27 px below the top edge */
#define FRAME_RADIUS   6      /* the top corners, measured on Vista's Aero frame at 96 dpi (it was 8 for all four) */
#define FRAME_RADIUS_BOT 3    /* the bottom corners are much squarer in Vista */
#define FRAME_RADII corner_radii_new(FRAME_RADIUS, FRAME_RADIUS, FRAME_RADIUS_BOT, FRAME_RADIUS_BOT)
#define FRAME_BTN_TOP          0   /* the caption buttons hang from the very top edge */
#define BTN_H          20   /* the real Vista caption button bitmaps (29/27/49 x 20) */
#define BTN_MIN_W      29
#define BTN_MAX_W      27
#define BTN_CLOSE_W    49
#define BTN_MARGIN     7

enum wh_layer_idx { LAYER_BG, LAYER_BOTTOM, LAYER_WINDOWS, LAYER_TOP,
                       LAYER_FLIP, LAYER_PANEL, LAYER_OVERLAY, LAYER_LOCK, LAYER_COUNT };

enum wh_grab { GRAB_NONE, GRAB_MOVE, GRAB_RESIZE, GRAB_TILE };   /* GRAB_TILE: Mod+right-drag moves a tiling divider */
enum wh_hit  { HIT_NONE, HIT_CONTENT, HIT_TITLE, HIT_BORDER,
                  HIT_MIN, HIT_MAX, HIT_CLOSE };

struct wh_server {
	struct wl_display *display;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_compositor *compositor;
	struct wlr_xwayland *xwayland;
	struct wl_listener new_xwayland_surface, xwayland_ready;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_output_layout *output_layout;

	struct wlr_scene_tree *layers[LAYER_COUNT];
	struct wlr_layer_shell_v1 *layer_shell;
	struct wl_listener new_layer_surface;
	struct wl_list layer_surfaces; /* wh_layer.link */

	struct wlr_foreign_toplevel_manager_v1 *toplevel_mgr;

	/* ext-session-lock: while locked only the lock client's surfaces get input */
	struct wlr_session_lock_manager_v1 *lock_mgr;
	struct wl_listener new_lock;
	bool locked;
	bool kiosk;                   /* greeter mode: no shortcuts, quit when the greeter exits */
	struct wlr_session_lock_v1 *lock;
	struct wlr_scene_tree *lock_tree;
	struct wl_listener lock_new_surface, lock_unlock, lock_destroy;

	struct wlr_xdg_shell *xdg_shell;
	struct wlr_xdg_decoration_manager_v1 *decoration_mgr;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wl_listener new_decoration;
	struct wl_list views; /* wh_view.link, front = topmost */

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *xcursor_mgr;
	struct wl_listener cursor_motion, cursor_motion_abs, cursor_button,
		cursor_axis, cursor_frame;

	struct wlr_seat *seat;
	struct wlr_session *session;  /* NULL when nested or headless: no VT switching then */
	struct wl_listener new_input, request_cursor, request_set_selection;
	struct wl_list keyboards;

	int cascade; /* offset counter for newly mapped windows */
	struct wh_view *hover_view, *press_view;
	unsigned view_seq;
	bool peek_active;             /* some window is being isolated / hidden by Aero Peek */
	struct wlr_scene_tree *snap_tree;   /* Aero Snap preview while dragging */
	int snap_side;                /* 0 none, 1 left, 2 right, 3 top (maximize) */
	uint32_t mod;                 /* ALT when nested (dev), LOGO on a real session */
	bool super_tap;               /* Windows key pressed with nothing else: opens Start on release */
	bool desktop_shown;           /* Win+D toggle */
	struct wh_view *last_click_view;
	uint32_t last_click_time;
	enum wh_hit hover_hit, press_hit;

	enum wh_grab grab;
	struct wh_view *grabbed_view;
	double grab_x, grab_y;
	struct wlr_box grab_box; /* content box in layout coords at grab start */
	uint32_t resize_edges;
	bool move_pending;  /* a press on a maximized / snapped title bar: it is restored only once the pointer really moves */
	double pend_x, pend_y;
	int tile_axis;      /* GRAB_TILE from an edge drag: 0 moves the divider sideways, 1 up and down, -1 whichever the pointer moves more */
	bool grab_sticky;   /* a grab started from the window menu (Move / Size): it follows the pointer until the next click */

	struct wlr_output_layout *layout_unused;
	struct wl_list outputs;
	struct wl_listener new_output;
};

struct wh_output {
	struct wl_list link;
	struct wh_server *server;
	struct wlr_output *wlr_output;
	struct wlr_box was;    /* the whole of it before a change of size (views_refit) */
	struct wlr_box usable; /* output area minus exclusive zones */
	int ws;                /* the workspace this monitor shows (0..8) */
	bool scratch;          /* the scratchpad is shown on this monitor */
	struct wl_listener frame, request_state, destroy;
	/* games: what the last frames did, so the driver is asked once and the log says what changed */
	struct wlr_surface *tear_surface;   /* the fullscreen surface the tearing answer below is for */
	bool tear_ok, tear_tested, scanout, tearing, vrr_logged;
	int64_t st_t0, st_last, st_frames, st_commits, st_max_gap, st_max_cost;   /* frame_stats=on: per-second figures (µs) */
};

struct wh_keyboard {
	struct wl_list link;
	struct wh_server *server;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers, key, destroy;
};

struct anim;

struct wh_view {
	struct wl_list link;
	struct wh_server *server;
	struct wlr_xdg_toplevel *toplevel;           /* a Wayland window, or NULL for an X11 one */
	struct wlr_xwayland_surface *xsurf;          /* an X11 window (managed: gets the Vista frame) */
	bool x_assoc, fullscreen;
	bool ontop;                                  /* Always on Top (window menu, Mod+Ctrl+T): over the others, also over a fullscreen one */
	bool floating;                               /* kept out of the tiling layout by the user */
	int tile_order;                              /* position in the tiling order (swapped with Mod+Shift+arrows) */
	bool force_tile;                             /* a window rule says: tile this even if it looks like a dialog */
	struct wlr_output *last_out;                 /* the monitor it was last seen on (to follow it across monitors) */
	double ratio;                                /* share of its split this tile takes (0 = the default half) */
	int split_axis, split_len;                   /* set by the layout: 0 side by side / 1 stacked, and the length being split */
	bool tile_dragging;                          /* being dragged out of its tile: dropping on another tile swaps them */
	int ws;                                      /* workspace, 0..8 */
	struct wlr_scene_surface *x_node;
	struct wlr_output *refit_on;
	struct wlr_box fs_restore;
	int sent_x, sent_y, sent_w, sent_h, want_w, want_h; /* ... and the size last asked of it */          /* the geometry last sent to an X11 client */
	struct wl_listener x_icon, x_associate, x_dissociate, x_configure, x_minimize, x_activate, content_destroy;
	bool content_hooked;                          /* content_destroy is attached to the content node */

	struct wlr_scene_tree *tree;    /* node.data == view */
	struct wlr_scene_tree *content; /* xdg surface subtree */
	struct wlr_scene_shadow *shadow;
	struct wlr_scene_blur *blur;
	struct wlr_scene_rect *glass;
	struct wlr_scene_rect *inner[4];     /* thin dark line around the content */
	struct wlr_scene_rect *inner_hi[4];  /* the light line just outside it */
	struct wlr_scene_rect *edge[4];      /* the dark 1 px outline of the whole window */
	struct wlr_scene_rect *edge_hi[4];   /* the light line just inside it */
	struct wlr_scene_buffer *corner[4];  /* the outline's rounded corners (top-left, top-right, bottom-left, bottom-right) */
	struct wlr_scene_buffer *refl;       /* the glass reflection: a texture fixed to the screen, seen through the frame */
	struct wlr_scene_buffer *skin;       /* Vista Basic / Classic: the frame as one picture (the glass is off) */
	struct wlr_scene_buffer *title_buf;  /* title text + top highlight */
	struct wlr_scene_buffer *btn[3];     /* minimize, maximize, close */
	int width, height; /* content size */
	int fw_ov, fh_ov;  /* while a resize animation runs: the content size the frame is drawn at (0 = none) */
	bool focused;
	bool maximized, minimized, desk_min;
	bool shake_min;               /* minimized by Aero Shake (input.c): the next shake brings it back */
	bool peek_hid;       /* view_apply_peek switched blur, shadow, glass and reflection off */
	double peek;                  /* 0 normal .. 1 fully peeked (content hidden, frame faint) */
	int snapped;                  /* 0 none, 1 left half, 2 right half */
	unsigned seq;                 /* map order: matches the taskbar's task order */
	struct anim *anim;            /* running animation, if any */
	struct wlr_buffer *last_buf;  /* locked latest client buffer, used for the close ghost */
	struct wl_event_source *hide_timer;  /* unmapped but not destroyed (hidden to the tray): the frame goes too, shortly after */
	struct wlr_box min_box;       /* the taskbar button (layout coords), for minimize animations */
	bool has_min_box;
	struct wl_listener ftl_rect;
	struct wlr_foreign_toplevel_handle_v1 *ftl; /* taskbar handle, valid while mapped */
	struct wlr_output *ftl_output;              /* the monitor reported to taskbars (output_enter), if any */
	struct wlr_ext_foreign_toplevel_handle_v1 *eftl; /* the same window for screen capture (ext-foreign-toplevel-list) */
	struct wh_wincap *wincap;                   /* its capture source, while a client asked for one */
	struct wl_listener set_app_id, ftl_activate, ftl_close, ftl_maximize, ftl_minimize;
	struct wlr_box restore; /* frame position + content size before maximize */
	struct wlr_xdg_toplevel_decoration_v1 *deco;
	struct wl_listener deco_request;
	bool own_glass;                              /* noframe, but its frame is transparent (Geckium): blur, colour and shadow stay behind it */
	bool noframe;                                /* the client draws its own frame (Steam, Vesktop...): ours is not shown and the client fills the whole outer box */
	struct wl_listener deco_destroy;

	struct wl_listener set_title, map, unmap, commit, destroy, request_move,
		request_resize, request_maximize, request_fullscreen;
	struct wl_listener xdg_minimize;   /* a Wayland window's own minimize button (GTK, Firefox): X11 ones use x_minimize */
};

/* main.c */
pid_t spawn(const char *cmd);
extern bool input_quiet;                 /* set when the compositor shuts down: no Device Disconnect sounds */
void inputdev_reload(void);                     /* Mouse Properties: re-read ~/.config/wayhorn/input */
double inputdev_scroll_factor(bool vertical);
bool inputdev_hide_typing(void);
bool inputdev_ctrl_locate(void);
void input_locate_pointer(struct wh_server *s);  /* the rings that show where the pointer is (CTRL) */
struct wlr_buffer *frame_locate_buffer(double t, int size);
extern char g_style_dir[1024];                   /* an imported visual style for the Basic frames, "" = the built-in one */
void frame_style_reload(void);
extern int g_scheme;                            /* Appearance Settings > Color scheme: SCHEME_AERO, _BASIC, _STANDARD, _CLASSIC */
enum { SCHEME_AERO, SCHEME_BASIC, SCHEME_STANDARD, SCHEME_CLASSIC };
void frame_button_layout(int w, int x[3], int *y, int bw[3], int *bh);   /* where the caption buttons go in a frame w wide */
struct wlr_buffer *frame_skin_buffer(int w, int h, bool focused);     /* the whole frame of a Basic or Classic window */
void spawn_sibling(const char *name);
/* laptop input (src/inputdev.c): touchpad settings, touchscreen as a pointer, gestures */
enum { GESTURE_LEFT, GESTURE_RIGHT, GESTURE_UP, GESTURE_DOWN };
void inputdev_init(struct wh_server *s);
void inputdev_fini(void);
void inputdev_dev_touch(struct wh_server *s, int kind, int id, double x, double y);
void inputdev_new_device(struct wh_server *s, struct wlr_input_device *dev);
void input_toggle_show_desktop(struct wh_server *s);              /* Win+D (input.c) */
void input_gesture(struct wh_server *s, int dir);                 /* a four-finger swipe finished (input.c); three without a window to move */
bool input_swipe_move_begin(struct wh_server *s);                 /* three fingers move the window under the pointer; false: there is none */
void input_swipe_move(struct wh_server *s, double dx, double dy);
void input_swipe_move_end(struct wh_server *s);
void inputdev_dev_swipe(struct wh_server *s, int kind, int fingers, double dx, double dy);
bool mediakeys_key(struct wh_server *s, const xkb_keysym_t *syms, int n, bool pressed);
void osd_show(struct wh_server *s, int kind, int value, bool muted);   /* the volume (0) / brightness (1) OSD, src/osd.c */
struct wlr_buffer *frame_osd_content(int w, int h, int kind, int value, bool muted);   /* the laptop multimedia keys; true: handled */
struct wlr_buffer *frame_endsession_screen(int w, int h, const char *text, int *spin_x, int *spin_y);   /* "Shutting down..." */
void frame_endsession_save(int w, int h);                                /* the same for Plymouth, if tools/plymouth-exit.sh was run */
struct wlr_buffer *frame_busy_circle(int i);   /* frame 0..17 of the logon busy circle, kept: do not drop */
void endsession_start(struct wh_server *s, const char *what);   /* logoff | restart | shutdown: Vista's way out (src/endsession.c) */
bool endsession_active(void);   /* input goes nowhere while it runs */
bool endsession_hold_quit(bool seat_lost);   /* SIGTERM while powering off: wait for the display manager to go first */
/* protocols.c: xdg-activation, presentation-time, gamma-control, keyboard-shortcuts-inhibit */
void protocols_init(struct wh_server *s);
bool protocols_shortcuts_inhibited(struct wh_server *s);   /* the focused window asked for every key (a VM) */
bool protocols_wants_tearing(struct wlr_surface *sf);
int protocols_glass_top(struct wlr_surface *sf);          /* wayhorn-glass-v1: the window's glass at its top, -1 if it did not say */      /* a game asked to present at once, tearing allowed */
void shell_stop(void);          /* end every shell client but the wallpaper, start none again */
void shell_resume(struct wh_server *s);   /* after a shutdown that did not happen */
void server_init_lock(struct wh_server *server);

/* flip3d.c */
void flip3d_toggle(struct wh_server *server);          /* open/close (taskbar button) */
void flip3d_open_by_key(struct wh_server *server);     /* Mod+Tab: releasing Mod selects */
bool flip3d_active(struct wh_server *server);
void flip3d_key(struct wh_server *server, xkb_keysym_t sym, uint32_t mods);
void flip3d_modifiers_released(struct wh_server *server);
bool flip3d_click(struct wh_server *server, double lx, double ly);
void flip3d_view_gone(struct wh_server *server);
void flip3d_next(struct wh_server *server);
void flip3d_view_committed(struct wh_view *view);
void snap_box(struct wlr_box area, int side, struct wlr_box *out);

/* input.c: dev IPC helpers */
void input_layout_next(struct wh_server *server);
void input_layout_ready(struct wh_server *server); /* $WAYLAND_DISPLAY is set: publish the layout */
void input_dev_motion(struct wh_server *server, double lx, double ly);
void input_dev_button(struct wh_server *server, bool pressed, uint32_t button);
void input_dev_axis(struct wh_server *server, double delta);
void input_dev_ckey(struct wh_server *s, uint32_t code, bool pressed);
void input_dev_key(struct wh_server *server, uint32_t code, bool pressed);

/* output.c */
void server_new_output(struct wl_listener *listener, void *data);
void output_manager_init(struct wh_server *s);     /* wlr-output-management + wlr-output-power-management */
void output_manager_fini(void);
void output_manager_update(struct wh_server *s);   /* tell their clients the current layout */
int output_frame_interval_ms(void);
void input_keyboard_reload(struct wh_server *s);
void output_config_save(struct wh_server *s);      /* ~/.config/wayhorn/monitors from what is in force */

/* shell.c: shell clients per output; the primary output carries the taskbar */
struct wlr_output *primary_output(struct wh_server *server);
void shell_watch(void);   /* respawn shell clients that died */
void shell_sync(struct wh_server *server);   /* after outputs come or go */
void thumb_listen(struct wh_server *server); /* thumb.c: open the dev/shell datagram socket (needs $WAYLAND_DISPLAY) */
void shell_ready(struct wh_server *server); /* the socket exists; start publishing */
void shell_disable(void);
void shell_restart(struct wh_server *server);
void shell_enable(struct wh_server *server); /* autostart the shell and keep it in step with the outputs */

/* view.c */
void server_init_views(struct wh_server *server);
struct wh_view *view_at(struct wh_server *server, double lx, double ly,
	struct wlr_surface **surface, double *sx, double *sy,
	enum wh_hit *hit, uint32_t *edges);
void view_focus(struct wh_view *view);
bool view_owned_by(struct wh_view *v, struct wh_view *owner);   /* a dialog of it, or a dialog of one */
void view_raise_owned(struct wh_view *view);
void view_frame_update(struct wh_view *view);
void focus_next_view(struct wh_server *server);
void view_focus_topmost(struct wh_server *server);
void view_update_buttons(struct wh_view *view);
void view_set_hover(struct wh_server *server, struct wh_view *view,
	enum wh_hit hit);
void view_set_maximized(struct wh_view *view, bool maximized);
void view_set_minimized(struct wh_view *view, bool minimized);
extern bool view_min_quiet;   /* set around a batch of minimizes (Aero Shake) so they make one sound, not one each */
void view_button_release(struct wh_server *server, struct wh_view *view,
	enum wh_hit hit);

/* frame.c: Aero frame art (title text, caption buttons) */
void frame_init(void);
void frame_rebuild_sheets(struct wl_list *views);
struct wlr_scene_buffer *frame_button_create(struct wlr_scene_tree *parent, int which);
void frame_button_set_state(struct wlr_scene_buffer *sb, int which, int state);
void frame_title_update(struct wh_view *view);
/* white text with a shadow into a scene buffer; returns the text width */
int frame_label_update(struct wlr_scene_buffer *sb, const char *text);
#define MENU_ROW_H 22
struct wlr_buffer *frame_menu_buffer(const char **labels, const char **keys, const int *glyph, int bold, const bool *enabled, const bool *sep_before,
		int n, int hover, int w, int *h_out);
/* window (system) menu */
void sysmenu_open(struct wh_server *s, struct wh_view *view, int x, int y);
bool sysmenu_active(void);
void sysmenu_close(void);
void sysmenu_motion(struct wh_server *s, double x, double y);
void sysmenu_pick(struct wh_server *s, int item); /* dev */
void sysmenu_press(struct wh_server *s, double x, double y);
struct wlr_buffer *frame_card_buffer(struct wh_view *view);
/* gl3d.c: perspective quads drawn with raw GLES inside a render pass (Flip 3D) */
struct wlr_render_pass *g3_begin(struct wlr_renderer *r, struct wlr_buffer *buf);
/* A mipmapped copy of a card texture: a window shrunk to a fifth of its size would otherwise shimmer and alias. The copy is made
 * lazily by g3_quad (and again after g3_mip_dirty, when the texture was replaced); g3_mip_free releases it (deferred to the next
 * g3_begin, because the GL context is not current at the time a card is destroyed). */
struct g3_mip { unsigned tex; int w, h; bool dirty; };
void g3_mip_dirty(struct g3_mip *m);
void g3_mip_free(struct g3_mip *m);
void g3_quad(struct wlr_texture *tex, struct g3_mip *mip, const double sx[4], const double sy[4], const double pw[4],
		float alpha, bool aa);
void g3_end(struct wlr_render_pass *pass);
int frame_label_update_ex(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w);
#define MEDIA_BTNS  5
#define MEDIA_BAR_H 26
#define MEDIA_BAR_W 189
int frame_media_button(int w, int i, int *bw);
struct wlr_buffer *frame_png_buffer(const char *path, int side);
struct wlr_buffer *frame_corner_buffer(int which, int r, const float dark[4], const float light[4]);   /* a window outline corner */
void glass_reflection_place(struct wh_server *s, struct wlr_scene_buffer *refl, int lx, int ly, int w, int h, float opacity);   /* view.c */
void glass_style(float tint[4], float dark[4], float light[4], float *texture, float *blur);   /* the window glass, for other surfaces */
/* gpu.c: slow or virtual graphics */
void gpu_prepare(void);
void gpu_retry_in_software(struct wh_server *s, char **argv);
void gpu_finish_frame(struct wh_server *s, struct wlr_buffer *buf);
void gpu_probe(struct wh_server *s);
void opaque_watch(struct wlr_surface *surface);          /* opaque.c: find the solid parts of a window whose program does not tell */
bool gpu_old_gl(void); bool gpu_es2(void);                                 /* before OpenGL ES 3: no Flip 3D */
bool gpu_light(void);
void gpu_set_light(bool on);
struct wlr_buffer *frame_alttab_selection(int w, int h, bool hover);  /* ... its selected (or hovered) item */
void view_icon_changed(struct wh_view *v);
void winicon_init(struct wh_server *s);                   /* the icons windows bring themselves (winicon.c) */
void winicon_map(struct wh_view *v);
void winicon_x11(struct wh_view *v);
struct wlr_buffer *frame_app_icon(const char *app_id, const char *title, int size);      /* a window's app icon, NULL when none */
struct wlr_buffer *desktop_snapshot(struct wh_server *s, int ox, int oy, int w, int h);   /* wallpaper + desktop icons (flip3d.c) */
/* Alt+Tab: the Windows 7 switcher (alttab.c); Win+Tab stays Flip 3D */
void alttab_open_held(struct wh_server *s, uint32_t mod);   /* in Flip 3D's place: letting go of `mod` picks (0: only a click, Enter or Esc) */
uint32_t alttab_mod(void);                                 /* the key that holds it open */
void alttab_open(struct wh_server *s, bool reverse);   /* Alt+Tab pressed: opens it, or moves on */
bool alttab_active(struct wh_server *s);
void alttab_key(struct wh_server *s, xkb_keysym_t sym, uint32_t mods);
void alttab_alt_released(struct wh_server *s);        /* letting go of Alt picks the selection */
bool alttab_pointer(struct wh_server *s, double lx, double ly, bool click);   /* true when it took the event */
void alttab_view_gone(struct wh_server *s, struct wh_view *v);
void alttab_view_committed(struct wh_view *v);         /* live thumbnails */
struct wlr_buffer *frame_media_toolbar(int w, bool playing, bool muted, int hover);
struct wlr_buffer *frame_media_panel(const char *png, int w, int h);
int frame_label_update_color(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w, double r, double g, double b, bool shadow);
int frame_label_update_glow(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w);   /* black, with the title glow */
bool thumb_press(struct wh_server *s, double x, double y);
void thumb_motion(struct wh_server *s, double x, double y);

/* view.c: Aero Peek / Snap helpers */
void view_apply_peek(struct wh_view *view);
void view_apply_content_opacity(struct wh_view *view);
void view_snap(struct wh_view *view, int side);        /* 1 left, 2 right */
struct wh_view *view_focused(struct wh_server *server);
void view_unsnap(struct wh_view *view);
void view_popups_press(struct wh_server *server, struct wlr_surface *target); /* dismiss popups on an outside click */
bool view_is_fixed(struct wh_view *view);   /* fixed size (min == max): dialog-style frame, close button only */
void views_track_outputs(struct wh_server *server);
/* a window, whether it is a Wayland toplevel or an X11 window */
struct wlr_surface *view_surface(const struct wh_view *v);
const char *view_title(const struct wh_view *v);
bool view_ie9_about(const struct wh_view *v);     /* Firefox as IE9 (app_id wayhorn-ie9): its About dialog */
bool view_ie9_browser(const struct wh_view *v);   /* ... and its browser windows (IE9 row on the glass, no title text) */
const char *view_app_id(const struct wh_view *v);
/* wincapture.c: capturing a single window (OBS, browsers) */
void wincap_init(struct wh_server *s);
void wincap_fini(void);
void wincap_view_mapped(struct wh_view *v);
void wincap_view_changed(struct wh_view *v);
void wincap_view_unmapped(struct wh_view *v);
void view_set_noframe(struct wh_view *v, bool on);
bool view_firefox_own_frame(const struct wh_view *v);   /* Geckium and the like: the theme draws the whole frame */
/* the frame is hidden for a window that draws its own (not while it is fullscreen: that case already has no frame) */
#define view_nf(v) ((v)->noframe && !(v)->fullscreen)
#define VOFF_X(v) (view_nf(v) ? 0 : FRAME_BORDER)
#define VOFF_Y(v) (view_nf(v) ? 0 : FRAME_TITLE)
struct wlr_box view_geometry(const struct wh_view *v);
void view_close(struct wh_view *v);
void view_limits(struct wh_view *v, struct wlr_box *lo, struct wlr_box *hi);   /* the smallest and largest size a drag may give it (0: no largest) */
void view_endtask(struct wh_server *s, bool force);        /* the Task Manager, after asking a window to close: see view.c */
void view_resize(struct wh_view *v, int w, int h);
void view_set_tiled(struct wh_view *v, uint32_t edges);
void view_set_max_state(struct wh_view *v, bool maximized);
void view_activate(struct wh_view *v, bool activated);
void view_set_fullscreen(struct wh_view *v, bool fullscreen);
bool view_snap_neighbor(struct wh_view *v, int dir);   /* snapped window continues on the next monitor */
void views_arrange(struct wh_server *s, int mode); /* 0 undo, 1 cascade, 2 stacked, 3 side by side */
void server_init_xwayland(struct wh_server *server);
void input_extras_fini(void);
/* window-manager mode (wm.c): tiling, focus follows mouse */
struct wm_conf { bool tiling, follow; int gap; bool numapps; };
extern struct wm_conf wm;
void power_init(struct wh_server *s);                    /* idle lock / screen off / sleep (power.c) */
void power_fini(void);
void power_activity(struct wh_server *s);                /* any input: the user is there */
void power_kill_saver(void);
void power_lock_changed(struct wh_server *s, bool locked);
void power_force(struct wh_server *s, const char *what);
void wm_init(struct wh_server *s);
void wm_poll(struct wh_server *s);
void wm_retile(struct wh_server *s);
bool wm_tileable(struct wh_view *v);
void wm_toggle_tiling(struct wh_server *s);
void wm_set_tiling(struct wh_server *s, bool on);
void wm_toggle_follow(struct wh_server *s);
void wm_toggle_floating(struct wh_view *v);
void wm_grab_begin(struct wh_view *v, bool move);      /* a drag or resize starts on a window */
void wm_drag_update(struct wh_server *s);
void wm_drag_end(struct wh_server *s);
void wm_reload(struct wh_server *s);
#define WM_SCRATCH 9                                        /* the scratchpad's workspace tag (regular ones are 0..8) */
bool wm_visible(const struct wh_view *v);                /* shown on its monitor right now (its workspace is the one displayed) */
struct wlr_output *wm_active_output(struct wh_server *s);   /* the monitor with the pointer */
void wm_output_added(struct wh_output *o);               /* a monitor appeared: it gets a workspace of its own */
void wm_assign_new(struct wh_view *v);                   /* a window maps: it lands on the active monitor's workspace */
void wm_publish(struct wh_server *s);                    /* tell the taskbars which workspace each monitor shows */
void wm_reveal(struct wh_view *v);                       /* bring the window's workspace up on its monitor */
void wm_ws_switch(struct wh_server *s, struct wlr_output *o, int n);   /* o == NULL: the active monitor */
void wm_ws_move(struct wh_view *v, int n);
void wm_scratch_toggle(struct wh_server *s);
void wm_scratch_send(struct wh_view *v);
bool wm_apply_rules(struct wh_view *v);                  /* window rules at map; true when the window should stay hidden */
void wm_resize_dir(struct wh_server *s, int dx, int dy); /* move the divider next to the focused tile (keys) */
bool wm_tile_resize_begin(struct wh_server *s, struct wh_view *v, uint32_t edges);   /* an edge drag moves the divider */
void wm_tile_drag(struct wh_server *s, double dx, double dy);   /* ... or with the mouse */
void view_move_to_output(struct wh_view *v, struct wh_output *dst);
void wm_view_moved(struct wh_view *v);                   /* a window changed monitor: it adopts that monitor's workspace */
struct wlr_buffer *view_snapshot(struct wh_view *v, int *w, int *h);   /* all of a window's surfaces in one image; caller drops it */
void glass_poll(struct wh_server *s);                   /* Window Color and Appearance: pick up a new glass colour */
bool view_topmost(const struct wh_view *v);           /* a window kept above the Sidebar (the Volume Mixer) */
void wm_raise_topmost(struct wh_server *s);              /* also raises the tray flyouts */
void layers_raise_flyouts(struct wh_server *s);
void view_set_ontop(struct wh_view *v, bool on);
void wm_ontop_app(struct wh_server *s, const char *app_id, bool on);   /* a program asks it for its own window (Task Manager) */
void view_reparent(struct wh_view *v);                  /* put the window's scene tree where its workspace/fullscreen state says */
void snap_preview_box(struct wh_server *s, struct wlr_box b);
void wm_focus_dir(struct wh_server *s, int dx, int dy);
void wm_swap_dir(struct wh_server *s, int dx, int dy);
void view_focus_hover(struct wh_view *v);      /* focus without raising (focus follows mouse) */ /* report each window's monitor to the taskbars (rate-limited) */
void view_move_to_monitor(struct wh_view *view, int dir); /* -1 left, +1 right */
void views_evacuate(struct wh_server *server, struct wlr_output *gone); /* move windows off an unplugged output */
void views_refit(struct wh_server *server, bool after);                /* the windows of a monitor that gets another size */

/* peek.c */
void peek_desktop(struct wh_server *server);           /* every window becomes glass */
void peek_view(struct wh_server *server, struct wh_view *view); /* only this one shows */
void peek_clear(struct wh_server *server);

/* snap.c */
void snap_drag_update(struct wh_server *server);
void snap_drag_end(struct wh_server *server);
void snap_cancel(struct wh_server *server);
void snap_debug_preview(struct wh_server *server, int side);

/* anim.c */
void anim_fade_peek(struct wh_view *view, double target);
void anim_forget_view(struct wh_view *view);
/* call after setting the final position: the frame moves and resizes from (fx, fy, fw x fh content) to its new place/size (tw x th) */
void anim_slide(struct wh_view *view, int fx, int fy, int fw, int fh, int tw, int th);
void anim_slide_end(struct wh_view *view);
void anim_init(struct wh_server *server);
void anim_open(struct wh_view *view);
void anim_cancel(struct wh_view *view);
bool anim_minimize(struct wh_view *view);   /* true: the animation will hide the window */
void anim_restore(struct wh_view *view);
bool anim_ghost(struct wh_view *view);      /* true: view->tree now belongs to a fading ghost */

/* layer.c */
void layers_animate(struct wh_server *server); /* per output frame: layer open fades */
bool layer_surface_origin(struct wlr_surface *surface, int *x, int *y);

/* thumb.c: taskbar hover previews, driven by datagrams on $XDG_RUNTIME_DIR/wayhorn-compositor.sock */
void thumb_init(struct wh_server *server);
void taskbar_send(const char *msg);
void thumb_hide(struct wh_server *server);
bool usable_area_at(struct wh_server *server, double lx, double ly,
	struct wlr_box *box);

/* layer.c */
void server_init_layers(struct wh_server *server);
void layers_arrange(struct wh_server *server);
void layer_focus_if_interactive(struct wh_server *server,
	struct wlr_surface *surface);

/* input.c */
void server_init_input(struct wh_server *server);
void begin_move(struct wh_view *view);
void view_update_reflection(struct wh_view *view);
struct wlr_buffer *frame_reflection_buffer(void);
extern bool g_frame_titles;
extern bool g_crystal, g_lhglass;
extern float g_refl, g_blur, g_sblur;
extern bool g_basic;        /* Windows Vista Basic: opaque flat frames */
void input_cursor_reload(struct wh_server *s);
void begin_resize(struct wh_view *view, uint32_t edges);

#endif
