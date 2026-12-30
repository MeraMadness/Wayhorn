/* wayhorn-help: Windows Help and Support, simplified. The look follows Vista's HelpPane (measured in a Vista VM): a teal-to-green
 * header with Back / Forward, the Home / Print / Browse Help / Ask toolbar and the Search Help box, a white page, and the green
 * footer. The pages are Wayhorn's own help, written below; the artwork comes from tools/extract-help-assets.sh.
 *   wayhorn-help [page]        page: one of the ids in pages[] (home when left out) */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <poll.h>
#include "wlloop.h"
#include "keyrep.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define HDR_H 72          /* the header, from the top of the client area to the grey line under it */
#define FTR_H 44
#define PAD 14            /* the page's left margin */

static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm;
	struct wl_surface *surface; struct xdg_surface *xsurf; struct xdg_toplevel *top;
	bool configured, running; int w, h;
} G = { .w = 492, .h = 606 };

/* ---------- the pages ----------
 * A page is a title and a list of blocks. Link targets: "page:<id>", "run:<shell command>" or "url:<address>". */
enum { B_P, B_SEC, B_LINK, B_ITEM, B_NUM };
struct block { int kind; const char *text, *target; };
struct page { const char *id, *title; struct block b[40]; };

#define P(t) { B_P, t, NULL }
#define SEC(t) { B_SEC, t, NULL }
#define LINK(t, to) { B_LINK, t, to }
#define ITEM(t) { B_ITEM, t, NULL }
#define NUM(t, to) { B_NUM, t, to }

static const char *const ISSUES = "url:https://github.com/MeraMadness/Wayhorn/issues";
static const char *const HOME_URL = "url:https://github.com/MeraMadness/Wayhorn";

static const struct page pages[] = {
	{ "basics", "Windows Basics: all topics", {
		P("Windows Basics topics introduce the parts of Wayhorn, the Vista-style desktop you are using. Whether you come from Windows Vista or from another Linux desktop, these topics show where things are and how they work."),
		SEC("Desktop fundamentals"),
		LINK("The desktop, the Start menu and the taskbar", "page:desktop"),
		LINK("Windows Sidebar and gadgets", "page:sidebar"),
		LINK("Keyboard shortcuts", "page:keys"),
		SEC("Programs, files, and folders"),
		LINK("Working with files and folders in Windows Explorer", "page:explorer"),
		LINK("Running Windows programs and games", "page:wine"),
		SEC("Personalizing your computer"),
		LINK("Changing colors, sounds and the desktop background", "page:personalize"),
		LINK("Sound and the Volume Mixer", "page:sound"),
	} },
	{ "security", "Security and Maintenance", {
		P("Keep your computer up to date and working well."),
		SEC("Maintenance"),
		LINK("Windows Update", "page:update"),
		LINK("Checking your system with Wayhorn Doctor", "page:doctor"),
		LINK("Restoring the Vista artwork", "page:artwork"),
		SEC("Security"),
		LINK("Open Windows Firewall", "run:wayhorn-explorer --firewall"),
		LINK("Open Windows Update", "run:wayhorn-explorer --update"),
	} },
	{ "trouble", "Troubleshooting", {
		P("When something does not look or work as it should, start here."),
		SEC("Common problems"),
		LINK("Parts of the desktop look plain or are missing pictures", "page:artwork"),
		LINK("There is no sound, or the wrong device plays", "page:sound"),
		LINK("A Windows program or game does not start", "page:wine"),
		LINK("Windows Update does not find updates", "page:update"),
		SEC("Tools"),
		LINK("Check your system with Wayhorn Doctor", "page:doctor"),
		LINK("Report a problem", ISSUES),
	} },
	{ "toc", "Contents", {
		SEC("Getting started"),
		LINK("What's new in Wayhorn", "page:new"),
		LINK("Windows Basics: all topics", "page:basics"),
		LINK("Keyboard shortcuts", "page:keys"),
		SEC("Using Wayhorn"),
		LINK("The desktop, the Start menu and the taskbar", "page:desktop"),
		LINK("Windows Explorer", "page:explorer"),
		LINK("Windows Sidebar and gadgets", "page:sidebar"),
		LINK("Personalization", "page:personalize"),
		LINK("Sound and the Volume Mixer", "page:sound"),
		LINK("Windows programs and games", "page:wine"),
		SEC("Maintenance and troubleshooting"),
		LINK("Windows Update", "page:update"),
		LINK("Restoring the Vista artwork", "page:artwork"),
		LINK("Wayhorn Doctor", "page:doctor"),
		LINK("Getting help", "page:ask"),
	} },
	{ "new", "What's new in Wayhorn", {
		P("Wayhorn brings the Windows Vista desktop to Linux. These are the latest additions."),
		SEC("Windows Explorer"),
		ITEM("The Folders list under Favorite Links: click the Folders bar to open it, drag the bar to make room for more links. The tree follows the folder you are in."),
		ITEM("Type the first letters of a name to select it, as in Vista."),
		ITEM("Archives open like folders, and copying shows Vista's Copy File box with its flying papers."),
		SEC("Sound"),
		ITEM("The Volume Mixer chooses the output and the input: click the device name under its picture."),
		SEC("Help"),
		ITEM("This Help and Support window."),
	} },
	{ "desktop", "The desktop, the Start menu and the taskbar", {
		P("The desktop is the main screen area you see after you log on. The taskbar runs along the bottom, with the Start button at its left and the notification area with the clock at its right."),
		SEC("The Start menu"),
		P("Click the Start button, or press the Windows logo key, to open the Start menu. The left side lists your programs; type in the search box at the bottom to find a program by name. The right side opens your folders, Control Panel and Help and Support. The power buttons at the bottom lock the computer or shut it down."),
		SEC("The taskbar"),
		P("Every open window has a button on the taskbar. Click a button to switch to that window, and point at it to see a thumbnail. The Quick Launch icons next to the Start button open programs with one click."),
		SEC("The notification area"),
		P("Click the speaker to change the volume, the network icon to see your connections, and the clock to see the calendar. Icons of other programs wait behind the arrow until they need your attention."),
		LINK("Keyboard shortcuts", "page:keys"),
	} },
	{ "keys", "Keyboard shortcuts", {
		P("These shortcuts work anywhere in Wayhorn. The Windows logo key is the key with the Windows flag (on some keyboards it shows another symbol)."),
		SEC("Windows and the desktop"),
		ITEM("Windows logo key + D: show the desktop, and press it again to bring the windows back"),
		ITEM("Windows logo key + Up arrow: maximize the window"),
		ITEM("Windows logo key + Down arrow: restore, or minimize the window"),
		ITEM("Windows logo key + Left or Right arrow: fill the left or right half of the screen"),
		ITEM("Windows logo key + Shift + Left or Right arrow: move the window to the other monitor"),
		ITEM("Windows logo key + F: full screen on or off"),
		ITEM("Windows logo key + Tab: Windows Flip 3D"),
		ITEM("Windows logo key + Space: the window menu"),
		SEC("Programs"),
		ITEM("Windows logo key + E: open Windows Explorer"),
		ITEM("Windows logo key + R: Run"),
		ITEM("Windows logo key + Enter: open a terminal"),
		ITEM("Ctrl + Shift + Esc: Task Manager"),
		ITEM("Windows logo key + L: lock the computer"),
		SEC("Screenshots"),
		ITEM("Print Screen, or Windows logo key + Shift + S: snip a part of the screen"),
		ITEM("Ctrl + Print Screen: the whole screen"),
		ITEM("Alt + Print Screen: one window"),
	} },
	{ "explorer", "Working with files and folders in Windows Explorer", {
		P("Windows Explorer shows the files and folders on your computer. Open it from the Start menu (Computer, Documents) or with the Windows logo key + E."),
		SEC("Finding your way"),
		P("The address bar shows where you are; click a name in it to go back up, or the arrow next to a name to see what is inside. Favorite Links on the left take you to your main folders. Open the Folders list at the bottom of the left pane to see every folder as a tree; drag the Folders bar to change how much room the links get."),
		SEC("Selecting files"),
		P("Click a file to select it. Hold Ctrl to add files, or Shift to select a range, or drag a rectangle around them. Type the first letters of a name and Explorer selects the first match; type the same letter again to go to the next one."),
		SEC("Copying and moving"),
		P("Copy (Ctrl + C) and paste (Ctrl + V), or drag files to another folder. When a file with the same name is already there, Explorer asks what to do: replace it, keep both, or skip it, and it can do the same for all the remaining files."),
		SEC("Archives"),
		P("Zip, 7z, rar and other archives open like folders. Use Extract All to unpack one."),
	} },
	{ "sidebar", "Windows Sidebar and gadgets", {
		P("Windows Sidebar is the pane at the right edge of the screen. It holds gadgets: small programs such as the clock, the calendar, the slide show and the feed headlines."),
		SEC("Adding and removing gadgets"),
		P("Click the + at the top of the Sidebar to open the gadget gallery and drag a gadget onto the Sidebar or the desktop. Point at a gadget to see its Close and Options buttons."),
		SEC("Sidebar options"),
		P("Right-click the Sidebar and click Properties to choose whether it starts with Wayhorn, stays on top of windows, and on which side and monitor it appears."),
	} },
	{ "personalize", "Personalization", {
		P("Right-click the desktop and click Personalize to change how Wayhorn looks and sounds."),
		SEC("What you can change"),
		ITEM("Window Color and Appearance: the color, the transparency and the blur of the glass, and the taskbar's transparency"),
		ITEM("Desktop Background: one of the Vista pictures or your own"),
		ITEM("Screen Saver"),
		ITEM("Sounds: the sound of each event"),
		ITEM("Mouse Pointers: Vista's pointer schemes (Windows Aero, Windows Black and the others), the buttons, the double-click speed, the pointer speed, the wheel"),
		ITEM("Theme and visual style"),
	} },
	{ "sound", "Sound and the Volume Mixer", {
		P("Click the speaker in the notification area to change the volume. Click Mixer to open the Volume Mixer, where every program that plays sound has its own slider."),
		SEC("Changing the sounds of Windows"),
		P("Right-click the desktop, click Personalize, then Sounds. Pick a sound scheme: Windows Default, No Sounds or, when you have installed them, the Ultimate Extras schemes Glass and Pearl. To change one event, click it in the list and pick a file under Sounds, or click Browse. Save As keeps your changes as a scheme of your own."),
		ITEM("The Ultimate Extras schemes come from your own copy of the Windows Ultimate Extras: run tools/extract-ultimate-sounds.sh with its ISO."),
		ITEM("Clear \"Play Windows Startup sound\" to start without the startup sound."),
		SEC("Choosing the speakers or the microphone"),
		P("In the Volume Mixer, click the name under the speaker or under the microphone and pick the device you want. The device with the dot is the one in use."),
		SEC("If there is no sound"),
		ITEM("Check that the speaker is not muted (a red mark on the speaker button)."),
		ITEM("Check in the Volume Mixer that the right output device is chosen."),
		ITEM("Wayhorn uses PipeWire or PulseAudio: make sure one of them is running."),
	} },
	{ "wine", "Windows programs and games", {
		P("Wayhorn runs Windows programs with Wine. The Vista games (Chess Titans, Mahjong Titans, Purble Place and the others) come from your own Vista installation media."),
		SEC("If a program does not start"),
		ITEM("Check that Wine is installed: run Wayhorn Doctor."),
		ITEM("Games need their Wine prefix: tools/wayhorn-games-setup.sh prepares it."),
		LINK("Run Wayhorn Doctor", "page:doctor"),
	} },
	{ "update", "Windows Update", {
		P("Windows Update checks your distribution for newer packages. Open it from Control Panel, from System, or with the link below."),
		SEC("Which distributions"),
		P("Windows Update knows Gentoo (emerge), Arch and the distributions built on it (pacman; checkupdates from pacman-contrib gives fresher results), Fedora (dnf), Void Linux (xbps), Debian and Ubuntu (apt) and openSUSE (zypper), plus Flatpak apps on any of them. Install updates opens a terminal, where your password is asked."),
		ITEM("On Debian and Ubuntu the list is as fresh as the last apt update: Install updates runs one first."),
		LINK("Open Windows Update", "run:wayhorn-explorer --update"),
	} },
	{ "artwork", "Restoring the Vista artwork", {
		P("Wayhorn draws with the artwork of Windows Vista, which it cannot ship. It builds it from your own Vista installation DVD or ISO. When parts of the desktop look plain, some of that artwork is missing."),
		SEC("Building the artwork"),
		P("Run tools/setup-assets.sh with the path of your Vista ISO. It extracts everything it can; tools/check-assets.sh lists what is still missing and which program it affects."),
		SEC("The hand-made files"),
		P("A few files cannot be rebuilt from the ISO. Move them between your own computers with tools/assets-private-pack.sh, and keep that archive private."),
	} },
	{ "doctor", "Wayhorn Doctor", {
		P("Wayhorn Doctor checks that the programs Wayhorn needs are installed, and tells you how to install what is missing on your distribution."),
		LINK("Run Wayhorn Doctor now", "run:wayhorn-cmd sh -c 'wayhorn-doctor.sh || wayhorn-doctor; echo; echo Press Enter to close; read x'"),
		SEC("Reporting a problem"),
		P("If something still does not work, report it with the output of Wayhorn Doctor and a description of what you did."),
		LINK("Report a problem", ISSUES),
	} },
	{ "ask", "Ask someone", {
		P("If the help topics do not answer your question, ask someone."),
		LINK("Ask a question or report a problem on the Wayhorn project page", ISSUES),
		LINK("Visit the Wayhorn project page", HOME_URL),
		LINK("Check your system with Wayhorn Doctor", "page:doctor"),
	} },
};
#define N_PAGES ((int)(sizeof pages / sizeof *pages))

/* ---------- state ---------- */
static char cur[32] = "home";                 /* the page shown; "search" shows the results of `query` */
static char query[128], search_box[128];
static bool search_focus;
static char hist[64][32]; static int hn, hpos = -1;
static double scroll, content_h;
static double px = -1, py = -1; static bool mouse_down;
static double text_scale = 1.0;
static bool opts_open; static int opts_hot = -1;
struct hit { double x, y, w, h; char target[300]; };
static struct hit hits[96]; static int n_hits;
static cairo_surface_t *img_tb, *img_ask, *img_offline, *img_search, *img_arrow, *img_home[6], *img_nav[2];

static const struct page *page_by_id(const char *id) { for (int i = 0; i < N_PAGES; i++) if (!strcmp(pages[i].id, id)) return &pages[i]; return NULL; }
static bool in(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
static cairo_surface_t *png(const char *rel) {
	char p[700]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static void blit(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }

static void go(const char *id, bool push) {
	if (push) {
		if (hpos >= 0 && !strcmp(hist[hpos], id) && strcmp(id, "search")) return;
		if (hpos < 63) hpos++; else memmove(hist[0], hist[1], sizeof hist[0] * 63);
		snprintf(hist[hpos], sizeof hist[hpos], "%s", id); hn = hpos + 1;
	}
	snprintf(cur, sizeof cur, "%s", id); scroll = 0;
}
static void spawn(const char *cmd) { if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } }
static void follow(const char *t) {
	if (!strncmp(t, "page:", 5)) go(t + 5, true);
	else if (!strncmp(t, "run:", 4)) spawn(t + 4);
	else if (!strncmp(t, "url:", 4)) { char c[400]; snprintf(c, sizeof c, "xdg-open '%s'", t + 4); spawn(c); }
}

/* ---------- text ---------- */
static PangoLayout *layout_for(cairo_t *cr, const char *font, double pt, bool bold, const char *text, double width, bool markup) {
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);
	pango_font_description_set_size(fd, (int)(pt * text_scale * PANGO_SCALE));
	if (bold) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
	pango_layout_set_font_description(l, fd); pango_font_description_free(fd);
	if (width > 0) { pango_layout_set_width(l, (int)(width * PANGO_SCALE)); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); }
	if (markup) pango_layout_set_markup(l, text, -1); else pango_layout_set_text(l, text, -1);
	return l;
}
/* draws (when cr draws) and returns the height */
static double text_at(cairo_t *cr, const char *text, double x, double y, double width, double pt, bool bold, double r, double g, double b, bool markup) {
	PangoLayout *l = layout_for(cr, "Segoe UI", pt, bold, text, width, markup);
	int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh);
	cairo_move_to(cr, x, y); dk_text_src(cr, r, g, b);           /* the dark mode: dark text light (and not darkened again as a pale colour) */
	 pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return lh;
}
static double text_w(cairo_t *cr, const char *text, double pt, bool bold) {
	PangoLayout *l = layout_for(cr, "Segoe UI", pt, bold, text, 0, false);
	int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh); g_object_unref(l); return lw;
}
static void add_hit(double x, double y, double w, double h, const char *t) {
	if (n_hits < 96) { hits[n_hits] = (struct hit){ x, y, w, h, "" }; snprintf(hits[n_hits].target, sizeof hits[n_hits].target, "%s", t); n_hits++; }
}
/* a blue link: underlined while the pointer is on it */
static double link_at(cairo_t *cr, const char *text, double x, double y, double width, const char *target) {
	PangoLayout *l = layout_for(cr, "Segoe UI", 9, false, text, width, false);
	int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh);
	bool hot = in(px, py, x, y, lw, lh) && py > HDR_H && py < G.h - FTR_H;
	if (hot) { PangoAttrList *a = pango_attr_list_new(); pango_attr_list_insert(a, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE)); pango_layout_set_attributes(l, a); pango_attr_list_unref(a); }
	{ double lr = 0, lg = 51 / 255.0, lb = 204 / 255.0; if (ui_dark()) ui_dark_rgb(&lr, &lg, &lb); cairo_move_to(cr, x, y); cairo_set_source_rgb(cr, lr, lg, lb); }   /* the link blue, lighter in the dark */
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	add_hit(x, y, lw, lh, target);
	return lh;
}
/* "Find an answer": the first words in the teal of the page headings, the last one bold */
static double heading2(cairo_t *cr, const char *light, const char *bold, double x, double y, double width) {
	char m[200]; snprintf(m, sizeof m, "%s <b>%s</b>", light, bold);
	double h = text_at(cr, m, x, y, 0, 13.5, false, 25 / 255.0, 131 / 255.0, 130 / 255.0, true);
	cairo_set_source_rgb(cr, 0.8, 0.8, 0.8); cairo_rectangle(cr, x, y + h + 2, width, 1); cairo_fill(cr);
	return h + 8;
}

/* ---------- the page body (y counts from the top of the scrolled page) ---------- */
static double body_home(cairo_t *cr, double y, double W) {
	static const char *lab[6] = { "Windows Basics", "Security and Maintenance", "Windows Online Help", "Table of Contents", "Troubleshooting", "What's new?" };
	static const char *to[6] = { "page:basics", "page:security", NULL, "page:toc", "page:trouble", "page:new" };
	y += heading2(cr, "Find an", "answer", PAD + 8, y, W - 2 * PAD - 8) + 4;
	double cw = (W - 2 * PAD) / 3;
	for (int i = 0; i < 6; i++) {
		double cx = PAD + (i % 3) * cw + cw / 2, ty = y + (i / 3) * 86;
		if (img_home[i]) blit(cr, img_home[i], cx - cairo_image_surface_get_width(img_home[i]) / 2.0, ty);
		double lw = text_w(cr, lab[i], 9, false);
		link_at(cr, lab[i], cx - lw / 2, ty + 47, 0, to[i] ? to[i] : HOME_URL);
		add_hit(cx - 22, ty, 44, 44, to[i] ? to[i] : HOME_URL);           /* the picture opens it too */
	}
	y += 2 * 86 + 18;
	y += heading2(cr, "Ask", "someone", PAD + 8, y, W - 2 * PAD - 8) + 2;
	struct { const char *pre, *link, *post, *to; } ask[3] = {
		{ "Use ", "Wayhorn Doctor", " to check your system.", "page:doctor" },
		{ "Ask a question or report a problem on the ", "Wayhorn project page", ".", NULL },
		{ "", "More support options...", "", "page:ask" } };
	for (int i = 0; i < 3; i++) {
		double x = PAD + 32;                                             /* Vista: the dot 14 px in from the heading, the text 24 */
		cairo_set_source_rgb(cr, 0.2, 0.2, 0.2); cairo_arc(cr, PAD + 24, y + 9, 2, 0, 2 * M_PI); cairo_fill(cr);
		if (ask[i].pre[0]) { text_at(cr, ask[i].pre, x, y, 0, 9, false, 0.2, 0.2, 0.2, false); x += text_w(cr, ask[i].pre, 9, false); }
		if (i == 0 && img_arrow) { blit(cr, img_arrow, x, y + 3); x += 14; }
		link_at(cr, ask[i].link, x, y, 0, ask[i].to ? ask[i].to : ISSUES); x += text_w(cr, ask[i].link, 9, false);
		if (ask[i].post[0]) text_at(cr, ask[i].post, x, y, 0, 9, false, 0.2, 0.2, 0.2, false);
		y += 19;
	}
	y += 22;
	y += heading2(cr, "Information from", "Wayhorn", PAD + 8, y, W - 2 * PAD - 8) + 2;
	static const char *info[3][2] = { { "Find your files and folders", "page:explorer" }, { "Get your Windows programs and games to work", "page:wine" }, { "Restore the Vista artwork", "page:artwork" } };
	for (int i = 0; i < 3; i++) {
		char n[8]; snprintf(n, sizeof n, "%d.", i + 1);
		text_at(cr, n, PAD + 14, y, 0, 9, false, 0.2, 0.2, 0.2, false);
		link_at(cr, info[i][0], PAD + 38, y, 0, info[i][1]);
		y += 19;
	}
	return y + 10;
}

static double body_page(cairo_t *cr, const struct page *pg, double y, double W) {
	double x0 = PAD + 8, tw = W - x0 - PAD - 8;
	y += text_at(cr, pg->title, x0, y, tw, 12, true, 25 / 255.0, 131 / 255.0, 130 / 255.0, false) + 10;
	for (int i = 0; i < 40 && pg->b[i].text; i++) {
		const struct block *b = &pg->b[i];
		switch (b->kind) {
		case B_P: y += text_at(cr, b->text, x0, y, tw, 9, false, 0.2, 0.2, 0.2, false) + 10; break;
		case B_SEC: {                                                    /* over a list of links it is indented, over text it is not (as Vista) */
			double ind = i + 1 < 40 && pg->b[i + 1].text && pg->b[i + 1].kind == B_LINK ? 12 : 0;
			y += 2; y += text_at(cr, b->text, x0 + ind, y, tw - ind, 9, true, 0, 0, 0, false) + 6; break; }
		case B_LINK:
			cairo_set_source_rgb(cr, 0.2, 0.2, 0.2); cairo_arc(cr, x0 + 21, y + 9, 2, 0, 2 * M_PI); cairo_fill(cr);
			y += fmax(18, link_at(cr, b->text, x0 + 30, y, tw - 30, b->target)) + 6; break;
		case B_ITEM:
			cairo_set_source_rgb(cr, 0.2, 0.2, 0.2); cairo_arc(cr, x0 + 21, y + 9, 2, 0, 2 * M_PI); cairo_fill(cr);
			y += text_at(cr, b->text, x0 + 30, y, tw - 30, 9, false, 0.2, 0.2, 0.2, false) + 6; break;
		}
	}
	return y + 10;
}

/* Search: every page that holds all the words, best first (a word in the title counts more) */
static bool has_word(const char *hay, const char *w) { return hay && strcasestr(hay, w) != NULL; }
static double body_search(cairo_t *cr, double y, double W) {
	int score[N_PAGES], order[N_PAGES], n = 0;
	char q[128]; snprintf(q, sizeof q, "%s", query);
	char *words[16]; int nw = 0;
	for (char *t = strtok(q, " \t"); t && nw < 16; t = strtok(NULL, " \t")) words[nw++] = t;
	for (int i = 0; i < N_PAGES; i++) {
		int s = 0; bool all = nw > 0;
		for (int k = 0; k < nw && all; k++) {
			bool found = false;
			if (has_word(pages[i].title, words[k])) { s += 5; found = true; }
			for (int j = 0; j < 40 && pages[i].b[j].text; j++) if (has_word(pages[i].b[j].text, words[k])) { s++; found = true; }
			all = found;
		}
		if (all) { score[i] = s; order[n++] = i; }
	}
	for (int a = 0; a < n; a++) for (int b = a + 1; b < n; b++) if (score[order[b]] > score[order[a]]) { int t = order[a]; order[a] = order[b]; order[b] = t; }
	char t[200]; snprintf(t, sizeof t, "Best %d results for %s", n, query);
	double x0 = PAD + 8;
	y += text_at(cr, t, x0, y, W - x0 - PAD, 12, true, 25 / 255.0, 131 / 255.0, 130 / 255.0, false) + 12;
	if (!n) { y += text_at(cr, "No topics were found. Check the spelling, or try fewer or other words.", x0, y, W - x0 - PAD, 9, false, 0.2, 0.2, 0.2, false) + 10; return y; }
	for (int k = 0; k < n; k++) {
		char num[8]; snprintf(num, sizeof num, "%d.", k + 1);
		text_at(cr, num, x0, y, 0, 9, false, 0.2, 0.2, 0.2, false);
		char to[48]; snprintf(to, sizeof to, "page:%s", pages[order[k]].id);
		y += link_at(cr, pages[order[k]].title, x0 + 24, y, W - x0 - PAD - 24, to) + 8;
	}
	return y + 10;
}

/* ---------- chrome ---------- */
/* the bar text and hover: white on HelpPane's green, black and a thin raised box in the classic schemes */
#define BARC (ui_classic() ? 0.0 : 1.0), (ui_classic() ? 0.0 : 1.0), (ui_classic() ? 0.0 : 1.0)
static void hl_hover(cairo_t *cr, double x, double y, double w, double h) {
	if (!ui_classic()) { ui_glass_hover(cr, x, y, w, h, 3, 2); return; }
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w - 1, 1); cairo_rectangle(cr, x, y, 1, h - 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
}
static void gradient_band(cairo_t *cr, double y, double h) {        /* teal at the left, green at the right, as HelpPane */
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, y, G.w, h); cairo_fill(cr); return; }   /* classic (the VM): plain face */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, G.w, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 82 / 255.0, 143 / 255.0, 134 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1, 82 / 255.0, 159 / 255.0, 90 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, G.w, h); cairo_fill(cr); cairo_pattern_destroy(g);
}
static bool can_back(void) { return hpos > 0; }
static bool can_fwd(void) { return hpos >= 0 && hpos < hn - 1; }
struct rect_ { double x, y, w, h; };
static struct rect_ r_nav[2], r_tb[4], r_ask, r_opts, r_search, r_footer_ask;

static void draw_header(cairo_t *cr) {
	gradient_band(cr, 0, HDR_H);
	cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_rectangle(cr, 0, HDR_H, G.w, 1); cairo_fill(cr);
	for (int i = 0; i < 2; i++) {                                         /* Back / Forward: the Vista orbs, four stacked states */
		cairo_surface_t *im = img_nav[i]; if (!im) continue;
		int fw = cairo_image_surface_get_width(im), fh = cairo_image_surface_get_height(im) / 4;
		double bx = 6 + i * 27, by = 6;
		bool can = i ? can_fwd() : can_back(), hot = can && in(px, py, bx, by, fw, fh);
		int st = !can ? 3 : (hot && mouse_down) ? 2 : hot ? 1 : 0;
		r_nav[i] = (struct rect_){ bx, by, fw, fh };
		cairo_save(cr); cairo_rectangle(cr, bx, by, fw, fh); cairo_clip(cr);
		if (ui_classic()) {                                              /* classic: the same orbs in grey */
			cairo_push_group(cr); cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr); cairo_pattern_t *g = cairo_pop_group(cr);
			cairo_push_group(cr); cairo_set_source(cr, g); cairo_paint(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_HSL_SATURATION); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_mask(cr, g);
			cairo_pop_group_to_source(cr); cairo_paint(cr); cairo_pattern_destroy(g);
		} else { cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr); }
		cairo_restore(cr);
	}
	/* Home, Print, Browse Help, Ask, then "Ask" and "Options" */
	double ox = G.w - 8 - text_w(cr, "Options", 9, false) - 14, ax = ox - 12 - text_w(cr, "Ask", 9, false);
	for (int i = 0; i < 4; i++) {
		double bx = ax - 8 - (4 - i) * 41 + 8, by = 7;
		r_tb[i] = (struct rect_){ bx - 4, by - 3, 32, 30 };
		if (in(px, py, r_tb[i].x, r_tb[i].y, r_tb[i].w, r_tb[i].h)) hl_hover(cr, r_tb[i].x, r_tb[i].y, r_tb[i].w, r_tb[i].h);
		if (img_tb) { cairo_save(cr); cairo_rectangle(cr, bx, by, 24, 24); cairo_clip(cr); cairo_set_source_surface(cr, img_tb, bx - i * 24, by); cairo_paint(cr); cairo_restore(cr); }
	}
	r_ask = (struct rect_){ ax - 3, 9, text_w(cr, "Ask", 9, false) + 6, 20 };
	r_opts = (struct rect_){ ox - 3, 9, G.w - ox, 20 };
	for (int k = 0; k < 2; k++) {
		struct rect_ r = k ? r_opts : r_ask;
		if (in(px, py, r.x, r.y, r.w, r.h) || (k && opts_open)) hl_hover(cr, r.x, r.y, r.w, r.h);
	}
	ui_text_mn(cr, ui_font, "&Ask", ax, 11, 60, 0, BARC, 1, false);
	ui_text_mn(cr, ui_font, "&Options", ox, 11, 80, 0, BARC, 1, false);
	cairo_set_source_rgb(cr, BARC);                                       /* the little arrow after Options */
	double tx = ox + text_w(cr, "Options", 9, false) + 5; cairo_move_to(cr, tx, 17); cairo_line_to(cr, tx + 7, 17); cairo_line_to(cr, tx + 3.5, 20.5); cairo_close_path(cr); cairo_fill(cr);
	/* Search Help */
	double sw = fmin(328, G.w - 180), sx = (G.w - sw) / 2 - 2, sy = 42;
	r_search = (struct rect_){ sx, sy, sw, 23 };
	if (ui_classic()) ui_classic_field(cr, sx, sy, sw, 23, true);        /* classic: the white sunken field */
	else {
	cairo_set_source_rgba(cr, 1, 1, 1, search_focus ? 0.95 : 0.78); cairo_rectangle(cr, sx, sy, sw, 23); cairo_fill(cr);
	cairo_set_source_rgba(cr, 0.27, 0.37, 0.36, 0.9); cairo_set_line_width(cr, 1); cairo_rectangle(cr, sx + 0.5, sy + 0.5, sw - 1, 22); cairo_stroke(cr);
	}
	if (search_box[0] || search_focus) {
		int w = ui_text(cr, ui_font, search_box, sx + 5, sy + 3, sw - 30, 0, 0, 0, 0, 1, false);
		if (search_focus) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, sx + 6 + w, sy + 4, 1, 15); cairo_fill(cr); }
	} else ui_text(cr, "Segoe UI Italic 9", "Search Help", sx + 5, sy + 3, sw - 30, 0, 0.43, 0.43, 0.43, 1, false);
	blit(cr, img_search, sx + sw - 20, sy + 3);
}

static void draw_footer(cairo_t *cr) {
	double y = G.h - FTR_H;
	gradient_band(cr, y, FTR_H);
	if (!ui_classic()) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, y, G.w, 1); cairo_fill(cr); }
	r_footer_ask = (struct rect_){ 2, y + 2, text_w(cr, "Ask someone or expand your search", 9, false) + 26, 20 };
	if (in(px, py, r_footer_ask.x, r_footer_ask.y, r_footer_ask.w, r_footer_ask.h)) hl_hover(cr, r_footer_ask.x, r_footer_ask.y, r_footer_ask.w, r_footer_ask.h);
	blit(cr, img_ask, 4, y + 4);
	ui_text_mn(cr, ui_font, "&Ask someone or expand your search", 23, y + 4, G.w - 30, 0, BARC, 1, false);
	double ow = text_w(cr, "Offline Help", 9, false), ox = G.w - 22 - ow;
	blit(cr, img_offline, ox - 21, y + 25);
	ui_text_mn(cr, ui_font, "Offli&ne Help", ox, y + 25, ow + 4, 0, BARC, 1, false);
	cairo_set_source_rgb(cr, BARC); cairo_move_to(cr, ox + ow + 6, y + 31); cairo_line_to(cr, ox + ow + 13, y + 31); cairo_line_to(cr, ox + ow + 9.5, y + 34.5); cairo_close_path(cr); cairo_fill(cr);
}

static const char *opt_items[4] = { "Print...", "Browse Help", "Larger text", "Smaller text" };
static void opts_rect(double *x, double *y, double *w, double *h) { *w = 150; *h = 4 * 22 + 6; *x = G.w - *w - 4; *y = 30; }

static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	n_hits = 0;
	double top = HDR_H + 1, bot = G.h - FTR_H, vh = bot - top;
	bool sb = content_h > vh;
	double W = G.w - (sb ? 17 : 0);
	cairo_save(cr);
	cairo_rectangle(cr, 0, top, W, vh); cairo_clip(cr);
	cairo_translate(cr, 0, top - scroll);
	double save_py = py; py += scroll - top;                              /* links test the pointer in page coordinates */
	const struct page *pg = page_by_id(cur);
	double end = !strcmp(cur, "home") ? body_home(cr, 18, W) : !strcmp(cur, "search") ? body_search(cr, 18, W) : pg ? body_page(cr, pg, 18, W) : body_home(cr, 18, W);
	py = save_py;
	for (int i = 0; i < n_hits; i++) hits[i].y += top - scroll;          /* back to window coordinates for clicks */
	cairo_restore(cr);
	content_h = end;
	if (scroll > fmax(0, content_h - vh)) scroll = fmax(0, content_h - vh);
	if (sb) {
		double th = fmax(17, (vh - 32) * vh / content_h);
		ui_scrollbar_v(cr, G.w - 17, top, vh, (vh - 32 - th) * scroll / fmax(1, content_h - vh), th, false);
	}
	if (ui_classic()) ui_classic_field(cr, 0, top, G.w, vh, false);      /* classic: the page sits in a sunken frame */
	draw_header(cr);
	draw_footer(cr);
	if (opts_open) {                                                      /* Options, drawn as a Vista menu */
		double x, y, w, h; opts_rect(&x, &y, &w, &h);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_rectangle(cr, x + 3, y + 3, w, h); cairo_fill(cr);
		ui_set_face(cr); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
		cairo_set_source_rgb(cr, 151 / 255.0, 151 / 255.0, 151 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 226 / 255.0, 227 / 255.0, 227 / 255.0); cairo_rectangle(cr, x + 27, y + 2, 1, h - 4); cairo_fill(cr);
		for (int i = 0; i < 4; i++) {
			double ry = y + 3 + i * 22;
			if (i == opts_hot) ui_glass_hover(cr, x + 3, ry, w - 6, 22, 3, 0);
			ui_text(cr, ui_font, opt_items[i], x + 35, ry + 3, w - 40, 0, 0, 0, 0, 1, false);
		}
	}
}

/* ---------- buffer ---------- */
struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void redraw(void) {
	if (!G.configured) return;
	int stride = G.w * 4; size_t size = (size_t)stride * G.h;
	int fd = memfd_create("wayhorn-help", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, G.w, G.h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *buf = calloc(1, sizeof *buf); buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, G.w, G.h, stride);
	cairo_t *cr = cairo_create(cs);
	draw(cr);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0); wl_surface_damage_buffer(G.surface, 0, 0, G.w, G.h); wl_surface_commit(G.surface);
}

/* ---------- actions ---------- */
static void print_page(void) {                                            /* the page as plain text, to the default printer */
	const struct page *pg = page_by_id(cur);
	if (!pg) return;
	char tmp[] = "/tmp/wayhorn-help-XXXXXX"; int fd = mkstemp(tmp); if (fd < 0) return;
	FILE *f = fdopen(fd, "w"); fprintf(f, "%s\n\n", pg->title);
	for (int i = 0; i < 40 && pg->b[i].text; i++) fprintf(f, pg->b[i].kind == B_P || pg->b[i].kind == B_SEC ? "%s\n\n" : "  - %s\n", pg->b[i].text);
	fclose(f);
	char c[300]; snprintf(c, sizeof c, "lp '%s' >/dev/null 2>&1; rm -f '%s'", tmp, tmp); spawn(c);
}
static void option(int i) {
	if (i == 0) print_page();
	else if (i == 1) go("toc", true);
	else if (i == 2) text_scale = fmin(1.6, text_scale + 0.15);
	else if (i == 3) text_scale = fmax(0.8, text_scale - 0.15);
}
static void run_search(void) {
	if (!search_box[0]) return;
	snprintf(query, sizeof query, "%s", search_box); go("search", true); search_focus = false;
}

/* ---------- input ---------- */
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map);
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { kr_stop(); (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
static void key_one(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	double vh = G.h - FTR_H - HDR_H - 1, mx = fmax(0, content_h - vh);
	if (opts_open && sym == XKB_KEY_Escape) { opts_open = false; redraw(); return; }
	if ((ctrl && (sym == XKB_KEY_e || sym == XKB_KEY_E)) || sym == XKB_KEY_F3) { search_focus = true; redraw(); return; }
	if (alt && sym == XKB_KEY_Left) { if (can_back()) { hpos--; go(hist[hpos], false); } redraw(); return; }
	if (alt && sym == XKB_KEY_Right) { if (can_fwd()) { hpos++; go(hist[hpos], false); } redraw(); return; }
	if (alt && sym == XKB_KEY_Home) { go("home", true); redraw(); return; }
	if (search_focus) {
		size_t l = strlen(search_box);
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) run_search();
		else if (sym == XKB_KEY_Escape) search_focus = false;
		else if (sym == XKB_KEY_BackSpace) { if (l) { while (l > 0 && (search_box[l - 1] & 0xC0) == 0x80) l--; if (l) l--; search_box[l] = 0; } }
		else if (!ctrl) { char u[8]; int n = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (n > 0 && (unsigned char)u[0] >= 32 && l + n < sizeof search_box - 1) { memcpy(search_box + l, u, n); search_box[l + n] = 0; } }
		redraw(); return;
	}
	switch (sym) {
	case XKB_KEY_Escape: G.running = false; return;
	case XKB_KEY_BackSpace: if (can_back()) { hpos--; go(hist[hpos], false); } break;
	case XKB_KEY_Down: scroll = fmin(mx, scroll + 40); break;
	case XKB_KEY_Up: scroll = fmax(0, scroll - 40); break;
	case XKB_KEY_Page_Down: case XKB_KEY_space: scroll = fmin(mx, scroll + vh - 40); break;
	case XKB_KEY_Page_Up: scroll = fmax(0, scroll - vh + 40); break;
	case XKB_KEY_Home: scroll = 0; break;
	case XKB_KEY_End: scroll = mx; break;
	default: {                                                            /* typing starts a search, as in HelpPane */
		char u[8]; int n = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
		if (!ctrl && !alt && n > 0 && isalnum((unsigned char)u[0])) { search_focus = true; snprintf(search_box, sizeof search_box, "%s", u); }
	} }
	redraw();
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	key_one(d, k, serial, time, key, state);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) kr_up(key); else if (search_focus) kr_press(xkb_map, xkb_st, key); else kr_stop();
}
static void key_again(void) { uint32_t k = kr_due(); if (k && (search_focus)) key_one(NULL, NULL, 0, 0, k, WL_KEYBOARD_KEY_STATE_PRESSED); else if (k) kr_stop(); }      /* held down, in a text box */
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); redraw(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (opts_open) { double ox, oy, ow, oh; opts_rect(&ox, &oy, &ow, &oh); opts_hot = in(px, py, ox, oy + 3, ow, oh - 6) ? (int)((py - oy - 3) / 22) : -1; }
	redraw();
}
static bool hit_r(struct rect_ r) { return in(px, py, r.x, r.y, r.w, r.h); }
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	mouse_down = down;
	if (opts_open) {
		double ox, oy, ow, oh; opts_rect(&ox, &oy, &ow, &oh);
		if (!down) { if (opts_hot >= 0 && opts_hot < 4) option(opts_hot); if (!hit_r(r_opts)) opts_open = false; }
		else if (!in(px, py, ox, oy, ow, oh) && !hit_r(r_opts)) opts_open = false;
		redraw(); return;
	}
	if (down) { search_focus = hit_r(r_search); redraw(); return; }
	if (hit_r(r_search) && px > r_search.x + r_search.w - 24) { run_search(); redraw(); return; }
	if (hit_r(r_nav[0]) && can_back()) { hpos--; go(hist[hpos], false); }
	else if (hit_r(r_nav[1]) && can_fwd()) { hpos++; go(hist[hpos], false); }
	else if (hit_r(r_tb[0])) go("home", true);
	else if (hit_r(r_tb[1])) print_page();
	else if (hit_r(r_tb[2])) go("toc", true);
	else if (hit_r(r_tb[3]) || hit_r(r_ask) || hit_r(r_footer_ask)) go("ask", true);
	else if (hit_r(r_opts)) { opts_open = true; opts_hot = -1; }
	else if (py > HDR_H && py < G.h - FTR_H)
		for (int i = 0; i < n_hits; i++) if (in(px, py, hits[i].x, hits[i].y, hits[i].w, hits[i].h)) { char to[300]; snprintf(to, sizeof to, "%s", hits[i].target); follow(to); break; }
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	double vh = G.h - FTR_H - HDR_H - 1;
	scroll = fmin(fmax(0, content_h - vh), fmax(0, scroll + (wl_fixed_to_double(v) > 0 ? 48 : -48)));
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)d; (void)t; (void)s;
	if (w > 0 && h > 0) { G.w = w < 360 ? 360 : w; G.h = h < 300 ? 300 : h; }
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	ui_init();
	ui_dark_text(true);
	signal(SIGCHLD, SIG_IGN);                                              /* the programs and links it opens are not waited for */
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	img_tb = png("help/toolbar.png"); img_ask = png("help/ask.png"); img_offline = png("help/offline.png");
	img_search = png("help/search.png"); img_arrow = png("help/arrow.png");
	static const char *hn6[6] = { "basics", "security", "online", "toc", "troubleshoot", "whatsnew" };
	for (int i = 0; i < 6; i++) { char r[64]; snprintf(r, sizeof r, "help/%s.png", hn6[i]); img_home[i] = png(r); }
	img_nav[0] = png("personalize/nav_back.png"); img_nav[1] = png("personalize/nav_fwd.png");
	go(argc > 1 && page_by_id(argv[1]) ? argv[1] : "home", true);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Windows Help and Support");
	xdg_toplevel_set_app_id(G.top, "wayhorn-help");
	xdg_toplevel_set_min_size(G.top, 360, 300);
	wl_surface_commit(G.surface);
	G.running = true;
	while (G.running) {
		if (!wl_loop_prepare(G.display)) break;
		wl_display_flush(G.display); struct pollfd pf = { wl_display_get_fd(G.display), POLLIN, 0 };
		if (poll(&pf, 1, kr_wait(-1)) > 0 ) { if (wl_display_read_events(G.display) < 0) break; } else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		key_again();
	}
	return 0;
}
