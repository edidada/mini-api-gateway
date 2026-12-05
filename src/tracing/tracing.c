/* tracing.c - request ids and traceparent handling. */

#include "gw_tracing.h"

static int is_hex(const char *s, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

void gw_trace_child_span(gw_trace *t)
{
    if (t == NULL) {
        return;
    }
    gw_random_hex(t->span_id, 8);
}

void gw_trace_begin(gw_trace *t, const char *incoming_request_id, const char *traceparent)
{
    memset(t, 0, sizeof(*t));
    if (incoming_request_id != NULL && incoming_request_id[0] != '\0' &&
        strlen(incoming_request_id) <= 36) {
        snprintf(t->request_id, sizeof(t->request_id), "%s", incoming_request_id);
    } else {
        char hex[17];
        gw_random_hex(hex, 8);
        snprintf(t->request_id, sizeof(t->request_id), "%s-%d", hex, gw_getpid());
    }

    t->sampled = 1;
    if (traceparent != NULL && strlen(traceparent) >= 55 && traceparent[2] == '-' &&
        traceparent[35] == '-' && traceparent[52] == '-' && is_hex(traceparent + 3, 32) &&
        is_hex(traceparent + 36, 16)) {
        memcpy(t->trace_id, traceparent + 3, 32);
        t->trace_id[32] = '\0';
        memcpy(t->span_id, traceparent + 36, 16);
        t->span_id[16] = '\0';
        if (strlen(traceparent) >= 56 && traceparent[53] == '0') {
            t->sampled = 0;
        }
        gw_trace_child_span(t);
        return;
    }
    gw_random_hex(t->trace_id, 16);
    gw_random_hex(t->span_id, 8);
}

void gw_trace_format_traceparent(const gw_trace *t, char *buf, size_t n)
{
    snprintf(buf, n, "00-%s-%s-%s", t->trace_id, t->span_id, t->sampled ? "01" : "00");
}
