/* gw_tracing.h - request id and W3C trace context propagation. */
#ifndef GW_TRACING_H
#define GW_TRACING_H

#include "gw_common.h"

typedef struct gw_trace {
    char request_id[40];
    char trace_id[33];
    char span_id[17];
    int sampled;
} gw_trace;

void gw_trace_begin(gw_trace *t, const char *incoming_request_id, const char *traceparent);
void gw_trace_format_traceparent(const gw_trace *t, char *buf, size_t n);
void gw_trace_child_span(gw_trace *t);

#endif /* GW_TRACING_H */
