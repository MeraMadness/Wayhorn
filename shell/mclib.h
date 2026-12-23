/* Wayhorn Media Center's library: pictures, videos, music and recorded TV found under the folders of Library Setup
 * (Settings), scanned in a thread; thumbnails and album covers made by a small pool of workers and cached on disk. */
#pragma once
#include <cairo.h>
#include <stdbool.h>
#include <time.h>

enum mkind { MK_PICTURE, MK_VIDEO, MK_SONG, MK_REMOTE };
struct mitem {
	char *path, *name;           /* name: the file name without its extension */
	int kind;
	time_t date;                 /* pictures: taken (EXIF), else modified */
	char *tags;                  /* pictures: Photo Gallery's tags, ';' separated */
	/* songs */
	char *title, *artist, *album, *genre, *composer;
	int year, track, length;     /* length in seconds */
	/* the picture shown for it: its thumbnail (pictures, videos) or its album's cover (songs) */
	cairo_surface_t *thumb;
	int thumb_state;             /* 0 not asked, 1 being made, 2 made, 3 none */
	char *thumb_url;             /* a picture on a server (Jellyfin): downloaded instead of read from the file */
	char *id;                    /* the server's id for it */
	long long resume_ticks;      /* where it was left (Jellyfin), in 100 ns ticks */
};
struct mlist { struct mitem **v; int n, cap; };

enum mroot { ROOT_PICTURES, ROOT_VIDEOS, ROOT_MUSIC, ROOT_RECTV, ROOT_GAMES, N_ROOTS };   /* games: mcgames.c scans them itself */
extern struct mlist lib_pictures, lib_videos, lib_songs, lib_rectv;
extern int lib_generation;        /* grows every time a scan brings a new library */
extern bool lib_scanning;
/* the folders watched for each kind (Library Setup): ';' separated in the settings, XDG folders by default */
int lib_roots(int kind, char out[][1024], int max);
void lib_set_roots(int kind, char roots[][1024], int n);
void lib_rescan(void);

/* thumbnails: asks for it once; the item's thumb is filled in later and the page redrawn */
cairo_surface_t *lib_thumb(struct mitem *it);
/* the picture itself, at about the given size (the viewer and slide show); loaded synchronously */
cairo_surface_t *lib_load_picture(const char *path, int max_w, int max_h);

void mlist_add(struct mlist *l, struct mitem *it);
void mlist_free(struct mlist *l);   /* the list only, not the items */
const char *lib_month(time_t t, char *buf, size_t n);   /* "nov 2005" in the user's language */
void lib_fmt_length(int secs, char *buf, size_t n);     /* "5.56", "1.02.03" as Media Center writes it */
