/* Wayhorn Media Center: games from emulators (not PC games, not Steam). Online Media > games.
 *
 * Where: the Games folders of Library Setup (by default the usual homes of ROM collections: ~/Games, ~/ROMs,
 * ~/Emulation/roms, ~/ES-DE/ROMs, ~/RetroPie/roms...). What: a file is a game of a system by its extension; the
 * extensions several systems share (.iso .chd .cue/.bin .zip .7z) by the folder it is in (PS2, snes, gamecube...),
 * and an .iso also by what is inside it (SYSTEM.CNF, PSP_GAME, the GameCube / Wii / Xbox marks). A .m3u (several discs)
 * stands for the discs it lists, a .cue for its .bin; a PS3 / PS4 game is a folder (PS3_GAME / sce_sys), named by its
 * PARAM.SFO. Which emulator: the standalone one for the system (in PATH, as a Flatpak, or an AppImage in ~/Apps,
 * ~/Applications, ~/AppImages, ~/.local/bin), else RetroArch with a core for it.
 * Covers: a picture beside the game (same name, or covers / boxart / media folders), the emulators' own covers
 * (PCSX2, DuckStation, RPCS3), ES-DE's and RetroArch's downloaded boxarts, a PS3 game's ICON0; else a drawn box. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "mc.h"
#include "mclib.h"

/* ---------- systems and their emulators ---------- */
enum sys { S_NES, S_SNES, S_N64, S_GB, S_GBC, S_GBA, S_NDS, S_3DS, S_GC, S_WII, S_SWITCH, S_MD, S_SMS, S_GG, S_PCE, S_A26,
           S_PS1, S_PS2, S_PSP, S_PS3, S_PS4, S_DC, S_SAT, S_XBOX, S_ARCADE, N_SYS };
struct emu { const char *bin, *flatpak, *appimage; const char *args[6]; };   /* args: "%f" is the game */
struct system {
	const char *name, *shortname, *folders;     /* folders: names (lower case, '|' separated) that hold its games */
	const char *exts;                           /* its own extensions, '|' separated */
	const char *retro_core, *retro_db;          /* RetroArch: core file prefix; thumbnails folder */
	double rgb[3];                              /* the drawn box's colour */
	struct emu emus[4];
};
#define F "%f"
static const struct system systems[N_SYS] = {
	[S_NES] = { "Nintendo Entertainment System", "NES", "nes|famicom|fds", "nes|fds|unf", "mesen_libretro|nestopia_libretro|fceumm_libretro", "Nintendo - Nintendo Entertainment System", { 0.55, 0.12, 0.12 },
		{ { "mesen", NULL, "mesen", { F } }, { "fceux", NULL, NULL, { F } }, { "nestopia", NULL, NULL, { F } } } },
	[S_SNES] = { "Super Nintendo", "SNES", "snes|sfc|superfamicom|super nintendo", "sfc|smc", "snes9x_libretro|bsnes_libretro", "Nintendo - Super Nintendo Entertainment System", { 0.36, 0.30, 0.62 },
		{ { "snes9x-gtk", "com.snes9x.Snes9x", NULL, { F } }, { "bsnes", NULL, NULL, { F } } } },
	[S_N64] = { "Nintendo 64", "N64", "n64|nintendo 64", "n64|z64|v64", "mupen64plus_next_libretro|parallel_n64_libretro", "Nintendo - Nintendo 64", { 0.10, 0.45, 0.25 },
		{ { "RMG", "com.github.Rosalie241.RMG", "rmg", { F } }, { "simple64-gui", "io.github.simple64.simple64", NULL, { F } }, { "mupen64plus", NULL, NULL, { "--fullscreen", F } } } },
	[S_GB] = { "Game Boy", "GB", "gb|gameboy|game boy", "gb", "gambatte_libretro|mgba_libretro|sameboy_libretro", "Nintendo - Game Boy", { 0.45, 0.50, 0.30 },
		{ { "mgba-qt", "io.mgba.mGBA", "mgba", { "-f", F } }, { "sameboy", NULL, NULL, { F } } } },
	[S_GBC] = { "Game Boy Color", "GBC", "gbc|gameboy color|game boy color", "gbc", "gambatte_libretro|mgba_libretro|sameboy_libretro", "Nintendo - Game Boy Color", { 0.55, 0.25, 0.55 },
		{ { "mgba-qt", "io.mgba.mGBA", "mgba", { "-f", F } }, { "sameboy", NULL, NULL, { F } } } },
	[S_GBA] = { "Game Boy Advance", "GBA", "gba|gameboy advance|game boy advance", "gba", "mgba_libretro|vba_next_libretro", "Nintendo - Game Boy Advance", { 0.30, 0.25, 0.60 },
		{ { "mgba-qt", "io.mgba.mGBA", "mgba", { "-f", F } }, { "visualboyadvance-m", "com.vba_m.visualboyadvance-m", NULL, { F } } } },
	[S_NDS] = { "Nintendo DS", "DS", "nds|ds|nintendo ds", "nds|dsi", "melonds_libretro|desmume_libretro", "Nintendo - Nintendo DS", { 0.35, 0.35, 0.38 },
		{ { "melonDS", "net.kuribo64.melonDS", "melonds", { "-f", F } }, { "desmume", "org.desmume.DeSmuME", NULL, { F } } } },
	[S_3DS] = { "Nintendo 3DS", "3DS", "3ds|n3ds|nintendo 3ds", "3ds|cci|cxi|3dsx", "citra_libretro", "Nintendo - Nintendo 3DS", { 0.70, 0.12, 0.15 },
		{ { "azahar", "org.azahar_emu.Azahar", "azahar", { F } }, { "lime3ds", "io.github.lime3ds.Lime3DS", "lime3ds", { F } }, { "citra-qt", NULL, "citra", { F } } } },
	[S_GC] = { "Nintendo GameCube", "GameCube", "gc|gamecube|ngc|nintendo gamecube", "gcm|gcz", "dolphin_libretro", "Nintendo - GameCube", { 0.33, 0.22, 0.50 },
		{ { "dolphin-emu", "org.DolphinEmu.dolphin-emu", "dolphin", { "-b", "-e", F } } } },
	[S_WII] = { "Nintendo Wii", "Wii", "wii|nintendo wii", "wbfs|wad", "dolphin_libretro", "Nintendo - Wii", { 0.45, 0.55, 0.62 },
		{ { "dolphin-emu", "org.DolphinEmu.dolphin-emu", "dolphin", { "-b", "-e", F } } } },
	[S_SWITCH] = { "Nintendo Switch", "Switch", "switch|nintendo switch", "nsp|xci", NULL, NULL, { 0.80, 0.15, 0.15 },
		{ { "ryujinx", "org.ryujinx.Ryujinx", "ryujinx", { F } }, { "Ryujinx", NULL, NULL, { F } }, { "eden", NULL, "eden", { F } }, { "citron", NULL, "citron", { F } } } },
	[S_MD] = { "Sega Genesis", "Genesis", "genesis|megadrive|mega drive|md", "gen|smd", "genesis_plus_gx_libretro|picodrive_libretro", "Sega - Mega Drive - Genesis", { 0.12, 0.12, 0.14 },
		{ { "blastem", NULL, "blastem", { F } } } },
	[S_SMS] = { "Sega Master System", "Master System", "sms|mastersystem|master system", "sms", "genesis_plus_gx_libretro", "Sega - Master System - Mark III", { 0.15, 0.20, 0.45 }, { { .bin = NULL } } },
	[S_GG] = { "Sega Game Gear", "Game Gear", "gg|gamegear|game gear", "gg", "genesis_plus_gx_libretro", "Sega - Game Gear", { 0.20, 0.20, 0.22 }, { { .bin = NULL } } },
	[S_PCE] = { "PC Engine", "PC Engine", "pce|pcengine|pc engine|turbografx|tg16", "pce", "mednafen_pce_fast_libretro|mednafen_pce_libretro", "NEC - PC Engine - TurboGrafx 16", { 0.55, 0.55, 0.55 },
		{ { "mednafen", NULL, NULL, { F } } } },
	[S_A26] = { "Atari 2600", "Atari 2600", "atari2600|atari 2600|a2600", "a26", "stella_libretro", "Atari - 2600", { 0.45, 0.28, 0.12 },
		{ { "stella", NULL, NULL, { F } } } },
	[S_PS1] = { "PlayStation", "PS1", "ps1|psx|playstation|playstation 1|psone", "m3u|pbp", "swanstation_libretro|mednafen_psx_hw_libretro|mednafen_psx_libretro|pcsx_rearmed_libretro", "Sony - PlayStation", { 0.42, 0.44, 0.48 },
		{ { "duckstation-qt", "org.duckstation.DuckStation", "duckstation", { "-fullscreen", F } }, { "duckstation", NULL, NULL, { "-fullscreen", F } }, { "mednafen", NULL, NULL, { F } } } },
	[S_PS2] = { "PlayStation 2", "PS2", "ps2|playstation 2|playstation2", "zso", "pcsx2_libretro|play_libretro", "Sony - PlayStation 2", { 0.08, 0.12, 0.30 },
		{ { "pcsx2-qt", "net.pcsx2.PCSX2", "pcsx2", { "-fullscreen", "--", F } }, { "pcsx2", NULL, NULL, { "--fullscreen", F } } } },
	[S_PSP] = { "PlayStation Portable", "PSP", "psp|playstation portable", "cso", "ppsspp_libretro", "Sony - PlayStation Portable", { 0.18, 0.18, 0.20 },
		{ { "PPSSPPSDL", "org.ppsspp.PPSSPP", "ppsspp", { "--fullscreen", F } }, { "PPSSPPQt", NULL, NULL, { "--fullscreen", F } }, { "ppsspp", NULL, NULL, { F } } } },
	[S_PS3] = { "PlayStation 3", "PS3", "ps3|playstation 3|playstation3", "", NULL, "Sony - PlayStation 3", { 0.10, 0.10, 0.12 },
		{ { "rpcs3", "net.rpcs3.RPCS3", "rpcs3", { "--no-gui", F } } } },
	[S_PS4] = { "PlayStation 4", "PS4", "ps4|playstation 4|playstation4", "", NULL, NULL, { 0.05, 0.20, 0.45 },
		{ { "shadps4", "net.shadps4.shadPS4", "shadps4", { "-g", F } } } },
	[S_DC] = { "Sega Dreamcast", "Dreamcast", "dc|dreamcast", "cdi|gdi", "flycast_libretro", "Sega - Dreamcast", { 0.85, 0.40, 0.10 },
		{ { "flycast", "org.flycast.Flycast", "flycast", { F } }, { "redream", NULL, "redream", { F } } } },
	[S_SAT] = { "Sega Saturn", "Saturn", "saturn|sega saturn", "", "mednafen_saturn_libretro|yabasanshiro_libretro|kronos_libretro", "Sega - Saturn", { 0.25, 0.25, 0.30 },
		{ { "mednafen", NULL, NULL, { F } } } },
	[S_XBOX] = { "Xbox", "Xbox", "xbox", "xiso", NULL, NULL, { 0.10, 0.45, 0.10 },
		{ { "xemu", "app.xemu.xemu", "xemu", { "-dvd_path", F } } } },
	[S_ARCADE] = { "Arcade", "Arcade", "arcade|mame|fbneo|fba|neogeo", "", "fbneo_libretro|mame_libretro|mame2003_plus_libretro", "MAME", { 0.50, 0.10, 0.45 },
		{ { "mame", "org.mamedev.MAME", NULL, { F } } } },
};

struct game { char *path, *title, *cover, *launch, *script; int sys; time_t mtime; struct mitem *item; };   /* script: your own launcher for it */
static struct game *games; static int n_games;
static volatile int scan_state;                  /* 0 not yet, 1 scanning, 2 done */
static struct game *scanned; static int n_scanned;

/* ---------- small helpers ---------- */
static bool word_in(const char *list, const char *w) {             /* w is one of the '|' separated words */
	size_t n = strlen(w); if (!n) return false;
	for (const char *p = list; *p;) {
		const char *e = strchr(p, '|'); size_t l = e ? (size_t)(e - p) : strlen(p);
		if (l == n && !strncasecmp(p, w, n)) return true;
		if (!e) break; p = e + 1;
	}
	return false;
}
static const char *ext_of(const char *p) { const char *d = strrchr(p, '.'), *s = strrchr(p, '/'); return d && (!s || d > s) ? d + 1 : ""; }
static bool is_file(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }
static bool is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }

/* the system named by a folder on the way to the file (its parents, nearest first) */
static int sys_of_folders(const char *path, const char *root) {
	char buf[2048]; snprintf(buf, sizeof buf, "%s", path); size_t rl = strlen(root);
	for (char *s = strrchr(buf, '/'); s && (size_t)(s - buf) >= rl; s = strrchr(buf, '/')) {
		*s = 0; const char *name = strrchr(buf, '/'); name = name ? name + 1 : buf;
		if ((size_t)(name - buf) < rl) break;
		char low[256]; snprintf(low, sizeof low, "%s", name); for (char *c = low; *c; c++) *c = (char)tolower((unsigned char)*c);
		for (int i = 0; i < N_SYS; i++) if (word_in(systems[i].folders, low)) return i;
		/* "Sony - PlayStation 2", "PS2 Games", "[PS2]": any word of the folder's name */
		char tmp[256]; snprintf(tmp, sizeof tmp, "%s", low); char *sv = NULL;
		for (char *t = strtok_r(tmp, " -_[]()", &sv); t; t = strtok_r(NULL, " -_[]()", &sv))
			for (int i = 0; i < N_SYS; i++) if (strlen(t) >= 2 && word_in(systems[i].folders, t) && strcmp(t, "ds") && strcmp(t, "dc") && strcmp(t, "md") && strcmp(t, "gc") && strcmp(t, "gg")) return i;
	}
	return -1;
}

/* inside an ISO image: GameCube / Wii marks, an Xbox image, and on ISO 9660 the root's SYSTEM.CNF (PS1 / PS2) or
 * PSP_GAME / UMD_DATA.BIN (PSP) */
static int sys_of_iso(const char *path) {
	int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return -1;
	unsigned char h[0x20]; int r = -1;
	if (pread(fd, h, sizeof h, 0) == (ssize_t)sizeof h) {
		if (h[0x1c] == 0xc2 && h[0x1d] == 0x33 && h[0x1e] == 0x9f && h[0x1f] == 0x3d) r = S_GC;
		else if (h[0x18] == 0x5d && h[0x19] == 0x1c && h[0x1a] == 0x9e && h[0x1b] == 0xa3) r = S_WII;
	}
	char xb[20];
	if (r < 0 && pread(fd, xb, 20, 0x10000) == 20 && !memcmp(xb, "MICROSOFT*XBOX*MEDIA", 20)) r = S_XBOX;
	unsigned char pvd[2048];
	if (r < 0 && pread(fd, pvd, sizeof pvd, 16 * 2048) == (ssize_t)sizeof pvd && !memcmp(pvd + 1, "CD001", 5)) {
		uint32_t lba = pvd[156 + 2] | pvd[156 + 3] << 8 | pvd[156 + 4] << 16 | (uint32_t)pvd[156 + 5] << 24;
		uint32_t len = pvd[156 + 10] | pvd[156 + 11] << 8 | pvd[156 + 12] << 16 | (uint32_t)pvd[156 + 13] << 24;
		if (len > 65536) len = 65536;
		unsigned char *dir = malloc(len ? len : 1);
		if (dir && pread(fd, dir, len, (off_t)lba * 2048) == (ssize_t)len) {
			for (uint32_t o = 0; o < len && r < 0;) {
				unsigned rl = dir[o]; if (!rl) { o = (o / 2048 + 1) * 2048; continue; }
				unsigned nl = dir[o + 32]; const char *nm = (const char *)dir + o + 33;
				if (nl >= 8 && !strncasecmp(nm, "PSP_GAME", 8)) r = S_PSP;
				else if (nl >= 12 && !strncasecmp(nm, "UMD_DATA.BIN", 12)) r = S_PSP;
				else if (nl >= 10 && !strncasecmp(nm, "SYSTEM.CNF", 10)) {
					uint32_t fl = dir[o + 2] | dir[o + 3] << 8 | dir[o + 4] << 16 | (uint32_t)dir[o + 5] << 24;
					char cnf[512] = ""; ssize_t k = pread(fd, cnf, sizeof cnf - 1, (off_t)fl * 2048); if (k > 0) cnf[k] = 0;
					r = strstr(cnf, "BOOT2") ? S_PS2 : S_PS1;
				}
				o += rl;
			}
		}
		free(dir);
	}
	close(fd); return r;
}

/* a PARAM.SFO's value (TITLE, TITLE_ID) (PS3 / PS4 / PSP) */
static char *sfo_get(const char *file, const char *key) {
	FILE *f = fopen(file, "rb"); if (!f) return NULL;
	unsigned char b[65536]; size_t n = fread(b, 1, sizeof b, f); fclose(f);
	if (n < 20 || memcmp(b, "\0PSF", 4)) return NULL;
	uint32_t kt = b[8] | b[9] << 8 | b[10] << 16 | (uint32_t)b[11] << 24, dt = b[12] | b[13] << 8 | b[14] << 16 | (uint32_t)b[15] << 24, ne = b[16] | b[17] << 8;
	for (uint32_t i = 0; i < ne && 20 + i * 16 + 16 <= n; i++) {
		unsigned char *e = b + 20 + i * 16; uint32_t ko = e[0] | e[1] << 8, dl = e[4] | e[5] << 8 | e[6] << 16 | (uint32_t)e[7] << 24, doff = e[12] | e[13] << 8 | e[14] << 16 | (uint32_t)e[15] << 24;
		if (kt + ko < n && !strcmp((char *)b + kt + ko, key) && dt + doff + dl <= n) {
			char t[256]; snprintf(t, sizeof t, "%.*s", (int)(dl < 255 ? dl : 255), (char *)b + dt + doff);
			for (char *c = t; *c; c++) if (*c == '\n') *c = ' ';
			return strdup(t);
		}
	}
	return NULL;
}

/* "Lunar 2 - Eternal Blue Complete (USA) (Disc 1)" -> "Lunar 2 - Eternal Blue Complete": no (...) [...] tags */
static char *clean_title(const char *name) {
	char *t = malloc(strlen(name) + 1); size_t j = 0; int depth = 0;
	for (const char *c = name; *c; c++) {
		if (*c == '(' || *c == '[') depth++;
		else if ((*c == ')' || *c == ']') && depth) depth--;
		else if (!depth) t[j++] = *c == '_' ? ' ' : *c;
	}
	t[j] = 0; while (j && t[j - 1] == ' ') t[--j] = 0;
	char *s = t; while (*s == ' ') s++;
	if (!*s) { free(t); return strdup(name); }
	char *r = strdup(s); free(t); return r;
}
static char *base_noext(const char *path) {
	const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
	const char *d = strrchr(b, '.'); return d ? g_strndup(b, (gsize)(d - b)) : g_strdup(b);
}

/* ---------- covers ---------- */
static bool try_pic(char *out, size_t n, const char *dir, const char *name) {
	static const char *ex[] = { "png", "jpg", "jpeg", "webp", "PNG", "JPG" };
	for (unsigned i = 0; i < sizeof ex / sizeof *ex; i++) { snprintf(out, n, "%s/%s.%s", dir, name, ex[i]); if (is_file(out)) return true; }
	return false;
}
/* where your own chosen covers go (data) and the downloaded ones (cache): by the game's path */
static void key_of(const char *path, char *out, size_t n) { char *h = g_compute_checksum_for_string(G_CHECKSUM_MD5, path, -1); snprintf(out, n, "%s", h); g_free(h); }
static void covers_dir(bool custom, char *out, size_t n) {
	const char *x = getenv(custom ? "XDG_DATA_HOME" : "XDG_CACHE_HOME"), *h = getenv("HOME");
	if (x && *x) snprintf(out, n, "%s/wayhorn/mediacenter/%s", x, custom ? "covers" : "covers");
	else snprintf(out, n, "%s/%s/wayhorn/mediacenter/covers", h ? h : "", custom ? ".local/share" : ".cache");
	g_mkdir_with_parents(out, 0755);
}
static char *custom_cover(const char *path) {
	char d[1100], k[64], out[1300]; covers_dir(true, d, sizeof d); key_of(path, k, sizeof k);
	return try_pic(out, sizeof out, d, k) ? strdup(out) : NULL;
}
static bool is_png(const char *p) { char b[4] = ""; int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return false; bool ok = read(fd, b, 4) == 4 && !memcmp(b, "\211PNG", 4); close(fd); return ok; }
static char *cached_cover(const char *path) {
	char d[1100], k[64], out[1300]; covers_dir(false, d, sizeof d); key_of(path, k, sizeof k);
	snprintf(out, sizeof out, "%s/%s.png", d, k); return is_png(out) ? strdup(out) : NULL;
}
static char *find_cover(const struct game *g, const char *base, const char *title) {
	char out[2300], dir[2048]; const char *h = getenv("HOME"); if (!h) h = "";
	{ char *c = custom_cover(g->path); if (c) return c; }        /* yours first */
	snprintf(dir, sizeof dir, "%s", g->path); char *sl = strrchr(dir, '/'); if (sl) *sl = 0;
	const char *names[2] = { base, title };
	for (int k = 0; k < 2; k++) {
		if (try_pic(out, sizeof out, dir, names[k])) return strdup(out);
		static const char *sub[] = { "covers", "Covers", "boxart", "boxarts", "media/covers", "media/box2dfront", "images", "Named_Boxarts" };
		for (unsigned i = 0; i < sizeof sub / sizeof *sub; i++) { char d2[2100]; snprintf(d2, sizeof d2, "%s/%s", dir, sub[i]); if (try_pic(out, sizeof out, d2, names[k])) return strdup(out); }
		char d3[2100];
		if (g->sys == S_PS2) { snprintf(d3, sizeof d3, "%s/.config/PCSX2/covers", h); if (try_pic(out, sizeof out, d3, names[k])) return strdup(out); }
		if (g->sys == S_PS1) { snprintf(d3, sizeof d3, "%s/.local/share/duckstation/covers", h); if (try_pic(out, sizeof out, d3, names[k])) return strdup(out); }
		if (g->sys == S_PS3) { snprintf(d3, sizeof d3, "%s/.config/rpcs3/covers", h); if (try_pic(out, sizeof out, d3, names[k])) return strdup(out); }
		const char *sn = systems[g->sys].folders; char first[64]; snprintf(first, sizeof first, "%.*s", (int)strcspn(sn, "|"), sn);
		snprintf(d3, sizeof d3, "%s/ES-DE/downloaded_media/%s/covers", h, first); if (try_pic(out, sizeof out, d3, names[k])) return strdup(out);
		if (systems[g->sys].retro_db) {
			snprintf(d3, sizeof d3, "%s/.config/retroarch/thumbnails/%s/Named_Boxarts", h, systems[g->sys].retro_db); if (try_pic(out, sizeof out, d3, names[k])) return strdup(out);
		}
	}
	{ char *c = cached_cover(g->path); if (c) return c; }        /* downloaded earlier */
	if (g->sys == S_PS3 || g->sys == S_PS4) {                       /* a folder game: its own picture */
		static const char *own[] = { "PS3_GAME/ICON0.PNG", "sce_sys/icon0.png", "ICON0.PNG" };
		for (int i = 0; i < 3; i++) { snprintf(out, sizeof out, "%s/%s", g->path, own[i]); if (is_file(out)) return strdup(out); }
	}
	return NULL;
}
static bool cover_is_icon(const char *c) { return c && (strstr(c, "/PS3_GAME/ICON0.PNG") || strstr(c, "/sce_sys/icon0.png")); }

/* a Mega Drive / Genesis ROM says SEGA at 0x100 (a .md file is otherwise Markdown) */
static bool genesis_header(const char *path) {
	int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return false;
	char b[4]; bool ok = pread(fd, b, 4, 0x100) == 4 && !memcmp(b, "SEGA", 4); close(fd); return ok;
}
/* a .m3u of discs (not of songs): it lists .cue / .chd / .iso ... files */
static bool m3u_of_discs(const char *path) {
	FILE *f = fopen(path, "r"); if (!f) return false;
	char line[1024]; bool ok = false;
	while (!ok && fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (*line && *line != '#') ok = word_in("cue|chd|iso|bin|img|ccd|pbp|cdi|gdi|mds|toc", ext_of(line)); }
	fclose(f); return ok;
}

/* your own launcher: an executable script beside the game (or in its folder) named as the game, or naming its serial
 * (BLUS31197, from the name's [...] or the PARAM.SFO) - e.g. one that sets vkBasalt / ReShade up and starts RPCS3 */
static bool serial_like(const char *t) {                    /* four letters and five digits: BLUS31197, SLUS20986 */
	for (int i = 0; i < 4; i++) if (!isupper((unsigned char)t[i])) return false;
	for (int i = 4; i < 9; i++) if (!isdigit((unsigned char)t[i])) return false;
	return true;
}
static void serial_of(const struct game *g, char *out, size_t n) {
	out[0] = 0;
	char sfo[2200]; snprintf(sfo, sizeof sfo, "%s/PS3_GAME/PARAM.SFO", g->path);
	if (g->sys == S_PS3) { char *id = sfo_get(sfo, "TITLE_ID"); if (id) { snprintf(out, n, "%s", id); free(id); return; } }
	const char *b = strrchr(g->path, '/'); b = b ? b + 1 : g->path;
	char clean[512]; size_t j = 0; for (const char *c = b; *c && j < sizeof clean - 1; c++) if (*c != '-' && *c != '_' && *c != '.') clean[j++] = *c; clean[j] = 0;
	for (size_t i = 0; i + 9 <= j; i++) if (serial_like(clean + i)) { snprintf(out, n, "%.9s", clean + i); return; }
}
static bool script_names(const char *file, const char *serial) {
	if (!serial[0]) return false;
	FILE *f = fopen(file, "r"); if (!f) return false;
	char buf[16384]; size_t k = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[k] = 0;
	char alt[16]; snprintf(alt, sizeof alt, "%.4s-%s", serial, serial + 4);
	return strstr(buf, serial) || strstr(buf, alt);
}
static char *find_launcher(const struct game *g) {
	char serial[32]; serial_of(g, serial, sizeof serial);
	char *base = base_noext(g->path); char dirs[2][2048]; int nd = 0;
	snprintf(dirs[nd++], 2048, "%s", g->path); { char *s = strrchr(dirs[0], '/'); if (s) *s = 0; }   /* the folder it is in */
	if (is_dir(g->path)) snprintf(dirs[nd++], 2048, "%s", g->path);                                  /* a folder game: inside it too */
	char *found = NULL;
	for (int d = 0; d < nd && !found; d++) {
		DIR *dd = opendir(dirs[d]); if (!dd) continue; struct dirent *e;
		while ((e = readdir(dd)) && !found) {
			const char *x = ext_of(e->d_name); if (strcasecmp(x, "sh")) continue;
			char p[2400]; snprintf(p, sizeof p, "%s/%s", dirs[d], e->d_name); if (access(p, X_OK) != 0) continue;
			char *sb = base_noext(p); bool same = !strcmp(sb, base); g_free(sb);
			if (same || script_names(p, serial)) found = strdup(p);
		}
		closedir(dd);
	}
	g_free(base); return found;
}

/* ---------- the scan (a thread) ---------- */
struct scanctx { struct game *v; int n, cap; GHashTable *hidden, *seen; const char *root; };   /* seen: the folders visited (dev:inode) */
static void add_game(struct scanctx *c, const char *path, int sys, const char *title_in) {
	if (c->n == c->cap) { c->cap = c->cap ? c->cap * 2 : 64; c->v = realloc(c->v, (size_t)c->cap * sizeof *c->v); }
	struct game *g = &c->v[c->n++]; memset(g, 0, sizeof *g);
	g->path = strdup(path); g->sys = sys;
	struct stat st; if (stat(path, &st) == 0) g->mtime = st.st_mtime;
	char *base = base_noext(path);
	g->title = title_in ? strdup(title_in) : clean_title(base);
	g->cover = find_cover(g, base, g->title);
	if (sys == S_PS3) { char e[2100]; snprintf(e, sizeof e, "%s/PS3_GAME/USRDIR/EBOOT.BIN", path); g->launch = strdup(is_file(e) ? e : path); }
	else if (sys == S_PS4) { char e[2100]; snprintf(e, sizeof e, "%s/eboot.bin", path); g->launch = strdup(is_file(e) ? e : path); }
	else g->launch = strdup(path);
	g->script = find_launcher(g);
	g_free(base);
}
/* the discs a .m3u lists and the .bin files a .cue names: not games by themselves */
static void hide_listed(struct scanctx *c, const char *file, bool cue) {
	FILE *f = fopen(file, "r"); if (!f) return;
	char dir[2048]; snprintf(dir, sizeof dir, "%s", file); char *s = strrchr(dir, '/'); if (s) *s = 0;
	char line[1024];
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0; char *name = line;
		if (cue) { char *q = strchr(line, '"'); if (strncasecmp(line, "FILE", 4) || !q) continue; name = q + 1; char *q2 = strchr(name, '"'); if (q2) *q2 = 0; }
		if (!*name || *name == '#') continue;
		char full[3100]; snprintf(full, sizeof full, "%s/%s", dir, name);
		g_hash_table_add(c->hidden, g_strdup(full));
	}
	fclose(f);
}
static void scan(struct scanctx *c, const char *dir, int depth) {
	if (depth > 5) return;
	struct stat ds; if (stat(dir, &ds) != 0) return;
	char key[64]; snprintf(key, sizeof key, "%lu:%lu", (unsigned long)ds.st_dev, (unsigned long)ds.st_ino);
	if (g_hash_table_contains(c->seen, key)) return;            /* a folder reached twice (a link back): once */
	g_hash_table_add(c->seen, g_strdup(key));
	DIR *d = opendir(dir); if (!d) return;
	struct dirent *e; char **names = NULL; int nn = 0, cap = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (nn == cap) { cap = cap ? cap * 2 : 64; names = realloc(names, (size_t)cap * sizeof *names); }
		names[nn++] = strdup(e->d_name);
	}
	closedir(d);
	/* first the lists (.m3u, .cue), so what they name is known before the files */
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < nn; i++) {
			char p[2048]; snprintf(p, sizeof p, "%s/%s", dir, names[i]);
			const char *x = ext_of(names[i]);
			if (pass == 0) { if (!strcasecmp(x, "m3u")) hide_listed(c, p, false); else if (!strcasecmp(x, "cue")) hide_listed(c, p, true); continue; }
			struct stat st, lst; if (stat(p, &st) != 0 || lstat(p, &lst) != 0) continue;
			if (S_ISDIR(st.st_mode)) {
				if (S_ISLNK(lst.st_mode)) continue;                  /* links to folders are not followed (Wine's dosdevices lead back to the home) */
				static const char *skip = "wine-prefixes|dosdevices|drive_c|steamapps|heroic|lutris|prefix|pfx|windows|system32|bios|saves|states|savestates|screenshots|cheats|shaders|covers|boxart|boxarts|media|images|manuals|snap|PS3_GAME|USRDIR|sce_sys";
				char ps3[2100], ps4[2100]; snprintf(ps3, sizeof ps3, "%s/PS3_GAME/PARAM.SFO", p); snprintf(ps4, sizeof ps4, "%s/sce_sys/param.sfo", p);
				if (is_file(ps3)) { char *t = sfo_get(ps3, "TITLE"); add_game(c, p, S_PS3, t); free(t); continue; }
				if (is_file(ps4)) { char *t = sfo_get(ps4, "TITLE"); add_game(c, p, S_PS4, t); free(t); continue; }
				if (word_in(skip, names[i])) continue;
				scan(c, p, depth + 1); continue;
			}
			if (!S_ISREG(st.st_mode) || g_hash_table_contains(c->hidden, p)) continue;
			int sys = -1;
			for (int k = 0; k < N_SYS && sys < 0; k++) if (*systems[k].exts && word_in(systems[k].exts, x)) sys = k;
			bool shared = word_in("iso|chd|cue|bin|img|zip|7z|rvz|wia|ciso|m3u|pbp|elf|md|wad", x);
			if (sys < 0 && shared) {
				if (!strcasecmp(x, "elf") || !strcasecmp(x, "wad")) continue;
				int f = sys_of_folders(p, c->root);
				if (!strcasecmp(x, "md")) { if (f == S_MD || genesis_header(p)) add_game(c, p, S_MD, NULL); continue; }
				if (!strcasecmp(x, "m3u") && !m3u_of_discs(p)) continue;
				if (!strcasecmp(x, "bin") || !strcasecmp(x, "img")) {
					char cue[2100]; snprintf(cue, sizeof cue, "%.*s.cue", (int)(strlen(p) - strlen(x) - 1), p); if (is_file(cue)) continue;   /* its .cue stands for it */
					/* a .bin alone is a cartridge's ROM; a disc's .bin without its .cue is no game */
					if (f == S_MD || f == S_A26 || f == S_SMS || f == S_GG || f == S_PCE || f == S_NES || f == S_SNES || f == S_GBA) { add_game(c, p, f, NULL); }
					continue;
				}
				if (!strcasecmp(x, "iso")) { int in = sys_of_iso(p); sys = in >= 0 ? in : f; }
				else if (!strcasecmp(x, "rvz") || !strcasecmp(x, "wia") || !strcasecmp(x, "ciso")) sys = f == S_WII ? S_WII : S_GC;
				else if (!strcasecmp(x, "zip") || !strcasecmp(x, "7z")) sys = f;   /* only where the folder says (arcade, a console's roms) */
				else sys = f >= 0 ? f : (!strcasecmp(x, "cue") || !strcasecmp(x, "m3u") || !strcasecmp(x, "pbp")) ? S_PS1 : -1;
				if ((sys == S_PS3 || sys == S_PS4) && strcasecmp(x, "iso")) sys = -1;   /* a PS3 game is a folder (or an .iso) */
			}
			if (sys < 0) continue;
			add_game(c, p, sys, NULL);
		}
	for (int i = 0; i < nn; i++) free(names[i]);
	free(names);
}
static int game_cmp(const void *a, const void *b) { return g_utf8_collate(((const struct game *)a)->title, ((const struct game *)b)->title); }
static void *scan_thread(void *a) {
	(void)a;
	struct scanctx c = { 0 }; c.hidden = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); c.seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char roots[16][1024]; int n = lib_roots(ROOT_GAMES, roots, 16);
	for (int i = 0; i < n; i++) { c.root = roots[i]; scan(&c, roots[i], 0); }
	/* a disc a .m3u lists, found before the list was read (another folder): out */
	int k = 0; for (int i = 0; i < c.n; i++) { if (g_hash_table_contains(c.hidden, c.v[i].path)) { free(c.v[i].path); free(c.v[i].title); free(c.v[i].cover); free(c.v[i].launch); free(c.v[i].script); } else c.v[k++] = c.v[i]; }
	c.n = k;
	qsort(c.v, (size_t)c.n, sizeof *c.v, game_cmp);
	if (getenv("WAYHORN_MC_GAMES_DEBUG")) for (int i = 0; i < c.n; i++) fprintf(stderr, "game %s | %s | %s | %s\n", systems[c.v[i].sys].shortname, c.v[i].title, c.v[i].path, c.v[i].script ? c.v[i].script : "-");   /* tests */
	g_hash_table_destroy(c.hidden); g_hash_table_destroy(c.seen);
	scanned = c.v; n_scanned = c.n; __atomic_store_n(&scan_state, 2, __ATOMIC_RELEASE);
	return NULL;
}

/* ---------- emulators: which one, and how it is started ---------- */
static bool in_path(const char *bin, char *out, size_t n) {
	const char *p = getenv("PATH"); if (!p || !bin) return false;
	char *cp = strdup(p); bool ok = false;
	for (char *s = strtok(cp, ":"); s && !ok; s = strtok(NULL, ":")) { snprintf(out, n, "%s/%s", s, bin); ok = access(out, X_OK) == 0; }
	free(cp); return ok;
}
static bool has_flatpak(const char *id) {
	if (!id) return false;
	char p[1100]; const char *h = getenv("HOME");
	snprintf(p, sizeof p, "/var/lib/flatpak/app/%s", id); if (is_dir(p)) return true;
	snprintf(p, sizeof p, "%s/.local/share/flatpak/app/%s", h ? h : "", id); return is_dir(p);
}
static bool find_appimage(const char *word, char *out, size_t n) {
	if (!word) return false;
	const char *h = getenv("HOME"); static const char *dirs[] = { "Apps", "Applications", "AppImages", ".local/bin", "bin", "Emulation/tools", "Downloads" };
	for (unsigned i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		char d[1100]; snprintf(d, sizeof d, "%s/%s", h ? h : "", dirs[i]);
		DIR *dd = opendir(d); if (!dd) continue; struct dirent *e; bool ok = false;
		while ((e = readdir(dd)) && !ok) {
			if (!strcasestr(e->d_name, word) || !strcasestr(e->d_name, ".appimage")) continue;
			snprintf(out, n, "%s/%s", d, e->d_name); ok = access(out, X_OK) == 0;   /* one that is not executable is left alone */
		}
		closedir(dd); if (ok) return true;
	}
	return false;
}
static bool find_core(const char *cores, char *out, size_t n) {
	if (!cores) return false;
	const char *h = getenv("HOME"); char d[6][1100];
	snprintf(d[0], sizeof d[0], "%s/.config/retroarch/cores", h ? h : ""); snprintf(d[1], sizeof d[1], "/usr/lib64/libretro"); snprintf(d[2], sizeof d[2], "/usr/lib/libretro");
	snprintf(d[3], sizeof d[3], "%s/.var/app/org.libretro.RetroArch/config/retroarch/cores", h ? h : ""); snprintf(d[4], sizeof d[4], "/usr/lib/x86_64-linux-gnu/libretro"); snprintf(d[5], sizeof d[5], "/usr/local/lib/libretro");
	char *cp = strdup(cores); bool ok = false;
	for (char *c = strtok(cp, "|"); c && !ok; c = strtok(NULL, "|"))
		for (int i = 0; i < 6 && !ok; i++) { snprintf(out, n, "%s/%s.so", d[i], c); ok = is_file(out); }
	free(cp); return ok;
}
/* the command for a game, as argv (strings owned by the caller: free each and the array); NULL: none installed */
static char **emu_command(const struct game *g, char *name, size_t nn) {
	const struct system *s = &systems[g->sys]; char exe[1100];
	char **av = calloc(16, sizeof *av); int k = 0;
	for (int i = 0; i < 4 && s->emus[i].bin; i++) {
		const struct emu *e = &s->emus[i]; bool fp = false;
		if (in_path(e->bin, exe, sizeof exe)) {}
		else if (find_appimage(e->appimage, exe, sizeof exe)) {}
		else if (has_flatpak(e->flatpak)) fp = true;
		else continue;
		if (fp) { av[k++] = strdup("flatpak"); av[k++] = strdup("run"); av[k++] = strdup(e->flatpak); snprintf(name, nn, "%s (Flatpak)", e->bin); }
		else { av[k++] = strdup(exe); const char *b = strrchr(exe, '/'); snprintf(name, nn, "%s", b ? b + 1 : exe); }
		for (int a = 0; a < 6 && e->args[a]; a++) av[k++] = strdup(!strcmp(e->args[a], "%f") ? g->launch : e->args[a]);
		return av;
	}
	char core[1100];
	if (find_core(s->retro_core, core, sizeof core)) {
		bool fp = !in_path("retroarch", exe, sizeof exe) && !find_appimage("retroarch", exe, sizeof exe);
		if (fp && !has_flatpak("org.libretro.RetroArch")) { free(av); return NULL; }
		if (fp) { av[k++] = strdup("flatpak"); av[k++] = strdup("run"); av[k++] = strdup("org.libretro.RetroArch"); }
		else av[k++] = strdup(exe);
		av[k++] = strdup("-f"); av[k++] = strdup("-L"); av[k++] = strdup(core); av[k++] = strdup(g->launch);
		const char *b = strrchr(core, '/'); snprintf(name, nn, "RetroArch (%s)", b ? b + 1 : core);
		return av;
	}
	free(av); return NULL;
}
static void free_argv(char **av) { if (!av) return; for (int i = 0; av[i]; i++) free(av[i]); free(av); }

/* ---------- recently played ---------- */
static void recent_add(const char *path) {
	const char *old = cfg_get("games_recent", ""); GString *s = g_string_new(path);
	char *cp = strdup(old); int n = 1;
	for (char *t = strtok(cp, "\x1e"); t && n < 24; t = strtok(NULL, "\x1e")) if (strcmp(t, path)) { g_string_append_c(s, '\x1e'); g_string_append(s, t); n++; }
	free(cp); cfg_set("games_recent", s->str); cfg_save(); g_string_free(s, TRUE);
}

/* ---------- playing ---------- */
static void play_game(struct game *g) {
	char name[200]; char **av = NULL;
	if (g->script && access(g->script, X_OK) == 0) { av = calloc(2, sizeof *av); av[0] = strdup(g->script); }   /* your own launcher */
	else av = emu_command(g, name, sizeof name);
	if (!av) {
		char m[600]; snprintf(m, sizeof m, "No emulator for %s was found. Install one (as a program, a Flatpak or an AppImage in ~/Apps), or RetroArch with a core for it, then try again.", systems[g->sys].name);
		dialog_show("GAMES", m, "OK", NULL, NULL, NULL); return;
	}
	if (play_active()) transport(T_STOP);                     /* the music or a video would play over the game */
	sound("select_a"); recent_add(g->path);
	pid_t pid = fork();
	if (pid == 0) {
		setsid(); pid_t p2 = fork(); if (p2 != 0) _exit(0);
		int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
		char dir[2048]; snprintf(dir, sizeof dir, "%s", g->path); char *s = strrchr(dir, '/'); if (s) { *s = 0; if (chdir(dir) != 0) {} }
		execvp(av[0], av); _exit(127);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
	free_argv(av);
}

/* ---------- the pages ---------- */
struct gview { int sys; struct page *p; };                   /* sys -1: the library (pivots), else one system's games */
static cairo_surface_t *drawn_box(const struct game *g) {     /* a box for a game with no cover: its system's colour, names */
	int w = 224, h = 316; const struct system *s = &systems[g->sys];
	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_t *c = cairo_create(sf);
	cairo_pattern_t *gr = cairo_pattern_create_linear(0, 0, 0, h);
	cairo_pattern_add_color_stop_rgb(gr, 0, s->rgb[0] * 1.35 + 0.05, s->rgb[1] * 1.35 + 0.05, s->rgb[2] * 1.35 + 0.05); cairo_pattern_add_color_stop_rgb(gr, 1, s->rgb[0] * 0.55, s->rgb[1] * 0.55, s->rgb[2] * 0.55);
	cairo_set_source(c, gr); cairo_paint(c); cairo_pattern_destroy(gr);
	cairo_set_source_rgba(c, 1, 1, 1, 0.12); cairo_rectangle(c, 0, 0, w, 44); cairo_fill(c);
	static const double wt[3] = { 1, 1, 1 };
	draw_text_w(c, F_SEMI, 15, s->shortname, 14, 10, w - 28, 0, wt, 0.95);
	draw_text_box(c, F_SEMI, 20, g->title, 14, 70, w - 28, 6, wt, 1);
	cairo_destroy(c); return sf;
}
static void prepare_items(void) {
	for (int i = 0; i < n_games; i++) {
		struct game *g = &games[i]; if (g->item) continue;
		struct mitem *it = calloc(1, sizeof *it); it->kind = MK_REMOTE; it->path = strdup(g->path); it->name = strdup(g->title);
		if (g->cover) it->thumb_url = strdup(g->cover);
		else { it->thumb = drawn_box(g); it->thumb_state = 2; }
		g->item = it;
	}
}
static int count_sys(int s) { int n = 0; for (int i = 0; i < n_games; i++) if (games[i].sys == s) n++; return n; }
struct gpage { int sys; struct game **v; int n; double opened; };
static void gpage_free(void *u) { struct gpage *gp = u; free(gp->v); free(gp); }
static void fill(struct page *p, struct gpage *gp, int piv) {
	prepare_items(); free(gp->v); gp->v = NULL; gp->n = 0;
	struct rentry *re = calloc((size_t)n_games + N_SYS + 1, sizeof *re); int n = 0;
	char subs[N_SYS][64];
	if (gp->sys < 0 && piv == 1) {                          /* systems: one entry each, the first game's cover */
		gp->n = 0; gp->v = calloc(N_SYS, sizeof *gp->v);
		for (int s = 0; s < N_SYS; s++) {
			int c = count_sys(s); if (!c) continue;
			struct game *first = NULL; for (int i = 0; i < n_games && !first; i++) if (games[i].sys == s) first = &games[i];
			snprintf(subs[s], sizeof subs[s], "%d game%s", c, c == 1 ? "" : "s");
			re[n] = (struct rentry){ systems[s].name, subs[s], NULL, first->item }; gp->v[n] = (struct game *)(intptr_t)(s + 1); n++;
		}
		rpage_set(p, re, n, RM_POSTER2, "No games were found. Put them in a Games folder of Library Setup."); free(re); gp->n = n; return;
	}
	gp->v = calloc((size_t)n_games + 1, sizeof *gp->v);
	if (gp->sys < 0 && piv == 2) {                          /* recently played, newest first */
		char *cp = strdup(cfg_get("games_recent", ""));
		for (char *t = strtok(cp, "\x1e"); t; t = strtok(NULL, "\x1e"))
			for (int i = 0; i < n_games; i++) if (!strcmp(games[i].path, t)) { gp->v[gp->n++] = &games[i]; break; }
		free(cp);
	} else for (int i = 0; i < n_games; i++) if (gp->sys < 0 || games[i].sys == gp->sys) gp->v[gp->n++] = &games[i];
	static char sub2[4096][120]; int ns = 0;
	for (int i = 0; i < gp->n; i++) {
		const char *s2 = NULL;
		if (gp->v[i]->script && ns < 4096) { const char *b = strrchr(gp->v[i]->script, '/'); snprintf(sub2[ns], sizeof sub2[ns], "starts with %s", b ? b + 1 : gp->v[i]->script); s2 = sub2[ns++]; }
		re[n++] = (struct rentry){ gp->v[i]->title, systems[gp->v[i]->sys].name, s2, gp->v[i]->item };
	}
	rpage_set(p, re, n, RM_POSTER2, gp->sys < 0 && piv == 2 ? "No game has been played from here yet." : scan_state == 2 ? "No games were found. Put them in a Games folder of Library Setup (Settings > Library Setup > Games)." : "Looking for games...");
	free(re);
}
static void sys_open(int s);
static const char *const game_ctx[];
static void g_context(struct page *p, int index, int which, void *u);
static void g_open(struct page *p, int index, void *u) {
	(void)p; struct gpage *gp = u; if (index < 0 || index >= gp->n) return;
	if (now_s() - gp->opened < 0.5) return;                    /* the Enter that opened the page, arriving late: not a choice */
	if (gp->sys < 0 && rpage_pivot(p) == 1) { sys_open((int)(intptr_t)gp->v[index] - 1); return; }
	play_game(gp->v[index]);
}
static void g_pivot(struct page *p, int piv, void *u) { fill(p, u, piv); }
static struct page *lib_page; static struct gpage *lib_gp;
static void sys_open(int s) {
	sound("select_a");
	struct gpage *gp = calloc(1, sizeof *gp); gp->sys = s; gp->opened = now_s();
	char t[96]; snprintf(t, sizeof t, "%s", systems[s].name); for (char *c = t; *c; c++) *c = (char)tolower((unsigned char)*c);
	struct page *p = rpage_new(t, NULL, 0, NULL, g_open, NULL, NULL, gp); rpage_on_free(p, gpage_free);
	rpage_context(p, game_ctx, 3, g_context);
	fill(p, gp, 0); page_push(p);
}
static void lib_freed(void *u) { gpage_free(u); lib_page = NULL; lib_gp = NULL; }
static void start_scan(void) {
	if (scan_state == 1) return;
	scan_state = 1; pthread_t t; pthread_create(&t, NULL, scan_thread, NULL); pthread_detach(t);
}
void open_games(void) {
	static const char *const pv[] = { "all games", "systems", "recently played" };
	struct gpage *gp = calloc(1, sizeof *gp); gp->sys = -1; gp->opened = now_s();
	struct page *p = rpage_new("game library", pv, 3, NULL, g_open, g_pivot, NULL, gp); rpage_on_free(p, lib_freed);
	rpage_context(p, game_ctx, 3, g_context);
	lib_page = p; lib_gp = gp; fill(p, gp, 0); page_push(p);
	start_scan();                                             /* every visit: new games show when it is done */
}
/* main loop: the scan's result to the page. The games found again keep their items (and loaded covers). */
void games_tick(void) {
	extern void games_poll(void); games_poll();
	if (__atomic_load_n(&scan_state, __ATOMIC_ACQUIRE) != 2 || !scanned) return;
	GHashTable *old = g_hash_table_new(g_str_hash, g_str_equal);
	for (int i = 0; i < n_games; i++) g_hash_table_insert(old, games[i].path, &games[i]);
	for (int i = 0; i < n_scanned; i++) { struct game *o = g_hash_table_lookup(old, scanned[i].path); if (o && o->item) { scanned[i].item = o->item; o->item = NULL; } }
	g_hash_table_destroy(old);
	/* the items of games gone are kept: a thumbnail job may still be on its way to them */
	for (int i = 0; i < n_games; i++) { free(games[i].path); free(games[i].title); free(games[i].cover); free(games[i].launch); free(games[i].script); }
	free(games);
	games = scanned; n_games = n_scanned; scanned = NULL;
	if (lib_page && page_alive(lib_page) && lib_gp) fill(lib_page, lib_gp, rpage_pivot(lib_page));
	extern void games_after_scan(void); games_after_scan();
}

/* ---------- covers from libretro-thumbnails (no key): the list of a system's boxarts (GitHub's tree, kept a week),
 * matched here by name - the file's own name, its first disc, else the same title (the same region first) - and only
 * the one found downloaded, into the cache. Games with none are asked again after a week (a ".none" mark). ---------- */
struct dljob { char *path, *file; struct dljob *next; };
static pthread_mutex_t dl_mu = PTHREAD_MUTEX_INITIALIZER; static struct dljob *dl_done; static volatile bool dl_running;
static int run_quiet_argv(char *const av[]) {
	pid_t pid = fork();
	if (pid == 0) { int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(av[0], av); _exit(127); }
	if (pid < 0) return -1;
	int st; waitpid(pid, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static bool fresh(const char *file, int days) { struct stat st; return stat(file, &st) == 0 && time(NULL) - st.st_mtime < days * 86400; }
static void repo_of(int sys, char *out, size_t n) {               /* "Sony - PlayStation" -> "Sony_-_PlayStation" */
	snprintf(out, n, "%s", systems[sys].retro_db); for (char *c = out; *c; c++) if (*c == ' ') *c = '_';
}
static GPtrArray *boxart_list(int sys) {                           /* the names, from the cache or GitHub */
	static GPtrArray *lists[N_SYS];
	if (lists[sys]) return lists[sys];
	char d[1100], f[1300], repo[200]; covers_dir(false, d, sizeof d); repo_of(sys, repo, sizeof repo); snprintf(f, sizeof f, "%s/%s.list", d, repo);
	if (!fresh(f, 7)) {
		char url[400], tmp[1400]; snprintf(url, sizeof url, "https://api.github.com/repos/libretro-thumbnails/%s/git/trees/master?recursive=1", repo); snprintf(tmp, sizeof tmp, "%s.json", f);
		char *const av[] = { "curl", "-sfL", "--max-time", "60", "-H", "Accept: application/vnd.github+json", "-o", tmp, url, NULL };
		if (run_quiet_argv(av) == 0) {
			JsonParser *jp = json_parser_new(); FILE *o = NULL;
			if (json_parser_load_from_file(jp, tmp, NULL)) {
				JsonNode *root = json_parser_get_root(jp); JsonObject *ro = JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
				JsonArray *tree = ro && json_object_has_member(ro, "tree") ? json_object_get_array_member(ro, "tree") : NULL;
				if (tree && (o = fopen(f, "w"))) {
					for (guint i = 0; i < json_array_get_length(tree); i++) {
						JsonObject *e = json_array_get_object_element(tree, i); const char *pth = e ? json_object_get_string_member_with_default(e, "path", "") : "";
						size_t l = strlen(pth);
						if (!strncmp(pth, "Named_Boxarts/", 14) && l > 18 && !strcmp(pth + l - 4, ".png")) fprintf(o, "%.*s\n", (int)(l - 18), pth + 14);
					}
					fclose(o);
				}
			}
			g_object_unref(jp);
		}
		unlink(tmp);
	}
	GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
	FILE *in = fopen(f, "r"); char line[600];
	if (in) { while (fgets(line, sizeof line, in)) { line[strcspn(line, "\n")] = 0; if (*line) g_ptr_array_add(a, g_strdup(line)); } fclose(in); }
	lists[sys] = a; return a;
}
static void norm_title(const char *in, char *out, size_t n) {      /* lower case letters and digits, no tags */
	char *t = clean_title(in); size_t j = 0;
	for (const char *c = t; *c && j < n - 1; c++) if (isalnum((unsigned char)*c)) out[j++] = (char)tolower((unsigned char)*c);
	out[j] = 0; free(t);
}
static const char *best_boxart(const struct game *g, GPtrArray *a) {
	char *base = base_noext(g->path); const char *pick = NULL;
	char want[600], d1[640]; snprintf(want, sizeof want, "%s", base);
	for (char *c = want; *c; c++) if (strchr("&*/:`<>?\\|\"", *c)) *c = '_';          /* libretro's file names */
	snprintf(d1, sizeof d1, "%s (Disc 1)", want);
	for (guint i = 0; i < a->len && !pick; i++) if (!strcmp(a->pdata[i], want)) pick = a->pdata[i];
	for (guint i = 0; i < a->len && !pick; i++) if (!strcmp(a->pdata[i], d1)) pick = a->pdata[i];
	if (!pick) {                                                   /* the same title: the same region, then USA, Europe, any */
		char nt[300], nc[300]; norm_title(g->title, nt, sizeof nt);
		const char *reg = strstr(base, "(USA") ? "(USA" : strstr(base, "(Europe") ? "(Europe" : strstr(base, "(Japan") ? "(Japan" : NULL;
		const char *prefs[4] = { reg, "(USA", "(Europe", "" }; int best = 99;
		for (guint i = 0; i < a->len; i++) {
			const char *nm = a->pdata[i];
			if (strstr(nm, "(Demo") || strstr(nm, "(Beta") || strstr(nm, "(Proto") || strstr(nm, "Making of")) continue;
			norm_title(nm, nc, sizeof nc); if (strcmp(nc, nt)) continue;
			for (int p = 0; p < 4; p++) if (prefs[p] && strstr(nm, prefs[p]) && p < best) { best = p; pick = nm; }
		}
	}
	g_free(base); return pick;
}
static void *dl_thread(void *a) {
	struct game *list = a; int n = 0; while (list[n].path) n++;
	char d[1100]; covers_dir(false, d, sizeof d);
	for (int i = 0; i < n; i++) {
		struct game *g = &list[i]; char k[64], f[1300], none[1300]; key_of(g->path, k, sizeof k);
		snprintf(f, sizeof f, "%s/%s.png", d, k); snprintf(none, sizeof none, "%s/%s.none", d, k);
		if (fresh(none, 7)) continue;
		GPtrArray *names = boxart_list(g->sys); const char *pick = best_boxart(g, names);
		bool ok = false;
		char name[600]; snprintf(name, sizeof name, "%s", pick ? pick : "");
		for (int hop = 0; name[0] && !ok && hop < 3; hop++) {
			char repo[200], *enc = g_uri_escape_string(name, NULL, FALSE), url[2200], tmp[1400]; name[0] = 0;
			repo_of(g->sys, repo, sizeof repo); snprintf(url, sizeof url, "https://raw.githubusercontent.com/libretro-thumbnails/%s/master/Named_Boxarts/%s.png", repo, enc); g_free(enc);
			snprintf(tmp, sizeof tmp, "%s.part", f);
			char *const av[] = { "curl", "-sfL", "--max-time", "60", "-o", tmp, url, NULL };
			if (run_quiet_argv(av) != 0) { unlink(tmp); break; }
			if (is_png(tmp)) ok = rename(tmp, f) == 0;
			else {                                             /* a link in the repository: the file only says the name of the other one */
				FILE *l = fopen(tmp, "r"); char to[600] = ""; if (l) { if (!fgets(to, sizeof to, l)) to[0] = 0; fclose(l); }
				to[strcspn(to, "\r\n")] = 0; size_t n2 = strlen(to);
				if (n2 > 4 && n2 < 300 && !strchr(to, '/') && !strcmp(to + n2 - 4, ".png")) snprintf(name, sizeof name, "%.*s", (int)(n2 - 4), to);
			}
			if (!ok) unlink(tmp);
		}
		if (ok) { struct dljob *j = calloc(1, sizeof *j); j->path = strdup(g->path); j->file = strdup(f); pthread_mutex_lock(&dl_mu); j->next = dl_done; dl_done = j; pthread_mutex_unlock(&dl_mu); }
		else { FILE *o = fopen(none, "w"); if (o) fclose(o); }
	}
	for (int i = 0; i < n; i++) { free(list[i].path); free(list[i].title); }
	free(list); dl_running = false; return NULL;
}
static void start_downloads(void) {                                /* the games with no cover (or only a PS3 icon) */
	if (dl_running || !cfg_int("games_download_covers", 1)) return;
	struct game *list = calloc((size_t)n_games + 1, sizeof *list); int n = 0;
	for (int i = 0; i < n_games; i++) {
		struct game *g = &games[i];
		if ((g->cover && !cover_is_icon(g->cover)) || !systems[g->sys].retro_db) continue;
		list[n].path = strdup(g->path); list[n].title = strdup(g->title); list[n].sys = g->sys; n++;
	}
	if (!n) { free(list); return; }
	dl_running = true; pthread_t t; pthread_create(&t, NULL, dl_thread, list); pthread_detach(t);
}
static struct game *game_by_path(const char *p) { for (int i = 0; i < n_games; i++) if (!strcmp(games[i].path, p)) return &games[i]; return NULL; }
static void set_cover(struct game *g, const char *file) {         /* main thread: the game shows another cover */
	free(g->cover); g->cover = file ? strdup(file) : NULL;
	struct mitem *it = g->item; if (!it) return;
	if (it->thumb_state == 1) { struct mitem *n2 = calloc(1, sizeof *n2); *n2 = *it; it = n2; }   /* a job on its way to the old one: leave it that */
	else if (it->thumb) cairo_surface_destroy(it->thumb);
	it->thumb = NULL; free(it->thumb_url); it->thumb_url = file ? strdup(file) : NULL; it->thumb_state = 0;
	if (!file) { extern cairo_surface_t *games_drawn_box(const struct game *); it->thumb = games_drawn_box(g); it->thumb_state = 2; }
	g->item = it;
	if (lib_page && page_alive(lib_page) && lib_gp) fill(lib_page, lib_gp, rpage_pivot(lib_page));
}
cairo_surface_t *games_drawn_box(const struct game *g) { return drawn_box(g); }

/* ---------- SteamGridDB: your own API key (steamgriddb.com > Preferences > API); search the game, its 600x900 grids
 * as a gallery, the one chosen downloaded as your cover. The key goes to curl in a file (0600), never on its argv. ---------- */
struct sgjob { int kind; char *url, *out; int status; struct game *g; char path[2048]; struct sgjob *next; };   /* kind 0 search, 1 grids, 2 download */
static pthread_mutex_t sg_mu = PTHREAD_MUTEX_INITIALIZER; static struct sgjob *sg_done;
static const char *sgdb_base(void) { const char *e = getenv("WAYHORN_SGDB_URL"); return e && *e ? e : "https://www.steamgriddb.com/api/v2"; }   /* tests: a local server */
static void *sg_thread(void *a) {
	struct sgjob *j = a; char d[1100], cfgf[1300]; covers_dir(false, d, sizeof d);
	snprintf(cfgf, sizeof cfgf, "%s/.sgdb-%d.curl", d, (int)getpid());
	int fd = open(cfgf, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd >= 0) {
		FILE *o = fdopen(fd, "w");
		if (j->kind < 2) fprintf(o, "header = \"Authorization: Bearer %s\"\n", cfg_get("sgdb_key", ""));
		fprintf(o, "url = \"%s\"\noutput = \"%s\"\nsilent\nlocation\nmax-time = 60\nwrite-out = \"%%{http_code}\"\n", j->url, j->out);
		fclose(o);
		char *const av[] = { "curl", "-K", cfgf, NULL };
		int p[2]; if (pipe(p) == 0) {
			pid_t pid = fork();
			if (pid == 0) { dup2(p[1], 1); close(p[0]); close(p[1]); int nf = open("/dev/null", O_RDWR); if (nf >= 0) { dup2(nf, 0); dup2(nf, 2); } execvp(av[0], av); _exit(127); }
			close(p[1]); char code[16] = ""; ssize_t k = read(p[0], code, sizeof code - 1); if (k > 0) code[k] = 0; close(p[0]);
			if (pid > 0) waitpid(pid, NULL, 0);
			j->status = atoi(code);
		}
		unlink(cfgf);
	}
	pthread_mutex_lock(&sg_mu); j->next = sg_done; sg_done = j; pthread_mutex_unlock(&sg_mu);
	return NULL;
}
static void sg_start(int kind, const char *url, const char *out, struct game *g) {
	struct sgjob *j = calloc(1, sizeof *j); j->kind = kind; j->url = strdup(url); j->out = strdup(out); j->g = g; snprintf(j->path, sizeof j->path, "%s", g->path);
	pthread_t t; pthread_create(&t, NULL, sg_thread, j); pthread_detach(t);
}
static struct page *sg_page; static struct gpage *sg_gp; static char sg_urls[200][600]; static struct mitem *sg_items[200]; static int sg_n; static char sg_game[2048];
static void sg_tmp(const char *what, char *out, size_t n) { char d[1100]; covers_dir(false, d, sizeof d); snprintf(out, n, "%s/.sgdb-%d-%s", d, (int)getpid(), what); }
static void sg_search(struct game *g) {
	char *term = g_uri_escape_string(g->title, NULL, FALSE), url[800], out[1300];
	snprintf(url, sizeof url, "%s/search/autocomplete/%s", sgdb_base(), term); g_free(term);
	sg_tmp("search.json", out, sizeof out); snprintf(sg_game, sizeof sg_game, "%s", g->path);
	sg_start(0, url, out, g);
}
static void sg_open(struct page *p, int index, void *u) {         /* a grid chosen: downloaded as the game's cover */
	(void)p; (void)u; if (index < 0 || index >= sg_n) return;
	struct game *g = game_by_path(sg_game); if (!g) return;
	char d[1100], k[64], out[1300]; covers_dir(true, d, sizeof d); key_of(g->path, k, sizeof k);
	const char *x = strrchr(sg_urls[index], '.'); snprintf(out, sizeof out, "%s/%s.%s", d, k, x && strlen(x) <= 5 ? x + 1 : "png");
	char old[1300]; if (try_pic(old, sizeof old, d, k)) unlink(old);
	sg_start(2, sg_urls[index], out, g);
	page_pop(); dialog_show("CHANGE COVER", "Downloading the cover from SteamGridDB...", "OK", NULL, NULL, NULL);
}
static void sg_freed(void *u) { free(u); sg_page = NULL; sg_gp = NULL; }
static void sg_results(struct sgjob *j) {                          /* main thread: what came back */
	if (j->kind == 2) {
		struct game *g = game_by_path(j->path);
		if (j->status == 200 && g) { set_cover(g, j->out); if (page_top() && page_top()->title && !strcmp(page_top()->title, "CHANGE COVER")) page_pop();   /* "Downloading..." */ sound("select_a"); }
		else { unlink(j->out); dialog_show("CHANGE COVER", "The cover could not be downloaded.", "OK", NULL, NULL, NULL); }
		return;
	}
	if (j->status == 401 || j->status == 403) { dialog_show("STEAMGRIDDB", "SteamGridDB did not accept the API key. Set it again in Settings > Games.", "OK", NULL, NULL, NULL); unlink(j->out); return; }
	JsonParser *jp = json_parser_new(); bool ok = j->status == 200 && json_parser_load_from_file(jp, j->out, NULL);
	JsonObject *ro = ok && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp)) ? json_node_get_object(json_parser_get_root(jp)) : NULL;
	JsonArray *data = ro && json_object_has_member(ro, "data") && JSON_NODE_HOLDS_ARRAY(json_object_get_member(ro, "data")) ? json_object_get_array_member(ro, "data") : NULL;
	unlink(j->out);
	if (j->kind == 0) {
		gint64 id = data && json_array_get_length(data) ? json_object_get_int_member_with_default(json_array_get_object_element(data, 0), "id", 0) : 0;
		if (!id) { dialog_show("STEAMGRIDDB", ok ? "SteamGridDB knows no game by this name." : "SteamGridDB could not be reached.", "OK", NULL, NULL, NULL); g_object_unref(jp); return; }
		char url[400], out[1300]; snprintf(url, sizeof url, "%s/grids/game/%lld?dimensions=600x900,342x482,660x930&types=static", sgdb_base(), (long long)id);
		sg_tmp("grids.json", out, sizeof out); struct game *g = game_by_path(j->path); if (g) sg_start(1, url, out, g);
		g_object_unref(jp); return;
	}
	struct rentry re[200]; sg_n = 0;
	for (guint i = 0; data && i < json_array_get_length(data) && sg_n < 200; i++) {
		JsonObject *e = json_array_get_object_element(data, i); if (!e) continue;
		const char *url = json_object_get_string_member_with_default(e, "url", NULL), *th = json_object_get_string_member_with_default(e, "thumb", url);
		if (!url) continue;
		snprintf(sg_urls[sg_n], sizeof sg_urls[sg_n], "%s", url);
		struct mitem *it = calloc(1, sizeof *it); it->kind = MK_REMOTE; it->path = strdup(url); it->name = strdup(""); it->thumb_url = strdup(th);
		sg_items[sg_n] = it; re[sg_n] = (struct rentry){ "", "SteamGridDB", NULL, it }; sg_n++;
	}
	g_object_unref(jp);
	if (sg_page && page_alive(sg_page)) rpage_set(sg_page, re, sg_n, RM_POSTER2, "SteamGridDB has no covers of this game.");
}
static void sg_key_done(const char *text, void *u) {
	struct game *g = game_by_path((const char *)u); free(u);
	if (!text || !*text) return;
	cfg_set("sgdb_key", text); cfg_save();
	if (g) { extern void games_sgdb_open(struct game *); games_sgdb_open(g); }
}
void games_sgdb_open(struct game *g) {
	if (!*cfg_get("sgdb_key", "")) {
		text_prompt("STEAMGRIDDB", "Your SteamGridDB API key (steamgriddb.com, Preferences > API):", "", false, sg_key_done, strdup(g->path));
		return;
	}
	struct gpage *gp = calloc(1, sizeof *gp); gp->sys = -2; gp->opened = now_s();
	char t[300]; snprintf(t, sizeof t, "%s", g->title); for (char *c = t; *c; c++) *c = (char)tolower((unsigned char)*c);
	struct page *p = rpage_new(t, NULL, 0, NULL, sg_open, NULL, NULL, gp); rpage_on_free(p, sg_freed);
	rpage_set(p, NULL, 0, RM_POSTER2, "Searching SteamGridDB...");
	sg_page = p; sg_gp = gp; page_push(p); sg_search(g);
}

/* ---------- a game's More Info: Play, Change Cover (SteamGridDB, a picture of yours), Default Cover ---------- */
static char opt_path[2048];
static void opt_sgdb(void *a) { (void)a; struct game *g = game_by_path(opt_path); page_pop(); if (g) games_sgdb_open(g); }
static void opt_file(void *a) {
	(void)a; struct game *g = game_by_path(opt_path); if (!g) return;
	FILE *f = popen("wayhorn-dialog --file-selection --title='Choose a cover' --file-filter='Pictures | *.png *.jpg *.jpeg *.webp *.PNG *.JPG' 2>/dev/null", "r");
	char pic[2048] = ""; if (f) { if (fgets(pic, sizeof pic, f)) pic[strcspn(pic, "\n")] = 0; pclose(f); }
	if (!pic[0]) return;
	char d[1100], k[64], out[1300], old[1300]; covers_dir(true, d, sizeof d); key_of(g->path, k, sizeof k);
	if (try_pic(old, sizeof old, d, k)) unlink(old);
	const char *x = ext_of(pic); snprintf(out, sizeof out, "%s/%s.%s", d, k, *x ? x : "png");
	char *const av[] = { "cp", "--", pic, out, NULL };
	if (run_quiet_argv(av) == 0) { page_pop(); set_cover(g, out); sound("select_a"); }
}
static void default_cover(struct game *g) {                        /* yours removed: the cover it would have by itself */
	char d[1100], k[64], old[1300]; covers_dir(true, d, sizeof d); key_of(g->path, k, sizeof k);
	while (try_pic(old, sizeof old, d, k)) unlink(old);
	char *base = base_noext(g->path); char *c = find_cover(g, base, g->title); g_free(base);
	set_cover(g, c); free(c); sound("select_a");
}
static void opt_default(void *a) { (void)a; struct game *g = game_by_path(opt_path); if (!g) return; page_pop(); default_cover(g); }
static void change_cover(struct game *g) {
	snprintf(opt_path, sizeof opt_path, "%s", g->path);
	static char head[300]; snprintf(head, sizeof head, "CHANGE COVER: %s", g->title); for (char *c = head; *c; c++) *c = (char)toupper((unsigned char)*c);
	void *m = menu_open("game library", head);
	menu_item(m, "Search SteamGridDB", opt_sgdb, NULL);
	menu_item(m, "Choose a Picture...", opt_file, NULL);
	menu_item(m, "Default Cover", opt_default, NULL);
}
static const char *const game_ctx[] = { "Play", "Change Cover", "Default Cover" };
static void g_context(struct page *p, int index, int which, void *u) {
	struct gpage *gp = u; if (index < 0 || index >= gp->n) return;
	if (gp->sys < 0 && rpage_pivot(p) == 1) { if (which == 0) sys_open((int)(intptr_t)gp->v[index] - 1); return; }   /* a system */
	struct game *g = gp->v[index];
	if (which == 0) play_game(g);
	else if (which == 1) change_cover(g);
	else default_cover(g);
}

/* ---------- Settings > Games ---------- */
static void set_toggle_dl(void *a) { (void)a; cfg_set("games_download_covers", cfg_int("games_download_covers", 1) ? "0" : "1"); cfg_save(); page_pop(); extern void games_settings(void); games_settings(); }
static void set_key_done(const char *text, void *u) { (void)u; if (text) { cfg_set("sgdb_key", text); cfg_save(); } }
static void set_key(void *a) { (void)a; text_prompt("STEAMGRIDDB", "Your SteamGridDB API key (steamgriddb.com, Preferences > API):", cfg_get("sgdb_key", ""), false, set_key_done, NULL); }
static void set_forget(void *a) {                                  /* the downloaded covers and "none found" marks: asked again */
	(void)a; char d[1100]; covers_dir(false, d, sizeof d); DIR *dd = opendir(d); struct dirent *e;
	while (dd && (e = readdir(dd))) { const char *x = ext_of(e->d_name); if (!strcmp(x, "none") || !strcmp(x, "png") || !strcmp(x, "list")) { char f[1400]; snprintf(f, sizeof f, "%s/%s", d, e->d_name); unlink(f); } }
	if (dd) closedir(dd);
	dialog_show("GAMES", "The downloaded covers were removed; they are looked for again the next time you open games.", "OK", NULL, NULL, NULL);
}
void games_settings(void) {
	void *m = menu_open("settings", "GAMES");
	menu_item(m, cfg_int("games_download_covers", 1) ? "Download Missing Covers: On" : "Download Missing Covers: Off", set_toggle_dl, NULL);
	menu_item(m, *cfg_get("sgdb_key", "") ? "SteamGridDB API Key: Set" : "SteamGridDB API Key...", set_key, NULL);
	menu_item(m, "Look for Covers Again", set_forget, NULL);
}

/* ---------- the Start page's games link: a fan of covers (focused), a gamepad (not) ---------- */
void games_init(void) { start_scan(); }
int games_link_covers(cairo_surface_t **out, int max) {
	int n = 0;
	for (int pass = 0; pass < 2 && n < max; pass++)
		for (int i = 0; i < n_games && n < max; i++) {
			struct game *g = &games[i]; bool real = g->cover && !cover_is_icon(g->cover);
			if ((pass == 0) != real) continue;
			if (!g->item) prepare_items();
			cairo_surface_t *t = lib_thumb(g->item); if (t) out[n++] = t;
		}
	return n;
}

void games_after_scan(void) { start_downloads(); }
void games_poll(void) {                                            /* covers downloaded, SteamGridDB's answers */
	pthread_mutex_lock(&dl_mu); struct dljob *d = dl_done; dl_done = NULL; pthread_mutex_unlock(&dl_mu);
	while (d) { struct dljob *nx = d->next; struct game *g = game_by_path(d->path); if (g && (!g->cover || cover_is_icon(g->cover))) set_cover(g, d->file); free(d->path); free(d->file); free(d); d = nx; }
	pthread_mutex_lock(&sg_mu); struct sgjob *j = sg_done; sg_done = NULL; pthread_mutex_unlock(&sg_mu);
	while (j) { struct sgjob *nx = j->next; sg_results(j); free(j->url); free(j->out); free(j); j = nx; }
}
