/* test_crypto.c - SHA-2, HMAC and Base64 known answer tests. */

#include "gw_test.h"

#include "gw_crypto.h"

static void to_hex(const unsigned char *in, size_t n, char *out)
{
    gw_hex_encode(in, n, out);
}

static void test_sha256(void)
{
    char hex[65];
    gw_sha256_hex("abc", 3, hex);
    CHECK_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    gw_sha256_hex("", 0, hex);
    CHECK_STR(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

static void test_hmac_rfc4231(void)
{
    unsigned char key[20];
    unsigned char out[64];
    char hex[129];
    int n;

    memset(key, 0x0b, sizeof(key));
    n = gw_hmac("HS256", key, sizeof(key), "Hi There", 8, out);
    CHECK_INT(n, 32);
    to_hex(out, 32, hex);
    CHECK_STR(hex, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");

    n = gw_hmac("HS512", key, sizeof(key), "Hi There", 8, out);
    CHECK_INT(n, 64);
    to_hex(out, 64, hex);
    CHECK_STR(hex,
              "87aa7cdea5ef619d4ff0b4241a1d6cb02379f4e2ce4ec2787ad0b30545e17cde"
              "daa833b7d6b8a702038b274eaea3f4e4be9d914eeb61f1702e696c203a126854");
}

static void test_base64(void)
{
    char enc[64];
    unsigned char dec[64];
    int n;

    CHECK_INT((int)gw_b64_encode("hello", 5, enc, sizeof(enc), 0), 8);
    CHECK_STR(enc, "aGVsbG8=");
    n = gw_b64_decode(enc, strlen(enc), dec, sizeof(dec), 0);
    CHECK_INT(n, 5);
    CHECK(memcmp(dec, "hello", 5) == 0);

    CHECK_INT((int)gw_b64_encode("\xfb\xff", 2, enc, sizeof(enc), 1), 3);
    CHECK_STR(enc, "-_8");
    n = gw_b64_decode(enc, strlen(enc), dec, sizeof(dec), 1);
    CHECK_INT(n, 2);
}

int main(void)
{
    TEST_BEGIN();
    test_sha256();
    test_hmac_rfc4231();
    test_base64();
    TEST_REPORT();
}
