/*
 * gtk-cards.c - the GTK app's Help and About pages, and its icon
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own). Phase 8.
 *
 * The Windows app's Help and About cards, as GTK widgets in a scrolled page. The help guide (PDF), the
 * license and the website open through GtkFileLauncher / GtkUriLauncher, the desktop's own way. The logo
 * is plat/com.stratuo.lbe-mini-gpsdo-control.svg: from the icon theme once installed (make -f makefile.linux
 * install-gui puts it in hicolor), else beside the program or in ../plat or ../../plat.
 */

/* A file beside the program, or in one of the folders above it; NULL if none. Free with g_free(). */
static char *find_near(const char *const *where, int n)
{
    char *dir = NULL;
#ifdef _WIN32
    char *exe = g_win32_get_package_installation_directory_of_module(NULL);
    dir = exe;
#else
    char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (exe) { dir = g_path_get_dirname(exe); g_free(exe); }
#endif
    if (!dir) return NULL;
    for (int i = 0; i < n; i++) {
        char *p = g_build_filename(dir, where[i], NULL);
        if (g_file_test(p, G_FILE_TEST_IS_REGULAR)) { g_free(dir); return p; }
        g_free(p);
    }
    g_free(dir);
    return NULL;
}

static char *logo_file(void)
{
    static const char *const where[] = { APP_ID ".svg", "../plat/" APP_ID ".svg", "../../plat/" APP_ID ".svg",
                                         "../share/icons/hicolor/scalable/apps/" APP_ID ".svg" };
    return find_near(where, 4);
}

/* The window icon: the icon theme's (installed), else the SVG near the program added to the theme's path. */
static void icon_setup(void)
{
    GtkIconTheme *t = gtk_icon_theme_get_for_display(gdk_display_get_default());
    if (!gtk_icon_theme_has_icon(t, APP_ID)) {
        char *f = logo_file();
        if (f) {
            char *d = g_path_get_dirname(f);
            gtk_icon_theme_add_search_path(t, d);
            g_free(d);
            g_free(f);
        }
    }
    gtk_window_set_default_icon_name(APP_ID);
}

static void open_uri(const char *uri)
{
    GtkUriLauncher *l = gtk_uri_launcher_new(uri);
    gtk_uri_launcher_launch(l, GTK_WINDOW(g_win), NULL, NULL, NULL);
    g_object_unref(l);
}

static void on_site(GtkButton *b, gpointer u) { (void)b; (void)u; open_uri("https://www.stratuo.com"); }

static void on_license(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    static const char *const where[] = { "license.txt", "../license.txt", "../../license.txt",
                                         "../share/doc/lbe-mini-gpsdo-control/license.txt" };
    char *p = find_near(where, 4);
    if (p) { open_file(p); g_free(p); }
    else open_uri("https://opensource.org/license/bsd-3-clause");
}

static gboolean on_license_link(GtkLabel *l, const char *uri, gpointer u)
{
    (void)l; (void)uri; (void)u;
    on_license(NULL, NULL);
    return TRUE;                          /* handled: not opened as a web address */
}

static void on_help_guide(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    static const char *const where[] = { "lbe-mini-gpsdo-control-help.pdf", "../docs/lbe-mini-gpsdo-control-help.pdf",
                                         "../../docs/lbe-mini-gpsdo-control-help.pdf",
                                         "../share/doc/lbe-mini-gpsdo-control/lbe-mini-gpsdo-control-help.pdf" };
    char *p = find_near(where, 4);
    if (p) { open_file(p); g_free(p); }
    else message("Help", "lbe-mini-gpsdo-control-help.pdf was not found beside the program or in the docs folder.");
}

static gboolean diag_back(gpointer b)
{
    if (!g_closed && GTK_IS_BUTTON(b)) gtk_button_set_label(GTK_BUTTON(b), "Copy diagnostics");
    g_object_unref(b);
    return G_SOURCE_REMOVE;
}

/* Copy diagnostics: the system, the device's state, the servers and the latest alerts, for a bug report. */
static void on_diag(GtkButton *b, gpointer u)
{
    (void)u;
    static char t[8192];
    int k = diag_system(t, sizeof t);
    status_t st;
    gui_status(&st, 0);
    k += diag_state(&st, t + k, sizeof t - k);
    k += snprintf(t + k, sizeof t - k, "App: GTK %u.%u.%u\n", gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version());
    k += snprintf(t + k, sizeof t - k, "Servers: NMEA %s, NTP %s, status %s, UBX %s\n", g_nmea.up ? "on" : "off",
                  g_ntp.up ? "on" : "off", g_http.up ? "on" : "off", g_ubxs.up ? "on" : "off");
    k += snprintf(t + k, sizeof t - k, "Alert actions: system log %s, command %s, webhook %s\n", g_act.event_log ? "on" : "off",
                  g_act.command[0] ? "set" : "none", g_act.webhook[0] ? "set" : "none");
    k += snprintf(t + k, sizeof t - k, "History: %u samples a second, kept %s\n", g_ring[0].n ? 1u : 0u,
                  g_hist_service ? "by the background service" : g_keep_hist && g_hist_dir[0] ? "on this computer" : "for this run only");
    k += snprintf(t + k, sizeof t - k, "Recent alerts:%s\n", g_alert_n ? "" : " none");
    for (int i = 0; i < g_alert_n && k < (int)sizeof t; i++) k += snprintf(t + k, sizeof t - k, "  %s\n", g_alert_log[i]);
    copy_text(GTK_WIDGET(b), t);
    g_timeout_add(1500, diag_back, g_object_ref(b));
}

/* ---- the cards ---- */

static GtkWidget *g_card_scroll[2];

static void card_top(int page)
{
    GtkWidget *s = g_card_scroll[page == PG_ABOUT];
    if (s) gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(s)), 0);
}

static GtkWidget *wrap(const char *s, int dim, const char *cls)
{
    GtkWidget *l = mklabel(s, dim);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_selectable(GTK_LABEL(l), FALSE);
    if (cls) gtk_widget_add_css_class(l, cls);
    return l;
}

/* A section heading with a rule to its right. */
static GtkWidget *section(const char *s)
{
    GtkWidget *r = hbox(14);
    GtkWidget *l = mklabel(s, 0);
    gtk_widget_add_css_class(l, "head");
    GtkWidget *line = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(line, "rule");
    gtk_widget_set_hexpand(line, TRUE);
    gtk_widget_set_valign(line, GTK_ALIGN_CENTER);
    add(r, l);
    add(r, line);
    gtk_widget_set_margin_top(r, 26);
    gtk_widget_set_margin_bottom(r, 10);
    return r;
}

static GtkWidget *rule(void)
{
    GtkWidget *line = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(line, "rule");
    gtk_widget_set_margin_top(line, 30);
    gtk_widget_set_margin_bottom(line, 16);
    return line;
}

static GtkWidget *card_page(int about, GtkWidget *content)
{
    GtkWidget *p = page_box();
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(sc, TRUE);
    gtk_widget_set_margin_start(content, 20);
    gtk_widget_set_margin_end(content, 20);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), content);
    g_card_scroll[about] = sc;
    add(p, sc);
    return p;
}

static GtkWidget *card_buttons(GtkWidget *a, GtkWidget *b, GtkWidget *c)
{
    GtkWidget *r = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(r), GTK_SELECTION_NONE);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(r), 12);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(r), 10);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(r), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(r), 3);
    GtkWidget *bs[] = { a, b, c };
    for (int i = 0; i < 3 && bs[i]; i++) {
        gtk_widget_set_size_request(bs[i], 160, 34);
        gtk_flow_box_append(GTK_FLOW_BOX(r), bs[i]);
    }
    gtk_widget_set_halign(r, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(r, 30);
    return r;
}

static GtkWidget *page_help(void)
{
    static const char *const what[][2] = {
        { "Home", "Device, GPS and PLL status, and the running frequency plan." },
        { "Dashboard", "Status and every plot and graph on one screen." },
        { "Sky plot", "Where the satellites are, coloured by network." },
        { "Satellites", "Signal strength of each satellite, and antenna tests to compare places." },
        { "History", "Signal and drift graphs, and CSV recording." },
        { "Stability", "Time locked and losses from a day to 5 years; Allan deviation and drift." },
        { "Position", "Heat map or scatter of position fixes, and the position survey." },
        { "X-Y plot", "Any history value plotted against another." },
        { "Frequency", "Output, frequency plans, presets, your own frequencies and profiles." },
        { "NMEA server", "Position and time for other programs, with the address." },
        { "Automation", "Status for monitoring tools, UBX bridge and automatic profiles." },
        { "Alerts", "What is reported and how, still-running message, reports, output off after a long loss of lock." },
        { "Events", "What has happened: start, losses, alerts and changes of the settings." },
        { "NTP server", "Experimental and unsupported; shown only when ticked on Settings." },
        { "Terminal", "Every lbe-mini-gpsdo-control-cli command." } };
    GtkWidget *c = vbox(0);
    gtk_widget_set_size_request(c, 640, -1);
    gtk_widget_set_halign(c, GTK_ALIGN_START);
    add(c, section("Pages"));
    GtkWidget *g = vbox(10);                  /* rows of boxes, not a grid: a grid of wrapping labels told GTK a
                                                 minimum height above its natural one */
    for (int i = 0; i < (int)(sizeof what / sizeof what[0]); i++) {
        GtkWidget *row = hbox(20);
        GtkWidget *n = mklabel(what[i][0], 0);
        gtk_widget_add_css_class(n, "head");
        gtk_widget_set_size_request(n, 114, -1);
        gtk_widget_set_valign(n, GTK_ALIGN_START);
        add(row, n);
        GtkWidget *w = wrap(what[i][1], 0, NULL);
        gtk_widget_set_hexpand(w, TRUE);
        add(row, w);
        add(g, row);
    }
    add(c, g);
    GtkWidget *e = wrap("Enlarge on a chart, or a double-click, opens it in its own window (Esc closes it, F11 fills the screen). "
                        "A click on a Dashboard card opens its page.", 1, NULL);
    gtk_widget_set_margin_top(e, 14);
    add(c, e);
    add(c, rule());
    GtkWidget *d = wrap("The help guide has pictures and every command in full.", 1, NULL);
    gtk_widget_set_margin_bottom(d, 18);
    add(c, d);
    GtkWidget *hg = button("Open help guide", G_CALLBACK(on_help_guide), NULL), *cl = button("Command list", G_CALLBACK(on_cmdlist), NULL);
    name(hg, "help-guide");
    name(cl, "help-commands");
    add(c, card_buttons(hg, cl, NULL));
    GtkWidget *outer = hbox(0);               /* in a row, as on About: a column straight in the scroller made GTK
                                                 measure its width for the window's height on a page switch */
    add(outer, c);
    return card_page(0, outer);
}

static GtkWidget *page_about(void)
{
    GtkWidget *outer = hbox(40);
    char *lf = logo_file();
    GtkWidget *logo = lf ? gtk_picture_new_for_filename(lf) : gtk_image_new_from_icon_name(APP_ID);
    g_free(lf);
    if (GTK_IS_PICTURE(logo)) gtk_picture_set_content_fit(GTK_PICTURE(logo), GTK_CONTENT_FIT_CONTAIN);
    else gtk_image_set_pixel_size(GTK_IMAGE(logo), 160);
    gtk_widget_set_size_request(logo, 160, 160);
    gtk_widget_set_valign(logo, GTK_ALIGN_START);
    gtk_widget_set_margin_top(logo, 34);
    name(logo, "about-logo");
    add(outer, logo);
    GtkWidget *c = vbox(0);
    gtk_widget_set_size_request(c, 600, -1);
    gtk_widget_set_margin_top(c, 34);
    add(c, wrap("LBE-Mini GPSDO Control " MINIGPS_VERSION, 0, "big"));
    add(c, wrap("for Leo Bodnar Mini Precision GPS Reference Clock", 1, "sub"));
    GtkWidget *t = wrap("Free, open-source desktop app and command-line tool for the device: frequency settings, GPS and "
                        "satellite status, history, stability and plots, NMEA and status servers, and alert actions.", 0, NULL);
    gtk_widget_set_margin_top(t, 16);
    gtk_widget_set_margin_bottom(t, 18);
    add(c, t);
    add(c, wrap("Version " MINIGPS_VERSION "  \xC2\xB7  released " MINIGPS_RELEASED, 1, NULL));
    char plat[200];
    snprintf(plat, sizeof plat, "GTK %u.%u (" MINIGPS_PLATFORM ")  \xC2\xB7  not made or endorsed by Leo Bodnar Electronics",
             gtk_get_major_version(), gtk_get_minor_version());
    GtkWidget *pl = wrap(plat, 1, NULL);
    gtk_widget_set_margin_top(pl, 4);
    add(c, pl);
    add(c, section("Credits"));
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 14);
    gtk_grid_set_column_spacing(GTK_GRID(g), 20);
    static const char *const credits[][2] = { { "Author", "Martin Niec" },
        { "Company", "Stratuo \xC2\xB7 <a href=\"https://www.stratuo.com\">www.stratuo.com</a>" },
        { "Copyright", "Copyright \xC2\xA9 2026 Martin Niec, Stratuo" } };
    for (int i = 0; i < 3; i++) {
        GtkWidget *k = mklabel(credits[i][0], 1);
        gtk_widget_set_size_request(k, 114, -1);
        gtk_grid_attach(GTK_GRID(g), k, 0, i, 1, 1);
        GtkWidget *v = mklabel("", 0);
        gtk_label_set_markup(GTK_LABEL(v), credits[i][1]);
        gtk_grid_attach(GTK_GRID(g), v, 1, i, 1, 1);
    }
    add(c, g);
    add(c, section("License"));
    GtkWidget *lic = mklabel("", 0);
    gtk_label_set_markup(GTK_LABEL(lic), "Licensed under the <a href=\"license\">BSD 3-Clause License</a>\n(BSD-3-Clause), open source.");
    g_signal_connect(lic, "activate-link", G_CALLBACK(on_license_link), NULL);
    add(c, lic);
    GtkWidget *asis = wrap("Provided \"as is\". No warranty of accuracy or completeness.", 1, NULL);
    gtk_widget_set_margin_top(asis, 10);
    add(c, asis);
    add(c, section("Privacy"));
    char priv[2200];
    snprintf(priv, sizeof priv, "Nothing is sent to the author or anyone else, and there are no analytics or advertising. The network "
             "is used only by the servers on the NMEA server, Automation and NTP pages when you switch them on, by a webhook you "
             "set up, and by your browser when you open a web link. Programs that connect to the NMEA server receive your "
             "position, unless its Position setting leaves it out; the UBX bridge always passes it on. While \"Hide the position\" is "
             "on (Settings), neither gives it away. History is saved only on "
             "this computer, in %s (or by the background service, in its own folder, while that has the device), with the average "
             "position of your fixes.",
             g_hist_dir[0] ? g_hist_dir : "your data folder");
    add(c, wrap(priv, 0, NULL));
    add(outer, c);

    GtkWidget *col = vbox(0);
    add(col, outer);
    add(col, rule());
    char where[1200];
    snprintf(where, sizeof where, "Settings are kept in %s.", g_conf_path);
    GtkWidget *w = wrap(where, 1, NULL);
    gtk_label_set_selectable(GTK_LABEL(w), TRUE);
    gtk_widget_set_margin_bottom(w, 18);
    add(col, w);
    GtkWidget *s = button("Visit website", G_CALLBACK(on_site), NULL), *l = button("View license", G_CALLBACK(on_license), NULL),
              *d = button("Copy diagnostics", G_CALLBACK(on_diag), NULL);
    name(s, "about-site");
    name(l, "about-license");
    name(d, "about-diag");
    GtkWidget *cb = card_buttons(s, l, d), *st = button("Self-test", G_CALLBACK(on_selftest), NULL);
    name(st, "about-selftest");
    gtk_widget_set_tooltip_text(st, "Checks the device, its signals and this computer for 20 seconds; it changes nothing");
    gtk_widget_set_size_request(st, 160, 34);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(cb), 4);
    gtk_flow_box_append(GTK_FLOW_BOX(cb), st);
    add(col, cb);
    return card_page(1, col);
}
