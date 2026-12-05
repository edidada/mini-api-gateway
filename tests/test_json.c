/* test_json.c - parser coverage for etcd style documents. */

#include "gw_test.h"

#include "gw_json.h"

int main(void)
{
    TEST_BEGIN();
    const char *doc =
        "{\"header\":{\"cluster_id\":\"1\"},\"kvs\":[{\"key\":\"L3N2Yy9hcGkvMQ==\","
        "\"value\":\"MTAuMC4wLjE6ODA4MA==\"},{\"key\":\"L3N2Yy9hcGkvMg==\","
        "\"value\":\"MTAuMC4wLjI6ODA4MCB3ZWlnaHQ9Mg==\"}],\"count\":\"2\"}";
    char err[128];
    gw_json *v = gw_json_parse(doc, strlen(doc), err, sizeof(err));
    const gw_json *kvs;

    CHECK(v != NULL);
    CHECK_INT(gw_json_type_of(v), GW_JSON_OBJECT);
    kvs = gw_json_obj_get(v, "kvs");
    CHECK_INT((int)gw_json_len(kvs), 2);
    CHECK_STR(gw_json_str(gw_json_obj_get(gw_json_at(kvs, 0), "value"), ""),
              "MTAuMC4wLjE6ODA4MA==");

    CHECK(gw_json_parse("{bad}", 5, err, sizeof(err)) == NULL);
    CHECK(err[0] != '\0');
    gw_json_free(v);

    {
        const char *esc = "{\"a\":\"line\\nquote\\\"end\",\"n\":1.5,\"b\":true,\"z\":null}";
        gw_json *e = gw_json_parse(esc, strlen(esc), err, sizeof(err));
        CHECK(e != NULL);
        CHECK_STR(gw_json_str(gw_json_obj_get(e, "a"), ""), "line\nquote\"end");
        CHECK(gw_json_boolean(gw_json_obj_get(e, "b"), 0));
        CHECK(gw_json_number(gw_json_obj_get(e, "n"), 0) > 1.4);
        gw_json_free(e);
    }

    {
        gw_buf b;
        gw_buf_init(&b, 0);
        gw_json_escape(&b, "a\"b\n");
        CHECK_STR(gw_buf_cstr(&b), "\"a\\\"b\\n\"");
        gw_buf_free(&b);
    }

    TEST_REPORT();
}
