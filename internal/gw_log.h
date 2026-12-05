/* gw_log.h - leveled logger and access log. */
#ifndef GW_LOG_H
#define GW_LOG_H

#include "gw_common.h"

enum {
    GW_LOG_DEBUG = 0,
    GW_LOG_INFO = 1,
    GW_LOG_WARN = 2,
    GW_LOG_ERROR = 3,
    GW_LOG_NONE = 4
};

typedef struct gw_log {
    gw_mutex lock;
    FILE *fp;
    int level;
    int json;
    int owns_fp;
} gw_log;

gw_log *gw_log_create(const char *path, int level, int json, char *err, size_t errlen);
void gw_log_destroy(gw_log *log);
void gw_log_set_level(gw_log *log, int level);
void gw_log_msg(gw_log *log, int level, const char *fmt, ...);
/* Writes a pre-formatted line (used for access and trace logs). */
void gw_log_line(gw_log *log, const char *line);
int gw_log_level_from_name(const char *name);
const char *gw_log_level_name(int level);

extern gw_log *gw_log_global;

/* Logs through the global logger. Kept as a function (not a macro over the
 * global pointer) so it can cross a DLL boundary on Windows, where data
 * symbols are not auto-imported on x64. */
void gw_log_printf(int level, const char *fmt, ...);

#define GW_LOGD(...) gw_log_printf(GW_LOG_DEBUG, __VA_ARGS__)
#define GW_LOGI(...) gw_log_printf(GW_LOG_INFO, __VA_ARGS__)
#define GW_LOGW(...) gw_log_printf(GW_LOG_WARN, __VA_ARGS__)
#define GW_LOGE(...) gw_log_printf(GW_LOG_ERROR, __VA_ARGS__)

#endif /* GW_LOG_H */
