#pragma once
#include <stddef.h>

void logger_init(void);
void logger_write(const char *level, const char *msg);
char *logger_read_all(void);   /* caller must g_free() */

#define LOG_INFO(m)  logger_write("INFO ", m)
#define LOG_WARN(m)  logger_write("WARN ", m)
#define LOG_ERROR(m) logger_write("ERROR", m)
