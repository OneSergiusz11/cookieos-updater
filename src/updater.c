#include "updater.h"
#include "config.h"
#include "logger.h"

#include <curl/curl.h>
#include <json-glib/json-glib.h>
#include <archive.h>
#include <archive_entry.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

/* ── ReleaseInfo ─────────────────────────────────────────────────────────── */

void release_info_free(ReleaseInfo *r)
{
    if (!r) return;
    g_free(r->tag);           g_free(r->name);
    g_free(r->body);          g_free(r->date);
    g_free(r->download_url);  g_free(r->asset_name);
    g_free(r->current_version);
    g_free(r);
}

/* ── Signal payloads ─────────────────────────────────────────────────────── */

typedef struct { Updater *u; char *line;             } PayloadLog;
typedef struct { Updater *u; int pct; char *label;   } PayloadProgress;
typedef struct { Updater *u; ReleaseInfo *info;      } PayloadRelease;
typedef struct { Updater *u; gboolean ok; char *msg; } PayloadFinished;

/* ── GObject ─────────────────────────────────────────────────────────────── */

struct _Updater {
    GObject       parent;
    UpdaterAction action;
    ReleaseInfo  *release;
    GThread      *thread;
    guint sig_log, sig_progress, sig_release, sig_finished;
};

G_DEFINE_TYPE(Updater, updater, G_TYPE_OBJECT)

static void updater_finalize(GObject *obj)
{
    Updater *u = UPDATER_UPDATER(obj);
    if (u->release) release_info_free(u->release);
    G_OBJECT_CLASS(updater_parent_class)->finalize(obj);
}
static void updater_class_init(UpdaterClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = updater_finalize;
}
static void updater_init(Updater *u) { u->release = NULL; u->thread = NULL; }

Updater *updater_new(UpdaterAction action)
{
    Updater *u = g_object_new(UPDATER_TYPE, NULL);
    u->action  = action;

    u->sig_log = g_signal_new("log", UPDATER_TYPE, G_SIGNAL_RUN_LAST, 0,
        NULL, NULL, g_cclosure_marshal_VOID__STRING,
        G_TYPE_NONE, 1, G_TYPE_STRING);

    u->sig_progress = g_signal_new("progress", UPDATER_TYPE, G_SIGNAL_RUN_LAST,
        0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_STRING);

    u->sig_release = g_signal_new("release-ready", UPDATER_TYPE, G_SIGNAL_RUN_LAST,
        0, NULL, NULL, g_cclosure_marshal_VOID__POINTER,
        G_TYPE_NONE, 1, G_TYPE_POINTER);

    u->sig_finished = g_signal_new("finished", UPDATER_TYPE, G_SIGNAL_RUN_LAST,
        0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_STRING);

    return u;
}

void updater_set_release(Updater *u, const ReleaseInfo *r)
{
    if (u->release) release_info_free(u->release);
    ReleaseInfo *c = g_new0(ReleaseInfo, 1);
    c->tag          = g_strdup(r->tag);
    c->download_url = g_strdup(r->download_url);
    c->asset_name   = g_strdup(r->asset_name);
    c->asset_size   = r->asset_size;
    u->release = c;
}

/* ── Idle callbacks ──────────────────────────────────────────────────────── */

static gboolean idle_log(gpointer d)
{
    PayloadLog *p = d;
    g_signal_emit_by_name(p->u, "log", p->line);
    g_free(p->line); g_object_unref(p->u); g_free(p);
    return G_SOURCE_REMOVE;
}
static gboolean idle_progress(gpointer d)
{
    PayloadProgress *p = d;
    g_signal_emit_by_name(p->u, "progress", p->pct, p->label);
    g_free(p->label); g_object_unref(p->u); g_free(p);
    return G_SOURCE_REMOVE;
}
static gboolean idle_release(gpointer d)
{
    PayloadRelease *p = d;
    g_signal_emit_by_name(p->u, "release-ready", p->info);
    g_object_unref(p->u); g_free(p);
    return G_SOURCE_REMOVE;
}
static gboolean idle_finished(gpointer d)
{
    PayloadFinished *p = d;
    g_signal_emit_by_name(p->u, "finished", p->ok, p->msg);
    g_free(p->msg); g_object_unref(p->u); g_free(p);
    return G_SOURCE_REMOVE;
}

/* ── Emit helpers ────────────────────────────────────────────────────────── */

static void emit_log(Updater *u, const char *line)
{
    PayloadLog *p = g_new0(PayloadLog, 1);
    p->u = g_object_ref(u); p->line = g_strdup(line);
    g_idle_add(idle_log, p);
    LOG_INFO(line);
}
static void emit_progress(Updater *u, int pct, const char *label)
{
    PayloadProgress *p = g_new0(PayloadProgress, 1);
    p->u = g_object_ref(u); p->pct = pct; p->label = g_strdup(label);
    g_idle_add(idle_progress, p);
}
static void emit_finished(Updater *u, gboolean ok, const char *msg)
{
    PayloadFinished *p = g_new0(PayloadFinished, 1);
    p->u = g_object_ref(u); p->ok = ok; p->msg = g_strdup(msg);
    g_idle_add(idle_finished, p);
}

/* ── Misc helpers ────────────────────────────────────────────────────────── */

static char *human_size(gint64 b)
{
    const char *u[] = {"B","KB","MB","GB"};
    double v = (double)b; int i = 0;
    while (v >= 1024.0 && i < 3) { v /= 1024.0; i++; }
    return g_strdup_printf("%.1f %s", v, u[i]);
}

static char *read_current_version(void)
{
    char *ver = NULL; gsize len = 0;
    if (g_file_get_contents(VERSION_FILE, &ver, &len, NULL)) {
        g_strstrip(ver); return ver;
    }
    return g_strdup("brak");
}

/* ── CURL write callbacks ────────────────────────────────────────────────── */

typedef struct { GByteArray *buf; } WriteCtx;

static size_t write_to_buf(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    WriteCtx *ctx = userdata;
    g_byte_array_append(ctx->buf, (const guint8*)ptr, (guint)(size * nmemb));
    return size * nmemb;
}

typedef struct {
    FILE    *f;
    Updater *u;
    gint64   total;
    gint64   recv;
} DownloadCtx;

static size_t write_to_file(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    DownloadCtx *ctx = userdata;
    size_t written = fwrite(ptr, size, nmemb, ctx->f);
    ctx->recv += (gint64)(written * size);
    if (ctx->total > 0) {
        int pct = (int)(ctx->recv * 60 / ctx->total) + 5;
        if (pct > 60) pct = 60;
        char *sr  = human_size(ctx->recv);
        char *st  = human_size(ctx->total);
        char *lbl = g_strdup_printf("Pobieranie... %s / %s", sr, st);
        emit_progress(ctx->u, pct, lbl);
        g_free(lbl); g_free(sr); g_free(st);
    }
    return written * size;
}

/* ── HTTP GET → GBytes ───────────────────────────────────────────────────── */

static GBytes *curl_get_bytes(const char *url, char **err_out)
{
    CURL *curl = curl_easy_init();
    if (!curl) { if (err_out) *err_out = g_strdup("curl_easy_init failed"); return NULL; }

    WriteCtx ctx = { g_byte_array_new() };

    curl_easy_setopt(curl, CURLOPT_URL,           url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT,      "CookieOS-Updater/1.0");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER,
        ({ struct curl_slist *h = NULL;
           h = curl_slist_append(h, "Accept: application/vnd.github+json");
           h; }));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION,  write_to_buf);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA,      &ctx);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT,        30L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        if (err_out) *err_out = g_strdup(curl_easy_strerror(res));
        g_byte_array_free(ctx.buf, TRUE);
        return NULL;
    }
    if (http_code < 200 || http_code >= 300) {
        if (err_out) *err_out = g_strdup_printf("HTTP %ld", http_code);
        g_byte_array_free(ctx.buf, TRUE);
        return NULL;
    }
    return g_byte_array_free_to_bytes(ctx.buf);
}

/* ── Download file ───────────────────────────────────────────────────────── */

static gboolean download_file(Updater *u, const char *url,
                               const char *dest, gint64 total_size)
{
    FILE *f = fopen(dest, "wb");
    if (!f) {
        char *m = g_strdup_printf("Nie moge zapisac do: %s", dest);
        emit_log(u, m); g_free(m); return FALSE;
    }

    CURL *curl = curl_easy_init();
    if (!curl) { fclose(f); emit_log(u, "curl_easy_init failed"); return FALSE; }

    DownloadCtx ctx = { f, u, total_size, 0 };

    curl_easy_setopt(curl, CURLOPT_URL,            url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION,  1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT,       "CookieOS-Updater/1.0");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION,   write_to_file);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA,       &ctx);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT,         300L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER,  1L);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);
    fclose(f);

    if (res != CURLE_OK) {
        char *m = g_strdup_printf("Blad pobierania: %s", curl_easy_strerror(res));
        emit_log(u, m); g_free(m); return FALSE;
    }
    if (http_code < 200 || http_code >= 300) {
        char *m = g_strdup_printf("Blad HTTP: %ld", http_code);
        emit_log(u, m); g_free(m); return FALSE;
    }
    return TRUE;
}

/* ── Extract tar.gz ──────────────────────────────────────────────────────── */

static gboolean extract_tar_gz(Updater *u, const char *archive_path,
                                const char *dest_dir)
{
    struct archive       *a   = archive_read_new();
    struct archive       *out = archive_write_disk_new();
    struct archive_entry *entry;

    archive_read_support_filter_gzip(a);
    archive_read_support_format_tar(a);
    archive_write_disk_set_options(out,
        ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_FFLAGS);

    if (archive_read_open_filename(a, archive_path, 65536) != ARCHIVE_OK) {
        char *m = g_strdup_printf("Blad archiwum: %s", archive_error_string(a));
        emit_log(u, m); g_free(m);
        archive_read_free(a); archive_write_free(out);
        return FALSE;
    }

    while (archive_read_next_header(a, &entry) == ARCHIVE_OK) {
        char *full = g_strdup_printf("%s/%s", dest_dir,
                                     archive_entry_pathname(entry));
        archive_entry_set_pathname(entry, full);
        g_free(full);
        if (archive_write_header(out, entry) != ARCHIVE_OK) continue;
        const void *buf; size_t sz; la_int64_t off;
        for (;;) {
            int r = archive_read_data_block(a, &buf, &sz, &off);
            if (r == ARCHIVE_EOF) break;
            if (r != ARCHIVE_OK) break;
            archive_write_data_block(out, buf, sz, off);
        }
    }
    archive_read_close(a);    archive_read_free(a);
    archive_write_close(out); archive_write_free(out);
    return TRUE;
}

/* ── Find file recursively ───────────────────────────────────────────────── */

static char *find_file_recursive(const char *dir, const char *name)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return NULL;
    const char *e; char *result = NULL;
    while ((e = g_dir_read_name(d)) && !result) {
        char *path = g_build_filename(dir, e, NULL);
        if (g_strcmp0(e, name) == 0) { result = path; path = NULL; }
        else if (g_file_test(path, G_FILE_TEST_IS_DIR))
            result = find_file_recursive(path, name);
        g_free(path);
    }
    g_dir_close(d);
    return result;
}

/* ── Run Install.sh ──────────────────────────────────────────────────────── */

static void run_install_sh(Updater *u, const char *path)
{
    char *dirpath = g_path_get_dirname(path);
    chmod(path, 0755);
    char *argv[] = { "/bin/bash", (char*)path, NULL };
    GPid pid; gint out_fd, err_fd; GError *gerr = NULL;

    gboolean ok = g_spawn_async_with_pipes(dirpath, argv, NULL,
        G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid,
        NULL, &out_fd, &err_fd, &gerr);
    g_free(dirpath);

    if (!ok) {
        char *m = g_strdup_printf("Nie mozna uruchomic Install.sh: %s",
                                  gerr ? gerr->message : "?");
        emit_log(u, m); g_free(m);
        if (gerr) g_error_free(gerr); return;
    }
    GIOChannel *ch = g_io_channel_unix_new(out_fd);
    gchar *line = NULL; gsize term;
    while (g_io_channel_read_line(ch, &line, NULL, &term, NULL) == G_IO_STATUS_NORMAL) {
        if (line && term < strlen(line)) line[term] = '\0';
        if (line) {
            char *m = g_strdup_printf("  > %s", line);
            emit_log(u, m); g_free(m); g_free(line); line = NULL;
        }
    }
    g_io_channel_unref(ch);
    close(out_fd); close(err_fd);
    g_spawn_close_pid(pid);
    emit_log(u, "Install.sh zakonczony.");
}

/* ── do_check ────────────────────────────────────────────────────────────── */

static void do_check(Updater *u)
{
    emit_log(u, "Sprawdzam aktualizacje na GitHub...");
    emit_progress(u, 10, "Laczenie z GitHub API...");

    char *err_str = NULL;
    GBytes *bytes = curl_get_bytes(API_URL, &err_str);
    if (!bytes) {
        char *m = g_strdup_printf("Blad sieci: %s", err_str ? err_str : "?");
        emit_log(u, m); g_free(m); g_free(err_str);
        emit_finished(u, FALSE, "Blad polaczenia z GitHub API.");
        return;
    }

    emit_progress(u, 50, "Analizowanie danych...");

    gsize sz = 0;
    const char *data = g_bytes_get_data(bytes, &sz);
    JsonParser *parser = json_parser_new();
    json_parser_load_from_data(parser, data, (gssize)sz, NULL);
    g_bytes_unref(bytes);

    JsonObject *root = json_node_get_object(json_parser_get_root(parser));

    ReleaseInfo *r = g_new0(ReleaseInfo, 1);
    r->tag  = g_strdup(json_object_get_string_member_with_default(root, "tag_name", ""));
    r->name = g_strdup(json_object_get_string_member_with_default(root, "name", ""));
    r->body = g_strdup(json_object_get_string_member_with_default(root, "body", ""));
    const char *pub = json_object_get_string_member_with_default(root, "published_at", "");
    r->date = g_strndup(pub, 10);
    r->current_version = read_current_version();

    JsonArray *assets = json_object_get_array_member(root, "assets");
    if (assets) {
        guint i;
        for (i = 0; i < json_array_get_length(assets); i++) {
            JsonObject *a = json_array_get_object_element(assets, i);
            const char *aname = json_object_get_string_member_with_default(a, "name", "");
            if (g_strcmp0(aname, ASSET_NAME) == 0) {
                r->download_url = g_strdup(
                    json_object_get_string_member_with_default(
                        a, "browser_download_url", ""));
                r->asset_name = g_strdup(aname);
                r->asset_size = (gint64)json_object_get_int_member(a, "size");
                break;
            }
        }
    }
    g_object_unref(parser);

    if (!r->download_url || r->download_url[0] == '\0') {
        emit_log(u, "Nie znaleziono update.tar.gz w release!");
        release_info_free(r);
        emit_finished(u, FALSE, "Brak update.tar.gz w release.");
        return;
    }

    r->up_to_date = (g_strcmp0(r->current_version, r->tag) == 0);

    char *m1 = g_strdup_printf("Najnowsza wersja : %s", r->tag);
    char *m2 = g_strdup_printf("Zainstalowana    : %s", r->current_version);
    emit_log(u, m1); g_free(m1);
    emit_log(u, m2); g_free(m2);

    if (r->body && r->body[0]) {
        emit_log(u, "\nCo nowego:");
        char **lines = g_strsplit(r->body, "\n", 20);
        int i;
        for (i = 0; lines[i] && i < 15; i++) {
            if (lines[i][0]) {
                char *m = g_strdup_printf("   %s", lines[i]);
                emit_log(u, m); g_free(m);
            }
        }
        g_strfreev(lines);
    }

    PayloadRelease *pr = g_new0(PayloadRelease, 1);
    pr->u = g_object_ref(u); pr->info = r;
    g_idle_add(idle_release, pr);

    emit_progress(u, 100, "Gotowe");
    emit_finished(u, TRUE, "");
}

/* ── do_update ───────────────────────────────────────────────────────────── */

static void do_update(Updater *u)
{
    ReleaseInfo *r = u->release;
    char *m;

    m = g_strdup_printf("Rozpoczynam aktualizacje do %s...", r->tag);
    emit_log(u, m); g_free(m);

    g_mkdir_with_parents(CACHE_DIR, 0755);
    char *dest = g_build_filename(CACHE_DIR, ASSET_NAME, NULL);

    char *szT = human_size(r->asset_size);
    m = g_strdup_printf("Pobieranie update.tar.gz (%s)...", szT);
    emit_log(u, m); g_free(m); g_free(szT);
    emit_progress(u, 5, "Pobieranie...");

    if (!download_file(u, r->download_url, dest, r->asset_size)) {
        g_free(dest); emit_finished(u, FALSE, "Blad pobierania."); return;
    }
    m = g_strdup_printf("Pobrano: %s", dest);
    emit_log(u, m); g_free(m);

    emit_progress(u, 62, "Weryfikacja archiwum...");
    emit_log(u, "Weryfikuje archiwum...");
    {
        struct archive *a = archive_read_new();
        archive_read_support_filter_gzip(a);
        archive_read_support_format_tar(a);
        gboolean valid = archive_read_open_filename(a, dest, 10240) == ARCHIVE_OK;
        archive_read_free(a);
        if (!valid) {
            emit_log(u, "Nieprawidlowe archiwum tar.gz!");
            g_free(dest); emit_finished(u, FALSE, "Nieprawidlowe archiwum."); return;
        }
    }

    char *extract_dir = g_strdup_printf("%s/extract_%s", CACHE_DIR, r->tag);
    if (g_file_test(extract_dir, G_FILE_TEST_EXISTS)) {
        char *cmd = g_strdup_printf("rm -rf '%s'", extract_dir);
        g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL); g_free(cmd);
    }
    g_mkdir_with_parents(extract_dir, 0755);

    emit_progress(u, 70, "Rozpakowywanie...");
    m = g_strdup_printf("Rozpakowuje do: %s", extract_dir);
    emit_log(u, m); g_free(m);

    if (!extract_tar_gz(u, dest, extract_dir)) {
        g_free(dest); g_free(extract_dir);
        emit_finished(u, FALSE, "Blad rozpakowywania."); return;
    }
    emit_log(u, "Rozpakowano pomyslnie.");

    emit_progress(u, 82, "Instalowanie...");
    char *install_sh = find_file_recursive(extract_dir, "Install.sh");
    if (!install_sh) install_sh = find_file_recursive(extract_dir, "install.sh");

    if (install_sh) {
        m = g_strdup_printf("Uruchamianie Install.sh: %s", install_sh);
        emit_log(u, m); g_free(m);
        run_install_sh(u, install_sh);
        g_free(install_sh);
    } else {
        emit_log(u, "Brak Install.sh - kopiuje src/ recznie...");
        char *src_dir = g_build_filename(extract_dir, "src", NULL);
        if (g_file_test(src_dir, G_FILE_TEST_IS_DIR)) {
            char *cmd = g_strdup_printf("cp -rf '%s'/. /", src_dir);
            g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL); g_free(cmd);
        }
        g_free(src_dir);
    }

    emit_progress(u, 95, "Zapisywanie wersji...");
    g_mkdir_with_parents("/etc/cookieos-updater", 0755);
    g_file_set_contents(VERSION_FILE, r->tag, -1, NULL);
    m = g_strdup_printf("Wersja zapisana: %s", r->tag);
    emit_log(u, m); g_free(m);

    emit_progress(u, 100, "Aktualizacja zakonczona!");
    m = g_strdup_printf("CookieOS zaktualizowany do %s!", r->tag);
    emit_log(u, m); g_free(m);

    g_free(dest); g_free(extract_dir);
    emit_finished(u, TRUE, r->tag);
}

/* ── Thread ──────────────────────────────────────────────────────────────── */

static gpointer worker_thread(gpointer data)
{
    Updater *u = UPDATER_UPDATER(data);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    if (u->action == UPDATER_ACTION_CHECK) do_check(u);
    else                                   do_update(u);
    curl_global_cleanup();
    g_object_unref(u);
    return NULL;
}

void updater_start(Updater *u)
{
    g_object_ref(u);
    u->thread = g_thread_new("updater-worker", worker_thread, u);
}
