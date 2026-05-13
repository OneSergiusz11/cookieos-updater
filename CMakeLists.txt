cmake_minimum_required(VERSION 3.16)
project(cookieos-updater VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4      REQUIRED gtk4)
pkg_check_modules(JSON_GLIB REQUIRED json-glib-1.0)
pkg_check_modules(ARCHIVE   REQUIRED libarchive)
pkg_check_modules(CURL      REQUIRED libcurl)

add_executable(cookieos-updater
    src/main.c
    src/updater.c
    src/logger.c
)

target_include_directories(cookieos-updater PRIVATE
    src
    ${GTK4_INCLUDE_DIRS}
    ${JSON_GLIB_INCLUDE_DIRS}
    ${ARCHIVE_INCLUDE_DIRS}
    ${CURL_INCLUDE_DIRS}
)

target_link_libraries(cookieos-updater PRIVATE
    ${GTK4_LIBRARIES}
    ${JSON_GLIB_LIBRARIES}
    ${ARCHIVE_LIBRARIES}
    ${CURL_LIBRARIES}
)

target_compile_options(cookieos-updater PRIVATE
    ${GTK4_CFLAGS_OTHER}
    -O2 -Wall -Wextra
)

install(TARGETS cookieos-updater RUNTIME DESTINATION bin)
