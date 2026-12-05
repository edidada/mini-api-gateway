/* log.c - leveled logger with optional JSON output. */

#include "gw_log.h"

#include <stdarg.h>
#include <time.h>

gw_log *gw_log_global = NULL;

static const char *level_names[] = {"DEBUG", "INFO", "WARN", "ERROR", "NONE"};

int gw_log_level_from_name(const char *name)
{
    if (name == NULL) {
        return GW_LOG_INFO;
    }
    if (gw_str_ieq(name, "debug")) return GW_LOG_DEBUG;
    if (gw_str_ieq(name, "info")) return GW_LOG_INFO;
    if (gw_str_ieq(name, "warn") || gw_str_ieq(name, "warning")) return GW_LOG_WARN;
    if (gw_str_ieq(name, "error")) return GW_LOG_ERROR;
    if (gw_str_ieq(name, "none") || gw_str_ieq(name, "off")) return GW_LOG_NONE;
    return GW_LOG_INFO;
}

const char *gw_log_level_name(int level)
{
    if (level < 0 || level > GW_LOG_NONE) {
        return "INFO";
    }
    return level_names[level];
}

gw_log *gw_log_create(const char *path, int level, int json, char *err, size_t errlen)
{
    gw_log *log = (gw_log *)calloc(1, sizeof(gw_log));

    if (log == NULL) {
        return NULL;
    }
    gw_mutex_init(&log->lock);
    log->level = level;
    log->json = json;
    log->fp = stderr;
    log->owns_fp = 0;
    if (path != NULL && path[0] != '\0' && !gw_str_ieq(path, "stderr")) {
        log->fp = fopen(path, "a");
        if (log->fp == NULL) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "cannot open log file '%s'", path);
            }
            gw_mutex_destroy(&log->lock);
            free(log);
            return NULL;
        }
        log->owns_fp = 1;
    }
    return log;
}

void gw_log_destroy(gw_log *log)
{
    if (log == NULL) {
        return;
    }
    if (log->owns_fp && log->fp != NULL) {
        fclose(log->fp);
    }
    gw_mutex_destroy(&log->lock);
    free(log);
}

void gw_log_set_level(gw_log *log, int level)
{
    if (log != NULL) {
        log->level = level;
    }
}

void gw_log_msg(gw_log *log, int level, const char *fmt, ...)
{
    char msg[2048];
    char ts[64];
    va_list ap;

    if (log == NULL || level < log->level || log->level == GW_LOG_NONE) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    gw_time_iso8601(gw_wall_ms(), ts, sizeof(ts));

    gw_mutex_lock(&log->lock);
    if (log->json) {
        fprintf(log->fp, "{\"ts\":\"%s\",\"level\":\"%s\",\"msg\":", ts,
                gw_log_level_name(level));
        {
            /* Minimal escaping for the message body. */
            const char *p;
            fputc('"', log->fp);
            for (p = msg; *p != '\0'; p++) {
                if (*p == '"' || *p == '\\') {
                    fputc('\\', log->fp);
                    fputc(*p, log->fp);
                } else if ((unsigned char)*p < 0x20) {
                    fprintf(log->fp, "\\u%04x", (unsigned char)*p);
                } else {
                    fputc(*p, log->fp);
                }
            }
            fputc('"', log->fp);
        }
        fputs("}\n", log->fp);
    } else {
        fprintf(log->fp, "%s [%s] %s\n", ts, gw_log_level_name(level), msg);
    }
    fflush(log->fp);
    gw_mutex_unlock(&log->lock);
}

void gw_log_printf(int level, const char *fmt, ...)
{
    char msg[2048];
    va_list ap;

    if (gw_log_global == NULL) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    gw_log_msg(gw_log_global, level, "%s", msg);
}

void gw_log_line(gw_log *log, const char *line)
{
    if (log == NULL || log->level == GW_LOG_NONE || line == NULL) {
        return;
    }
    gw_mutex_lock(&log->lock);
    fputs(line, log->fp);
    fputc('\n', log->fp);
    fflush(log->fp);
    gw_mutex_unlock(&log->lock);
}
