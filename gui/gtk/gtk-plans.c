/*
 * gtk-plans.c - the GTK app's Frequency page beyond its first box: the preview, "Other plans...", "My frequencies" and
 *               the result line of a command that sets the output; also the work on other threads and the app's dialogs
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own).
 *
 * The core finds the plans (plan_find()); that can take a second when a value has none, so it runs on a thread of its
 * own. Every change is a command of the terminal ("set F --plan N -y"): the app has asked, the core checks what it
 * wrote and waits for the PLL on the command's thread. What it prints comes here as well, for the result line.
 */

static GtkWidget *mklabel(const char *s, int dim);
static GtkWidget *vbox(int gap);
static GtkWidget *hbox(int gap);
static GtkWidget *button(const char *s, GCallback cb, gpointer data);
static GtkWidget *entry(const char *text, int width, GCallback changed, gpointer data);
static void name(GtkWidget *w, const char *n);
static void add(GtkWidget *box, GtkWidget *w);
static void message(const char *title, const char *detail);
static void confirm(const char *title, const char *detail, const char *cmd);
static void enqueue(const char *cmd);
static void enqueue_as(const char *cmd, int change);
static void set_label(GtkWidget *w, const char *s);
static const char *freq_text(void);
static void on_calc(GtkButton *b, gpointer u);
static void layout_walk(GtkWidget *w, GtkWidget *top, FILE *f);
static int can_write(void);

/* ------------------------------------------------------------------ */
/* Work that may take a while: a thread of its own, then the main thread */
/* ------------------------------------------------------------------ */

typedef struct { void (*work)(gpointer), (*done)(gpointer); gpointer data; int keep; } bg_t;
static gint g_bg_keep;                    /* works that save something: the app waits for them before it ends */

static gboolean bg_idle(gpointer p)
{
    bg_t *b = p;
    b->done(b->data);                     /* looks at g_closed itself, and frees its data */
    g_free(b);
    return G_SOURCE_REMOVE;
}

static gpointer bg_thread(gpointer p)
{
    bg_t *b = p;
    int keep = b->keep;
    b->work(b->data);
    g_idle_add(bg_idle, b);
    if (keep) g_atomic_int_add(&g_bg_keep, -1);
    return NULL;
}

static void bg_run(void (*work)(gpointer), void (*done)(gpointer), gpointer data, int keep)
{
    bg_t *b = g_new(bg_t, 1);
    *b = (bg_t){ work, done, data, keep };
    if (keep) g_atomic_int_add(&g_bg_keep, 1);
    g_thread_unref(g_thread_new("work", bg_thread, b));
}

static void bg_wait(int ms)
{
    gint64 until = g_get_monotonic_time() + ms * G_TIME_SPAN_MILLISECOND;
    while (g_atomic_int_get(&g_bg_keep) > 0 && g_get_monotonic_time() < until) g_usleep(20000);
}

/* What a screen reader says for a control that has no text of its own. */
static void say_name(GtkWidget *w, const char *what)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, what, -1);
}

/* ------------------------------------------------------------------ */
/* The app's own dialogs: one at a time, Esc closes them                */
/* ------------------------------------------------------------------ */

static GtkWidget *g_dlg;

static void dlg_gone(GtkWidget *w, gpointer u) { (void)u; if (g_dlg == w) g_dlg = NULL; }
static void dlg_close(GtkWidget *b, gpointer u) { (void)b; (void)u; if (g_dlg) gtk_window_destroy(GTK_WINDOW(g_dlg)); }

static gboolean dlg_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType st, gpointer u)
{
    (void)k; (void)code; (void)st; (void)u;
    if (key != GDK_KEY_Escape) return FALSE;
    dlg_close(NULL, NULL);
    return TRUE;
}

static void touch_dialog(GtkWidget *d, GtkWidget *box, const char *title);

/* Returns the box for its content. */
static GtkWidget *dlg_new(const char *title, int w, int h)
{
    dlg_close(NULL, NULL);
    g_dlg = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(g_dlg), title);
    gtk_window_set_transient_for(GTK_WINDOW(g_dlg), GTK_WINDOW(g_win));
    gtk_window_set_modal(GTK_WINDOW(g_dlg), TRUE);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(g_dlg), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(g_dlg), w, h);
    gtk_widget_add_css_class(g_dlg, "main");
    g_signal_connect(g_dlg, "destroy", G_CALLBACK(dlg_gone), NULL);
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(dlg_key), NULL);
    gtk_widget_add_controller(g_dlg, k);
    GtkWidget *b = vbox(10);
    gtk_widget_add_css_class(b, "page");
    gtk_widget_set_margin_start(b, 16); gtk_widget_set_margin_end(b, 16);
    gtk_widget_set_margin_top(b, 12); gtk_widget_set_margin_bottom(b, 14);
    touch_dialog(g_dlg, b, title);
    return b;
}

/* The dialog's row of buttons, at its lower right. */
static GtkWidget *dlg_buttons(GtkWidget *box)
{
    GtkWidget *r = hbox(8);
    gtk_widget_set_halign(r, GTK_ALIGN_END);
    add(box, r);
    return r;
}

/* For the tests (GPSDO_GTK_LAYOUT): the open dialog's controls, by its own corner; and the number formats in use. */
static void layout_dialog(FILE *f)
{
    double x = 0, y = 0;
    const struct lconv *l = localeconv();
    fprintf(f, "locale 0 0 0 0 | number %s money %s\n", l->decimal_point, l->mon_decimal_point);
    if (!g_dlg || !gtk_widget_get_mapped(g_dlg)) return;
    gtk_native_get_surface_transform(GTK_NATIVE(g_dlg), &x, &y);
    fprintf(f, "dialog %.0f %.0f 0 0 | %s\n", x, y, gtk_window_get_title(GTK_WINDOW(g_dlg)));
    layout_walk(g_dlg, g_dlg, f);
}

/* ------------------------------------------------------------------ */
/* Finding plans                                                        */
/* ------------------------------------------------------------------ */

#define PLANS_LISTED 10
#define PLANS_MOST   20                   /* as "plans -n" and "set --plan" */

/* "+0.001 Hz (100.0 ppb)": how far the closest value that has a plan is from the wanted one. */
static void off_text(freq_t want, freq_t act, char *t, size_t n)
{
    double off = freq_diff(act, want), ppb = off / freq_hz(want) * 1e9;
    int k = want.den == 1 && act.den == 1 ? snprintf(t, n, "%+lld Hz", (long long)act.num - (long long)want.num) : snprintf(t, n, "%+.4g Hz", off);
    snprintf(t + k, n - (size_t)k, fabs(ppb) < 0.05 ? " (%.1g ppb)" : " (%.1f ppb)", ppb);
}

static int unpublished(freq_t f) { return freq_hz(f) < PUB_MIN || freq_diff(f, (freq_t){ PUB_MAX, 1 }) > 0; }

/* Any thread but the main one: it can take a second. nth: the plan's number, as in "set F --plan N". */
static void preview_text(const char *arg, int nth, char *t, size_t n)
{
    freq_t want, act;
    plan_t list[PLANS_MOST];
    char why[400], head[200], what[32] = "Preview";
    nth = nth < 1 ? 1 : nth > PLANS_MOST ? PLANS_MOST : nth;
    if (nth > 1) snprintf(what, sizeof what, "Preview of plan %d", nth);
    if (freq_check(arg, &want, why, sizeof why)) { snprintf(t, n, "Preview\n%s", why); return; }
    int found = plan_find(want, list, nth, &act);
    if (!found) { snprintf(t, n, "Preview\n  No plan found near %s Hz.", arg); return; }
    if (nth > found) { snprintf(t, n, "Preview\n  There are only %d plans for this frequency.", found); return; }
    if (unpublished(act)) snprintf(head, sizeof head, "%s: OUTSIDE published 400 Hz-810 MHz", what);
    else if (freq_same(act, want)) snprintf(head, sizeof head, "%s: exact, %s VCO range", what, list[nth - 1].pass == 1 ? "in-spec" : "extended");
    else {
        off_text(want, act, why, sizeof why);
        char *p = strstr(why, " (");                       /* "nearest is +1 Hz away (100.0 ppb)" */
        snprintf(head, sizeof head, "%s: nearest is %.*s away%s", what, (int)(p - why), why, p);
    }
    fmt_plan(t, n, head, &list[nth - 1]);
}

enum { FIND_PREVIEW, FIND_WRITE, FIND_LIST };
typedef struct { char arg[64]; int mode, n; freq_t want, act; plan_t p[PLANS_LISTED]; char preview[600]; } find_t;
static int g_finding;                     /* a write question or a list is being prepared */
static void plans_dialog(const find_t *f);

static void find_work(gpointer p)
{
    find_t *f = p;
    if (f->mode == FIND_PREVIEW) preview_text(f->arg, 1, f->preview, sizeof f->preview);
    else f->n = plan_find(f->want, f->p, f->mode == FIND_LIST ? PLANS_LISTED : 1, &f->act);
}

static void find_done(gpointer p)
{
    find_t *f = p;
    if (f->mode != FIND_PREVIEW) g_finding = 0;
    if (g_closed || g_closing) { g_free(f); return; }
    if (f->mode == FIND_PREVIEW) set_label(g_preview, f->preview);
    else if (!f->n) message("No plan was found near this frequency", f->arg);
    else if (f->mode == FIND_LIST) plans_dialog(f);
    else {
        char title[160], t[500], a[64], off[80], cmd[100];
        int k = snprintf(t, sizeof t, "The output changes frequency straight away.");
        if (!freq_same(f->want, f->act)) {
            freq_to_text(f->act, a, sizeof a);
            off_text(f->want, f->act, off, sizeof off);
            k += snprintf(t + k, sizeof t - (size_t)k, "\nThis value has no exact plan. The closest is %s Hz, off by %s.", a, off);
        }
        if (unpublished(f->act)) snprintf(t + k, sizeof t - (size_t)k, "\nThis is outside the published 400 Hz - 810 MHz.");
        snprintf(title, sizeof title, "Write a frequency plan for %s to the device?", f->arg);
        snprintf(cmd, sizeof cmd, "set %s -y", f->arg);
        confirm(title, t, cmd);
    }
    g_free(f);
}

/* Main thread. FIND_PREVIEW fills the preview, FIND_WRITE asks and writes, FIND_LIST shows the other plans. */
static void plans_ask(const char *arg, int mode)
{
    char why[400];
    find_t *f = g_new0(find_t, 1);
    snprintf(f->arg, sizeof f->arg, "%s", arg);
    f->mode = mode;
    if (mode != FIND_PREVIEW) {
        int bad = !*arg || g_finding;
        if (!*arg) gtk_widget_grab_focus(g_freq);
        else if (!bad && freq_check(arg, &f->want, why, sizeof why)) { message(why, NULL); bad = 1; }
        if (bad) { g_free(f); return; }
        g_finding = 1;
    }
    bg_run(find_work, find_done, f, 0);
}

/* ---- Other plans... ---- */

static GtkWidget *g_plan_list, *g_plan_write;
static struct { char arg[64], serial[192]; } g_plan_for;

static int same_plan(const plan_t *a, const plan_t *b)
{
    return a->gps_hz == b->gps_hz && a->n31 == b->n31 && a->n2_hs == b->n2_hs && a->n2_ls == b->n2_ls && a->n1_hs == b->n1_hs &&
           a->nc1_ls == b->nc1_ls && a->bw == b->bw;
}

static void plan_picked(GtkListBox *l, GtkListBoxRow *row, gpointer u)
{
    (void)l; (void)u;
    char t[40] = "Write to device";
    if (row) snprintf(t, sizeof t, "Write plan %d to device", gtk_list_box_row_get_index(row) + 1);
    gtk_button_set_label(GTK_BUTTON(g_plan_write), t);
    gtk_widget_set_sensitive(g_plan_write, row && can_write());
}

static void on_plan_write(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_plan_list));
    if (!row) return;
    char cmd[120];
    snprintf(cmd, sizeof cmd, "set %s --plan %d -y", g_plan_for.arg, gtk_list_box_row_get_index(row) + 1);
    dlg_close(NULL, NULL);
    if (!g_ui.connected || strcmp(g_plan_for.serial, g_ui.info.serial))
        message("Nothing was changed", "The device that was connected when the list came up is not there.");
    else enqueue_as(cmd, 1);
}

static void plans_dialog(const find_t *f)
{
    char t[500], a[64], off[80], c[4][32];
    snprintf(g_plan_for.arg, sizeof g_plan_for.arg, "%s", f->arg);
    snprintf(g_plan_for.serial, sizeof g_plan_for.serial, "%s", g_ui.info.serial);
    GtkWidget *in = dlg_new("Other plans", 720, 420);
    freq_to_text(f->act, a, sizeof a);
    int k = f->n == 1 ? snprintf(t, sizeof t, "The only plan for %s Hz.", a) :
            snprintf(t, sizeof t, "%d plans for %s Hz, best first. They differ in the frequency that the GPS receiver gives the PLL.", f->n, a);
    if (!freq_same(f->want, f->act)) {
        off_text(f->want, f->act, off, sizeof off);
        snprintf(t + k, sizeof t - (size_t)k, "\n%s has no exact plan; this is the closest value, off by %s.", f->arg, off);
    }
    GtkWidget *l = mklabel(t, 0);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    name(l, "dlg-plans-head");
    add(in, l);
    GtkWidget *cols = mklabel("", 1);
    snprintf(t, sizeof t, "%2s  %-14s %-13s %-13s %-14s %s", "No", "GPS reference", "N2", "N1", "Fosc", "VCO range");
    set_label(cols, t);
    gtk_widget_add_css_class(cols, "mono");
    gtk_widget_set_margin_start(cols, 9);
    add(in, cols);
    g_plan_list = gtk_list_box_new();
    gtk_widget_add_css_class(g_plan_list, "clients");
    say_name(g_plan_list, "Frequency plans, best first");
    name(g_plan_list, "dlg-plans");
    int here = -1;
    for (int i = 0; i < f->n; i++) {
        const plan_t *p = &f->p[i];
        const char *range = p->pass == 1 ? "in-spec" : "extended";
        int same = g_ui.connected && g_ui.have_cfg && same_plan(p, &g_ui.plan);
        if (same) here = i;
        snprintf(c[0], sizeof c[0], "%u Hz", p->gps_hz);
        snprintf(c[1], sizeof c[1], "%u x %u", p->n2_hs, p->n2_ls);
        snprintf(c[2], sizeof c[2], "%u x %u", p->n1_hs, p->nc1_ls);
        snprintf(c[3], sizeof c[3], "%.6f GHz", plan_fosc(p) / 1e9);
        snprintf(t, sizeof t, "%2d  %-14s %-13s %-13s %-14s %s%s", i + 1, c[0], c[1], c[2], c[3], range, same ? ", in the device" : "");
        GtkWidget *row = gtk_list_box_row_new(), *rl = mklabel(t, 0);
        char rn[24];
        snprintf(rn, sizeof rn, "dlg-plan%d", i + 1);
        name(rl, rn);
        gtk_widget_add_css_class(rl, "mono");
        gtk_widget_set_margin_start(rl, 6);
        gtk_widget_set_margin_top(rl, 3); gtk_widget_set_margin_bottom(rl, 3);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), rl);
        snprintf(t, sizeof t, "Plan %d: GPS reference %s, N2 %s, N1 %s, Fosc %s, %s%s", i + 1, c[0], c[1], c[2], c[3], range, same ? ", in the device" : "");
        say_name(row, t);
        gtk_list_box_append(GTK_LIST_BOX(g_plan_list), row);
    }
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), g_plan_list);
    gtk_widget_set_vexpand(sc, TRUE);
    add(in, sc);
    snprintf(t, sizeof t, !g_ui.connected ? "No device is connected: nothing can be written." : !can_write() ?
             "Read-only: nothing can be written." : g_ui.via ?
             "The output changes frequency straight away. The change goes through %s, which has the device." :
             "The output changes frequency straight away.", holder_name());
    l = mklabel(t, 1);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    add(in, l);
    GtkWidget *r = dlg_buttons(in), *no = button("Cancel", G_CALLBACK(dlg_close), NULL);
    g_plan_write = button("Write to device", G_CALLBACK(on_plan_write), NULL);
    name(no, "dlg-cancel");
    name(g_plan_write, "dlg-write");
    add(r, no);
    add(r, g_plan_write);
    g_signal_connect(g_plan_list, "row-selected", G_CALLBACK(plan_picked), NULL);
    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_plan_list), here < 0 ? 0 : here);
    gtk_list_box_select_row(GTK_LIST_BOX(g_plan_list), row);
    gtk_window_present(GTK_WINDOW(g_dlg));
    gtk_widget_grab_focus(GTK_WIDGET(row));
}

static void on_plans(GtkButton *b, gpointer u) { (void)b; (void)u; plans_ask(freq_text(), FIND_LIST); }

static GtkWidget *plans_button(void)
{
    GtkWidget *b = button("Other plans...", G_CALLBACK(on_plans), NULL);
    gtk_widget_set_tooltip_text(b, "Different dividers for the same frequency, to choose from");
    name(b, "other-plans");
    return b;
}

/* ------------------------------------------------------------------ */
/* My frequencies                                                       */
/* ------------------------------------------------------------------ */

static fav_t g_favs[FAV_MAX];
static int g_nfav;
static GtkWidget *g_fav_box, *g_fav_name[FAV_MAX], *g_fav_freq[FAV_MAX], *g_fav_why;

static void on_fav(GtkButton *b, gpointer u)
{
    (void)b;
    int i = GPOINTER_TO_INT(u);
    if (i >= g_nfav) return;
    gtk_editable_set_text(GTK_EDITABLE(g_freq), g_favs[i].freq);
    on_calc(NULL, NULL);
}

static void favs_shown(void)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(g_fav_box))) gtk_box_remove(GTK_BOX(g_fav_box), c);
    for (int i = 0; i < g_nfav; i++) {
        char t[200], n[16];
        GtkWidget *b = button("", G_CALLBACK(on_fav), GINT_TO_POINTER(i)), *l = gtk_label_new(g_favs[i].name);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_button_set_child(GTK_BUTTON(b), l);
        snprintf(t, sizeof t, "%.100s: %.31s", g_favs[i].name, g_favs[i].freq);
        gtk_widget_set_tooltip_text(b, t);
        say_name(b, t);
        snprintf(n, sizeof n, "fav%d", i + 1);
        name(b, n);
        name(l, n);                       /* its text, for the tests */
        add(g_fav_box, b);
    }
    if (!g_nfav) add(g_fav_box, mklabel("No buttons yet.", 1));
}

static void on_favs_save(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    fav_t f[FAV_MAX];
    int n = 0;
    char t[600], why[400], s[2048];
    memset(f, 0, sizeof f);
    for (int i = 0; i < FAV_MAX; i++) {
        char *nm = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(g_fav_name[i])))), *fr = g_strdup(gtk_editable_get_text(GTK_EDITABLE(g_fav_freq[i])));
        char *q = fr;
        for (char *p = fr; *p; p++) if (*p != ' ') *q++ = *p;          /* "10 MHz", as in the frequency box */
        *q = 0;
        int used = *nm || *fr, bad = strlen(nm) >= sizeof f[n].name || strlen(fr) >= sizeof f[n].freq;
        if (used && !bad) {
            strcpy(f[n].name, nm);
            strcpy(f[n].freq, fr);
        }
        if (bad) snprintf(why, sizeof why, "The text is too long.");
        else if (used) bad = !fav_ok(&f[n], why, sizeof why);
        GtkWidget *wrong = !*nm || strlen(nm) >= sizeof f[n].name ? g_fav_name[i] : g_fav_freq[i];
        g_free(nm);
        g_free(fr);
        if (bad) {
            snprintf(t, sizeof t, "Button %d: %s", i + 1, why);
            set_label(g_fav_why, t);
            gtk_widget_grab_focus(wrong);
            return;
        }
        if (used) n++;
    }
    if (favs_text(f, n, s, sizeof s)) { set_label(g_fav_why, "The names and frequencies are too long together."); return; }
    conf_set_str("favourites", s);
    memcpy(g_favs, f, sizeof f);
    g_nfav = n;
    favs_shown();
    dlg_close(NULL, NULL);
    if (g_conf_bad) message("The buttons were not saved", "They stay until this app ends. The settings file cannot be written.");
}

static void on_favs_edit(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    GtkWidget *in = dlg_new("My frequencies", 460, -1), *g = gtk_grid_new();
    GtkWidget *l = mklabel("Up to six buttons. The frequency is typed as in the frequency box: 10M, 28.8M, 1000.5, or a period such as "
                           "100us. A row left empty gives no button.", 0);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 58);
    add(in, l);
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    gtk_grid_attach(GTK_GRID(g), mklabel("Name", 1), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), mklabel("Frequency", 1), 2, 0, 1, 1);
    for (int i = 0; i < FAV_MAX; i++) {
        char t[40];
        g_fav_name[i] = entry(i < g_nfav ? g_favs[i].name : "", 220, NULL, NULL);
        g_fav_freq[i] = entry(i < g_nfav ? g_favs[i].freq : "", 140, NULL, NULL);
        gtk_entry_set_max_length(GTK_ENTRY(g_fav_name[i]), FAV_NAME);
        gtk_entry_set_max_length(GTK_ENTRY(g_fav_freq[i]), (int)sizeof g_favs[0].freq - 1);
        gtk_widget_set_hexpand(g_fav_name[i], TRUE);
        snprintf(t, sizeof t, "Name of button %d", i + 1);
        say_name(g_fav_name[i], t);
        snprintf(t, sizeof t, "Frequency of button %d", i + 1);
        say_name(g_fav_freq[i], t);
        snprintf(t, sizeof t, "dlg-fav-name%d", i + 1);
        name(g_fav_name[i], t);
        snprintf(t, sizeof t, "dlg-fav-freq%d", i + 1);
        name(g_fav_freq[i], t);
        snprintf(t, sizeof t, "%d", i + 1);
        gtk_grid_attach(GTK_GRID(g), mklabel(t, 1), 0, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(g), g_fav_name[i], 1, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(g), g_fav_freq[i], 2, i + 1, 1, 1);
    }
    add(in, g);
    g_fav_why = mklabel("", 0);
    gtk_widget_add_css_class(g_fav_why, "warn");
    gtk_label_set_wrap(GTK_LABEL(g_fav_why), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(g_fav_why), 58);
    name(g_fav_why, "dlg-why");
    add(in, g_fav_why);
    GtkWidget *r = dlg_buttons(in), *no = button("Cancel", G_CALLBACK(dlg_close), NULL), *ok = button("Save", G_CALLBACK(on_favs_save), NULL);
    name(no, "dlg-cancel");
    name(ok, "dlg-save");
    add(r, no);
    add(r, ok);
    gtk_window_set_default_widget(GTK_WINDOW(g_dlg), ok);
    for (int i = 0; i < FAV_MAX; i++) {                                /* Enter saves */
        gtk_entry_set_activates_default(GTK_ENTRY(g_fav_name[i]), TRUE);
        gtk_entry_set_activates_default(GTK_ENTRY(g_fav_freq[i]), TRUE);
    }
    gtk_window_present(GTK_WINDOW(g_dlg));
}

static GtkWidget *favs_box(void)
{
    GtkWidget *fr = gtk_frame_new("My frequencies"), *v = vbox(8), *e;
    gtk_widget_set_margin_start(v, 12); gtk_widget_set_margin_end(v, 12);
    gtk_widget_set_margin_top(v, 6); gtk_widget_set_margin_bottom(v, 12);
    g_fav_box = vbox(6);
    add(v, g_fav_box);
    e = button("Edit...", G_CALLBACK(on_favs_edit), NULL);
    gtk_widget_set_tooltip_text(e, "Names and frequencies of these buttons");
    say_name(e, "Edit my frequencies");
    name(e, "favs-edit");
    add(v, e);
    gtk_frame_set_child(GTK_FRAME(fr), v);
    gtk_widget_set_size_request(fr, 180, -1);
    gtk_widget_set_valign(fr, GTK_ALIGN_START);
    char *s = g_key_file_get_string(g_conf, "settings", "favourites", NULL);
    g_nfav = favs_parse(s, g_favs);
    g_free(s);
    favs_shown();
    return fr;
}

/* ------------------------------------------------------------------ */
/* What a command prints, for the result line and the self-test          */
/* ------------------------------------------------------------------ */

static GThread *g_job_thread;             /* the command's thread, while its text is wanted here */
static char g_job_kind;                   /* 'R' result line, 'S' self-test; the first letter of each piece */

static void job_post(int what, const char *s)
{
    char *t = g_strdup_printf("%c%s", g_job_kind, s);
    ui_post(what, t);
    g_free(t);
}

static void job_begin(const char *cmd)
{
    static const char *const sets[] = { "set", "load", "output", "drive" };
    g_job_kind = !strcmp(cmd, "selftest") ? 'S' : 0;
    for (int i = 0; i < 4; i++) if (!strcmp(cmd, sets[i])) g_job_kind = 'R';
    if (!g_job_kind) return;
    g_job_thread = g_thread_self();
    job_post(UI_JOB_BEGIN, "");
}
static void job_text(const char *s)
{
    if (!g_job_kind || g_job_thread != g_thread_self()) return;
    if (g_job_kind == 'R') job_waits(s);
    job_post(UI_JOB_TEXT, s);
}
static void job_end(int rc)
{
    char t[16];
    if (!g_job_kind) return;
    snprintf(t, sizeof t, "%d", rc);
    job_post(UI_JOB_END, t);
    g_job_kind = 0;
    g_job_thread = NULL;
}

static GtkWidget *g_result;
static struct { char part[1024], all[1024], now[200]; } g_res;        /* a line not yet whole; the sentences; the progress */

static void result_line(char *s)
{
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\r')) *--e = 0;
    if (!*s) return;
    if (strstr(s, "not locked yet")) { snprintf(g_res.now, sizeof g_res.now, "%s", s + strspn(s, " ")); return; }
    g_res.now[0] = 0;
    if (*s == ' ') return;                                             /* the plan itself: it is in the terminal */
    if (e[-1] == ':') {                                                /* what leads to it; a sentence before that counts */
        while (e > s && !(e[-1] == '.' && *e == ' ')) e--;
        if (e == s) return;
        *e = 0;
    }
    char *w = strstr(g_res.all, "Waiting for the PLL");                 /* that has its answer now */
    if (w) *w = 0;
    size_t k = strlen(g_res.all);
    snprintf(g_res.all + k, sizeof g_res.all - k, "%s%s", k && g_res.all[k - 1] != ' ' ? " " : "", s);
}

static void result_shown(int what, const char *s)
{
    char t[1300];
    if (*s++ != 'R') return;
    if (what == UI_JOB_BEGIN) {
        memset(&g_res, 0, sizeof g_res);
        gtk_widget_remove_css_class(g_result, "warn");
        set_label(g_result, "Working...");
        gtk_widget_set_visible(g_result, TRUE);
        return;
    }
    if (what == UI_JOB_TEXT) {
        size_t k = strlen(g_res.part);
        snprintf(g_res.part + k, sizeof g_res.part - k, "%s", s);
        for (char *e; (e = strchr(g_res.part, '\n')); memmove(g_res.part, e + 1, strlen(e + 1) + 1)) { *e = 0; result_line(g_res.part); }
    } else result_line(g_res.part);
    snprintf(t, sizeof t, "%s%s%s", g_res.all, *g_res.now ? " " : "", g_res.now);
    if (!*t && what == UI_JOB_END) snprintf(t, sizeof t, atoi(s) ? "The command failed; see the terminal." : "Done.");
    if (*t) set_label(g_result, t);
    if (what != UI_JOB_END) return;
    if (atoi(s)) gtk_widget_add_css_class(g_result, "warn");
#if GTK_CHECK_VERSION(4, 14, 0)
    gtk_accessible_announce(GTK_ACCESSIBLE(g_result), t, GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
#endif
}

/* Under the plan's box: what became of the last change. */
static GtkWidget *result_label(void)
{
    gtk_label_set_wrap(GTK_LABEL(g_preview), TRUE);                    /* why a value cannot be used can be long */
    gtk_label_set_max_width_chars(GTK_LABEL(g_preview), 62);
    g_result = mklabel("", 0);
    gtk_label_set_wrap(GTK_LABEL(g_result), TRUE);
    gtk_label_set_selectable(GTK_LABEL(g_result), FALSE);
    gtk_widget_set_visible(g_result, FALSE);                           /* its line belongs to the terminal until then */
    name(g_result, "result");
    return g_result;
}
