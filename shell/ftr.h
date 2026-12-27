/* ftr.h : Vista's file-operation animations. shell32.dll keeps them as 'FTR' resources: vector movies of 400 x 40 at 24 frames a second,
   Flash timelines turned into a flat binary (the same tag numbers: 1 show frame, 9 background, 26 place, 28 remove, 32 shape, 39 sprite). */
#pragma once
#include <cairo.h>
#include <stdbool.h>

struct ftr;
struct ftr *ftr_load(const char *path);                       /* NULL if the file is missing or not what it should be */
int ftr_frames(struct ftr *f);                                /* 24 a second */
void ftr_draw(struct ftr *f, cairo_t *cr, int frame);         /* the 400 x 40 picture at 0,0; frames wrap around */
void ftr_free(struct ftr *f);
