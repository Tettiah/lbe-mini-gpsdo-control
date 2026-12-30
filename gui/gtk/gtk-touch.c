/* gtk-touch.c - the touch layout of the Pi app, made for a 7 inch screen of 1280 x 720 (8 pixels per mm): a menu of two columns that
   shows every page, controls about 6 mm high, bigger charts, a finger that scrolls, and room for the on-screen keyboard.
   Included by lbe-mini-gpsdo-control-gtk.c. Without it (g_touch 0) the window is the one for a mouse, unchanged.

   Raspberry Pi OS gives a touch screen "mouseEmulation": the app gets a pointer that presses, moves and lets go, no touch events, and
   GTK scrolls nothing for those. So the drag that scrolls is done here. The on-screen keyboard (squeekboard) stays behind a window
   that fills the screen, and takes half of the height from any other: the app gives up the full screen while something is typed. */

enum { TOUCH_AUTO, TOUCH_ON, TOUCH_OFF };
#define TOUCH_LOW 500                 /* a window lower than this has the keyboard under it: only the page is shown */
#define NO_KEYBOARD "gtk-im-context-simple"     /* a GtkText with this input method never calls the on-screen keyboard */

static GtkWidget *g_nav_sc, *g_tnav_sc, *g_tnav[PG_COUNT], *g_tnav_full, *g_page_sc, *g_statusbar, *g_done, *g_touch_dd, *g_full_btn;
static int g_full;                    /* the window fills the screen, or will again when the typing has ended */
static int g_typing, g_low;            /* something is typed; only the page is shown */
static guint g_typed;

/* A touch screen: a device whose places are those of the screen (INPUT_PROP_DIRECT, bit 1 of PROP). */
static int touch_found(void)
{
    const char *path = g_getenv("GPSDO_INPUT_DEVICES");              /* the tests' own list */
    char line[512];
    int found = 0;
    FILE *f = fopen(path && *path ? path : "/proc/bus/input/devices", "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "B: PROP=", 8)) continue;
        const char *low = strrchr(line, ' ');                        /* the lowest word is the last one */
        found |= strtoull(low && low > line + 7 ? low : line + 8, NULL, 16) >> 1 & 1;
    }
    fclose(f);
    return found;
}

static int touch_choice(void) { int t = conf_int("touch", TOUCH_AUTO); return t == TOUCH_ON || t == TOUCH_OFF ? t : TOUCH_AUTO; }
static int touch_wanted(void)
{
    int t = touch_choice();
    return t == TOUCH_ON || (t != TOUCH_OFF && touch_found());
}

/* Heights in px, on purpose: a finger does not grow with the text size. */
static const char touch_css[] =
    "button { min-height: 42px; padding: 4px 13px; }\n"
    "windowcontrols button { min-height: 34px; min-width: 34px; padding: 4px; }\n"
    "entry { min-height: 50px; }\n"
    "spinbutton { min-height: 50px; } spinbutton > text { min-height: 48px; } spinbutton > button { min-width: 50px; padding: 0; }\n"
    "checkbutton { min-height: 50px; } checkbutton check { min-width: 26px; min-height: 26px; -gtk-icon-size: 24px; margin-right: 4px; }\n"
    "popover listview > row, list.clients > row, columnview listview > row { min-height: 46px; }\n"
    ".small { font-size: 10pt; }\n"
    ".pill { font-size: 13pt; padding: 8px 10px; min-width: 150px; }\n"
    ".home label { font-size: 13pt; } .home label.pill { font-size: 14pt; }\n"
    ".tnav { padding: 4px; }\n"
    ".tnav button { border-radius: 8px; padding: 2px 4px; margin: 2px; min-height: 40px; }\n"
    ".tnav button label { font-size: 12pt; }\n";

/* ---- The menu ---- */

static void on_tnav(GtkButton *b, gpointer page) { (void)b; show_page(GPOINTER_TO_INT(page)); }

static void tnav_shown(void)
{
    if (!g_tnav_sc) return;
    for (int i = 0; i < PG_COUNT; i++) {
        if (i == g_page) gtk_widget_add_css_class(g_tnav[i], "on"); else gtk_widget_remove_css_class(g_tnav[i], "on");
        gtk_accessible_update_state(GTK_ACCESSIBLE(g_tnav[i]), GTK_ACCESSIBLE_STATE_SELECTED, i == g_page, -1);
    }
}

/* Down the left column, then down the right one; the last cell is the full screen. Rows: as many as the pages shown need. */
static void tnav_place(void)
{
    if (!g_tnav_sc) return;
    GtkWidget *g = g_object_get_data(G_OBJECT(g_tnav_sc), "grid"), *cell[PG_COUNT + 1];
    int n = 0;
    for (int i = 0; i < PG_COUNT; i++) {
        gtk_widget_set_visible(g_tnav[i], i != PG_NTP || g_ntp_menu);
        if (i != PG_NTP || g_ntp_menu) cell[n++] = g_tnav[i];
    }
    cell[n++] = g_tnav_full;
    for (int i = 0; i < n; i++) {
        int rows = (n + 1) / 2;
        g_object_set(gtk_layout_manager_get_layout_child(gtk_widget_get_layout_manager(g), cell[i]), "column", i / rows, "row", i % rows, NULL);
    }
}

static void full_choose(int full);
static void on_full_cell(GtkButton *b, gpointer u) { (void)b; (void)u; full_choose(!g_full); }

static GtkWidget *tnav_new(void)
{
    GtkWidget *g = gtk_grid_new(), *sc = gtk_scrolled_window_new();
    gtk_widget_add_css_class(g, "tnav");
    gtk_widget_add_css_class(g, "nav");
    gtk_grid_set_row_homogeneous(GTK_GRID(g), TRUE);
    gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE);
    for (int i = 0; i <= PG_COUNT; i++) {
        GtkWidget *b = i < PG_COUNT ? button(pages[i].name, G_CALLBACK(on_tnav), GINT_TO_POINTER(i)) : button("Full screen", G_CALLBACK(on_full_cell), NULL);
        char t[40];
        gtk_button_set_has_frame(GTK_BUTTON(b), FALSE);
        gtk_label_set_justify(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(b))), GTK_JUSTIFY_CENTER);
        gtk_widget_set_vexpand(b, TRUE);
        gtk_widget_set_hexpand(b, TRUE);
        snprintf(t, sizeof t, "tnav-%s", i < PG_COUNT ? pages[i].key : "full");
        name(b, t);
        gtk_grid_attach(GTK_GRID(g), b, i / 10, i % 10, 1, 1);
        if (i < PG_COUNT) g_tnav[i] = b; else g_tnav_full = b;
    }
    gtk_widget_set_size_request(g, 248, -1);
    gtk_widget_set_hexpand(g, FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), g);
    gtk_widget_set_hexpand(sc, FALSE);
    g_object_set_data(G_OBJECT(sc), "grid", g);
    g_tnav_sc = sc;
    tnav_place();
    return sc;
}

/* ---- A finger scrolls ---- */

/* spin, focus: what the press is about to change, put back when it turns out to scroll */
typedef struct { GtkWidget *sc; double from, base, v, y; gint64 t; int on; guint fling; GtkWidget *spin, *focus; double value; } pull_t;

static int pressed_now(void)          /* the finger is on the screen */
{
    GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
    GdkDevice *d = seat ? gdk_seat_get_pointer(seat) : NULL;
    return d && gdk_device_get_modifier_state(d) & GDK_BUTTON1_MASK;
}

static GtkAdjustment *pull_adj(GtkWidget *sc) { return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)); }
static int pull_can(GtkWidget *sc)
{
    GtkAdjustment *a = pull_adj(sc);
    return gtk_adjustment_get_upper(a) - gtk_adjustment_get_lower(a) > gtk_adjustment_get_page_size(a) + 1;
}

static void fling_stop(pull_t *p)
{
    if (p->fling) gtk_widget_remove_tick_callback(p->sc, p->fling);
    p->fling = 0;
}

static gboolean fling_step(GtkWidget *sc, GdkFrameClock *c, gpointer data)
{
    pull_t *p = data;
    gint64 now = gdk_frame_clock_get_frame_time(c);
    double dt = (double)(now - p->t) / 1e6;
    p->t = now;
    if (dt < 0) dt = 0;
    if (dt > 0.1) dt = 0.1;
    GtkAdjustment *a = pull_adj(sc);
    double was = gtk_adjustment_get_value(a);
    gtk_adjustment_set_value(a, was + p->v * dt);
    p->v *= exp(-dt * 4);
    if (fabs(p->v) > 20 && (dt == 0 || gtk_adjustment_get_value(a) != was)) return G_SOURCE_CONTINUE;
    p->fling = 0;
    return G_SOURCE_REMOVE;
}

static void on_pull(GtkGestureDrag *g, double x, double y, gpointer data)
{
    pull_t *p = data;
    fling_stop(p);
    p->on = 0;
    GdkEvent *e = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(g));
    GdkDevice *d = e ? gdk_event_get_device(e) : NULL;
    int mine = g_touch && pull_can(p->sc) && !(d && gdk_device_get_source(d) == GDK_SOURCE_TOUCHSCREEN);      /* those GTK scrolls itself */
    for (GtkWidget *w = mine ? gtk_widget_pick(p->sc, x, y, GTK_PICK_DEFAULT) : NULL; w && w != p->sc; w = gtk_widget_get_parent(w))
        if (GTK_IS_SCROLLBAR(w) || (GTK_IS_SCROLLED_WINDOW(w) && pull_can(w))) { mine = 0; break; }              /* the innermost one that can */
    if (!mine) { gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_DENIED); return; }
    p->from = gtk_adjustment_get_value(pull_adj(p->sc));
    GtkWidget *w = gtk_widget_pick(p->sc, x, y, GTK_PICK_DEFAULT);
    GtkRoot *r = gtk_widget_get_root(p->sc);
    g_set_weak_pointer(&p->spin, w ? gtk_widget_get_ancestor(w, GTK_TYPE_SPIN_BUTTON) : NULL);
    g_set_weak_pointer(&p->focus, GTK_IS_WINDOW(r) ? gtk_window_get_focus(GTK_WINDOW(r)) : NULL);
    if (p->spin) p->value = gtk_spin_button_get_value(GTK_SPIN_BUTTON(p->spin));
}

static void on_pulled(GtkGestureDrag *g, double dx, double dy, gpointer data)
{
    pull_t *p = data;
    gint64 now = g_get_monotonic_time();
    if (!p->on) {
        if (fabs(dx) < 14 && fabs(dy) < 14) return;                  /* still a tap */
        if (fabs(dx) > fabs(dy)) { gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_DENIED); return; }
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);          /* what is under the finger is not pressed */
        p->on = 1; p->base = p->y = dy; p->v = 0; p->t = now;
        GtkRoot *r = gtk_widget_get_root(p->sc);
        if (p->spin && gtk_spin_button_get_value(GTK_SPIN_BUTTON(p->spin)) != p->value) gtk_spin_button_set_value(GTK_SPIN_BUTTON(p->spin), p->value);
        if (GTK_IS_WINDOW(r) && gtk_window_get_focus(GTK_WINDOW(r)) != p->focus) gtk_window_set_focus(GTK_WINDOW(r), p->focus);
    }
    if (now - p->t >= 8000) {
        p->v = 0.4 * p->v + 0.6 * -(dy - p->y) * 1e6 / (double)(now - p->t);
        p->y = dy; p->t = now;
    }
    gtk_adjustment_set_value(pull_adj(p->sc), p->from - (dy - p->base));
}

static void on_pull_end(GtkGestureDrag *g, double dx, double dy, gpointer data)
{
    (void)g; (void)dx; (void)dy;
    pull_t *p = data;
    if (!p->on) return;
    p->on = 0;
    if (g_get_monotonic_time() - p->t > 90000 || fabs(p->v) < 120) return;                 /* it had come to rest */
    p->v = CLAMP(p->v, -5000, 5000);
    p->t = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(p->sc));
    p->fling = gtk_widget_add_tick_callback(p->sc, fling_step, p, NULL);
}

/* ---- The on-screen keyboard ---- */

static GtkText *text_typed(GtkWindow *w)
{
    GtkWidget *f = w ? gtk_window_get_focus(w) : NULL;
    if (!f || !GTK_IS_TEXT(f) || !gtk_editable_get_editable(GTK_EDITABLE(f))) return NULL;
    char *im = NULL;
    g_object_get(f, "im-module", &im, NULL);
    int none = !g_strcmp0(im, NO_KEYBOARD);
    g_free(im);
    return none ? NULL : GTK_TEXT(f);
}

/* + and - of a number give it the focus: the keyboard comes only when the number itself is touched. */
static void on_spin_press(GtkGestureClick *g, int n, double x, double y, gpointer text)
{
    (void)g; (void)n; (void)x; (void)y;
    if (!g_touch) return;
    char *im = NULL;
    g_object_get(text, "im-module", &im, NULL);
    if (im) {
        GtkRoot *r = gtk_widget_get_root(text);
        if (GTK_IS_WINDOW(r) && gtk_window_get_focus(GTK_WINDOW(r)) == text) gtk_window_set_focus(GTK_WINDOW(r), NULL);
        g_object_set(text, "im-module", NULL, NULL);
    }
    g_free(im);
}
static void on_spin_leave(GtkEventControllerFocus *f, gpointer text) { (void)f; if (g_touch) g_object_set(text, "im-module", NO_KEYBOARD, NULL); }

/* Every scroller that holds w brings it into view. */
static void touch_show(GtkWidget *w)
{
    graphene_rect_t r;
    if (!w) return;
    if (GTK_IS_TEXT(w) && gtk_widget_get_parent(w)) w = gtk_widget_get_parent(w);
    for (GtkWidget *p = gtk_widget_get_parent(w); p; p = gtk_widget_get_parent(p)) {
        GtkWidget *view = GTK_IS_SCROLLED_WINDOW(p) ? gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(p)) : NULL;
        GtkWidget *in = view && GTK_IS_VIEWPORT(view) ? gtk_viewport_get_child(GTK_VIEWPORT(view)) : NULL;
        if (in && gtk_widget_compute_bounds(w, in, &r)) gtk_adjustment_clamp_page(pull_adj(p), r.origin.y - 8, r.origin.y + r.size.height + 8);
    }
}

static void touch_low_now(void)
{
    gtk_widget_set_visible(g_tnav_sc, g_touch && !g_low);
    gtk_widget_set_visible(g_statusbar, !g_low);
    gtk_widget_set_visible(g_title, !g_touch || g_low);
    gtk_widget_set_visible(g_done, g_low);
    gtk_widget_set_visible(g_term_hint, !g_touch);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(g_term_sc), !g_touch ? -1 : g_low ? 60 : 200);
}

/* Only the page is shown while the keyboard takes its half, not on a screen that is small by itself. It waits for the finger to leave:
   what is being pressed must not move away. */
static int g_height;
static guint g_low_wait;
static gboolean low_check(gpointer u)
{
    (void)u;
    if (!g_closed && pressed_now()) return G_SOURCE_CONTINUE;
    g_low_wait = 0;
    int low = g_touch && g_typing && g_osk && g_height < TOUCH_LOW;
    if (g_closed || low == g_low) return G_SOURCE_REMOVE;
    g_low = low;
    touch_low_now();
    return G_SOURCE_REMOVE;
}
static void low_soon(void) { if (!g_low_wait) g_low_wait = g_timeout_add(30, low_check, NULL); }
static gboolean touch_show_now(gpointer win)
{
    if (!g_closed && (win == g_win || win == g_dlg)) touch_show((GtkWidget *)text_typed(win));
    return G_SOURCE_REMOVE;
}

static void on_touch_layout(GdkSurface *s, int w, int h, gpointer win)
{
    (void)s; (void)w;
    if (g_closed || !g_touch) return;
    if (win == g_win) { g_height = h; low_soon(); }
    if (h < TOUCH_LOW) g_timeout_add(120, touch_show_now, win);                /* once it is laid out */
}

static gboolean typing_over(gpointer u)
{
    (void)u;
    if (!g_closed && pressed_now()) return G_SOURCE_CONTINUE;         /* a button is being pressed: it stays there */
    g_typed = 0;
    if (g_closed || text_typed(GTK_WINDOW(g_win))) return G_SOURCE_REMOVE;
    g_typing = 0;
    if (g_touch && g_full) gtk_window_fullscreen(GTK_WINDOW(g_win));
    low_soon();
    return G_SOURCE_REMOVE;
}

/* The finger has left and the box still has the focus: it was a tap, not the beginning of a scroll. */
static guint g_begin;
static gboolean typing_begins(gpointer u)
{
    (void)u;
    if (!g_closed && pressed_now()) return G_SOURCE_CONTINUE;
    g_begin = 0;
    if (g_closed || !g_touch || g_typing || !text_typed(GTK_WINDOW(g_win))) return G_SOURCE_REMOVE;
    g_typing = 1;
    if (g_full && g_osk) gtk_window_unfullscreen(GTK_WINDOW(g_win));               /* it is maximised below that */
    low_soon();
    return G_SOURCE_REMOVE;
}

static void on_focus(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)o; (void)ps; (void)u;
    if (g_closed || !g_touch) return;
    if (!text_typed(GTK_WINDOW(g_win))) { if (g_typing && !g_typed) g_typed = g_timeout_add(250, typing_over, NULL); return; }
    if (!g_typing && !g_begin) g_begin = g_timeout_add(30, typing_begins, NULL);
}

/* labwc takes no "maximise" from a window that fills the screen: asked for again when that has ended, or the window would be a loose one
   with the half height that the keyboard once left it */
static void on_fullscreened(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (!g_closed && g_touch && !gtk_window_is_fullscreen(GTK_WINDOW(o))) gtk_window_maximize(GTK_WINDOW(o));
}

static void on_done(GtkButton *b, gpointer u) { (void)b; (void)u; gtk_window_set_focus(GTK_WINDOW(g_win), NULL); }

/* Enter ends the typing on the on-screen keyboard, and so does a touch beside every control. */
static gboolean typed_end(gpointer w)
{
    GtkRoot *r = gtk_widget_get_root(w);
    if (!g_closed && r && GTK_IS_WINDOW(r) && gtk_window_get_focus(GTK_WINDOW(r)) == w) gtk_window_set_focus(GTK_WINDOW(r), NULL);
    g_object_unref(w);
    return G_SOURCE_REMOVE;
}
static void on_text_enter(GtkText *t, gpointer u) { (void)u; if (g_touch && g_osk) g_idle_add(typed_end, g_object_ref(t)); }
static void on_beside(GtkGestureClick *g, int n, double x, double y, gpointer u)
{
    (void)n; (void)u;
    GtkWidget *me = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), *w = gtk_widget_pick(me, x, y, GTK_PICK_DEFAULT);
    GtkRoot *r = gtk_widget_get_root(me);
    if (!g_touch || !r || !GTK_IS_WINDOW(r) || !text_typed(GTK_WINDOW(r))) return;
    for (; w && w != me; w = gtk_widget_get_parent(w)) if (GTK_IS_EDITABLE(w)) return;
    gtk_window_set_focus(GTK_WINDOW(r), NULL);
}

static void osk_there(GDBusConnection *c, const char *n, const char *o, gpointer u) { (void)c; (void)n; (void)o; (void)u; g_osk = 1; }
static void osk_gone(GDBusConnection *c, const char *n, gpointer u) { (void)c; (void)n; (void)u; g_osk = 0; }

/* ---- What every window gets ---- */

/* Gives the scrollers, numbers and boxes below w what a finger needs; once each. It does nothing while g_touch is 0. */
static void touch_hook(GtkWidget *w)
{
    int first = !g_object_get_data(G_OBJECT(w), "touch-hook");
    g_object_set_data(G_OBJECT(w), "touch-hook", w);
    if (first && GTK_IS_SCROLLED_WINDOW(w)) {
        pull_t *p = g_new0(pull_t, 1);
        p->sc = w;
        GtkGesture *g = gtk_gesture_drag_new();
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE);
        g_signal_connect(g, "drag-begin", G_CALLBACK(on_pull), p);
        g_signal_connect(g, "drag-update", G_CALLBACK(on_pulled), p);
        g_signal_connect(g, "drag-end", G_CALLBACK(on_pull_end), p);
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
        g_object_set_data_full(G_OBJECT(w), "touch-pull", p, g_free);
    }
    if (GTK_IS_DROP_DOWN(w) && GTK_IS_POPOVER(gtk_widget_get_last_child(w)))         /* GTK's 400 px hide the last times without a hint */
        for (GtkWidget *c = gtk_popover_get_child(GTK_POPOVER(gtk_widget_get_last_child(w))); c; c = gtk_widget_get_next_sibling(c))
            for (GtkWidget *l = c; l; l = gtk_widget_get_last_child(l))
                if (GTK_IS_SCROLLED_WINDOW(l)) { gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(l), g_touch ? 600 : 400); break; }
    if (GTK_IS_SPIN_BUTTON(w)) {
        GtkEditable *t = gtk_editable_get_delegate(GTK_EDITABLE(w));
        if (t && first) {
            GtkGesture *g = gtk_gesture_click_new();
            gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE);
            g_signal_connect(g, "pressed", G_CALLBACK(on_spin_press), t);
            gtk_widget_add_controller(GTK_WIDGET(t), GTK_EVENT_CONTROLLER(g));
            GtkEventController *f = gtk_event_controller_focus_new();
            g_signal_connect(f, "leave", G_CALLBACK(on_spin_leave), t);
            gtk_widget_add_controller(GTK_WIDGET(t), f);
        }
        if (t) g_object_set(t, "im-module", g_touch ? NO_KEYBOARD : NULL, NULL);
    }
    if (first && GTK_IS_TEXT(w)) g_signal_connect_after(w, "activate", G_CALLBACK(on_text_enter), NULL);
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) touch_hook(c);
}

static void touch_beside(GtkWidget *w)
{
    GtkGesture *g = gtk_gesture_click_new();
    g_signal_connect(g, "released", G_CALLBACK(on_beside), NULL);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
}

/* A dialog of the app: it takes the whole screen but the keyboard's part, and what does not fit is scrolled. */
static gboolean dlg_no_focus(gpointer d) { if (d == g_dlg) gtk_window_set_focus(GTK_WINDOW(d), NULL); return G_SOURCE_REMOVE; }
static void on_dlg_map(GtkWidget *d, gpointer u)
{
    (void)u;
    touch_hook(d);
    g_idle_add(dlg_no_focus, d);                                       /* first the whole dialog, then the keyboard */
    g_signal_connect(gtk_native_get_surface(GTK_NATIVE(d)), "layout", G_CALLBACK(on_touch_layout), d);
}
static void touch_dialog(GtkWidget *d, GtkWidget *box, const char *title)
{
    if (!g_touch) { gtk_window_set_child(GTK_WINDOW(d), box); return; }
    GtkWidget *sc = gtk_scrolled_window_new(), *t = mklabel(title, 0);
    gtk_widget_add_css_class(t, "title");
    add(box, t);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), box);
    gtk_window_set_child(GTK_WINDOW(d), sc);
    gtk_window_set_decorated(GTK_WINDOW(d), FALSE);
    gtk_window_maximize(GTK_WINDOW(d));
    touch_beside(box);
    g_signal_connect(d, "map", G_CALLBACK(on_dlg_map), NULL);
}

/* The other windows, GTK's own to choose a file among them: their lists follow a finger too. */
static void on_top_map(GtkWidget *w, gpointer u) { (void)u; if (g_touch && w != g_win) touch_hook(w); }
static void on_tops(GListModel *l, guint at, guint gone, guint more, gpointer u)
{
    (void)gone; (void)u;
    for (guint i = 0; i < more; i++) {
        GtkWidget *w = g_list_model_get_item(l, at + i);
        if (w) { g_signal_connect_after(w, "map", G_CALLBACK(on_top_map), NULL); g_object_unref(w); }
    }
}

/* ---- On and off ---- */

static void full_choose(int full)
{
    g_full = g_touch && full;
    GtkWindow *w = GTK_WINDOW(g_win);
    if (g_touch) gtk_window_maximize(w);                               /* what is left when the full screen ends */
    if (g_full && !(g_typing && g_osk)) gtk_window_fullscreen(w); else gtk_window_unfullscreen(w);
    gtk_button_set_label(GTK_BUTTON(g_tnav_full), g_full ? "Leave\nfull screen" : "Full screen");
}

static void touch_apply(void)
{
    static GtkCssProvider *css;
    if (!css) {
        css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }
    gtk_css_provider_load_from_string(css, g_touch ? touch_css : "");
    GtkPolicyType p = g_touch ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER;
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_page_sc), p, p);
    gtk_stack_set_vhomogeneous(GTK_STACK(g_stack), !g_touch);
    gtk_stack_set_hhomogeneous(GTK_STACK(g_stack), !g_touch);
    gtk_widget_set_size_request(g_win, g_touch ? 640 : 1000, g_touch ? 200 : 640);
    gtk_widget_set_visible(g_nav_sc, !g_touch);
    if (!g_touch) g_low = g_typing = 0;
    touch_low_now();
    touch_hook(g_win);
    charts_refresh();
}

static void on_touch(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (g_updating) return;
    conf_set_int("touch", (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(o)));
    int was = g_touch;
    g_touch = touch_wanted();
    gtk_widget_set_sensitive(g_full_btn, g_touch);
    if (g_touch == was) return;
    touch_apply();
    full_choose(conf_int("full-screen", 1));
}

static void on_full(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    conf_set_int("full-screen", gtk_check_button_get_active(b));
    full_choose(gtk_check_button_get_active(b));
}

/* The rows of Settings. */
static GtkWidget *touch_rows(void)
{
    static const char *const names[] = { "Automatic", "On", "Off", NULL };
    GtkWidget *v = vbox(4), *r = hbox(8);
    g_touch_dd = dropdown(names, (guint)touch_choice(), G_CALLBACK(on_touch), NULL);
    say_name(g_touch_dd, "Touch layout");
    name(g_touch_dd, "touch");
    g_full_btn = check("Fill the screen", conf_int("full-screen", 1) != 0, G_CALLBACK(on_full), NULL);
    name(g_full_btn, "full-screen");
    gtk_widget_set_sensitive(g_full_btn, g_touch);
    add(r, g_touch_dd);
    add(r, g_full_btn);
    add(v, r);
    add(v, note("Large buttons and a large menu, for a small touch screen. Automatic: when a touch screen is found at the start.", 600));
    return v;
}

static void on_win_real(GtkWidget *w, gpointer u)
{
    (void)u;
    g_signal_connect(gtk_native_get_surface(GTK_NATIVE(w)), "layout", G_CALLBACK(on_touch_layout), w);
}

/* Once, before the window is shown. */
static void touch_start(void)
{
    g_bus_watch_name(G_BUS_TYPE_SESSION, "sm.puri.OSK0", G_BUS_NAME_WATCHER_FLAGS_NONE, osk_there, osk_gone, NULL, NULL);
    g_signal_connect(g_win, "realize", G_CALLBACK(on_win_real), NULL);
    g_signal_connect(g_win, "notify::focus-widget", G_CALLBACK(on_focus), NULL);
    g_signal_connect(g_win, "notify::fullscreened", G_CALLBACK(on_fullscreened), NULL);
    g_signal_connect(gtk_window_get_toplevels(), "items-changed", G_CALLBACK(on_tops), NULL);
    touch_apply();
    if (g_touch) full_choose(conf_int("full-screen", 1));
}
