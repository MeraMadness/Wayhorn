/* from here, the pale colours become dark in the dark mode (darken.h) */
#define cairo_set_source_rgb dkp_src_rgb
#define cairo_set_source_rgba dkp_src_rgba
#define cairo_pattern_add_color_stop_rgb dkp_stop_rgb
#define cairo_pattern_add_color_stop_rgba dkp_stop_rgba
