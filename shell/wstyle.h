/* Shell styles: a style is a folder of replacement assets (Start orb, taskbar, window buttons, logon screen, icons...) laid over the
 * stock art. The compositor builds one merged assets folder at start (stock < style < your own changes) and every program reads
 * it through WAYHORN_ASSETS, so nothing else needs to know about styles.
 *   ~/.config/wayhorn/style                 id=<style>       the style in force ("" = stock)
 *   ~/.config/wayhorn/styles/<id>/style.ini name= author= description=
 *   ~/.config/wayhorn/styles/<id>/assets/   the replacement files, same layout as local-assets/wayhorn
 *   ~/.config/wayhorn/style-custom/         your own single replacements (laid over the style)
 * A style pack for sharing is a zip (.wayhorn-style) with style.ini and assets/ at its top. */
#ifndef WAYHORN_WSTYLE_H
#define WAYHORN_WSTYLE_H
#include <stdbool.h>
#include <stddef.h>

struct ws_style { char id[64], name[96], author[96], desc[200]; };

void ws_config_dir(char *out, size_t n);
bool ws_active(char *id, size_t n);                        /* the style id in force; false when none */
bool ws_set_active(const char *id);                        /* "" = stock */
int ws_list(struct ws_style *out, int max);
/* Build the merged assets folder for `base` (the stock art) and point WAYHORN_ASSETS at it. Returns false (env untouched) on failure. */
bool ws_prepare(const char *base);
bool ws_rebuild(void);                                     /* again, for the running session: base is found from WAYHORN_ASSETS */
/* your own replacements */
int ws_origin(const char *rel);                            /* 0 stock, 1 style, 2 yours */
bool ws_custom_set(const char *rel, const char *src);      /* copy a file (or a folder) over `rel` */
bool ws_custom_reset(const char *rel);
void ws_custom_clear(void);
/* packs */
bool ws_import(const char *src, char *id_out, size_t n, char *err, size_t en);   /* a .wayhorn-style / zip / 7z / folder */
bool ws_export(const char *id, const char *dest, char *err, size_t en);
bool ws_save_current(const char *name, char *id_out, size_t n);                 /* the look in force (style + yours) as a new style */
bool ws_delete(const char *id);
#endif
