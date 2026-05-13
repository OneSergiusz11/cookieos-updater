#include "logger.h"
#include "config.h"

#include <stdio.h>
#include <time.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <glib.h>

static GMutex log_mutex;

void logger_init(void)
{
    g_mkdir_with_parents(LOG_DIR, 0755);
    g_mutex_init(&log_mutex);
    logger_write("INFO ", "=== cookieos-updater started ===");
}

static void rotate_if_needed(void)
{
    struct stat st;
    if (stat(LOG_FILE, &st) != 0) return;
    if (st.st_size < LOG_MAX_BYTES) return;

    if (stat(LOG_FILE_2, &st) == 0) remove(LOG_FILE_2);
    if (stat(LOG_FILE_1, &st) == 0) rename(LOG_FILE_1, LOG_FILE_2);
    rename(LOG_FILE, LOG_FILE_1);
}

void logger_write(const char *level, const char *msg)
{
    g_mutex_lock(&log_mutex);

    rotate_if_needed();

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);

    FILE *f = fopen(LOG_FILE, "a");
    if (f) {
        fprintf(f, "%s  [%s] %s\n", ts, level, msg);
        fclose(f);
    }

    g_mutex_unlock(&log_mutex);
}

char *logger_read_all(void)
{
    char *contents = NULL;
    gsize len = 0;
    if (g_file_get_contents(LOG_FILE, &contents, &len, NULL))
        return contents;
    return g_strdup("(pusty log)");
}
