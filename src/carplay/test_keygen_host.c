/* nbt_keygen's prime search (scripts/mbedtls_fast_primes.py) must make the keys Mbed TLS itself makes.
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 * (license: NOTICE.md, "GPLv3 parts")
 *
 * 20 keys from fixed "random" numbers; the checksum is the unchanged library's. Linux with gcc -m32, in the library folder of
 * a build (build/qnx-build-<time>/work/mbedtls-3.6.7/library):
 *   F="-m32 -no-pie -O2 -w -I. -I../include -I../3rdparty/everest/include -I../3rdparty/p256-m"
 *   O=$(ls *.c | grep -v "^keygen_\|^bignum.c\|^bignum_core.c")
 *   gcc $F ../../src/carplay/test_keygen_host.c $O bignum.c bignum_core.c -Wl,--unresolved-symbols=ignore-all -o normal
 *   gcc $F -DMBEDTLS_MPI_WINDOW_SIZE=5 -fomit-frame-pointer ../../src/carplay/test_keygen_host.c $O keygen_bignum.c \
 *       keygen_bignum_core.c -Wl,--unresolved-symbols=ignore-all -o fast
 *   ./normal && ./fast          (exit 0 = the same keys; the toolchain's keygen_*.o can be linked instead of the .c)
 */
#include <stdio.h>
#include "mbedtls/rsa.h"

#define EXPECTED 0x97de6724u

static int numbers(void* state, unsigned char* out, size_t n)
{
    unsigned long long* s = (unsigned long long*)state;
    while (n--) {
        *s ^= *s << 13;
        *s ^= *s >> 7;
        *s ^= *s << 17;
        *out++ = (unsigned char)(*s >> 32);
    }
    return 0;
}

int main(void)
{
    unsigned sum = 0;
    int i;
    size_t k;
    for (i = 1; i <= 20; ++i) {
        unsigned long long state = 0x9e3779b97f4a7c15ULL * i;
        unsigned char n[256], p[128], q[128], d[256];
        mbedtls_rsa_context key;
        mbedtls_rsa_init(&key);
        if (mbedtls_rsa_gen_key(&key, numbers, &state, 2048, 65537) ||
            mbedtls_rsa_export_raw(&key, n, sizeof(n), p, sizeof(p), q, sizeof(q), d, sizeof(d), 0, 0)) {
            printf("key %d: not made\n", i);
            return 1;
        }
        for (k = 0; k < 256; ++k)
            sum = sum * 31 + n[k] + 7 * d[k] + (k < 128 ? 3 * p[k] + 5 * q[k] : 0);
        mbedtls_rsa_free(&key);
    }
    printf("20 keys: %08x, %s\n", sum, sum == EXPECTED ? "ok" : "NOT the unchanged library's");
    return sum != EXPECTED;
}
