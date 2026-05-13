#pragma once
#include <glib.h>
#include <glib-object.h>

/* ── Release info ──────────────────────────────────────────────────────────── */
typedef struct {
    char   *tag;
    char   *name;
    char   *body;
    char   *date;
    char   *download_url;
    char   *asset_name;
    gint64  asset_size;
    char   *current_version;
    gboolean up_to_date;
} ReleaseInfo;

void release_info_free(ReleaseInfo *r);

/* ── Updater GObject ───────────────────────────────────────────────────────── */
#define UPDATER_TYPE (updater_get_type())
G_DECLARE_FINAL_TYPE(Updater, updater, UPDATER, UPDATER, GObject)

typedef enum { UPDATER_ACTION_CHECK, UPDATER_ACTION_UPDATE } UpdaterAction;

Updater    *updater_new       (UpdaterAction action);
void        updater_set_release(Updater *u, const ReleaseInfo *r);
void        updater_start     (Updater *u);

/* Signals emitted on main thread via g_idle_add:
 *   "log"          (const char *line)
 *   "progress"     (int pct, const char *label)
 *   "release-ready"(ReleaseInfo *)
 *   "finished"     (gboolean ok, const char *message)
 */
