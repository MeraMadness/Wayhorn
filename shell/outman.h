/* The monitors as the compositor reports them through wlr-output-management (the protocol wlr-randr uses), and a way to
 * change them. Display Settings uses it; it keeps its own Wayland connection. */
#pragma once
#include <stdbool.h>

#define OM_MAX_HEADS 8
#define OM_MAX_MODES 96

struct om_mode { int w, h, refresh; bool preferred; void *obj; };   /* refresh in mHz */
struct om_head {
	char name[64], description[160], make[64], model[64];
	int phys_w, phys_h;                                        /* mm */
	bool enabled;
	int cur;                                                   /* index in modes, -1 none */
	int x, y, transform;
	double scale;
	int n_modes;
	struct om_mode modes[OM_MAX_MODES];
	void *obj;
};

/* read the monitors; returns how many (0 when the compositor has no wlr-output-management) */
int om_read(struct om_head *out, int max);
/* ask the compositor to test (test = true) or apply a configuration for these heads; mode = index in modes */
bool om_apply(const struct om_head *heads, int n, bool test);
