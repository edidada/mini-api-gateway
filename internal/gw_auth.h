/* gw_auth.h - API key, JWT and ACL helpers. */
#ifndef GW_AUTH_H
#define GW_AUTH_H

#include "gw_types.h"

typedef struct gw_jwt_claims {
    char subject[128];
    char issuer[160];
    char audience[256];
    char scope[256];
    long long exp;
    long long nbf;
    long long iat;
    int has_exp;
} gw_jwt_claims;

/* Returns 0 and fills claims when the token is valid for this route. */
int gw_jwt_verify(const char *token, const gw_route *route, gw_jwt_claims *claims, char *err,
                  size_t errlen);
int gw_api_key_valid(const gw_route *route, const char *key);
/* Extracts the bearer token from the Authorization header (may be NULL). */
const char *gw_bearer_token(const gw_request *req);
/* Looks up X-API-Key or the apikey query parameter. */
const char *gw_apikey_from_request(const gw_request *req, char *buf, size_t buflen);

int gw_acl_check(const gw_route *route, const gw_addr *peer, char *err, size_t errlen);

#endif /* GW_AUTH_H */
