/* Computer's drives from GIO's volume monitor (udisks2, MTP), included by explorer.c after scan_drives.
 * scan_drives() lists the mounted file systems; this adds what Vista's Computer shows besides: volumes nobody mounted yet
 * (mounted when opened), card-reader slots with no card, external disks under Hard Disk Drives, encrypted (LUKS) volumes
 * (unlocked with a password box) and phones and cameras under Portable Devices. Disc drives stay with burn.c.
 * Explorer's loop is not GLib's: vm_tick() runs the default main context so the monitor's signals and the mounts arrive. */
#include <sys/sysmacros.h>

static GVolumeMonitor *vm_mon;
static bool vm_changed;                                                /* a drive, volume or mount came or went */
static int vm_busy;                                                    /* mounts and ejects under way */
static GPtrArray *vm_keep;                                             /* the GDrive/GVolume refs drives[] points at */
static GMountOperation *vm_pw_op;                                      /* an encrypted volume waiting for its password */
struct vm_req { bool push; char name[128]; };

static void vm_on_change(gpointer u) { (void)u; vm_changed = true; }
static void vm_init(void) {
	if (vm_mon) return;
	vm_mon = g_volume_monitor_get();
	static const char *sig[] = { "drive-connected", "drive-disconnected", "drive-changed", "volume-added", "volume-removed", "volume-changed", "mount-added", "mount-removed", "mount-changed", NULL };
	for (int i = 0; sig[i]; i++) g_signal_connect_swapped(vm_mon, sig[i], G_CALLBACK(vm_on_change), NULL);
}
static void *vm_hold(gpointer o) { if (o) g_ptr_array_add(vm_keep, g_object_ref(o)); return o; }

/* a property udev keeps for a block device (ID_FS_TYPE, ID_FS_LABEL_ENC...) */
static bool vm_udev(const char *dev, const char *key, char *out, size_t n) {
	struct stat st; out[0] = 0;
	if (!dev || stat(dev, &st) != 0 || !S_ISBLK(st.st_mode)) return false;
	char p[64]; snprintf(p, sizeof p, "/run/udev/data/b%u:%u", major(st.st_rdev), minor(st.st_rdev));
	FILE *f = fopen(p, "r"); if (!f) return false;
	char l[512]; size_t kl = strlen(key); bool ok = false;
	while (fgets(l, sizeof l, f)) if (!strncmp(l, "E:", 2) && !strncmp(l + 2, key, kl) && l[2 + kl] == '=') { l[strcspn(l, "\n")] = 0; snprintf(out, n, "%s", l + 3 + kl); ok = true; break; }
	fclose(f); return ok;
}
/* the file system's label ("" when it has none: Vista then says "Removable Disk" or "Local Disk") */
static void vm_label(const char *dev, char *out, size_t n) {
	char enc[256]; out[0] = 0;
	if (!vm_udev(dev, "ID_FS_LABEL_ENC", enc, sizeof enc)) return;
	size_t j = 0;
	for (size_t i = 0; enc[i] && j + 1 < n; i++) {
		if (enc[i] == '\\' && enc[i + 1] == 'x' && isxdigit((unsigned char)enc[i + 2]) && isxdigit((unsigned char)enc[i + 3])) { out[j++] = (char)strtol((char[]){ enc[i + 2], enc[i + 3], 0 }, NULL, 16); i += 3; }
		else out[j++] = enc[i];
	}
	out[j] = 0;
}
static char *vm_mount_path(GMount *m) { GFile *r = g_mount_get_root(m); char *p = r ? g_file_get_path(r) : NULL; if (r) g_object_unref(r); return p; }

static void vm_add_volume(GVolume *v, GDrive *gd, bool media_rm, bool hot) {
	char *vdev = g_volume_get_identifier(v, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
	if (!vdev) return;
	GMount *m = g_volume_get_mount(v); char *root = m ? vm_mount_path(m) : NULL; if (m) g_object_unref(m);
	struct drive *d = NULL;
	if (root) {                                                        /* mounted: scan_drives has it already; it gets Vista's name and group */
		for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, root)) d = &drives[i];
		g_free(root);
		if (!d || (!hot && !media_rm)) { if (d) { d->gv = vm_hold(v); d->gd = vm_hold(gd); } g_free(vdev); return; }   /* an internal disk keeps its name */
	} else {
		if (n_drives >= 40) { g_free(vdev); return; }
		d = &drives[n_drives++]; memset(d, 0, sizeof *d);
		snprintf(d->mount, sizeof d->mount, "gvol:%s", vdev); snprintf(d->dev, sizeof d->dev, "%s", vdev);
		char fst[32]; vm_udev(vdev, "ID_FS_TYPE", fst, sizeof fst);
		d->locked = !strcmp(fst, "crypto_LUKS"); if (!d->locked) snprintf(d->fs, sizeof d->fs, "%s", fst);
		d->nosize = true;
	}
	d->gv = vm_hold(v); d->gd = vm_hold(gd); d->removable = true;
	char lab[128]; vm_label(vdev, lab, sizeof lab);
	if (!lab[0] && d->mount[0] == '/') vm_label(d->dev, lab, sizeof lab);                    /* an unlocked LUKS volume: the label inside */
	char under[64]; const char *base = dev_under(vdev, under, sizeof under) ? under : vdev + 5;   /* an unlocked LUKS volume: named after the device under it */
	if (media_rm) { snprintf(d->name, sizeof d->name, "%s (%s)", lab[0] ? lab : "Removable Disk", base); snprintf(d->type, sizeof d->type, "Removable Disk"); d->icon = "driveusb"; d->tgroup = 1; }
	else { snprintf(d->name, sizeof d->name, "%s (%s)", lab[0] ? lab : "Local Disk", base); snprintf(d->type, sizeof d->type, "Local Disk"); d->icon = "drive"; d->tgroup = 0; }   /* an external hard disk */
	d->group = d->tgroup;
	g_free(vdev);
}
static void vm_add_portable(GVolume *v) {
	GFile *ar = g_volume_get_activation_root(v); char *uri = ar ? g_file_get_uri(ar) : NULL; if (ar) g_object_unref(ar);
	if (!uri || !(g_str_has_prefix(uri, "mtp:") || g_str_has_prefix(uri, "gphoto2:") || g_str_has_prefix(uri, "afc:")) || n_drives >= 40) { g_free(uri); return; }
	struct drive *d = &drives[n_drives++]; memset(d, 0, sizeof *d);
	char *nm = g_volume_get_name(v); snprintf(d->name, sizeof d->name, "%s", nm ? nm : "Portable Device"); g_free(nm);
	snprintf(d->mount, sizeof d->mount, "gvol:%s", uri);
	bool cam = g_str_has_prefix(uri, "gphoto2:");
	snprintf(d->type, sizeof d->type, "%s", cam ? "Digital Camera" : "Portable Device"); d->icon = cam ? "camera" : "portable";
	d->tgroup = d->group = 3; d->nosize = true; d->gv = vm_hold(v);
	g_free(uri);
}
/* called by scan_drives after the mounted file systems */
static void vm_add_drives(void) {
	vm_init();
	if (vm_keep) g_ptr_array_set_size(vm_keep, 0); else vm_keep = g_ptr_array_new_with_free_func(g_object_unref);
	GList *drv = g_volume_monitor_get_connected_drives(vm_mon);
	for (GList *l = drv; l; l = l->next) {
		GDrive *gd = l->data;
		char *ddev = g_drive_get_identifier(gd, G_DRIVE_IDENTIFIER_KIND_UNIX_DEVICE);
		if (!ddev || !strncmp(ddev, "/dev/sr", 7)) { g_free(ddev); continue; }       /* disc drives: burn.c */
		bool media_rm = g_drive_is_media_removable(gd), hot = g_drive_is_removable(gd);
		GList *vols = g_drive_get_volumes(gd);
		if (!vols && media_rm && n_drives < 40) {                       /* a card-reader slot with no card (or a disk with no file system) */
			struct drive *d = &drives[n_drives++]; memset(d, 0, sizeof *d);
			snprintf(d->name, sizeof d->name, "Removable Disk (%s)", ddev + 5); snprintf(d->type, sizeof d->type, "Removable Disk");
			snprintf(d->mount, sizeof d->mount, "nomedia:%s", ddev); snprintf(d->dev, sizeof d->dev, "%s", ddev);
			d->icon = "driveusb"; d->tgroup = d->group = 1; d->removable = true; d->nosize = true; d->gd = vm_hold(gd);
		}
		for (GList *v = vols; v; v = v->next) vm_add_volume(v->data, gd, media_rm, hot);
		g_list_free_full(vols, g_object_unref); g_free(ddev);
	}
	g_list_free_full(drv, g_object_unref);
	GList *vols = g_volume_monitor_get_volumes(vm_mon);                /* volumes with no drive: phones and cameras, disk images (loop devices) */
	for (GList *v = vols; v; v = v->next) {
		GDrive *gd = g_volume_get_drive(v->data); if (gd) { g_object_unref(gd); continue; }
		char *vdev = g_volume_get_identifier(v->data, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
		if (vdev) vm_add_volume(v->data, NULL, true, true); else vm_add_portable(v->data);
		g_free(vdev);
	}
	g_list_free_full(vols, g_object_unref);
}

/* ---- opening: mount first (udisks asks polkit when it must), an encrypted volume asks for its password ---- */
static void vm_pw_answer(bool ok) {
	GMountOperation *op = vm_pw_op; vm_pw_op = NULL; if (!op) return;
	if (ok) { g_mount_operation_set_password(op, dlg.edit); g_mount_operation_set_password_save(op, G_PASSWORD_SAVE_NEVER); }
	memset(dlg.edit, 0, sizeof dlg.edit);
	g_mount_operation_reply(op, ok ? G_MOUNT_OPERATION_HANDLED : G_MOUNT_OPERATION_ABORTED); g_object_unref(op);
}
static void vm_ask_password(GMountOperation *op, const char *msg, const char *user, const char *domain, GAskPasswordFlags fl, gpointer u) {
	(void)msg; (void)user; (void)domain; (void)fl;
	struct vm_req *r = u;
	g_signal_stop_emission_by_name(op, "ask-password");                /* else GMountOperation's own handler answers "unhandled" at once */
	if (vm_pw_op) { g_mount_operation_reply(vm_pw_op, G_MOUNT_OPERATION_ABORTED); g_object_unref(vm_pw_op); }
	vm_pw_op = g_object_ref(op);
	dlg_close(); dlg.kind = D_PASSWORD; dlg.icon = NULL; dlg.mask = true; dlg.edit[0] = 0;
	snprintf(dlg.title, sizeof dlg.title, "Unlock Drive");
	snprintf(dlg.l1, sizeof dlg.l1, "The drive '%s' is encrypted.", r ? r->name : "");
	snprintf(dlg.l2, sizeof dlg.l2, "Type the password to unlock this drive:");
	dlg_buttons(2, 0, "Unlock", "Cancel", NULL);
	redraw();
}
static void vm_mounted(GObject *src, GAsyncResult *res, gpointer u) {
	struct vm_req *r = u; GError *e = NULL; vm_busy--;
	if (!g_volume_mount_finish(G_VOLUME(src), res, &e)) {
		if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			bool pw = strstr(e->message, "assphrase") || strstr(e->message, "assword") || strstr(e->message, "No key available");
			char m[300]; snprintf(m, sizeof m, pw ? "The password is not correct, so the drive was not unlocked." : "%s is not accessible.", r->name);
			show_error(r->name, m);
			if (!pw) { snprintf(dlg.l2, sizeof dlg.l2, "%s", e->message); for (char *c = dlg.l2; *c; c++) if (*c == '\n') *c = ' '; }
		}
		g_error_free(e);
	} else {
		GMount *m = g_volume_get_mount(G_VOLUME(src)); char *p = m ? vm_mount_path(m) : NULL; if (m) g_object_unref(m);
		if (p) nav_to(p, r->push);
		else show_error(r->name, "The device is connected, but its files cannot be shown here: GVfs needs its FUSE support for that (on Gentoo, gnome-base/gvfs with USE=\"fuse\").");
		g_free(p);
	}
	vm_changed = true; g_free(r); redraw();
}
/* nav_to() hands "gvol:" and "nomedia:" places here */
static bool vm_open(const char *path, bool push) {
	struct drive *d = NULL;
	for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, path)) d = &drives[i];
	if (!d) { scan_drives(); for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, path)) d = &drives[i]; }
	if (!d) return false;
	if (!strncmp(path, "nomedia:", 8)) {
		char m[300];
		if (d->gd && g_drive_has_media(G_DRIVE(d->gd))) snprintf(m, sizeof m, "The disk in drive %s is not formatted.", d->name);
		else snprintf(m, sizeof m, "Please insert a disk into drive %s.", d->name);
		show_error(d->gd && g_drive_has_media(G_DRIVE(d->gd)) ? "Microsoft Windows" : "Insert disk", m);
		return false;
	}
	GVolume *v = d->gv; if (!v) return false;
	GMount *m = g_volume_get_mount(v);
	if (m) { char *p = vm_mount_path(m); g_object_unref(m); bool ok = p && nav_to(p, push); g_free(p); return ok; }
	if (vm_busy) return false;
	struct vm_req *r = g_new0(struct vm_req, 1); r->push = push; snprintf(r->name, sizeof r->name, "%s", d->name);
	GMountOperation *op = g_mount_operation_new();
	g_signal_connect(op, "ask-password", G_CALLBACK(vm_ask_password), r);
	vm_busy++; g_volume_mount(v, G_MOUNT_MOUNT_NONE, op, NULL, vm_mounted, r);
	g_object_unref(op);
	return false;                                                      /* the folder opens once it is mounted */
}

/* ---- Eject: what Vista's does for a USB stick or card: unmount every volume on it, lock it, then eject or power it off ---- */
enum { VM_EJECT, VM_STOP, VM_UNMOUNT, VM_VEJECT };
struct vm_ej { int how; char name[128]; };
static void vm_ejected(GObject *src, GAsyncResult *res, gpointer u) {
	struct vm_ej *j = u; GError *e = NULL; bool ok; vm_busy--;
	if (j->how == VM_EJECT) ok = g_drive_eject_with_operation_finish(G_DRIVE(src), res, &e);
	else if (j->how == VM_STOP) ok = g_drive_stop_finish(G_DRIVE(src), res, &e);
	else if (j->how == VM_VEJECT) ok = g_volume_eject_with_operation_finish(G_VOLUME(src), res, &e);
	else ok = g_mount_unmount_with_operation_finish(G_MOUNT(src), res, &e);
	if (!ok && e && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED) && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
		char m[600];
		if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_BUSY)) snprintf(m, sizeof m, "This device is currently in use. Close any programs or windows that might be using the device, and then try again.");
		else snprintf(m, sizeof m, "%s", e->message);
		show_error("Problem Ejecting", m);
	}
	if (e) g_error_free(e);
	vm_changed = true; g_free(j); redraw();
}
static bool vm_eject(struct drive *d) {
	if (!d->gd && !d->gv) return false;
	GDrive *gd = d->gd; GMountOperation *op = g_mount_operation_new();
	struct vm_ej *j = g_new0(struct vm_ej, 1); snprintf(j->name, sizeof j->name, "%s", d->name);
	GMount *m = d->gv ? g_volume_get_mount(d->gv) : NULL;
	if (!gd) {                                                         /* a disk image: detach it, or at least unmount it */
		if (g_volume_can_eject(d->gv)) { j->how = VM_VEJECT; vm_busy++; g_volume_eject_with_operation(d->gv, G_MOUNT_UNMOUNT_NONE, op, NULL, vm_ejected, j); }
		else if (m) { j->how = VM_UNMOUNT; vm_busy++; g_mount_unmount_with_operation(m, G_MOUNT_UNMOUNT_NONE, op, NULL, vm_ejected, j); }
		else g_free(j);
	}
	else if (g_drive_can_eject(gd)) { j->how = VM_EJECT; vm_busy++; g_drive_eject_with_operation(gd, G_MOUNT_UNMOUNT_NONE, op, NULL, vm_ejected, j); }
	else if (g_drive_can_stop(gd)) { j->how = VM_STOP; vm_busy++; g_drive_stop(gd, G_MOUNT_UNMOUNT_NONE, op, NULL, vm_ejected, j); }
	else if (m) { j->how = VM_UNMOUNT; vm_busy++; g_mount_unmount_with_operation(m, G_MOUNT_UNMOUNT_NONE, op, NULL, vm_ejected, j); }
	else g_free(j);
	if (m) g_object_unref(m);
	g_object_unref(op);
	return true;
}

static bool vm_pw_pending(void) { return vm_pw_op != NULL; }
static void vm_tick(void) {
	if (!vm_mon) return;
	while (g_main_context_iteration(NULL, FALSE)) {}
	if (vm_pw_op && dlg.kind != D_PASSWORD) vm_pw_answer(false);      /* the password box was closed some other way */
	if (vm_changed) {
		vm_changed = false;
		if (srh_mode) srh_load();                                     /* Safely Remove Hardware: its list follows the devices */
		if (computer) { char keep[PATH_MAX] = ""; if (drive_sel >= 0) snprintf(keep, sizeof keep, "%s", drives[drive_sel].mount);
			load_dir(true); for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, keep)) drive_sel = i; }
		redraw();
	}
}
