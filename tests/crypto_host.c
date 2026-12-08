/* crypto_host.c - ndk_crypto against published test vectors (NIST SHA-256, RFC 4231, RFC 7748). Exit 0 = all ok.
 * Also: `crypto_host x25519 SCALARHEX POINTHEX` prints the result (the Python client cross-checks with it). */
#include <stdio.h>
#include "ndk_crypto.h"

static void unhex(const char *h, uint8_t *o, size_t n) { for (size_t i = 0; i < n; i++) sscanf(h + 2 * i, "%2hhx", &o[i]); }
static void hex(const uint8_t *b, size_t n, char *o) { for (size_t i = 0; i < n; i++) sprintf(o + 2 * i, "%02x", b[i]); }
static int fails;
static void check(const char *what, const uint8_t *got, const char *want, size_t n) {
    char h[129];
    hex(got, n, h);
    int ok = !strcmp(h, want);
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) { printf("  got  %s\n  want %s\n", h, want); fails++; }
}

int main(int argc, char **argv) {
    uint8_t out[32], s[32], p[32];
    if (argc == 4 && !strcmp(argv[1], "x25519")) {
        char h[65];
        unhex(argv[2], s, 32); unhex(argv[3], p, 32);
        ndk_x25519(out, s, p); hex(out, 32, h); printf("%s\n", h);
        return 0;
    }
    ndk_sha256("abc", 3, out);
    check("sha256 abc", out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 32);
    ndk_sha256("", 0, out);
    check("sha256 empty", out, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", 32);
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    ndk_sha256(m, strlen(m), out);
    check("sha256 448 bits", out, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", 32);
    NdkSha256 c; ndk_sha256_init(&c);
    uint8_t a[1000]; memset(a, 'a', sizeof a);
    for (int i = 0; i < 1000; i++) ndk_sha256_update(&c, a, 1000);
    ndk_sha256_final(&c, out);
    check("sha256 million a", out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", 32);
    uint8_t key[131]; memset(key, 0x0b, 20);
    NdkHmac hm; ndk_hmac_init(&hm, key, 20); ndk_hmac_update(&hm, "Hi There", 8); ndk_hmac_final(&hm, out);
    check("hmac rfc4231 #1", out, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", 32);
    memset(key, 0xaa, 131);
    const char *m6 = "Test Using Larger Than Block-Size Key - Hash Key First";
    ndk_hmac_init(&hm, key, 131); ndk_hmac_update(&hm, m6, strlen(m6)); ndk_hmac_final(&hm, out);
    check("hmac rfc4231 #6", out, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", 32);
    unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", s, 32);
    unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", p, 32);
    ndk_x25519(out, s, p);
    check("x25519 rfc7748 5.2 #1", out, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", 32);
    uint8_t ap[32], bp[32], as[32], bs[32], k1[32], k2[32];
    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", as, 32);
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bs, 32);
    ndk_x25519(ap, as, ndk_x25519_base);
    check("x25519 rfc7748 6.1 alice pub", ap, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", 32);
    ndk_x25519(bp, bs, ndk_x25519_base);
    check("x25519 rfc7748 6.1 bob pub", bp, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", 32);
    ndk_x25519(k1, as, bp); ndk_x25519(k2, bs, ap);
    char h[65]; hex(k2, 32, h);
    check("x25519 shared alice == bob", k1, h, 32);
    printf("shared %s\n", h);
    return fails != 0;
}
