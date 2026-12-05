/* jwt.c - HS256/HS384/HS512 verification and API key checks. */

#include "gw_auth.h"

#include "gw_crypto.h"
#include "gw_json.h"

#include <math.h>

static int b64url_decode_str(const char *in, size_t len, unsigned char *out, size_t out_len)
{
    return gw_b64_decode(in, len, out, out_len, 1);
}

int gw_api_key_valid(const gw_route *route, const char *key)
{
    int i;

    if (key == NULL || *key == '\0') {
        return 0;
    }
    for (i = 0; i < route->nkeys; i++) {
        const char *candidate = route->api_keys[i];
        size_t a = strlen(key);
        size_t b = strlen(candidate);
        if (a == b && gw_constant_time_eq(key, candidate, a)) {
            return 1;
        }
    }
    return 0;
}

const char *gw_bearer_token(const gw_request *req)
{
    const char *auth = gw_req_header_value(req, "Authorization");
    if (auth == NULL) {
        return NULL;
    }
    while (*auth == ' ') {
        auth++;
    }
    if (gw_strnicmp(auth, "Bearer ", 7) != 0) {
        return NULL;
    }
    auth += 7;
    while (*auth == ' ') {
        auth++;
    }
    return *auth != '\0' ? auth : NULL;
}

const char *gw_apikey_from_request(const gw_request *req, char *buf, size_t buflen)
{
    const char *key = gw_req_header_value(req, "X-API-Key");
    if (key != NULL && *key != '\0') {
        return key;
    }
    if (req->query != NULL) {
        char tmp[1024];
        char *cursor;
        const char *tok;
        snprintf(tmp, sizeof(tmp), "%s", req->query);
        cursor = tmp;
        while ((tok = gw_next_token(&cursor, '&')) != NULL) {
            if (gw_str_prefix(tok, "apikey=")) {
                snprintf(buf, buflen, "%s", tok + 7);
                return buf;
            }
        }
    }
    return NULL;
}

static int jwt_check_audience(const gw_json *payload, const char *wanted)
{
    const gw_json *aud = gw_json_obj_get(payload, "aud");

    if (aud == NULL) {
        return 0;
    }
    if (gw_json_type_of(aud) == GW_JSON_STRING) {
        return gw_str_eq(gw_json_str(aud, ""), wanted);
    }
    if (gw_json_type_of(aud) == GW_JSON_ARRAY) {
        size_t i;
        for (i = 0; i < gw_json_len(aud); i++) {
            if (gw_str_eq(gw_json_str(gw_json_at(aud, i), ""), wanted)) {
                return 1;
            }
        }
    }
    return 0;
}

int gw_jwt_verify(const char *token, const gw_route *route, gw_jwt_claims *claims, char *err,
                  size_t errlen)
{
    const char *dot1;
    const char *dot2;
    size_t hlen;
    size_t plen;
    size_t slen;
    unsigned char digest[64];
    unsigned char sig[64];
    int digest_len;
    int sig_len;
    gw_json *header = NULL;
    gw_json *payload = NULL;
    const char *alg;
    char signed_input[8192];
    char alg_expected[8];
    long long now_s;

    memset(claims, 0, sizeof(*claims));
    if (token == NULL || *token == '\0') {
        snprintf(err, errlen, "missing token");
        return -1;
    }
    dot1 = strchr(token, '.');
    if (dot1 == NULL) {
        snprintf(err, errlen, "malformed token");
        return -1;
    }
    dot2 = strchr(dot1 + 1, '.');
    if (dot2 == NULL) {
        snprintf(err, errlen, "malformed token");
        return -1;
    }
    hlen = (size_t)(dot1 - token);
    plen = (size_t)(dot2 - dot1 - 1);
    slen = strlen(dot2 + 1);
    if (hlen + plen + 2 >= sizeof(signed_input)) {
        snprintf(err, errlen, "token too large");
        return -1;
    }

    {
        unsigned char header_raw[2048];
        unsigned char payload_raw[4096];
        int hn = b64url_decode_str(token, hlen, header_raw, sizeof(header_raw) - 1);
        int pn = b64url_decode_str(dot1 + 1, plen, payload_raw, sizeof(payload_raw) - 1);
        char jerr[128];

        if (hn <= 0 || pn <= 0) {
            snprintf(err, errlen, "invalid token encoding");
            return -1;
        }
        header_raw[hn] = '\0';
        payload_raw[pn] = '\0';
        header = gw_json_parse((const char *)header_raw, (size_t)hn, jerr, sizeof(jerr));
        payload = gw_json_parse((const char *)payload_raw, (size_t)pn, jerr, sizeof(jerr));
        if (header == NULL || payload == NULL) {
            snprintf(err, errlen, "invalid token payload");
            gw_json_free(header);
            gw_json_free(payload);
            return -1;
        }
    }

    alg = gw_json_str(gw_json_obj_get(header, "alg"), "");
    snprintf(alg_expected, sizeof(alg_expected), "HS%d", route->jwt_alg_bits);
    if (!gw_str_ieq(alg, alg_expected)) {
        snprintf(err, errlen, "unexpected alg '%s'", alg);
        gw_json_free(header);
        gw_json_free(payload);
        return -1;
    }

    memcpy(signed_input, token, hlen + 1 + plen);
    signed_input[hlen + 1 + plen] = '\0';
    digest_len = gw_hmac(alg, route->jwt_secret, strlen(route->jwt_secret), signed_input,
                         hlen + 1 + plen, digest);
    if (digest_len <= 0) {
        snprintf(err, errlen, "unsupported algorithm");
        gw_json_free(header);
        gw_json_free(payload);
        return -1;
    }
    sig_len = b64url_decode_str(dot2 + 1, slen, sig, sizeof(sig));
    if (sig_len != digest_len || !gw_constant_time_eq(sig, digest, (size_t)digest_len)) {
        snprintf(err, errlen, "invalid signature");
        gw_json_free(header);
        gw_json_free(payload);
        return -1;
    }

    now_s = gw_wall_ms() / 1000;
    {
        const gw_json *exp = gw_json_obj_get(payload, "exp");
        const gw_json *nbf = gw_json_obj_get(payload, "nbf");
        const gw_json *iat = gw_json_obj_get(payload, "iat");

        if (exp != NULL) {
            claims->exp = (long long)gw_json_number(exp, 0);
            claims->has_exp = 1;
        }
        if (nbf != NULL) {
            claims->nbf = (long long)gw_json_number(nbf, 0);
            if (now_s + route->jwt_leeway_s < claims->nbf) {
                snprintf(err, errlen, "token not yet valid");
                gw_json_free(header);
                gw_json_free(payload);
                return -1;
            }
        }
        if (iat != NULL) {
            claims->iat = (long long)gw_json_number(iat, 0);
        }
        if (route->jwt_require_exp && !claims->has_exp) {
            snprintf(err, errlen, "exp claim required");
            gw_json_free(header);
            gw_json_free(payload);
            return -1;
        }
        if (claims->has_exp && now_s > claims->exp + route->jwt_leeway_s) {
            snprintf(err, errlen, "token expired");
            gw_json_free(header);
            gw_json_free(payload);
            return -1;
        }
    }

    if (route->jwt_issuer[0] != '\0') {
        const char *iss = gw_json_str(gw_json_obj_get(payload, "iss"), "");
        if (!gw_str_eq(iss, route->jwt_issuer)) {
            snprintf(err, errlen, "issuer mismatch");
            gw_json_free(header);
            gw_json_free(payload);
            return -1;
        }
    }
    if (route->jwt_audience[0] != '\0' && !jwt_check_audience(payload, route->jwt_audience)) {
        snprintf(err, errlen, "audience mismatch");
        gw_json_free(header);
        gw_json_free(payload);
        return -1;
    }

    snprintf(claims->subject, sizeof(claims->subject), "%s",
             gw_json_str(gw_json_obj_get(payload, "sub"), ""));
    snprintf(claims->issuer, sizeof(claims->issuer), "%s",
             gw_json_str(gw_json_obj_get(payload, "iss"), ""));
    snprintf(claims->scope, sizeof(claims->scope), "%s",
             gw_json_str(gw_json_obj_get(payload, "scope"), ""));

    gw_json_free(header);
    gw_json_free(payload);
    return 0;
}
