/* The Start menu by keyboard (included by startmenu.c, after everything it moves among).
 *
 * What the pointer can hit is what the keys can reach: every picture of the menu lists its elements in hits[], each with the layer it is
 * on (the menu itself, or something open over it), and the arrows go from one to the next by where they are. Three groups on the menu:
 * the programs on the left with All Programs under them, the places on the right, the power buttons. As in Vista:
 *   typing searches from anywhere; Up / Down walk a column; Left / Right change column, and Right from the search box reaches the power
 *   buttons (Win, Right, Right, Right opens their menu; a letter there chooses: U shuts down); Tab goes round the groups; Right or Enter
 *   opens a place shown as a menu and Left or Esc closes it; Enter or Space opens; the Menu key or Shift+F10 is the right button.
 * The place of the keyboard is `kf`; in All Programs it is sel_all (a row may be scrolled away), in a search `sel`. */
enum { KL = 1, KR, KB };                          /* the groups */

static void relayout(void) {                      /* hits[] of the menu as it is now, not as last painted */
	cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); cairo_t *cr = cairo_create(t);
	if (lh) draw_menu_lh(cr, 0, 0); else draw_menu(cr, MX0, MY0);
	cairo_destroy(cr); cairo_surface_destroy(t);
}
static int kf_group(const struct hit *h) {
	if (h->layer != LAY_MENU) return 0;
	switch (h->kind) {
	case HK_APP: case HK_CMD: case HK_FOLDER: case HK_ALL: return KL;
	case HK_SRCH: return h->idx < 2 ? KL : 0;
	case HK_LINK: return KR;
	case HK_POWER: case HK_LOCK: case HK_MORE: case HK_PMENU: return KB;
	default: return 0;
	}
}
static int kf_list(int group, struct hit *out, int max) {     /* the group's elements, down the column (the buttons: from the left) */
	int n = 0;
	for (int i = 0; i < n_hits && n < max; i++) {
		if (kf_group(&hits[i]) != group) continue;
		double at = group == KB ? hits[i].r.x : hits[i].r.y; int k = n++;
		while (k > 0 && (group == KB ? out[k - 1].r.x : out[k - 1].r.y) > at) { out[k] = out[k - 1]; k--; }
		out[k] = hits[i];
	}
	return n;
}
static void kf_none(void) { kf = (struct hit){ .kind = HK_NONE }; }
static bool same_hit(const struct hit *a, const struct hit *b) { return a->kind == b->kind && a->idx == b->idx && a->layer == b->layer; }
static void kf_go(const struct hit *h) {
	if (h->kind != HK_LINK || h->idx != fly_link) fly_set(-1);
	kf_none(); sel_all = -1; sel = -1;
	if (mode == M_ALL && (h->kind == HK_APP || h->kind == HK_FOLDER)) {
		for (int k = 0; k < all_nr; k++) if (h->kind == HK_FOLDER ? rfold[k] == h->idx : rfold[k] < 0 && rapp[k] == h->idx) { sel_all = k; break; }
	} else if (mode == M_SEARCH && (h->kind == HK_APP || h->kind == HK_CMD)) {
		int row = 0;
		for (int i = 0; i < n_hits; i++) if (hits[i].kind == HK_APP || hits[i].kind == HK_CMD) { if (same_hit(&hits[i], h)) { sel = row; break; } row++; }
	} else kf = *h;
}
static struct hit kf_here(void) {                 /* the element the keyboard is on; HK_NONE: the search box */
	if (kf.kind != HK_NONE) { for (int i = 0; i < n_hits; i++) if (same_hit(&hits[i], &kf)) return hits[i]; return kf; }
	if (mode == M_SEARCH && sel >= 0) {
		int row = 0;
		for (int i = 0; i < n_hits; i++) if ((hits[i].kind == HK_APP || hits[i].kind == HK_CMD) && row++ == sel) return hits[i];
	}
	if (mode == M_ALL && sel_all >= 0 && sel_all < all_nr)
		for (int i = 0; i < n_hits; i++) if (hits[i].layer == LAY_MENU && (rfold[sel_all] >= 0 ? hits[i].kind == HK_FOLDER && hits[i].idx == rfold[sel_all] : hits[i].kind == HK_APP && hits[i].idx == rapp[sel_all])) return hits[i];
	return (struct hit){ .kind = HK_NONE };
}
static bool kf_enter(int group, double y, bool last) {        /* into a group: at its first or last element, or (y >= 0) at the one beside y */
	struct hit l[128]; int n = kf_list(group, l, 128), at = last ? n - 1 : 0;
	if (!n) return false;
	if (y >= 0) for (int i = 0; i < n; i++) if (fabs(l[i].r.y + l[i].r.h / 2 - y) < fabs(l[at].r.y + l[at].r.h / 2 - y)) at = i;
	if (mode == M_ALL && group == KL && y < 0) { kf_none(); sel = -1; fly_set(-1); if (last) kf_go(&l[n - 1]); else { sel_all = 0; sel_visible(); } return true; }
	kf_go(&l[at]); return true;
}
static void kf_popup(int layer, int step) {       /* an open menu's next choice, round the ends; step 0: its first */
	struct hit l[256]; int n = 0, at = -1;
	for (int i = 0; i < n_hits && n < 256; i++)
		if (hits[i].layer == layer && hits[i].kind != HK_MENU && hits[i].idx >= 0 && (hits[i].kind != HK_CTX || ctx_items[hits[i].idx].en)) { if (same_hit(&hits[i], &kf)) at = n; l[n++] = hits[i]; }
	if (n) kf = l[!step ? 0 : at < 0 ? (step > 0 ? 0 : n - 1) : (at + step + n) % n];
}
static void kf_fly(int idx) {                     /* a place's cascade: it may be longer than what is shown */
	int shown = 0; for (int i = 0; i < n_hits; i++) if (hits[i].layer == LAY_FLY && hits[i].idx >= 0) shown++;
	if (idx < 0 || idx >= n_fly) return;
	if (idx < fly_scroll) fly_scroll = idx; else if (shown && idx >= fly_scroll + shown) fly_scroll = idx - shown + 1;
	kf = (struct hit){ .kind = HK_RECENT, .idx = idx, .layer = LAY_FLY };
}
static struct hit kf_ctx;                         /* where the right-click menu was asked for */
static void kf_activate(struct hit h) {
	if (h.kind == HK_LINK && link_mode(h.idx) == 1) { fly_set(h.idx); kf = h; relayout(); if (n_fly) kf_fly(0); return; }
	if (h.kind == HK_CTX) {
		struct hit l[128]; int n = kf_list(KL, l, 128), at = 0; bool rm = ctx_items[h.idx].act == CA_REMOVE;
		for (int i = 0; i < n; i++) if (same_hit(&l[i], &kf_ctx)) at = i;
		kf = kf_ctx; activate(h);
		if (rm) { relayout(); n = kf_list(KL, l, 128); if (n) kf_go(&l[at < n ? at : n - 1]); }     /* the one that took its place */
		return;
	}
	activate(h);
	if (h.kind == HK_MORE && pmenu_open) { relayout(); kf_popup(LAY_POWER, 0); }
	else if (h.kind == HK_LHFOLD) { relayout(); kf_popup(LAY_SUB, 0); }
	else if (h.kind == HK_ALL) {
		if (lh_all) { relayout(); kf_popup(LAY_ALL, 0); }
		else if (mode == M_ALL) { kf_none(); build_all_rows(); sel_all = 0; }
		else kf = h;
	}
}

/* true: the key was the navigation's */
static bool nav_key(xkb_keysym_t sym, bool shift) {
	bool up = sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up, down = sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down, left = sym == XKB_KEY_Left || sym == XKB_KEY_KP_Left,
		right = sym == XKB_KEY_Right || sym == XKB_KEY_KP_Right, enter = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter, home = sym == XKB_KEY_Home || sym == XKB_KEY_KP_Home,
		end = sym == XKB_KEY_End || sym == XKB_KEY_KP_End, pgup = sym == XKB_KEY_Page_Up || sym == XKB_KEY_KP_Page_Up, pgdn = sym == XKB_KEY_Page_Down || sym == XKB_KEY_KP_Page_Down,
		tab = sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab, esc = sym == XKB_KEY_Escape, menu = sym == XKB_KEY_Menu || (sym == XKB_KEY_F10 && shift), space = sym == XKB_KEY_space;
	relayout();

	/* something is open over the menu: the keys are its own until it closes */
	if (ctx_open || pmenu_open) {
		int lay = ctx_open ? LAY_CTX : LAY_POWER;
		if (up || down || tab) kf_popup(lay, up || sym == XKB_KEY_ISO_Left_Tab ? -1 : 1);
		else if (home) kf_popup(lay, 0);
		else if (end) { kf_none(); kf_popup(lay, -1); }
		else if (esc || left || menu) {
			if (ctx_open) { ctx_open = false; kf = kf_ctx; } else { pmenu_open = false; kf = (struct hit){ .kind = HK_MORE }; }
		} else if ((enter || space) && kf.layer == lay) kf_activate(kf);
		else if (pmenu_open && !ctx_open) {        /* Vista's letters: sWitch User, Log Off, lOck, Restart, Sleep, shUt Down */
			static const char key[] = "wlorsu"; const char *at = sym < 128 && sym > ' ' ? strchr(key, tolower((int)sym)) : NULL;
			if (at) activate((struct hit){ .kind = HK_PMENU, .idx = (int)(at - key), .layer = LAY_POWER });
		}
		return true;
	}
	if (flyout_open && kf.layer == LAY_FLY) {
		if (up) kf_fly(kf.idx > 0 ? kf.idx - 1 : n_fly - 1);
		else if (down) kf_fly(kf.idx + 1 < n_fly ? kf.idx + 1 : 0);
		else if (home) kf_fly(0);
		else if (end) kf_fly(n_fly - 1);
		else if (pgup) kf_fly(kf.idx > 10 ? kf.idx - 10 : 0);
		else if (pgdn) kf_fly(kf.idx + 10 < n_fly ? kf.idx + 10 : n_fly - 1);
		else if (left || esc) { kf = (struct hit){ .kind = HK_LINK, .idx = fly_link }; fly_set(-1); }
		else if (enter || space) kf_activate(kf);
		else if (!right && !menu && !tab) return false;                        /* typing searches */
		return true;
	}
	if (lh_all && (kf.layer == LAY_ALL || kf.layer == LAY_SUB || kf.kind == HK_NONE)) {
		if (kf.kind == HK_NONE) { if (up || down || right) { kf_popup(LAY_ALL, up ? -1 : 0); return true; } }
		else if (up || down) { if (kf.layer == LAY_ALL) lh_fold = -1; kf_popup(kf.layer, up ? -1 : 1); return true; }
		else if (home || end) { int lay = kf.layer; kf_none(); kf_popup(lay, end ? -1 : 0); return true; }
		else if (enter || space || (right && kf.kind == HK_LHFOLD)) { kf_activate(kf); return true; }
		else if (left || esc) {
			if (kf.layer == LAY_SUB) { kf = (struct hit){ .kind = HK_LHFOLD, .idx = lh_fold, .layer = LAY_ALL }; lh_fold = -1; }
			else { lh_all = false; lh_fold = -1; kf = (struct hit){ .kind = HK_ALL }; }
			return true;
		} else if (right || menu || tab) return true;
		if (!esc) return false;
	}

	struct hit h = kf_here(), l[128]; int g = kf_group(&h), n = g ? kf_list(g, l, 128) : 0, at = -1;
	for (int i = 0; i < n; i++) if (same_hit(&l[i], &h)) at = i;
	bool row = mode == M_ALL && kf.kind == HK_NONE && sel_all >= 0 && sel_all < all_nr;       /* in the list of All Programs */
	double cy = g ? h.r.y + h.r.h / 2 : -1;

	if (esc) {
		if (flyout_open) fly_set(-1);
		else if (lh_all) { lh_all = false; lh_fold = -1; }
		else if (*query || mode == M_ALL) { bool all = mode == M_ALL; query[0] = 0; mode = M_MAIN; sel = sel_all = -1; kf_none(); if (all) kf = (struct hit){ .kind = HK_ALL }; }
		else pending_hide = true;
		return true;
	}
	if (tab) {
		bool back = shift || sym == XKB_KEY_ISO_Left_Tab;
		int stop = !g ? 0 : g == KR ? 3 : g == KB ? 4 : h.kind == HK_ALL ? 2 : 1;                /* search box, list, All Programs, places, buttons */
		for (int k = 0; k < 5; k++) {
			stop = (stop + (back ? 4 : 1)) % 5;
			if (stop == 0) { kf_none(); sel_all = -1; fly_set(-1); sel = mode == M_SEARCH ? 0 : -1; return true; }
			if (stop == 1 && mode == M_SEARCH) continue;                                        /* the results are the search box's */
			if (stop == 2) { bool any = false; for (int i = 0; i < n_hits && !any; i++) if (hits[i].kind == HK_ALL) { struct hit a = hits[i]; kf_go(&a); any = true; } if (any) return true; continue; }
			if (kf_enter(stop == 1 ? KL : stop == 3 ? KR : KB, -1, false)) return true;
		}
		return true;
	}
	if (menu) {
		if (h.kind == HK_APP || h.kind == HK_LINK) { kf_ctx = h; ctx_for(h, h.r.x + 40, h.r.y + h.r.h - 6); if (ctx_open) { if (h.kind == HK_LINK) fly_set(-1); relayout(); kf_popup(LAY_CTX, 0); } }
		return true;
	}
	if (row && (up || down || home || end || pgup || pgdn || left || right || enter || space)) {
		int f = rfold[sel_all], ap = rapp[sel_all];
		if (down && sel_all == all_nr - 1) kf_enter(KL, -1, true);                              /* on to Back */
		else if (down) sel_all++;
		else if (up) sel_all--;                                                                 /* above the first: the search box */
		else if (home) sel_all = 0;
		else if (end) sel_all = all_nr - 1;
		else if (pgdn) sel_all = sel_all + all_vis < all_nr ? sel_all + all_vis : all_nr - 1;
		else if (pgup) sel_all = sel_all > all_vis ? sel_all - all_vis : 0;
		else if (right && f >= 0 && !folder_open[f]) { folder_open[f] = true; folder_to_view(f); }
		else if (right) kf_enter(KR, cy, false);
		else if (left && f >= 0) folder_open[f] = false;
		else if (left) { if (ap >= 0 && apps[ap].cat >= 0) { folder_open[apps[ap].cat] = false; build_all_rows(); for (int k = 0; k < all_nr; k++) if (rfold[k] == apps[ap].cat) sel_all = k; } }
		else if (f >= 0) { folder_open[f] = !folder_open[f]; if (folder_open[f]) folder_to_view(f); }
		else if (ap >= 0) { launch_entry(&apps[ap]); pending_hide = true; }
		if (sel_all >= 0) sel_visible();
		return true;
	}
	if (enter || (space && g && !*query)) {
		if (g) kf_activate(h);
		else if (mode == M_SEARCH) kf_enter(KL, -1, false);
		else if (mode == M_ALL) sel_all = 0;
		else kf_enter(KL, -1, false);
		return true;
	}
	if (down) {
		if (!g) kf_enter(KL, -1, false);
		else if (at + 1 < n) { if (g != KB) kf_go(&l[at + 1]); }
		else if (g == KL) { kf_none(); sel = mode == M_SEARCH ? 0 : -1; fly_set(-1); }           /* round, through the search box */
		else if (g == KR) kf_enter(KB, -1, false);
	} else if (up) {
		if (!g) kf_enter(KL, -1, true);
		else if (g == KB) kf_enter(KR, -1, true);
		else if (mode == M_ALL && h.kind == HK_ALL) { kf_none(); sel_all = all_nr - 1; sel_visible(); }
		else if (at > 0) kf_go(&l[at - 1]);
		else if (g == KR) kf_enter(KR, -1, true);
		else if (mode == M_SEARCH) kf_go(&l[n - 1]);
		else kf_none();
	} else if (right) {
		if (!g) kf_enter(KB, -1, false);
		else if (h.kind == HK_ALL && mode != M_ALL) kf_activate(h);
		else if (g == KL) kf_enter(KR, cy, false);
		else if (g == KR) { if (link_mode(h.idx) == 1) kf_activate(h); }
		else if (h.kind != HK_MORE && at + 1 < n) { kf_go(&l[at + 1]); if (l[at + 1].kind == HK_MORE) kf_activate(l[at + 1]); }   /* the arrow opens as it is reached */
		else if (h.kind == HK_MORE) { if (at + 1 < n) kf_go(&l[at + 1]); else kf_activate(h); }
	} else if (left) {
		if (g == KR) kf_enter(KL, cy, false);
		else if (g == KB && at > 0) kf_go(&l[at - 1]);
		else if (g == KB) { kf_none(); sel = mode == M_SEARCH ? 0 : -1; }
		else if (h.kind == HK_ALL && mode == M_ALL) kf_activate(h);
	} else if (home || end) { if (g || mode == M_ALL) kf_enter(g ? g : KL, -1, end); }
	else if (pgup || pgdn) { if (mode == M_ALL) { sel_all = pgdn ? all_nr - 1 : 0; kf_none(); sel_visible(); } }
	else return false;
	return true;
}
