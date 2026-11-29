#include "app_init.h"

#include <gdk-pixbuf/gdk-pixbuf.h>

#if defined(GDK_WINDOWING_X11)
#include <X11/Xatom.h>
#include <gdk/x11/gdkx.h>
#endif

char *app_project_file(const char *relative_path)
{
	char *executable_path = g_file_read_link("/proc/self/exe", NULL);
	char *build_directory;
	char *project_directory;
	char *path;

	if (executable_path == NULL) {
		return NULL;
	}
	build_directory = g_path_get_dirname(executable_path);
	project_directory = g_path_get_dirname(build_directory);
	path = g_build_filename(project_directory, relative_path, NULL);
	g_free(build_directory);
	g_free(project_directory);
	g_free(executable_path);
	return path;
}

void app_apply_terminal_theme(VteTerminal *terminal, const Theme *theme)
{
	GdkRGBA foreground;
	GdkRGBA background;
	PangoFontDescription *font;
	GtkCssProvider *provider;
	GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(terminal));

	provider = g_object_get_data(G_OBJECT(display), "nieves-transparent-css");
	if (provider == NULL) {
		provider = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
		gtk_css_provider_load_from_string(provider, "vte-terminal.nieves-terminal-vte { background-color: transparent; }");
#else
		gtk_css_provider_load_from_data(provider, "vte-terminal.nieves-terminal-vte { background-color: transparent; }", -1);
#endif
		gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
		g_object_set_data_full(G_OBJECT(display), "nieves-transparent-css", provider, g_object_unref);
	}
	gtk_widget_add_css_class(GTK_WIDGET(terminal), "nieves-terminal-vte");

	if (!gdk_rgba_parse(&foreground, theme->terminal_foreground)) {
		g_printerr("Nieves: color de texto GTK inválido '%s'; se usará #e8e8e8.\n", theme->terminal_foreground);
		gdk_rgba_parse(&foreground, "#e8e8e8");
	}
	if (!gdk_rgba_parse(&background, theme->terminal_background)) {
		g_printerr("Nieves: color de fondo GTK inválido '%s'; se usará #101010.\n", theme->terminal_background);
		gdk_rgba_parse(&background, "#101010");
	}
	gtk_widget_set_opacity(GTK_WIDGET(terminal), 1.0);
	background.alpha = (theme->tab_opacity >= 0 ? theme->tab_opacity :
		(g_object_get_data(G_OBJECT(terminal), "nieves-wallpaper-active") != NULL ? 0 : 100)) / 100.0;
	vte_terminal_set_colors(terminal, &foreground, &background, NULL, 0);
	font = pango_font_description_new();
	pango_font_description_set_family(font, theme->font_family);
	pango_font_description_set_weight(font,
									  theme->font_bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
	pango_font_description_set_size(font, theme->font_size * PANGO_SCALE);
	vte_terminal_set_font(terminal, font);
	pango_font_description_free(font);
	vte_terminal_set_scrollback_lines(terminal, theme->scrollback_lines);
}

void app_apply_window_opacity(GtkWindow *window, const Theme *theme)
{
	GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(window));
	GtkWidget *background = g_object_get_data(G_OBJECT(window), "nieves-window-wallpaper");
	gtk_widget_set_opacity(GTK_WIDGET(window), 1.0);
	if (background != NULL) gtk_widget_set_opacity(background, theme->window_opacity / 100.0);

#if defined(GDK_WINDOWING_X11)
	if (GDK_IS_X11_DISPLAY(display)) {
		GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));

		if (surface != NULL) {
			Display *xdisplay = gdk_x11_display_get_xdisplay(display);
			Atom opacity = XInternAtom(xdisplay, "_NET_WM_WINDOW_OPACITY", False);
			XDeleteProperty(xdisplay, gdk_x11_surface_get_xid(surface), opacity);
			XFlush(xdisplay);
		}
		return;
	}
#else
	(void)display;
#endif
}

void app_initialize_terminal(GtkWindow *window, VteTerminal *terminal, Theme *theme)
{
	theme_load(theme, "theme.conf");
	gtk_window_set_title(window, "Nieves Terminal");
	gtk_window_set_default_size(window, theme->window_width, theme->window_height);
	app_apply_window_opacity(window, theme);
	app_apply_terminal_theme(terminal, theme);
}

void app_set_window_icon(GtkWindow *window)
{
	char *icon_path = app_project_file("include/imgs/nt.png");
	GdkPixbuf *pixbuf;
	GdkSurface *surface;
	GError *error = NULL;

	if (icon_path == NULL) {
		return;
	}
	pixbuf = gdk_pixbuf_new_from_file(icon_path, &error);
	g_free(icon_path);
	if (pixbuf == NULL) {
		g_warning("No se pudo cargar el icono de Nieves: %s", error->message);
		g_clear_error(&error);
		return;
	}

	surface = gtk_native_get_surface(GTK_NATIVE(window));
	if (surface == NULL || !GDK_IS_TOPLEVEL(surface)) {
		g_object_unref(pixbuf);
		return;
	}

#if defined(GDK_WINDOWING_X11)
	if (GDK_IS_X11_DISPLAY(gdk_surface_get_display(surface))) {
		Display *xdisplay = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
		Window xwindow = gdk_x11_surface_get_xid(surface);
		GdkPixbuf *icon_pixbuf = gdk_pixbuf_scale_simple(
			pixbuf, 128, 128, GDK_INTERP_BILINEAR);
		int width;
		int height;
		int channels;
		int rowstride;
		guchar *pixels;
		gsize pixel_count;
		unsigned long *icon_data;
		Atom icon_atom;
		gsize index;

		if (icon_pixbuf == NULL) {
			g_object_unref(pixbuf);
			return;
		}
		width = gdk_pixbuf_get_width(icon_pixbuf);
		height = gdk_pixbuf_get_height(icon_pixbuf);
		channels = gdk_pixbuf_get_n_channels(icon_pixbuf);
		rowstride = gdk_pixbuf_get_rowstride(icon_pixbuf);
		pixels = gdk_pixbuf_get_pixels(icon_pixbuf);
		pixel_count = (gsize)width * (gsize)height;
		icon_data = g_new(unsigned long, pixel_count + 2);
		icon_atom = XInternAtom(xdisplay, "_NET_WM_ICON", False);
		icon_data[0] = (unsigned long)width;
		icon_data[1] = (unsigned long)height;
		for (index = 0; index < pixel_count; index++) {
			int x = (int)(index % (gsize)width);
			int y = (int)(index / (gsize)width);
			guchar *pixel = pixels + y * rowstride + x * channels;
			unsigned int alpha = gdk_pixbuf_get_has_alpha(pixbuf) ? pixel[3] : 255;

			icon_data[index + 2] = ((unsigned long)alpha << 24) |
				((unsigned long)pixel[0] << 16) |
				((unsigned long)pixel[1] << 8) | pixel[2];
		}
		XChangeProperty(xdisplay, xwindow, icon_atom, XA_CARDINAL, 32,
				PropModeReplace, (unsigned char *)icon_data, (int)(pixel_count + 2));
		XFlush(xdisplay);
		g_free(icon_data);
		g_object_unref(icon_pixbuf);
		g_object_unref(pixbuf);
		return;
	}
#endif

	{
		GdkTexture *texture = gdk_texture_new_for_pixbuf(pixbuf);
		GList *icons = g_list_append(NULL, texture);

		gdk_toplevel_set_icon_list(GDK_TOPLEVEL(surface), icons);
		g_list_free(icons);
		g_object_unref(texture);
	}
	g_object_unref(pixbuf);
}