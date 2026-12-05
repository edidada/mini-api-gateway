/* acl.c - IP allow/deny lists (CIDR aware). */

#include "gw_auth.h"

int gw_acl_check(const gw_route *route, const gw_addr *peer, char *err, size_t errlen)
{
    int i;

    for (i = 0; i < route->ndeny; i++) {
        if (gw_cidr_match(&route->deny[i], peer)) {
            snprintf(err, errlen, "client address denied");
            return -1;
        }
    }
    if (route->nallow > 0) {
        for (i = 0; i < route->nallow; i++) {
            if (gw_cidr_match(&route->allow[i], peer)) {
                return 0;
            }
        }
        snprintf(err, errlen, "client address not allowed");
        return -1;
    }
    return 0;
}
