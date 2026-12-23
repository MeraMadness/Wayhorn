/* from here, the light colours a page sets become dark ones of the same tint in the dark mode (palette.h: dk_map) */
#define cairo_set_source_rgb dk_src_rgb
#define cairo_set_source_rgba dk_src_rgba
#define cairo_pattern_add_color_stop_rgb dk_stop_rgb
#define cairo_pattern_add_color_stop_rgba dk_stop_rgba
