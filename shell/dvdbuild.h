#ifndef WAYHORN_DVDBUILD_H
#define WAYHORN_DVDBUILD_H

#include <cairo.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>

/* a title on the disc: one video, or the picture slide show */
struct dvd_title {
	char name[160]; bool slideshow;
	char **files; int nfiles;            /* the video, or every picture */
	int secs;
};

struct dvd_job {
	struct dvd_title *titles; int ntitles;
	char label[64]; bool ntsc, wide; int playback;       /* playback: 0 start with menu, 1 play video and end with menu, 2 loop */
	int slide_secs;                                      /* seconds per picture */
	int transition; bool panzoom;                        /* slide show: 0 cross fade 1 cut 2 dissolve 3 flip 4 inset 5 page curl 6 pixelate 7 random 8 wipe */
	char **music; int nmusic;                            /* slide show soundtrack files (empty: silence) */
	char play_txt[80], scenes_txt[80], notes_txt[80], notes_body[1200];   /* the menu text */
	char font[80]; bool bold, italic; int fg[3]; int style, btn;   /* menu style, index as in dvdmaker.c */         /* menu font and colour */
	char bgvideo[500], menu_audio[500];                  /* Customize menu style: a looping background video and the menu music (empty: none) */
	char workdir[900], iso[1000];
	char burn_dev[300]; int speed;                       /* burn_dev empty: only make the image */
	/* progress (read by the window while the thread runs) */
	pthread_mutex_t mx; volatile int step, nsteps; char status[160], err[300]; volatile bool done, ok, cancel;
};

void dvd_job_start(struct dvd_job *j);               /* runs in a detached thread; poll `done` */

#endif
