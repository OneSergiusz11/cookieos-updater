#include "config.h"
#include "logger.h"
#include "updater.h"

#include <gtk/gtk.h>
#include <sys/stat.h>
#include <string.h>
#include <stdio.h>

/* ── CSS ───────────────────────────────────────────────────────────────────── */
static const char *CSS =
"window, .view { background-color: #0D1117; color: #E6EDF3; }"
"box, notebook > * { background-color: #0D1117; }"
".header { background-color: #161B22; border-bottom: 1px solid #30363D; padding: 12px 20px; }"
".card { background-color: #161B22; border: 1px solid #30363D; border-radius: 10px; padding: 14px 18px; }"
".ver-section { color: #8B949E; font-size: 10px; }"
".ver-value   { color: #58A6FF; font-size: 15px; font-weight: bold; }"
".status-ok   { color: #3FB950; font-size: 13px; font-weight: bold; }"
".status-warn { color: #D29922; font-size: 13px; font-weight: bold; }"
".status-err  { color: #F85149; font-size: 13px; font-weight: bold; }"
".title    { font-size: 20px; font-weight: bold; color: #E6EDF3; }"
".subtitle { font-size: 10px; color: #8B949E; letter-spacing: 2px; }"
".clock    { font-size: 11px; color: #8B949E; font-family: monospace; }"
".logpath  { font-size: 10px; color: #8B949E; padding: 2px 6px; }"
"textview { background-color: #010409; color: #79C0FF; font-family: monospace; font-size: 12px; }"
"textview.filelog { color: #8B949E; }"
"textview text { background-color: #010409; }"
"progressbar trough { background-color: #21262D; border-radius: 6px; min-height: 12px; }"
"progressbar progress { background-color: #58A6FF; border-radius: 6px; }"
".btn-check { background-color: #58A6FF; color: #000000; font-weight: bold;"
"  border-radius: 8px; padding: 8px 22px; border: none; }"
".btn-check:hover { background-color: #79C0FF; }"
".btn-check:disabled { background-color: #21262D; color: #8B949E; }"
".btn-update { background-color: #3FB950; color: #000000; font-weight: bold;"
"  border-radius: 8px; padding: 8px 22px; border: none; }"
".btn-update:hover { background-color: #56D364; }"
".btn-update:disabled { background-color: #21262D; color: #8B949E; }"
".btn-danger { background-color: transparent; color: #F85149; font-weight: bold;"
"  border-radius: 8px; padding: 8px 18px; border: 1px solid #F85149; }"
".btn-danger:hover { background-color: #2D1117; }"
".btn-small { background-color: transparent; color: #8B949E; border-radius: 6px;"
"  padding: 3px 12px; border: 1px solid #30363D; font-size: 11px; }"
".btn-small:hover { color: #E6EDF3; border-color: #58A6FF; }"
"notebook tab { background-color: #161B22; color: #8B949E; padding: 6px 16px; }"
"notebook tab:checked { background-color: #0D1117; color: #E6EDF3; }"
"separator { background-color: #30363D; min-width: 1px; min-height: 1px; }";

/* ── App state ─────────────────────────────────────────────────────────────── */
typedef struct {
    GtkApplication *app;
    GtkWindow      *window;
    GtkLabel       *clock_lbl;
    GtkLabel       *cur_ver_lbl;
    GtkLabel       *new_ver_lbl;
    GtkLabel       *date_lbl;
    GtkLabel       *status_lbl;
    GtkProgressBar *progress_bar;
    GtkLabel       *progress_lbl;
    GtkTextBuffer  *session_buf;
    GtkTextBuffer  *file_buf;
    GtkButton      *btn_check;
    GtkButton      *btn_update;
    GtkButton      *btn_clear_cache;
    ReleaseInfo    *release;
    Updater        *worker;
    guint           clock_source;
    guint           log_refresh_source;
} AppState;

static AppState *g_app = NULL;

/* ── Simple dialog ─────────────────────────────────────────────────────────── */
static void show_info_dialog(const char *title, const char *msg)
{
    GtkWidget *dlg = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dlg), title);
    gtk_window_set_modal(GTK_WINDOW(dlg), TRUE);
    gtk_window_set_transient_for(GTK_WINDOW(dlg), g_app->window);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 360, 140);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(vbox, 20); gtk_widget_set_margin_end(vbox, 20);
    gtk_widget_set_margin_top(vbox, 20); gtk_widget_set_margin_bottom(vbox, 20);
    gtk_window_set_child(GTK_WINDOW(dlg), vbox);

    GtkWidget *lbl = gtk_label_new(msg);
    gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_append(GTK_BOX(vbox), lbl);

    GtkWidget *btn = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(btn, "btn-check");
    gtk_widget_set_halign(btn, GTK_ALIGN_END);
    g_signal_connect_swapped(btn, "clicked", G_CALLBACK(gtk_window_destroy), dlg);
    gtk_box_append(GTK_BOX(vbox), btn);

    gtk_window_present(GTK_WINDOW(dlg));
}

/* ── Confirm dialog ────────────────────────────────────────────────────────── */
typedef struct { GtkWindow *dlg; GCallback ok_cb; gpointer ok_data; } ConfirmCtx;

static void on_confirm_yes(GtkButton *b, gpointer data)
{
    (void)b;
    ConfirmCtx *ctx = data;
    gtk_window_destroy(ctx->dlg);
    if (ctx->ok_cb) ((void(*)(gpointer))ctx->ok_cb)(ctx->ok_data);
    g_free(ctx);
}

static void on_confirm_no(GtkButton *b, gpointer data)
{
    (void)b;
    ConfirmCtx *ctx = data;
    gtk_window_destroy(ctx->dlg);
    g_free(ctx);
}

static void show_confirm_dialog(const char *title, const char *msg,
                                GCallback ok_cb, gpointer ok_data)
{
    GtkWidget *dlg = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dlg), title);
    gtk_window_set_modal(GTK_WINDOW(dlg), TRUE);
    gtk_window_set_transient_for(GTK_WINDOW(dlg), g_app->window);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 400, 160);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(vbox, 20); gtk_widget_set_margin_end(vbox, 20);
    gtk_widget_set_margin_top(vbox, 20); gtk_widget_set_margin_bottom(vbox, 20);
    gtk_window_set_child(GTK_WINDOW(dlg), vbox);

    GtkWidget *lbl = gtk_label_new(msg);
    gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_append(GTK_BOX(vbox), lbl);

    GtkWidget *brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(brow, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(vbox), brow);

    ConfirmCtx *ctx = g_new0(ConfirmCtx, 1);
    ctx->dlg     = GTK_WINDOW(dlg);
    ctx->ok_cb   = ok_cb;
    ctx->ok_data = ok_data;

    GtkWidget *bno  = gtk_button_new_with_label("Nie");
    gtk_widget_add_css_class(bno, "btn-small");
    g_signal_connect(bno,  "clicked", G_CALLBACK(on_confirm_no),  ctx);

    GtkWidget *byes = gtk_button_new_with_label("Tak");
    gtk_widget_add_css_class(byes, "btn-update");
    g_signal_connect(byes, "clicked", G_CALLBACK(on_confirm_yes), ctx);

    gtk_box_append(GTK_BOX(brow), bno);
    gtk_box_append(GTK_BOX(brow), byes);

    gtk_window_present(GTK_WINDOW(dlg));
}

/* ── Helpers ───────────────────────────────────────────────────────────────── */
static void append_log(GtkTextBuffer *buf, const char *line)
{
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_buffer_insert(buf, &end, line, -1);
    gtk_text_buffer_insert(buf, &end, "\n", -1);
}

static void set_busy(gboolean busy)
{
    gtk_widget_set_sensitive(GTK_WIDGET(g_app->btn_check), !busy);
    if (busy) {
        gtk_progress_bar_set_fraction(g_app->progress_bar, 0.0);
        gtk_label_set_text(g_app->progress_lbl, "Pracuje...");
    }
}

static void set_status(const char *text, const char *css_class)
{
    gtk_label_set_text(g_app->status_lbl, text);
    gtk_widget_remove_css_class(GTK_WIDGET(g_app->status_lbl), "status-ok");
    gtk_widget_remove_css_class(GTK_WIDGET(g_app->status_lbl), "status-warn");
    gtk_widget_remove_css_class(GTK_WIDGET(g_app->status_lbl), "status-err");
    gtk_widget_add_css_class(GTK_WIDGET(g_app->status_lbl), css_class);
}

static void refresh_file_log(void)
{
    char *contents = logger_read_all();
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(g_app->file_buf, &s, &e);
    char *current = gtk_text_buffer_get_text(g_app->file_buf, &s, &e, FALSE);
    if (g_strcmp0(contents, current) != 0)
        gtk_text_buffer_set_text(g_app->file_buf, contents, -1);
    g_free(contents);
    g_free(current);
}

/* ── Updater signal handlers ───────────────────────────────────────────────── */
static void on_log(Updater *u, const char *line, gpointer data)
{
    (void)u; (void)data;
    append_log(g_app->session_buf, line);
}

static void on_progress(Updater *u, int pct, const char *label, gpointer data)
{
    (void)u; (void)data;
    gtk_progress_bar_set_fraction(g_app->progress_bar, pct / 100.0);
    gtk_label_set_text(g_app->progress_lbl, label);
}

static void on_release_ready(Updater *u, ReleaseInfo *info, gpointer data)
{
    (void)u; (void)data;
    if (g_app->release) release_info_free(g_app->release);
    g_app->release = info;
    gtk_label_set_text(g_app->cur_ver_lbl,
        (info->current_version && info->current_version[0])
            ? info->current_version : "brak");
    gtk_label_set_text(g_app->new_ver_lbl, info->tag  ? info->tag  : "—");
    gtk_label_set_text(g_app->date_lbl,    info->date ? info->date : "—");
    if (info->up_to_date)
        set_status("System aktualny", "status-ok");
    else
        set_status("Dostepna aktualizacja!", "status-warn");
}

static void on_check_finished(Updater *u, gboolean ok, const char *msg, gpointer data)
{
    (void)u; (void)data;
    set_busy(FALSE);
    if (ok && g_app->release && !g_app->release->up_to_date
           && g_app->release->download_url && g_app->release->download_url[0]) {
        gtk_widget_set_sensitive(GTK_WIDGET(g_app->btn_update), TRUE);
    } else if (!ok) {
        set_status("Blad polaczenia", "status-err");
        char *m = g_strdup_printf("Blad: %s", msg ? msg : "");
        append_log(g_app->session_buf, m); g_free(m);
    }
}

static void on_update_finished(Updater *u, gboolean ok, const char *msg, gpointer data)
{
    (void)u; (void)data;
    set_busy(FALSE);
    refresh_file_log();
    if (ok) {
        char *s = g_strdup_printf("Zaktualizowano: %s", msg ? msg : "");
        set_status(s, "status-ok"); g_free(s);
        if (msg) gtk_label_set_text(g_app->cur_ver_lbl, msg);
        char *m = g_strdup_printf("CookieOS zaktualizowany do %s!\nLog: %s",
            msg ? msg : "", LOG_FILE);
        show_info_dialog("Aktualizacja zakonczona", m);
        g_free(m);
    } else {
        set_status("Blad aktualizacji", "status-err");
    }
}

/* ── do_check ──────────────────────────────────────────────────────────────── */
static void start_check(void)
{
    set_busy(TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(g_app->btn_update), FALSE);
    if (g_app->worker) g_object_unref(g_app->worker);
    g_app->worker = updater_new(UPDATER_ACTION_CHECK);
    g_signal_connect(g_app->worker, "log",           G_CALLBACK(on_log),           NULL);
    g_signal_connect(g_app->worker, "progress",      G_CALLBACK(on_progress),      NULL);
    g_signal_connect(g_app->worker, "release-ready", G_CALLBACK(on_release_ready), NULL);
    g_signal_connect(g_app->worker, "finished",      G_CALLBACK(on_check_finished),NULL);
    updater_start(g_app->worker);
}

static void on_check_btn(GtkButton *b, gpointer d) { (void)b; (void)d; start_check(); }
static gboolean do_check_cb(gpointer d) { (void)d; start_check(); return G_SOURCE_REMOVE; }

/* ── do_update ─────────────────────────────────────────────────────────────── */
static void start_update(gpointer data)
{
    (void)data;
    set_busy(TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(g_app->btn_update), FALSE);
    if (g_app->worker) g_object_unref(g_app->worker);
    g_app->worker = updater_new(UPDATER_ACTION_UPDATE);
    updater_set_release(g_app->worker, g_app->release);
    g_signal_connect(g_app->worker, "log",      G_CALLBACK(on_log),            NULL);
    g_signal_connect(g_app->worker, "progress", G_CALLBACK(on_progress),       NULL);
    g_signal_connect(g_app->worker, "finished", G_CALLBACK(on_update_finished),NULL);
    updater_start(g_app->worker);
}

static void on_update_btn(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    if (!g_app->release) return;
    char *msg = g_strdup_printf(
        "Zaktualizowac CookieOS do wersji %s?\n"
        "Cache: %s", g_app->release->tag, CACHE_DIR);
    show_confirm_dialog("Potwierdz aktualizacje", msg, G_CALLBACK(start_update), NULL);
    g_free(msg);
}

/* ── do_clear_cache ────────────────────────────────────────────────────────── */
static void do_clear(gpointer data)
{
    (void)data;
    char *cmd = g_strdup_printf("rm -rf '%s'/* 2>/dev/null; mkdir -p '%s'", CACHE_DIR, CACHE_DIR);
    g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);
    g_free(cmd);
    append_log(g_app->session_buf, "Cache wyczyszczony.");
    LOG_INFO("Cache cleared by user");
    gtk_label_set_text(g_app->progress_lbl, "Cache wyczyszczony.");
}

static void on_clear_cache_btn(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    gint64 total = 0;
    struct stat st;
    GDir *dir = g_dir_open(CACHE_DIR, 0, NULL);
    if (dir) {
        const char *e;
        while ((e = g_dir_read_name(dir))) {
            char *p = g_build_filename(CACHE_DIR, e, NULL);
            if (stat(p, &st) == 0) total += st.st_size;
            g_free(p);
        }
        g_dir_close(dir);
    }
    char *sz  = total > 0 ? g_strdup_printf("%.1f MB", total / 1048576.0) : g_strdup("0 B");
    char *msg = g_strdup_printf("Wyczyscic cache?\nSciezka: %s\nRozmiar: %s", CACHE_DIR, sz);
    g_free(sz);
    show_confirm_dialog("Wyczysc cache", msg, G_CALLBACK(do_clear), NULL);
    g_free(msg);
}

/* ── Log buttons ───────────────────────────────────────────────────────────── */
static void on_clear_session(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    gtk_text_buffer_set_text(g_app->session_buf, "", -1);
}
static void on_clear_file_log(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    FILE *f = fopen(LOG_FILE, "w"); if (f) fclose(f);
    LOG_INFO("Log file cleared by user");
    gtk_text_buffer_set_text(g_app->file_buf, "", -1);
}
static void on_refresh_file_log(GtkButton *b, gpointer d) { (void)b; (void)d; refresh_file_log(); }

/* ── Timers ────────────────────────────────────────────────────────────────── */
static gboolean tick_clock(gpointer d)
{
    (void)d;
    GDateTime *now = g_date_time_new_now_local();
    char *s = g_date_time_format(now, "%Y-%m-%d  %H:%M:%S");
    gtk_label_set_text(g_app->clock_lbl, s);
    g_free(s); g_date_time_unref(now);
    return G_SOURCE_CONTINUE;
}
static gboolean timer_refresh_log(gpointer d) { (void)d; refresh_file_log(); return G_SOURCE_CONTINUE; }

/* ── UI helpers ────────────────────────────────────────────────────────────── */
static GtkWidget *make_sep(void) { return gtk_separator_new(GTK_ORIENTATION_VERTICAL); }

static GtkWidget *make_ver_col(const char *section, GtkLabel **out)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *sec = gtk_label_new(section);
    gtk_widget_add_css_class(sec, "ver-section");
    gtk_label_set_xalign(GTK_LABEL(sec), 0.0f);
    gtk_box_append(GTK_BOX(box), sec);
    GtkWidget *val = gtk_label_new("—");
    gtk_widget_add_css_class(val, "ver-value");
    gtk_label_set_xalign(GTK_LABEL(val), 0.0f);
    gtk_box_append(GTK_BOX(box), val);
    if (out) *out = GTK_LABEL(val);
    return box;
}

static GtkWidget *make_small_btn(const char *label, GCallback cb, gpointer data)
{
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "btn-small");
    g_signal_connect(b, "clicked", cb, data);
    return b;
}

static GtkWidget *make_log_tab(GtkTextBuffer **buf_out, gboolean is_file)
{
    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(vb, 6); gtk_widget_set_margin_end(vb, 6);
    gtk_widget_set_margin_top(vb, 8);  gtk_widget_set_margin_bottom(vb, 6);

    *buf_out = gtk_text_buffer_new(NULL);
    GtkWidget *tv = gtk_text_view_new_with_buffer(*buf_out);
    if (is_file) gtk_widget_add_css_class(tv, "filelog");
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);

    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), tv);
    gtk_box_append(GTK_BOX(vb), sw);
    return vb;
}

/* ── activate ──────────────────────────────────────────────────────────────── */
static void activate(GtkApplication *app, gpointer data)
{
    (void)data;
    g_app->app = app;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CSS);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    GtkWidget *win = gtk_application_window_new(app);
    g_app->window = GTK_WINDOW(win);
    gtk_window_set_title(GTK_WINDOW(win), "CookieOS Updater");
    gtk_window_set_default_size(GTK_WINDOW(win), 900, 740);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(win), root);

    /* Header */
    {
        GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
        gtk_widget_add_css_class(hdr, "header");

        GtkWidget *ico = gtk_label_new("🍪");
        gtk_widget_set_valign(ico, GTK_ALIGN_CENTER);
        PangoAttrList *al = pango_attr_list_new();
        pango_attr_list_insert(al, pango_attr_size_new_absolute(28 * PANGO_SCALE));
        gtk_label_set_attributes(GTK_LABEL(ico), al);
        pango_attr_list_unref(al);
        gtk_box_append(GTK_BOX(hdr), ico);

        GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        GtkWidget *tl = gtk_label_new("CookieOS Updater");
        gtk_widget_add_css_class(tl, "title");
        gtk_label_set_xalign(GTK_LABEL(tl), 0.0f);
        GtkWidget *sl = gtk_label_new("SYSTEM UPDATE MANAGER");
        gtk_widget_add_css_class(sl, "subtitle");
        gtk_label_set_xalign(GTK_LABEL(sl), 0.0f);
        gtk_box_append(GTK_BOX(tb), tl);
        gtk_box_append(GTK_BOX(tb), sl);
        gtk_box_append(GTK_BOX(hdr), tb);

        GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(sp, TRUE);
        gtk_box_append(GTK_BOX(hdr), sp);

        GtkWidget *cl = gtk_label_new("");
        gtk_widget_add_css_class(cl, "clock");
        g_app->clock_lbl = GTK_LABEL(cl);
        gtk_box_append(GTK_BOX(hdr), cl);
        gtk_box_append(GTK_BOX(root), hdr);
    }

    /* Body */
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_start(body, 22); gtk_widget_set_margin_end(body, 22);
    gtk_widget_set_margin_top(body, 16);   gtk_widget_set_margin_bottom(body, 16);
    gtk_box_append(GTK_BOX(root), body);

    /* Version card */
    {
        GtkWidget *card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
        gtk_widget_add_css_class(card, "card");
        gtk_box_append(GTK_BOX(card), make_ver_col("ZAINSTALOWANA WERSJA", &g_app->cur_ver_lbl));
        gtk_box_append(GTK_BOX(card), make_sep());
        gtk_box_append(GTK_BOX(card), make_ver_col("DOSTEPNA WERSJA", &g_app->new_ver_lbl));
        gtk_box_append(GTK_BOX(card), make_sep());
        gtk_box_append(GTK_BOX(card), make_ver_col("DATA WYDANIA", &g_app->date_lbl));
        gtk_box_append(GTK_BOX(card), make_sep());

        GtkWidget *sc = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *ss = gtk_label_new("STATUS");
        gtk_widget_add_css_class(ss, "ver-section");
        gtk_label_set_xalign(GTK_LABEL(ss), 0.0f);
        GtkWidget *sv = gtk_label_new("Sprawdzanie...");
        gtk_widget_add_css_class(sv, "status-warn");
        gtk_label_set_xalign(GTK_LABEL(sv), 0.0f);
        g_app->status_lbl = GTK_LABEL(sv);
        gtk_box_append(GTK_BOX(sc), ss); gtk_box_append(GTK_BOX(sc), sv);
        gtk_box_append(GTK_BOX(card), sc);

        GtkWidget *sp2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(sp2, TRUE);
        gtk_box_append(GTK_BOX(card), sp2);
        gtk_box_append(GTK_BOX(body), card);
    }

    /* Progress */
    {
        GtkWidget *pbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
        GtkWidget *bar = gtk_progress_bar_new();
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 0.0);
        gtk_widget_set_hexpand(bar, TRUE);
        g_app->progress_bar = GTK_PROGRESS_BAR(bar);
        gtk_box_append(GTK_BOX(pbox), bar);
        GtkWidget *pl = gtk_label_new("Gotowy do dzialania.");
        gtk_widget_add_css_class(pl, "ver-section");
        gtk_label_set_xalign(GTK_LABEL(pl), 1.0f);
        g_app->progress_lbl = GTK_LABEL(pl);
        gtk_box_append(GTK_BOX(pbox), pl);
        gtk_box_append(GTK_BOX(body), pbox);
    }

    /* Notebook */
    {
        GtkWidget *nb = gtk_notebook_new();
        gtk_widget_set_vexpand(nb, TRUE);

        /* Tab 0 - Log sesji */
        {
            GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
            gtk_widget_set_margin_start(vb, 6); gtk_widget_set_margin_end(vb, 6);
            gtk_widget_set_margin_top(vb, 8);   gtk_widget_set_margin_bottom(vb, 6);

            GtkWidget *hdr2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            GtkWidget *sec = gtk_label_new("LOG SESJI");
            gtk_widget_add_css_class(sec, "ver-section");
            gtk_box_append(GTK_BOX(hdr2), sec);
            GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_set_hexpand(sp, TRUE);
            gtk_box_append(GTK_BOX(hdr2), sp);
            gtk_box_append(GTK_BOX(hdr2),
                make_small_btn("Wyczysc", G_CALLBACK(on_clear_session), NULL));
            gtk_box_append(GTK_BOX(vb), hdr2);

            GtkWidget *log_tab = make_log_tab(&g_app->session_buf, FALSE);
            gtk_box_append(GTK_BOX(vb), log_tab);
            gtk_notebook_append_page(GTK_NOTEBOOK(nb), vb, gtk_label_new("Log sesji"));
        }

        /* Tab 1 - Log z pliku */
        {
            GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
            gtk_widget_set_margin_start(vb, 6); gtk_widget_set_margin_end(vb, 6);
            gtk_widget_set_margin_top(vb, 8);   gtk_widget_set_margin_bottom(vb, 6);

            GtkWidget *hdr2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            GtkWidget *sec = gtk_label_new("LOG PLIKU");
            gtk_widget_add_css_class(sec, "ver-section");
            gtk_box_append(GTK_BOX(hdr2), sec);
            GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_set_hexpand(sp, TRUE);
            gtk_box_append(GTK_BOX(hdr2), sp);
            gtk_box_append(GTK_BOX(hdr2),
                make_small_btn("Odswiez",      G_CALLBACK(on_refresh_file_log), NULL));
            gtk_box_append(GTK_BOX(hdr2),
                make_small_btn("Wyczysc plik", G_CALLBACK(on_clear_file_log),   NULL));
            gtk_box_append(GTK_BOX(vb), hdr2);

            GtkWidget *pl = gtk_label_new("Plik: " LOG_FILE);
            gtk_widget_add_css_class(pl, "logpath");
            gtk_label_set_xalign(GTK_LABEL(pl), 0.0f);
            gtk_box_append(GTK_BOX(vb), pl);

            GtkWidget *log_tab = make_log_tab(&g_app->file_buf, TRUE);
            gtk_box_append(GTK_BOX(vb), log_tab);
            gtk_notebook_append_page(GTK_NOTEBOOK(nb), vb, gtk_label_new("Plik logu"));
        }

        gtk_box_append(GTK_BOX(body), nb);
    }

    /* Buttons */
    {
        GtkWidget *br = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_halign(br, GTK_ALIGN_END);

        GtkWidget *bc = gtk_button_new_with_label("Wyczysc cache");
        gtk_widget_add_css_class(bc, "btn-danger");
        g_app->btn_clear_cache = GTK_BUTTON(bc);
        g_signal_connect(bc, "clicked", G_CALLBACK(on_clear_cache_btn), NULL);
        gtk_box_append(GTK_BOX(br), bc);

        GtkWidget *bch = gtk_button_new_with_label("Sprawdz aktualizacje");
        gtk_widget_add_css_class(bch, "btn-check");
        g_app->btn_check = GTK_BUTTON(bch);
        g_signal_connect(bch, "clicked", G_CALLBACK(on_check_btn), NULL);
        gtk_box_append(GTK_BOX(br), bch);

        GtkWidget *bu = gtk_button_new_with_label("Zainstaluj aktualizacje");
        gtk_widget_add_css_class(bu, "btn-update");
        gtk_widget_set_sensitive(bu, FALSE);
        g_app->btn_update = GTK_BUTTON(bu);
        g_signal_connect(bu, "clicked", G_CALLBACK(on_update_btn), NULL);
        gtk_box_append(GTK_BOX(br), bu);

        gtk_box_append(GTK_BOX(body), br);
    }

    /* Timers */
    g_app->clock_source       = g_timeout_add_seconds(1, tick_clock, NULL);
    g_app->log_refresh_source = g_timeout_add_seconds(5, timer_refresh_log, NULL);
    tick_clock(NULL);
    refresh_file_log();

    gtk_window_present(GTK_WINDOW(win));
    g_timeout_add(600, do_check_cb, NULL);
}

/* ── main ──────────────────────────────────────────────────────────────────── */
int main(int argc, char **argv)
{
    logger_init();
    g_app = g_new0(AppState, 1);

    GtkApplication *app = gtk_application_new(
        "org.cookieos.updater", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);

    int status = g_application_run(G_APPLICATION(app), argc, argv);

    if (g_app->clock_source)       g_source_remove(g_app->clock_source);
    if (g_app->log_refresh_source) g_source_remove(g_app->log_refresh_source);
    if (g_app->release)            release_info_free(g_app->release);
    if (g_app->worker)             g_object_unref(g_app->worker);
    g_free(g_app);
    g_object_unref(app);
    return status;
}
