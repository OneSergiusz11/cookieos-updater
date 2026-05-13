#pragma once

#define GITHUB_OWNER   "GAJA-Team"
#define GITHUB_REPO    "CookieOS-repo"
#define ASSET_NAME     "update.tar.gz"
#define APP_VERSION    "1.0.0"

#define CACHE_DIR      "/etc/cookieos-updater/cache"
#define VERSION_FILE   "/etc/cookieos-updater/version"
#define LOG_DIR        "/var/log/cookieos-updater"
#define LOG_FILE       LOG_DIR "/updater.log"
#define LOG_FILE_1     LOG_DIR "/updater.log.1"
#define LOG_FILE_2     LOG_DIR "/updater.log.2"

#define LOG_MAX_BYTES  (512 * 1024)

#define API_URL \
    "https://api.github.com/repos/" GITHUB_OWNER "/" GITHUB_REPO "/releases/latest"
