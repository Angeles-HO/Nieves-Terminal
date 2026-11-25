#ifndef NIEVES_ICAT_SIXEL_H
#define NIEVES_ICAT_SIXEL_H

#include <gdk-pixbuf/gdk-pixbuf.h>

int icat_render_sixel(GdkPixbuf *pixbuf, const unsigned char background[3]);

#endif