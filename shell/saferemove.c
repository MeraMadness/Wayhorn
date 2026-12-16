/* Safely Remove Hardware (hotplug.dll's dialog), `wayhorn-explorer --safe-remove`: opened from the notification area's
 * icon (its right-click menu). Measured in the Vista VM on 2026-12-16 (an empty list: the VM had no removable device):
 * client 417 x 398, the 32 px icon at (11,16), the text from x 54 in three lines, "Hardware devices:" then the list
 * (11,85 396x166), Properties and Stop (81x21 at y 290), a rule at y 325, "Display device components" at (11,341), Close.
 * The devices are GIO's (volumes.c's monitor): the hot-pluggable drives, and with the box ticked their volumes.
 * Stop ejects through GIO as the notification area's menu does; Vista's "Stop a Hardware Device" confirmation is not
 * made (never seen: it needs a device in the VM). Included by explorer.c after volumes.c. */
#include <pango/pangocairo.h>
#define SRH_W 417
#define SRH_H 398
static bool srh_mode, srh_components;
struct srh_row { GDrive *d; char text[160]; const char *icon; int depth; char mount[PATH_MAX]; };
static struct srh_row srh_rows[32];
static int srh_n, srh_sel = -1, srh_busy;
static const struct rect srh_list_r = { 11, 85, 396, 166 }, srh_props_r = { 238, 290, 81, 21 }, srh_stop_r = { 325, 290, 81, 21 },
	srh_close_r = { 325, 365, 81, 21 }, srh_check_r = { 11, 339, 190, 17 };

static void srh_clear(void) { for (int i = 0; i < srh_n; i++) if (srh_rows[i].d) g_object_unref(srh_rows[i].d); srh_n = 0; }
/* Vista names a USB storage device by its class, the others by their model (as the notification area does) */
static char *srh_device_name(GDrive *d) {
	char *dev = g_drive_get_identifier(d, G_DRIVE_IDENTIFIER_KIND_UNIX_DEVICE); bool usb = false;
	if (dev) { char sp[96], rp[PATH_MAX]; snprintf(sp, sizeof sp, "/sys/class/block/%s", dev + 5); if (realpath(sp, rp) && strstr(rp, "/usb")) usb = true; }
	g_free(dev);
	return usb ? g_strdup("USB Mass Storage Device") : g_drive_get_name(d);
}
static void srh_load(void) {
	char keep[160] = ""; if (srh_sel >= 0 && srh_sel < srh_n) snprintf(keep, sizeof keep, "%s", srh_rows[srh_sel].text);
	vm_init(); srh_clear();
	GList *dl = g_volume_monitor_get_connected_drives(vm_mon);
	for (GList *l = dl; l && srh_n < 32; l = l->next) {
		GDrive *d = l->data;
		if (!g_drive_is_removable(d) || !(g_drive_can_eject(d) || g_drive_can_stop(d))) continue;
		struct srh_row *r = &srh_rows[srh_n++]; memset(r, 0, sizeof *r);
		r->d = g_object_ref(d); r->icon = "hotplug"; char *nm = srh_device_name(d); snprintf(r->text, sizeof r->text, "%s", nm); g_free(nm);
		if (!srh_components) continue;
		GList *vl = g_drive_get_volumes(d);                            /* its volumes: "Generic volume - (sda1)" */
		for (GList *v = vl; v && srh_n < 32; v = v->next) {
			char *vd = g_volume_get_identifier(v->data, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
			struct srh_row *c = &srh_rows[srh_n++]; memset(c, 0, sizeof *c);
			c->d = g_object_ref(d); c->icon = "driveusb"; c->depth = 1;
			snprintf(c->text, sizeof c->text, "Generic volume - (%s)", vd ? vd + 5 : "?");
			GMount *m = g_volume_get_mount(v->data); char *p = m ? vm_mount_path(m) : NULL;
			if (p) snprintf(c->mount, sizeof c->mount, "%s", p);
			g_free(p); if (m) g_object_unref(m); g_free(vd);
		}
		g_list_free_full(vl, g_object_unref);
	}
	g_list_free_full(dl, g_object_unref);
	srh_sel = -1; for (int i = 0; i < srh_n; i++) if (keep[0] && !strcmp(srh_rows[i].text, keep)) srh_sel = i;
}
static const char *srh_sel_mount(void) {                              /* Properties: the volume's, or the device's first mounted one */
	if (srh_sel < 0) return NULL;
	if (srh_rows[srh_sel].mount[0]) return srh_rows[srh_sel].mount;
	for (int i = srh_sel + 1; i < srh_n && srh_rows[i].depth > 0; i++) if (srh_rows[i].mount[0]) return srh_rows[i].mount;
	if (!srh_components) {
		GList *vl = g_drive_get_volumes(srh_rows[srh_sel].d); static char m1[PATH_MAX]; m1[0] = 0;
		for (GList *v = vl; v && !m1[0]; v = v->next) { GMount *m = g_volume_get_mount(v->data); char *p = m ? vm_mount_path(m) : NULL; if (p) snprintf(m1, sizeof m1, "%s", p); g_free(p); if (m) g_object_unref(m); }
		g_list_free_full(vl, g_object_unref);
		if (m1[0]) return m1;
	}
	return NULL;
}

static void srh_notify(const char *title, const char *body) {
	GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!c) return;
	g_dbus_connection_call(c, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
		g_variant_new("(susssasa{sv}i)", "Safely Remove Hardware", 0u, "dialog-information", title, body, NULL, NULL, -1), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
	g_object_unref(c);
}
struct srh_job { bool stop; char name[160]; };
static void srh_done(GObject *src, GAsyncResult *res, gpointer u) {
	struct srh_job *j = u; GError *e = NULL; srh_busy--;
	bool ok = j->stop ? g_drive_stop_finish(G_DRIVE(src), res, &e) : g_drive_eject_with_operation_finish(G_DRIVE(src), res, &e);
	if (ok) { char m[300]; snprintf(m, sizeof m, "The '%s' device can now be safely removed from the computer.", j->name); srh_notify("Safe To Remove Hardware", m); }   /* hotplug.dll's */
	else if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
		char t[220], m[600]; snprintf(t, sizeof t, "Problem Ejecting %s", j->name);
		if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_BUSY)) snprintf(m, sizeof m, "Windows can't stop your '%s' device because it is in use. Close any programs or windows that might be using the device, and then try again later.", j->name);
		else snprintf(m, sizeof m, "The device '%s' cannot be stopped.", j->name);
		show_error(t, m);
		if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_BUSY)) { snprintf(dlg.l2, sizeof dlg.l2, "%s", e->message); for (char *c = dlg.l2; *c; c++) if (*c == '\n') *c = ' '; }
	}
	if (e) g_error_free(e);
	g_free(j); vm_changed = true; redraw();
}
static void srh_stop(void) {
	if (srh_sel < 0 || srh_busy) return;
	GDrive *d = srh_rows[srh_sel].d; struct srh_job *j = g_new0(struct srh_job, 1);
	char *nm = srh_device_name(d); snprintf(j->name, sizeof j->name, "%s", nm); g_free(nm);
	GMountOperation *op = g_mount_operation_new(); srh_busy++;
	if (g_drive_can_eject(d)) g_drive_eject_with_operation(d, G_MOUNT_UNMOUNT_NONE, op, NULL, srh_done, j);
	else { j->stop = true; g_drive_stop(d, G_MOUNT_UNMOUNT_NONE, op, NULL, srh_done, j); }
	g_object_unref(op);
}

static void srh_button(cairo_t *cr, struct rect r, const char *label, bool enabled, bool def) {
	bool hot = enabled && inr(r, px, py);
	ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(enabled, hot, hot && mouse_down, def));
	double c = enabled ? 0 : 0.63;
	ui_text_mn(cr, ui_font, label, r.x, r.y + 2, r.w, 1, c, c, c, 1, false);
}
/* text wrapped at a width, its lines 'pitch' apart as GDI sets them (pango's own lines are taller); pango sets Segoe UI
 * a little wider than GDI, so the words break where they fit here rather than where the VM's do */
static void srh_wrapped(cairo_t *cr, const char *text, double x, double y, double w, double pitch) {
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(ui_font);
	pango_layout_set_font_description(l, fd); pango_layout_set_width(l, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(l, PANGO_WRAP_WORD);
	pango_layout_set_text(l, text, -1);
	int n = pango_layout_get_line_count(l);
	for (int i = 0; i < n; i++) {
		PangoLayoutLine *ln = pango_layout_get_line_readonly(l, i);
		char part[256]; int len = ln->length < (int)sizeof part - 1 ? ln->length : (int)sizeof part - 1;
		memcpy(part, text + ln->start_index, len); part[len] = 0;
		ui_text(cr, ui_font, part, x, y + i * pitch, w + 20, 0, 0, 0, 0, 1, false);
	}
	pango_font_description_free(fd); g_object_unref(l);
}
static void draw_srh(cairo_t *cr) {
	cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_paint(cr);
	blit_icon(cr, "hotplug", 11, 16, 32);
	srh_wrapped(cr, "Select the device you want to unplug or eject, and then click Stop. When Windows notifies you that it is "
		"safe to do so unplug the device from your computer.", 54, 18, 350, 13);   /* hotplug.dll's words */
	ui_text_mn(cr, ui_font, "&Hardware devices:", 11, 66, 200, 0, 0, 0, 0, 1, false);
	ui_list_box(cr, srh_list_r.x, srh_list_r.y, srh_list_r.w, srh_list_r.h);
	for (int i = 0; i < srh_n; i++) {
		double y = srh_list_r.y + 2 + i * 18, x = srh_list_r.x + 3 + srh_rows[i].depth * 19;
		if (y + 18 > srh_list_r.y + srh_list_r.h) break;
		struct rect rr = { x, y, ui_text_width(ui_font, srh_rows[i].text) + 24, 18 };
		if (i == srh_sel) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 2, 1);
		else if (inr(rr, px, py)) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 2, 0);
		blit_icon(cr, srh_rows[i].icon, x + 2, y + 1, 16);
		ui_text(cr, ui_font, srh_rows[i].text, x + 21, y + 2, srh_list_r.w - (x - srh_list_r.x) - 26, 0, 0, 0, 0, 1, false);
	}
	srh_button(cr, srh_props_r, "&Properties", srh_sel_mount() != NULL, false);
	srh_button(cr, srh_stop_r, "&Stop", srh_sel >= 0 && !srh_busy, false);
	cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_rectangle(cr, 11, 325, 396, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 11, 326, 396, 1); cairo_fill(cr);
	ui_checkbox(cr, 11, 341, srh_components, true, inr(srh_check_r, px, py), false);
	ui_text_mn(cr, ui_font, "&Display device components", 27, 339, 300, 0, 0, 0, 0, 1, false);
	srh_button(cr, srh_close_r, "&Close", true, true);
}
static void srh_click(bool down) {
	if (down) return;
	if (inr(srh_close_r, px, py)) { G.running = false; return; }
	if (inr(srh_check_r, px, py)) { srh_components = !srh_components; srh_load(); return; }
	if (inr(srh_stop_r, px, py)) { srh_stop(); return; }
	if (inr(srh_props_r, px, py)) { const char *m = srh_sel_mount(); if (m) { char self[PATH_MAX]; if (self_exe(self, sizeof self) && fork() == 0) { setsid(); execl(self, self, "--props", m, (char *)NULL); _exit(127); } } return; }
	if (inr(srh_list_r, px, py)) {
		int i = (int)((py - srh_list_r.y - 2) / 18);
		srh_sel = i >= 0 && i < srh_n ? i : -1;
	}
}
static bool srh_key(xkb_keysym_t sym) {
	if (!srh_mode) return false;
	if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { G.running = false; return true; }   /* Close is the default */
	if (sym == XKB_KEY_Down && srh_n) { srh_sel = srh_sel < 0 ? 0 : (srh_sel + 1) % srh_n; return true; }
	if (sym == XKB_KEY_Up && srh_n) { srh_sel = srh_sel <= 0 ? srh_n - 1 : srh_sel - 1; return true; }
	if (sym == XKB_KEY_s || sym == XKB_KEY_S) { srh_stop(); return true; }
	if (sym == XKB_KEY_d || sym == XKB_KEY_D) { srh_components = !srh_components; srh_load(); return true; }
	return false;
}
