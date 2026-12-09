#include "elms_auth.h"

#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <string.h>

int elms_auth_verify_token(const char *expected, const char *provided)
{
    if (expected == NULL || provided == NULL)
        return 0;

    size_t elen = strlen(expected);
    size_t plen = strlen(provided);
    if (elen == 0 || elen > ELMS_AUTH_MAX_TOKEN)
        return 0;

    unsigned char a[ELMS_AUTH_MAX_TOKEN], b[ELMS_AUTH_MAX_TOKEN];
    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    memcpy(a, expected, elen);
    if (plen <= ELMS_AUTH_MAX_TOKEN)
        memcpy(b, provided, plen);

    int eq = (CRYPTO_memcmp(a, b, ELMS_AUTH_MAX_TOKEN) == 0) & (elen == plen);
    OPENSSL_cleanse(a, sizeof(a));
    OPENSSL_cleanse(b, sizeof(b));
    return eq ? 1 : 0;
}

int elms_auth_gen_token(char *out, size_t out_cap, size_t random_bytes)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char raw[64];

    if (out == NULL || random_bytes == 0 || random_bytes > sizeof(raw) ||
        out_cap < random_bytes * 2 + 1)
        return -1;
    if (RAND_bytes(raw, (int)random_bytes) != 1)
        return -1;

    for (size_t i = 0; i < random_bytes; i++) {
        out[i * 2]     = hex[(raw[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex[raw[i] & 0x0F];
    }
    out[random_bytes * 2] = '\0';
    OPENSSL_cleanse(raw, sizeof(raw));
    return 0;
}
